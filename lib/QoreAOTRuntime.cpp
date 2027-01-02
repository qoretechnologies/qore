/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreAOTRuntime.cpp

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

#include "qore/intern/QoreJITIncludes.h"
#include "qore/intern/QoreNeverDestroyed.h"
#include "qore/intern/QoreJITException.h"

#include <time.h>
#include <atomic>
#include <cstdlib>
#include <cstring>

#include <qore/ModuleManager.h>
#include <qore/QoreThreadLock.h>
#include <qore/QoreAOT.h>
#include <qore/QoreSandboxManager.h>
#include "qore/intern/QoreAOT.h"
#ifdef DEBUG
#include "qore/intern/ql_debug.h"
#endif
#include "qore/intern/QoreJIT.h"
#include "qore/intern/qore_aot_deps.h"
#include "qore/intern/QoreAOTBinary.h"
#include "qore/intern/QoreForkHandlers.h"
#include "qore/intern/qore_program_private.h"
#include "qore/intern/Variable.h"
#include "qore/intern/GlobalVariableList.h"
#include "qore/intern/FunctionCallNode.h"
#include "qore/intern/QoreNamespaceIntern.h"
#include "qore/intern/FunctionList.h"
#include "qore/intern/QoreClassIntern.h"
#include "qore/intern/qore_enum_decl_private.h"
#include <qore/QoreEnumDecl.h>
#include "qore/intern/StatementBlock.h"
#include "qore/intern/Function.h"
#include "qore/intern/QoreIR.h"
#include "qore/intern/QoreIRBuilder.h"
#include "qore/intern/QoreIRLowering.h"
#include "qore/intern/QoreIRVerifier.h"
#include "qore/intern/QoreIRAnalysis.h"
#include "qore/intern/QoreIRInterpreter.h"
#include "qore/intern/QoreOpcodeRegistry.h"
#include "qore/intern/QoreAOTInstRegistry.h"
#include "qore/intern/QoreAOTExprRegistry.h"
#include "qore/intern/QoreAOTExprNodeRegistry.h"
#include "qore/intern/AssertStatement.h"
#include "qore/intern/CaseNodeRegex.h"
#include "qore/intern/ContextStatement.h"
#include "qore/intern/DebugStatement.h"
#include "qore/intern/ExpressionStatement.h"
#include "qore/intern/ForEachStatement.h"
#include "qore/intern/ForStatement.h"
#include "qore/intern/IfStatement.h"
#include "qore/intern/OnBlockExitStatement.h"
#include "qore/intern/RethrowStatement.h"
#include "qore/intern/ReturnStatement.h"
#include "qore/intern/SwitchStatement.h"
#include "qore/intern/ThrowStatement.h"
#include "qore/intern/TryStatement.h"
#include "qore/intern/WhileStatement.h"

#include "qore/intern/ModuleInfo.h"
#include "qore/intern/VarRefNode.h"
#include "qore/intern/StaticClassVarRefNode.h"
#include "qore/intern/ParseReferenceNode.h"
#include "qore/intern/qore_thread_intern.h"
#include "qore/intern/SelfVarrefNode.h"
#include "qore/intern/ScopedObjectCallNode.h"
#include "qore/intern/QorePseudoMethods.h"
#include "qore/intern/StaticClassVarRefNode.h"
#include "qore/intern/BackquoteNode.h"
#include "qore/intern/QoreDotEvalOperatorNode.h"
#include "qore/intern/QoreHashObjectDereferenceOperatorNode.h"
#include "qore/intern/QoreSquareBracketsOperatorNode.h"
#include "qore/intern/QoreKeysOperatorNode.h"
#include "qore/intern/QoreElementsOperatorNode.h"
#include "qore/intern/QoreExistsOperatorNode.h"
#include "qore/intern/QoreDeleteOperatorNode.h"
#include "qore/intern/QoreRemoveOperatorNode.h"
#include "qore/intern/QoreBackgroundOperatorNode.h"
#include "qore/intern/QoreInstanceOfOperatorNode.h"
#include "qore/intern/ContextrefNode.h"
#include "qore/intern/ContextRowNode.h"
#include "qore/intern/ComplexContextrefNode.h"
#include "qore/intern/QoreTrimOperatorNode.h"
#include "qore/intern/QoreChompOperatorNode.h"
#include "qore/intern/QorePushOperatorNode.h"
#include "qore/intern/QorePopOperatorNode.h"
#include "qore/intern/QoreUnshiftOperatorNode.h"
#include "qore/intern/QoreShiftOperatorNode.h"
#include "qore/intern/QoreListAssignmentOperatorNode.h"
#include "qore/intern/QoreExtractOperatorNode.h"
#include "qore/intern/QoreSpliceOperatorNode.h"
#include "qore/intern/ObjectMethodReferenceNode.h"
#include "qore/intern/CallReferenceNode.h"
#include "qore/intern/QoreCastOperatorNode.h"
#include "qore/intern/ConstantList.h"
#include "qore/intern/QoreRegexMatchOperatorNode.h"
#include "qore/intern/QoreRegexNMatchOperatorNode.h"
#include "qore/intern/QoreRegexSubstOperatorNode.h"
#include "qore/intern/QoreRegexExtractOperatorNode.h"
#include "qore/intern/QoreTransliterationOperatorNode.h"
#include "qore/intern/QoreParseListNode.h"
#include "qore/intern/QoreParseHashNode.h"
#include "qore/intern/CallReferenceCallNode.h"
#include "qore/intern/QoreAssignmentOperatorNode.h"
#include "qore/intern/QorePlusEqualsOperatorNode.h"
#include "qore/intern/QoreMinusEqualsOperatorNode.h"
#include "qore/intern/QorePlusOperatorNode.h"
#include "qore/intern/QoreMinusOperatorNode.h"
#include "qore/intern/QoreMultiplicationOperatorNode.h"
#include "qore/intern/QoreDivisionOperatorNode.h"
#include "qore/intern/QoreModuloOperatorNode.h"
#include "qore/intern/QoreLogicalAndOperatorNode.h"
#include "qore/intern/QoreLogicalOrOperatorNode.h"
#include "qore/intern/QoreLogicalEqualsOperatorNode.h"
#include "qore/intern/QoreLogicalNotEqualsOperatorNode.h"
#include "qore/intern/QoreLogicalAbsoluteEqualsOperatorNode.h"
#include "qore/intern/QoreLogicalAbsoluteNotEqualsOperatorNode.h"
#include "qore/intern/QoreLogicalLessThanOperatorNode.h"
#include "qore/intern/QoreLogicalGreaterThanOperatorNode.h"
#include "qore/intern/QoreLogicalLessThanOrEqualsOperatorNode.h"
#include "qore/intern/QoreLogicalGreaterThanOrEqualsOperatorNode.h"
#include "qore/intern/QoreLogicalComparisonOperatorNode.h"
#include "qore/intern/QoreLogicalNotOperatorNode.h"
#include "qore/intern/QoreNullCoalescingOperatorNode.h"
#include "qore/intern/QoreValueCoalescingOperatorNode.h"
#include "qore/intern/QoreQuestionMarkOperatorNode.h"
#include "qore/intern/QoreRangeOperatorNode.h"
#include "qore/intern/QoreUnaryMinusOperatorNode.h"
#include "qore/intern/QoreUnaryPlusOperatorNode.h"
#include "qore/intern/QoreReadReferenceOperatorNode.h"
#include "qore/intern/QoreBinaryNotOperatorNode.h"
#include "qore/intern/QoreShiftLeftOperatorNode.h"
#include "qore/intern/QoreShiftRightOperatorNode.h"
#include "qore/intern/QoreBinaryAndOperatorNode.h"
#include "qore/intern/QoreBinaryOrOperatorNode.h"
#include "qore/intern/QoreBinaryXorOperatorNode.h"
#include "qore/intern/QorePreIncrementOperatorNode.h"
#include "qore/intern/QorePreDecrementOperatorNode.h"
#include "qore/intern/QorePostIncrementOperatorNode.h"
#include "qore/intern/QorePostDecrementOperatorNode.h"
#include "qore/intern/QoreMultiplyEqualsOperatorNode.h"
#include "qore/intern/QoreDivideEqualsOperatorNode.h"
#include "qore/intern/QoreModuloEqualsOperatorNode.h"
#include "qore/intern/QoreAndEqualsOperatorNode.h"
#include "qore/intern/QoreOrEqualsOperatorNode.h"
#include "qore/intern/QoreXorEqualsOperatorNode.h"
#include "qore/intern/QoreShiftLeftEqualsOperatorNode.h"
#include "qore/intern/QoreShiftRightEqualsOperatorNode.h"
#include "qore/intern/QoreCastOperatorNode.h"
#include "qore/intern/QoreImplicitArgumentNode.h"
#include "qore/intern/QoreImplicitElementNode.h"
#include "qore/intern/ParseReferenceNode.h"
#include "qore/intern/NewComplexTypeNode.h"
#include "qore/intern/QoreSquareBracketsRangeOperatorNode.h"
#include "qore/intern/QoreMapOperatorNode.h"
#include "qore/intern/QoreMapSelectOperatorNode.h"
#include "qore/intern/QoreHashMapOperatorNode.h"
#include "qore/intern/QoreHashMapSelectOperatorNode.h"
#include "qore/intern/QoreSelectOperatorNode.h"
#include "qore/intern/QoreFoldlOperatorNode.h"
#include "qore/intern/QoreIterateOperatorNode.h"
#include "qore/intern/QoreStreamingOperatorNode.h"
#include "qore/intern/FindNode.h"
#include "qore/intern/QoreRegex.h"
#include "qore/intern/QoreRegexSubst.h"
#include "qore/intern/QoreTransliteration.h"
#include "qore/intern/QoreClosureNode.h"
#include "qore/intern/QoreClosureParseNode.h"
#include "qore/intern/qore_list_private.h"
#include "qore/intern/QoreTimeZoneManager.h"
#include "qore/intern/QoreTeardownSafeTls.h"
#include <qore/QoreNumberNode.h>
#include <qore/BinaryNode.h>

#include <cassert>
#include <algorithm>
#include <cctype>
#include <cstring>
#include <string>
#include <chrono>
#include <deque>
#include <map>
#include <limits>
#include <optional>
#include <unordered_map>
#include <set>
#include <unordered_set>
#include <vector>
#include <dlfcn.h>
#include <mutex>
#ifdef DEBUG
#include <condition_variable>
#include <thread>
#include <sys/wait.h>
#endif

// Defined in Function.cpp - collects all local variables from a StatementBlock and nested blocks
extern void collectAllStatementLocals(const StatementBlock* block, std::vector<LocalVar*>& locals);
extern void removeBlockLocalsFromBodyLocals(const StatementBlock* block, std::vector<LocalVar*>& locals);
extern void removeSignatureLocalsFromBodyLocals(std::vector<LocalVar*>& locals, const UserSignature* sig);

// Defined in QoreAOT.cpp - generates unique variant key with parameter types
extern std::string getVariantKey(const char* name, const AbstractQoreFunctionVariant* variant);

static bool isAOTInitFunctionName(const char* name) {
    return name && (!strncmp(name, "__const_init::", 14)
        || !strncmp(name, "__svar_init::", 13)
        || !strncmp(name, "__gvar_init::", 13)
        || !strncmp(name, "__module_init::", 15)
        || !strncmp(name, "__module_del::", 14));
}

static std::string describeAOTClassRef(const char* class_ref);
static std::string normalizeTypePaths(const std::string& sig);
static const QoreMethod* findAOTStaticMethod(const QoreClass* qc, const char* method_name);
static const QoreMethod* findAOTInstanceMethod(const QoreClass* qc, const char* method_name,
        const qore_class_private* class_ctx);
static qore_class_private* getAOTVariantClassContext(const UserVariantBase* uvb);
static std::string makeAOTQualifiedMethodName(const char* class_path, const char* method_name);

static void makeRuntimeDeserializedClosureIRNameUnique(QoreIRFunction& ir, const UserClosureVariant* variant) {
    static std::atomic<uint64_t> closure_ir_counter{0};
    ir.name += "@" + std::to_string(reinterpret_cast<uintptr_t>(variant))
        + "_" + std::to_string(closure_ir_counter.fetch_add(1));
}

static std::string getAOTTypePathForLValue(const QoreTypeInfo* ti) {
    return qore_get_aot_serializable_type_path(ti);
}

static std::string normalizeAOTTypePathForMatch(const char* s) {
    std::string out;
    if (!s) {
        return out;
    }
    out.reserve(strlen(s));
    for (size_t k = 0; s[k]; ++k) {
        if (s[k] == ':' && s[k + 1] == ':') {
            ++k;
            continue;
        }
        out.push_back(s[k]);
    }
    return out;
}

static bool aotLocalTypeMatches(const LocalVar* lv, const char* type_path,
        QoreAOTTypeResolver* type_resolver) {
    if (!lv || !type_path || !*type_path) {
        return true;
    }
    const QoreTypeInfo* declared_ti = lv->getTypeInfo();
    std::string declared_path = qore_get_aot_serializable_type_path(declared_ti);
    std::string lvalue_path = getAOTTypePathForLValue(lv->getTypeInfoForLValue());
    std::string normalized_type_path = normalizeAOTTypePathForMatch(type_path);
    if (normalizeAOTTypePathForMatch(declared_path.c_str()) == normalized_type_path
            || normalizeAOTTypePathForMatch(lvalue_path.c_str()) == normalized_type_path) {
        return true;
    }
    if (!type_resolver) {
        return false;
    }

    std::string type_error;
    // a type that names the type parameters of a generic function (qore#5885)
    const QoreTypeInfo* resolved_ti = type_resolver->resolveForSignature(type_path, type_error,
        qore_aot_get_type_param_owner());
    return resolved_ti && type_error.empty()
        && (QoreTypeInfo::isOutputIdentical(declared_ti, resolved_ti)
            || QoreTypeInfo::isOutputIdentical(lv->getTypeInfoForLValue(), resolved_ti));
}

//! the error of code with a type that could not be made within the stack
static constexpr const char* AOT_TYPE_STACK_ERROR = "there is not enough stack left in this thread for the types of "
    "the code";

//! releases \a ir and sets the error if a type could not be made within the stack since \a refusals was read
/** The next call makes it again; the code would keep a type that accepts no value otherwise
*/
static void qore_aot_check_stack_refusals(std::unique_ptr<QoreIRFunction>& ir, unsigned refusals, std::string& error) {
    if (ir && refusals != qore_get_type_stack_refusals()) {
        ir.reset();
        error = AOT_TYPE_STACK_ERROR;
    }
}

#ifdef DEBUG
//! Test hook: true for the function whose context is treated as if a type of it could not be made within the stack
/** Set with \c QORE_AOT_TEST_REFUSE_CONTEXT; \c "_toplevel" names the top-level code
*/
static bool aotTestRefuseContext(const char* name) {
    static constinit QoreLazyValue<QoreEnvironmentValue> name_setting([]() -> QoreEnvironmentValue {
        return QoreEnvironmentValue("QORE_AOT_TEST_REFUSE_CONTEXT");
    });
    const char* refused = name_setting.get().c_str();
    return refused && *refused && name && !strcmp(refused, name);
}
#endif

static bool isGenericAOTTypePath(const std::string& path) {
    std::string npath = normalizeAOTTypePathForMatch(path.c_str());
    return npath.empty() || npath == "auto" || npath == "*auto" || npath == "any" || npath == "*any";
}

static bool aotLocalTypeKnownMismatch(const LocalVar* lv, const char* type_path,
        QoreAOTTypeResolver* type_resolver) {
    if (!lv || !type_path || !*type_path || aotLocalTypeMatches(lv, type_path, type_resolver)
            || !type_resolver) {
        return false;
    }

    std::string declared_path = qore_get_aot_serializable_type_path(lv->getTypeInfo());
    std::string lvalue_path = getAOTTypePathForLValue(lv->getTypeInfoForLValue());
    std::string serialized_path = normalizeAOTTypePathForMatch(type_path);
    if (isGenericAOTTypePath(declared_path) || isGenericAOTTypePath(lvalue_path)
            || isGenericAOTTypePath(serialized_path)) {
        return false;
    }

    std::string type_error;
    // a type that names the type parameters of a generic function (qore#5885)
    const QoreTypeInfo* resolved_ti = type_resolver->resolveForSignature(type_path, type_error,
        qore_aot_get_type_param_owner());
    return resolved_ti && type_error.empty()
        && !QoreTypeInfo::isOutputIdentical(lv->getTypeInfo(), resolved_ti)
        && !QoreTypeInfo::isOutputIdentical(lv->getTypeInfoForLValue(), resolved_ti);
}

static LocalVar* popMatchingAOTLocal(std::unordered_map<std::string, std::deque<LocalVar*>>& local_map,
        const char* name, const char* type_path, QoreAOTTypeResolver* type_resolver) {
    if (!name || !*name) {
        return nullptr;
    }
    auto it = local_map.find(name);
    if (it == local_map.end() || it->second.empty()) {
        return nullptr;
    }

    auto cit = it->second.end();
    if (type_path && *type_path) {
        for (auto qi = it->second.begin(); qi != it->second.end(); ++qi) {
            if (aotLocalTypeMatches(*qi, type_path, type_resolver)) {
                cit = qi;
                break;
            }
        }
    } else {
        cit = it->second.begin();
    }

    if (cit == it->second.end()) {
        // Keep source-order LocalVar identity even when type-path comparison
        // cannot prove equality.  Reflection/hashdecl-derived paths can
        // stringify differently or fail resolver equality during source-stripped
        // AOT context reconstruction.  The producer and collectAllStatementLocals()
        // both walk locals in source/depth-first order, so consuming the next
        // same-name candidate is safer than creating a fresh LocalVar that cannot
        // match evalTiered's lvstack pre-instantiation.
        cit = it->second.begin();
    }
    LocalVar* rv = *cit;
    it->second.erase(cit);
    return rv;
}

static void removeAOTLocalCandidate(std::unordered_map<std::string, std::deque<LocalVar*>>& local_map,
        const char* name, LocalVar* lv) {
    if (!name || !*name || !lv) {
        return;
    }
    auto it = local_map.find(name);
    if (it == local_map.end()) {
        return;
    }
    auto& locals = it->second;
    auto lit = std::find(locals.begin(), locals.end(), lv);
    if (lit != locals.end()) {
        locals.erase(lit);
    }
}

//! Returns the Program top-level local a serialized binding names, or nullptr
/** @param pgm the Program whose top-level locals are searched
    @param index the variable's index in the top-level local list, or UINT32_MAX if unknown
    @param name the variable's name
    @param type_path the variable's serialized type path
    @param type_resolver resolves @a type_path for comparison with a candidate's type, or nullptr; a candidate is
    rejected only when its type is known not to match (see aotLocalTypeKnownMismatch())

    Without an index, the last matching declaration is returned: a later top-level declaration of the same name
    hides an earlier one for the code parsed after it.
*/
static LocalVar* findAOTTopLevelLocal(QoreProgram* pgm, uint32_t index, const char* name, const char* type_path,
        QoreAOTTypeResolver* type_resolver) {
    if (!pgm || !name || !*name) {
        return nullptr;
    }
    const LVList* top_lvars = qore_program_private::get(*pgm)->sb.getLVList();
    if (!top_lvars) {
        return nullptr;
    }
    auto matches = [name, type_path, type_resolver](LocalVar* lv) -> bool {
        return lv && lv->getName() && !strcmp(lv->getName(), name)
            && !aotLocalTypeKnownMismatch(lv, type_path, type_resolver);
    };
    if (index != UINT32_MAX) {
        return index < top_lvars->size() && matches(top_lvars->lv[index]) ? top_lvars->lv[index] : nullptr;
    }
    for (unsigned i = top_lvars->size(); i > 0; --i) {
        if (matches(top_lvars->lv[i - 1])) {
            return top_lvars->lv[i - 1];
        }
    }
    return nullptr;
}

// ---- Slot Map Context Builder (V2 — no IR re-lowering) ----

// toBitsNB is defined in QoreJITIncludes.h (shared with other JIT files)

static const QoreMethod* resolveAOTSelfMethod(const QoreClass* qc, const char* method_name,
        qore_class_private*& qcp) {
    qcp = qore_class_private::get(*const_cast<QoreClass*>(qc));
    const QoreMethod* m = qcp->parseFindSelfMethod(method_name);
    if (!m) {
        m = qc->findMethod(method_name);
        if (!m) {
            m = findAOTStaticMethod(qc, method_name);
        }
    }
    return m;
}

static qore_class_private* getAOTVariantClassContext(const UserVariantBase* uvb) {
    if (!uvb) {
        return nullptr;
    }

    if (const MethodVariantBase* mvb = dynamic_cast<const MethodVariantBase*>(uvb)) {
        if (const QoreClass* method_class = mvb->getClass()) {
            return qore_class_private::get(*const_cast<QoreClass*>(method_class));
        }
    }

    LocalVar* selfid = uvb->getUserSignature() ? uvb->getUserSignature()->getSelfId() : nullptr;
    const QoreTypeInfo* self_type_info = selfid ? selfid->getTypeInfo() : nullptr;
    const QoreClass* self_class = self_type_info ? QoreTypeInfo::getUniqueReturnClass(self_type_info) : nullptr;
    return self_class ? qore_class_private::get(*const_cast<QoreClass*>(self_class)) : nullptr;
}

static const QoreMethod* findAOTStaticMethod(const QoreClass* qc, const char* method_name) {
    if (!qc || !method_name || !*method_name) {
        return nullptr;
    }

    if (const QoreMethod* m = qc->findStaticMethod(method_name)) {
        return m;
    }
    if (const QoreMethod* m = qore_class_private::get(*const_cast<QoreClass*>(qc))
            ->parseFindLocalStaticMethod(method_name)) {
        return m;
    }

    QoreClassHierarchyIterator hi(*qc);
    size_t hierarchy_count = 0;
    while (hi.next()) {
        if (++hierarchy_count % 100 == 0 && qore_check_cancel(nullptr, "AOT static method hierarchy lookup")) {
            return nullptr;
        }
        const QoreClass& parent_qc = hi.get();
        if (const QoreMethod* m = parent_qc.findStaticMethod(method_name)) {
            return m;
        }
        if (const QoreMethod* m = qore_class_private::get(*const_cast<QoreClass*>(&parent_qc))
                ->parseFindLocalStaticMethod(method_name)) {
            return m;
        }
    }

    return nullptr;
}

static const QoreMethod* findAOTInstanceMethod(const QoreClass* qc, const char* method_name,
        const qore_class_private* class_ctx) {
    if (!qc || !method_name || !*method_name) {
        return nullptr;
    }

    ClassAccess access = Public;
    return qore_class_private::get(*const_cast<QoreClass*>(qc))->runtimeFindCommittedMethodIntern(method_name,
        access, class_ctx);
}

static QoreParseListNode* makeAOTParseArgsFromList(QoreListNode*& call_args) {
    if (!call_args) {
        return nullptr;
    }

    QoreParseListNode* pln = new QoreParseListNode(&loc_builtin);
    ConstListIterator li(call_args);
    while (li.next()) {
        QoreValue v = li.getValue();
        v.refSelf();
        pln->add(v, &loc_builtin);
    }
    call_args->deref(nullptr);
    call_args = nullptr;
    return pln;
}

static std::string makeAOTVariantSignature(const AbstractQoreFunctionVariant* v) {
    std::string rv("(");
    if (v) {
        if (AbstractFunctionSignature* sig = v->getSignature()) {
            const type_vec_t& types = sig->getTypeList();
            for (size_t i = 0; i < types.size(); ++i) {
                if (i && i % 100 == 0 && qore_check_cancel(nullptr, "AOT variant signature formatting")) {
                    return {};
                }
                if (i > 0) {
                    rv.append(",");
                }
                rv.append(qore_get_aot_serializable_type_path(types[i]));
            }
        }
    }
    rv.append(")");
    return rv;
}

static std::string trimAOTSignatureParam(const std::string& str) {
    size_t start = str.find_first_not_of(" \t\r\n");
    if (start == std::string::npos) {
        return {};
    }
    size_t end = str.find_last_not_of(" \t\r\n");
    return str.substr(start, end - start + 1);
}

static std::vector<std::string> splitAOTSignatureParams(const std::string& sig) {
    std::vector<std::string> out;
    if (sig.size() < 2 || sig.front() != '(' || sig.back() != ')') {
        return out;
    }

    std::string cur;
    int angle_depth = 0;
    int paren_depth = 0;
    for (size_t i = 1; i + 1 < sig.size(); ++i) {
        if (i && !(i % 100) && qore_check_cancel(nullptr, "AOT signature parameter splitting")) {
            return {};
        }
        char c = sig[i];
        if (c == '<' && paren_depth == 0) {
            ++angle_depth;
        } else if (c == '>' && paren_depth == 0 && angle_depth > 0) {
            --angle_depth;
        } else if (c == '(') {
            ++paren_depth;
        } else if (c == ')' && paren_depth > 0) {
            --paren_depth;
        }

        if (c == ',' && angle_depth == 0 && paren_depth == 0) {
            out.push_back(trimAOTSignatureParam(cur));
            cur.clear();
            continue;
        }
        cur.push_back(c);
    }

    std::string trimmed = trimAOTSignatureParam(cur);
    if (!trimmed.empty()) {
        out.push_back(std::move(trimmed));
    }
    return out;
}

static std::string stripAOTLeadingColons(std::string path) {
    while (path.rfind("::", 0) == 0) {
        path.erase(0, 2);
    }
    return path;
}

static bool decodeAOTModuleClassRefForMatch(const std::string& class_ref,
        bool& module_qualified, std::string& class_path) {
    static constexpr const char module_prefix[] = "@qore-module:";
    static constexpr size_t module_prefix_len = sizeof(module_prefix) - 1;

    module_qualified = false;
    if (class_ref.rfind(module_prefix, 0) == 0) {
        size_t sep = class_ref.find('\n', module_prefix_len);
        if (sep == std::string::npos) {
            return false;
        }
        module_qualified = true;
        class_path = class_ref.substr(sep + 1);
    } else {
        class_path = class_ref;
    }
    class_path = stripAOTLeadingColons(std::move(class_path));
    return !class_path.empty();
}

static size_t findAOTMatchingTypeClose(const std::string& type_sig, size_t open_pos) {
    assert(open_pos < type_sig.size() && type_sig[open_pos] == '<');

    unsigned depth = 0;
    for (size_t i = open_pos; i < type_sig.size(); ++i) {
        if (type_sig[i] == '<') {
            ++depth;
        } else if (type_sig[i] == '>') {
            assert(depth);
            if (!--depth) {
                return i;
            }
        }
    }
    return std::string::npos;
}

static std::string canonicalizeAOTObjectClassRefsForMatch(const std::string& type_sig) {
    static constexpr const char object_prefix[] = "object<";
    static constexpr const char object_or_nothing_prefix[] = "*object<";
    static constexpr size_t object_prefix_len = sizeof(object_prefix) - 1;
    static constexpr size_t object_or_nothing_prefix_len = sizeof(object_or_nothing_prefix) - 1;

    std::string rv;
    rv.reserve(type_sig.size());

    for (size_t i = 0; i < type_sig.size();) {
        size_t prefix_len = 0;
        if (!type_sig.compare(i, object_or_nothing_prefix_len, object_or_nothing_prefix)) {
            prefix_len = object_or_nothing_prefix_len;
        } else if (!type_sig.compare(i, object_prefix_len, object_prefix)) {
            prefix_len = object_prefix_len;
        }

        if (prefix_len) {
            size_t open_pos = i + prefix_len - 1;
            size_t close_pos = findAOTMatchingTypeClose(type_sig, open_pos);
            if (close_pos != std::string::npos) {
                bool module_qualified = false;
                std::string class_path;
                std::string class_ref = type_sig.substr(open_pos + 1, close_pos - open_pos - 1);
                if (decodeAOTModuleClassRefForMatch(class_ref, module_qualified, class_path)) {
                    rv.append(type_sig, i, prefix_len);
                    rv += class_path;
                    rv += '>';
                    i = close_pos + 1;
                    continue;
                }
            }
        }

        rv += type_sig[i++];
    }
    return rv;
}

static std::string canonicalizeAOTSignatureTypeForMatch(const std::string& type_sig) {
    return canonicalizeAOTObjectClassRefsForMatch(normalizeTypePaths(type_sig));
}

static bool getAOTDirectObjectClassRefForMatch(const std::string& param, bool& or_nothing,
        std::string& class_ref);

static std::string getAOTClassPathTerminalName(const std::string& class_path) {
    std::string stripped = stripAOTLeadingColons(class_path);
    size_t sep = stripped.rfind("::");
    return sep == std::string::npos ? stripped : stripped.substr(sep + 2);
}

static bool aotDirectObjectClassNameParamsCompatible(const std::string& left,
        const std::string& right) {
    bool left_or_nothing = false;
    bool right_or_nothing = false;
    std::string left_class_ref;
    std::string right_class_ref;
    if (!getAOTDirectObjectClassRefForMatch(left, left_or_nothing, left_class_ref)
            || !getAOTDirectObjectClassRefForMatch(right, right_or_nothing, right_class_ref)
            || left_or_nothing != right_or_nothing) {
        return false;
    }

    bool left_module_qualified = false;
    bool right_module_qualified = false;
    std::string left_class_path;
    std::string right_class_path;
    if (!decodeAOTModuleClassRefForMatch(left_class_ref, left_module_qualified, left_class_path)
            || !decodeAOTModuleClassRefForMatch(right_class_ref, right_module_qualified, right_class_path)) {
        return false;
    }
    if (left_class_path == right_class_path) {
        return true;
    }

    // Source-stripped AOT can have one side serialized with the canonical
    // module namespace and the other with the source-visible imported name.
    // Only accept the short-name form when one side is actually unqualified;
    // two different qualified paths remain distinct and overload ambiguity is
    // still handled by the caller.
    bool left_bare = left_class_path.find("::") == std::string::npos;
    bool right_bare = right_class_path.find("::") == std::string::npos;
    return (left_bare || right_bare)
        && getAOTClassPathTerminalName(left_class_path) == getAOTClassPathTerminalName(right_class_path);
}

static bool aotSignatureParamsCompatible(const std::string& left, const std::string& right) {
    if (left == right) {
        return true;
    }

    if (canonicalizeAOTSignatureTypeForMatch(left) == canonicalizeAOTSignatureTypeForMatch(right)) {
        return true;
    }

    return aotDirectObjectClassNameParamsCompatible(left, right);
}

static bool aotSignatureStringsCompatible(const std::string& left_sig, const std::string& right_sig) {
    std::string normalized_left = canonicalizeAOTSignatureTypeForMatch(left_sig);
    std::string normalized_right = canonicalizeAOTSignatureTypeForMatch(right_sig);
    if (normalized_left == normalized_right) {
        return true;
    }

    std::vector<std::string> left_params = splitAOTSignatureParams(normalized_left);
    std::vector<std::string> right_params = splitAOTSignatureParams(normalized_right);
    if (left_params.size() != right_params.size()) {
        return false;
    }
    for (size_t i = 0; i < left_params.size(); ++i) {
        if (i && !(i % 100) && qore_check_cancel(nullptr, "AOT signature string compatibility matching")) {
            return false;
        }
        if (!aotSignatureParamsCompatible(left_params[i], right_params[i])) {
            return false;
        }
    }
    return true;
}

static bool getAOTDirectObjectClassRefForMatch(const std::string& param, bool& or_nothing,
        std::string& class_ref) {
    static constexpr const char object_prefix[] = "object<";
    static constexpr const char object_or_nothing_prefix[] = "*object<";
    static constexpr size_t object_prefix_len = sizeof(object_prefix) - 1;
    static constexpr size_t object_or_nothing_prefix_len = sizeof(object_or_nothing_prefix) - 1;

    std::string normalized = normalizeTypePaths(param);
    size_t prefix_len = 0;
    or_nothing = false;
    if (!normalized.compare(0, object_or_nothing_prefix_len, object_or_nothing_prefix)) {
        prefix_len = object_or_nothing_prefix_len;
        or_nothing = true;
    } else if (!normalized.compare(0, object_prefix_len, object_prefix)) {
        prefix_len = object_prefix_len;
    } else {
        return false;
    }

    size_t open_pos = prefix_len - 1;
    size_t close_pos = findAOTMatchingTypeClose(normalized, open_pos);
    if (close_pos == std::string::npos || close_pos + 1 != normalized.size()) {
        return false;
    }

    class_ref = normalized.substr(open_pos + 1, close_pos - open_pos - 1);
    bool module_qualified = false;
    std::string class_path;
    return decodeAOTModuleClassRefForMatch(class_ref, module_qualified, class_path);
}

static bool aotDirectObjectClassParamMatchesVariant(const std::string& var_param,
        const std::string& target_param, const QoreTypeInfo* variant_ti,
        QoreAOTTypeResolver* type_resolver) {
    if (!type_resolver) {
        return false;
    }

    bool var_or_nothing = false;
    bool target_or_nothing = false;
    std::string var_class_ref;
    std::string target_class_ref;
    if (!getAOTDirectObjectClassRefForMatch(var_param, var_or_nothing, var_class_ref)
            || !getAOTDirectObjectClassRefForMatch(target_param, target_or_nothing, target_class_ref)
            || var_or_nothing != target_or_nothing) {
        return false;
    }

    const QoreClass* variant_qc = QoreTypeInfo::getUniqueReturnClass(variant_ti);
    if (!variant_qc) {
        return false;
    }

    const QoreClass* target_qc = qore_aot_resolve_class_ref(type_resolver->getProgram(),
        target_class_ref.c_str(), false);
    return target_qc && target_qc == variant_qc;
}

static std::string getAOTFunctionKeyPrefix(const std::string& key) {
    size_t paren = key.find('(');
    return paren == std::string::npos ? key : key.substr(0, paren);
}

static bool isAOTScopedTypeBuiltin(const std::string& token) {
    return token == "auto" || token == "any" || token == "binary" || token == "bool"
        || token == "code" || token == "date" || token == "float" || token == "hash"
        || token == "int" || token == "list" || token == "nothing" || token == "number"
        || token == "object" || token == "reference" || token == "softbool"
        || token == "softdate" || token == "softfloat" || token == "softint"
        || token == "softlist" || token == "softnumber" || token == "softstring"
        || token == "string" || token == "timeout" || token == "void";
}

static bool isAOTIdentifierChar(char c) {
    unsigned char uc = static_cast<unsigned char>(c);
    return qore_isalnum(uc) || c == '_';
}

static std::string getAOTEnclosingNamespacePath(const std::string& path) {
    std::string rv = path;
    while (rv.rfind("::", 0) == 0) {
        rv.erase(0, 2);
    }
    size_t sep = rv.rfind("::");
    return sep == std::string::npos ? std::string() : rv.substr(0, sep);
}

static std::string getAOTVariantScopeNamespace(const AbstractQoreFunctionVariant* v) {
    const MethodVariantBase* mvb = dynamic_cast<const MethodVariantBase*>(v);
    const QoreClass* qc = mvb ? mvb->getClass() : nullptr;
    if (!qc) {
        return {};
    }
    return getAOTEnclosingNamespacePath(qc->getNamespacePath());
}

static std::string qualifyAOTTypePathInScope(const std::string& path, const std::string& ns_path) {
    if (ns_path.empty()) {
        return path;
    }

    std::string out;
    out.reserve(path.size() + ns_path.size());
    for (size_t i = 0; i < path.size();) {
        char c = path[i];
        if (qore_isalpha(c) || c == '_') {
            size_t start = i;
            ++i;
            while (i < path.size() && isAOTIdentifierChar(path[i])) {
                ++i;
            }

            std::string token = path.substr(start, i - start);
            bool qualified = i + 1 < path.size() && path[i] == ':' && path[i + 1] == ':';
            bool maybe_type_name = !isAOTScopedTypeBuiltin(token) && !qualified;
            if (maybe_type_name) {
                out.append(ns_path);
                out.append("::");
            }
            out.append(token);
            continue;
        }
        out.push_back(c);
        ++i;
    }
    return out;
}

static bool aotVariantSignatureMatches(const AbstractQoreFunctionVariant* v,
        const std::string& target_sig, QoreAOTTypeResolver* type_resolver,
        const char* scope_path = nullptr) {
    // The slot-map registration path supplies no shared type resolver.  Without
    // one, a parameter type whose path differs only by namespace qualification
    // between the compiled slot and the runtime variant cannot be reconciled and
    // the method is left unregistered as AOT-native (its body becomes a silent
    // no-op).  This affects every category that can carry a qualified name:
    //   - object<class>: stub OMQ::SegmentEventQueue vs builtin Qorus::SegmentEventQueue
    //   - hash<hashdecl>: compiled hash<SlaInfo> vs runtime hash<OMQ::SlaInfo>
    // Bind a fallback resolver to the current (loading) program so the
    // resolve()+isInputIdentical comparison below can run for all such types.
    QoreProgram* fallback_pgm = type_resolver ? nullptr : ::getProgram();
    QoreAOTTypeResolver fallback_resolver(fallback_pgm);
    if (!type_resolver && fallback_pgm) {
        type_resolver = &fallback_resolver;
    }

    std::string var_sig = normalizeTypePaths(makeAOTVariantSignature(v));
    std::string normalized_target_sig = normalizeTypePaths(target_sig);
    if (var_sig == normalized_target_sig) {
        return true;
    }

    std::vector<std::string> var_params = splitAOTSignatureParams(var_sig);
    std::vector<std::string> target_params = splitAOTSignatureParams(normalized_target_sig);
    if (var_params.size() != target_params.size()) {
        return false;
    }

    AbstractFunctionSignature* sig = v ? v->getSignature() : nullptr;
    const type_vec_t* types = sig ? &sig->getTypeList() : nullptr;
    if (!types || types->size() != target_params.size()) {
        return target_params.empty();
    }

    std::string scope_ns = scope_path ? getAOTEnclosingNamespacePath(scope_path) : std::string();
    if (scope_ns.empty()) {
        scope_ns = getAOTVariantScopeNamespace(v);
    }

    for (size_t i = 0; i < target_params.size(); ++i) {
        if (i && !(i % 100) && qore_check_cancel(nullptr, "AOT variant signature semantic matching")) {
            return false;
        }
        if (aotSignatureParamsCompatible(var_params[i], target_params[i])) {
            continue;
        }
        if (aotDirectObjectClassParamMatchesVariant(var_params[i], target_params[i],
                (*types)[i], type_resolver)) {
            continue;
        }
        if (!scope_ns.empty()) {
            std::string scoped_target = normalizeTypePaths(qualifyAOTTypePathInScope(target_params[i], scope_ns));
            if (var_params[i] == scoped_target) {
                continue;
            }
            if (type_resolver) {
                std::string scoped_error;
                const QoreTypeInfo* scoped_ti = type_resolver->resolve(scoped_target.c_str(), scoped_error);
                if (scoped_ti && scoped_error.empty()
                        && QoreTypeInfo::isInputIdentical((*types)[i], scoped_ti)) {
                    continue;
                }
            }
        }
        if (!type_resolver) {
            return false;
        }
        std::string error;
        const QoreTypeInfo* target_ti = type_resolver->resolve(target_params[i].c_str(), error);
        if (!target_ti || !error.empty()) {
            return false;
        }
        if (!QoreTypeInfo::isInputIdentical((*types)[i], target_ti)) {
            return false;
        }
    }
    return true;
}

static const AbstractQoreFunctionVariant* findAOTVariantBySignatureText(MethodFunctionBase* mfb,
        const char* sig_text) {
    if (!mfb || !sig_text) {
        return nullptr;
    }

    if (const AbstractQoreFunctionVariant* v = mfb->findVariantBySignatureText(sig_text)) {
        return v;
    }

    std::string target_sig = normalizeTypePaths(sig_text);
    QoreFunctionIterator vi(*mfb);
    size_t variant_count = 0;
    while (vi.next()) {
        if (++variant_count % 100 == 0 && qore_check_cancel(nullptr, "AOT variant signature lookup")) {
            return nullptr;
        }
        const AbstractQoreFunctionVariant* v = vi.getVariant();
        if (normalizeTypePaths(makeAOTVariantSignature(v)) == target_sig) {
            return v;
        }
    }

    return nullptr;
}

static const AbstractQoreFunctionVariant* resolveAOTConstructorVariant(const QoreClass* qc,
        const QoreListNode* args, const char* class_path, std::string& error) {
    const QoreMethod* constructor = qc ? qc->getConstructor() : nullptr;
    if (!constructor) {
        if (args && !args->empty()) {
            error = "class '";
            error += class_path ? class_path : (qc ? qc->getName() : "<unknown>");
            error += "' has no constructor accepting ";
            error += std::to_string(args->size());
            error += " argument(s)";
        }
        return nullptr;
    }

    ExceptionSink xsink;
    // a variant resolved from the values of the arguments is bound only if the result depends on nothing else: when
    // the search can have depended on whether a variant with QCF_CONDITIONAL_ACCESS can be called now, the call is
    // left to the search made when it runs, as its module tells then whether the variant can be called (qore#8285)
    bool content_dependent = false;
    const QoreFunction* ctor_func = qore_method_private::get(*constructor)->getFunction();
    const AbstractQoreFunctionVariant* variant = ctor_func->runtimeFindVariant(&xsink, args, false, nullptr, nullptr,
        nullptr, nullptr, &content_dependent);
    if (!xsink && ctor_func->searchDependsOnCallableCheck(content_dependent)) {
        return nullptr;
    }
    if (xsink) {
        error = "exception resolving constructor variant for class '";
        error += class_path ? class_path : qc->getName();
        error += "'";
        QoreValue ex_err = xsink.getExceptionErr();
        QoreValue ex_desc = xsink.getExceptionDesc();
        if (ex_err.getType() == NT_STRING) {
            QoreStringValueHelper ex_err_str(ex_err);
            error += ": ";
            error += ex_err_str->c_str();
        }
        if (ex_desc.getType() == NT_STRING) {
            QoreStringValueHelper ex_desc_str(ex_desc);
            error += ": ";
            error += ex_desc_str->c_str();
        }
        xsink.clear();
        return nullptr;
    }
    if (!variant) {
        error = "cannot resolve constructor variant for class '";
        error += class_path ? class_path : qc->getName();
        error += "' with ";
        error += std::to_string(args ? args->size() : 0);
        error += " argument(s)";
    }
    return variant;
}

struct AOTSlotResolutionCache {
    QoreProgram* pgm;
    std::unordered_map<std::string, const FunctionEntry*> functions;
    //! the functions of calls left to other source objects, which can be found by their names alone
    std::unordered_map<std::string, const FunctionEntry*> deferred_source_functions;
    std::unordered_map<std::string, const QoreClass*> classes;
};

static thread_local AOTSlotResolutionCache* current_aot_slot_resolution_cache = nullptr;

class AOTSlotResolutionCacheScope {
public:
    explicit AOTSlotResolutionCacheScope(AOTSlotResolutionCache* cache)
            : previous(current_aot_slot_resolution_cache) {
        current_aot_slot_resolution_cache = cache;
    }

    ~AOTSlotResolutionCacheScope() {
        current_aot_slot_resolution_cache = previous;
    }

private:
    AOTSlotResolutionCache* previous;
};

std::string qore_aot_get_function_identity_name(const FunctionEntry* fe) {
    assert(fe && fe->getNamespace());
    std::string qualified;
    fe->getNamespace()->getPath(qualified);
    // a root function gets the leading "::" and no namespace
    qualified += "::";
    qualified += fe->getName();
    return qualified;
}

static constexpr const char* aot_ref_type_arg_marker = "\ntypeargs:";

// the name of the function of a call reference without the explicit type arguments
static std::string getAOTFunctionRefBaseName(const LocalFunctionCallReferenceNode* fcr) {
    // a function is named by the path of its namespace: when the reference is loaded, the bare name of a function of
    // the root namespace would find the builtin of that name, and that of a function of another namespace the
    // function of that name in the root namespace (\Other::step() would call ::step())
    const FunctionEntry* fe = fcr->getFunctionEntry();
    if (fe && fe->getNamespace()) {
        return qore_aot_get_function_identity_name(fe);
    }
    return fcr->getFunction()->getName();
}

std::string qore_aot_get_function_ref_name(const LocalFunctionCallReferenceNode* fcr) {
    if (!fcr || !fcr->getFunction()) {
        return std::string();
    }
    return qore_aot_encode_function_ref(getAOTFunctionRefBaseName(fcr), fcr->getExplicitTypeParamInstantiation());
}

std::string qore_aot_encode_function_ref(std::string name, const QoreTypeParamInstantiation* inst) {
    // the explicit type arguments (\f<T>()) follow the name: "\ntypeargs:N\n<type path>..."
    if (inst) {
        name += aot_ref_type_arg_marker;
        name += std::to_string(inst->type_args.size());
        for (const QoreTypeInfo* type_arg : inst->type_args) {
            name += "\n";
            name += qore_get_aot_serializable_type_path(type_arg);
        }
    }
    return name;
}

const FunctionEntry* qore_aot_resolve_function_ref(QoreProgram* pgm, const char* encoded,
        const UserSignature* containing_signature, std::vector<const QoreTypeInfo*>& type_args) {
    type_args.clear();
    if (!pgm || !encoded || !*encoded) {
        return nullptr;
    }
    const char* marker = strstr(encoded, aot_ref_type_arg_marker);
    if (!marker) {
        return qore_aot_resolve_function_entry_for_slot(pgm, encoded);
    }
    const std::string name(encoded, marker - encoded);
    const FunctionEntry* fe = qore_aot_resolve_function_entry_for_slot(pgm, name.c_str());
    if (!fe) {
        return nullptr;
    }
    // a named string: count_tail points into it and is read after strtoul() returns
    const std::string rest(marker + strlen(aot_ref_type_arg_marker));
    const size_t count_end = rest.find('\n');
    const std::string count_text = rest.substr(0, count_end);
    char* count_tail = nullptr;
    const unsigned long count = strtoul(count_text.c_str(), &count_tail, 10);
    if (!count_tail || *count_tail || !count) {
        return nullptr;
    }
    QoreAOTTypeResolver type_resolver(pgm);
    size_t path_start = count_end;
    std::vector<const QoreTypeInfo*> resolved;
    for (unsigned long i = 0; i < count; ++i) {
        if (path_start == std::string::npos) {
            return nullptr;
        }
        ++path_start;
        const size_t path_end = rest.find('\n', path_start);
        const std::string path = rest.substr(path_start,
            path_end == std::string::npos ? std::string::npos : path_end - path_start);
        std::string type_error;
        const QoreTypeInfo* type_arg = containing_signature
            ? type_resolver.resolveForSignature(path.c_str(), type_error, containing_signature)
            : type_resolver.resolve(path.c_str(), type_error);
        if (!type_arg || !type_error.empty()) {
            // a type parameter of a generic function cannot be resolved without the signature of that function,
            // which the loader of a nested expression does not have: the reference is made without the explicit type
            // arguments (as the AOT image did before they were recorded) rather than failing to load
            if (!containing_signature && qore_aot_type_path_has_signature_type_param(path.c_str())) {
                return fe;
            }
            return nullptr;
        }
        resolved.push_back(type_arg);
        path_start = path_end;
    }
    type_args = std::move(resolved);
    return fe;
}

LocalFunctionCallReferenceNode* qore_aot_make_function_ref(QoreProgram* pgm, const char* encoded,
        const UserSignature* containing_signature) {
    std::vector<const QoreTypeInfo*> type_args;
    const FunctionEntry* fe = qore_aot_resolve_function_ref(pgm, encoded, containing_signature, type_args);
    QoreFunction* f = fe ? fe->getFunction() : nullptr;
    if (!f) {
        return nullptr;
    }
    LocalFunctionCallReferenceNode* fcr = new LocalFunctionCallReferenceNode(&loc_builtin, f);
    fcr->setFunctionEntry(fe);
    fcr->setExplicitTypeArgs(std::move(type_args));
    return fcr;
}

static const FunctionEntry* resolveAOTFunctionEntryForSlotUncached(QoreProgram* pgm, const char* name,
        bool deferred_source) {
    qore_program_private* pp = qore_program_private::get(*pgm);
    // "::name": the function of the root namespace itself, never the builtin of the same name that the root function
    // index would find first
    if (name[0] == ':' && name[1] == ':' && name[2]) {
        if (FunctionEntry* fe = qore_ns_private::get(*pp->RootNS)->func_list.findNode(name + 2)) {
            return fe;
        }
        return nullptr;
    }
    if (const FunctionEntry* fe = qore_root_ns_private::runtimeFindFunctionEntry(*pp->RootNS, name, LexicalSemanticPolicy{})) {
        return fe;
    }

    // Native slot-map registration in a script batch runs while deserialized
    // functions are still pending.  The namespace tree is populated, but
    // runtimeFindFunctionEntry() rejects committedEmpty() functions; the
    // parse lookup can still see pending same-batch declarations.
    if (strstr(name, "::")) {
        NamedScope nscope(name);
        if (nscope.size() <= 1) {
            return nullptr;
        }
        qore_ns_private* ns = qore_ns_private::get(*pp->RootNS);
        bool full_scope_found = true;
        for (unsigned i = 0; i + 1 < nscope.size(); ++i) {
            QoreNamespace* child = ns->parseFindLocalNamespace(nscope[i]);
            if (!child) {
                full_scope_found = false;
                break;
            }
            ns = qore_ns_private::get(*child);
        }
        if (full_scope_found) {
            if (FunctionEntry* fe = ns->func_list.findNode(nscope.getIdentifier())) {
                return fe;
            }
        }

        // A standalone script fragment records a call that another source object provides with the path of the
        // source manifest, which for a call written without a namespace path can be the namespace of the call (for
        // example OMQ::QDBG_LOG), while the program that links the objects has the function elsewhere: it is found
        // by its name alone, as the parser finds it (qore_aot_resolve_deferred_source_function_entry()).  A name that
        // the compiler recorded for a function it resolved names that function, and finding another one with the same
        // name bound the reference to the wrong function silently (qore#5956)
        if (deferred_source) {
            if (const FunctionEntry* fe = qore_root_ns_private::runtimeFindFunctionEntry(
                    *pp->RootNS, nscope.getIdentifier(), LexicalSemanticPolicy{})) {
                return fe;
            }
        }
    }
    return nullptr;
}

static const FunctionEntry* resolveAOTFunctionEntryForSlot(QoreProgram* pgm, const char* name, bool deferred_source) {
    if (!name || !*name) {
        return nullptr;
    }
    AOTSlotResolutionCache* cache = current_aot_slot_resolution_cache;
    if (!cache || cache->pgm != pgm) {
        return resolveAOTFunctionEntryForSlotUncached(pgm, name, deferred_source);
    }

    std::unordered_map<std::string, const FunctionEntry*>& functions = deferred_source
        ? cache->deferred_source_functions : cache->functions;
    auto i = functions.find(name);
    if (i != functions.end()) {
        return i->second;
    }
    const FunctionEntry* fe = resolveAOTFunctionEntryForSlotUncached(pgm, name, deferred_source);
    if (fe) {
        functions.emplace(name, fe);
    }
    return fe;
}

const FunctionEntry* qore_aot_resolve_function_entry_for_slot(QoreProgram* pgm, const char* name) {
    const FunctionEntry* fe = resolveAOTFunctionEntryForSlot(pgm, name, false);
    if (fe && fe->getFunction()) {
        qore_aot_trace_member_owner(fe->getFunction()->getModuleName(), "resolved function slot");
    }
    return fe;
}

const FunctionEntry* qore_aot_resolve_deferred_source_function_entry(QoreProgram* pgm, const char* name) {
    const FunctionEntry* fe = resolveAOTFunctionEntryForSlot(pgm, name, true);
    if (fe && fe->getFunction()) {
        qore_aot_trace_member_owner(fe->getFunction()->getModuleName(), "resolved function slot");
    }
    return fe;
}

QoreValue qore_aot_make_deferred_function_call(QoreProgram* pgm, const char* name, QoreParseListNode* args) {
    if (!name || !*name) {
        if (args) {
            args->deref();
        }
        return QoreValue();
    }

    const FunctionEntry* fe = qore_aot_resolve_function_entry_for_slot(pgm, "call_function");
    if (!fe) {
        if (args) {
            args->deref();
        }
        return QoreValue();
    }

    QoreParseListNode* dynamic_args = new QoreParseListNode(&loc_builtin);
    dynamic_args->add(new QoreStringNode(name), &loc_builtin);
    if (args) {
        dynamic_args->appendFrom(args);
        args->deref();
    }

    FunctionCallNode* call = new FunctionCallNode(&loc_builtin, fe, dynamic_args);
    call->resolveParseArgs();
    return QoreValue(call);
}

static QoreValue makeDeferredObjectSlotCall(QoreProgram* pgm, const char* class_path, QoreParseListNode* args,
        const QoreTypeInfo* object_type_info) {
    ScopedObjectCallNode* call = new ScopedObjectCallNode(&loc_builtin, class_path, args, object_type_info, pgm);
    if (args) {
        call->resolveParseArgs();
    }
    return QoreValue(call);
}

//! Resolve an expression slot identity to NaN-boxed QoreValue bits
/** Looks up the referenced function/method/class in the program's namespace tree
    and creates the appropriate AST node.
    @param kind the expression kind
    @param ref1 primary reference (function name, class path)
    @param ref2 secondary reference (method name)
    @param pgm the QoreProgram for namespace lookups
    @return NaN-boxed bits, or 0 if unresolvable
*/
bool qore_aot_apply_explicit_type_args(FunctionCallBase& call,
        const QoreAOTStaticMethodRef& method_ref, QoreProgram* pgm,
        const UserSignature* containing_signature) {
    if (!method_ref.explicit_type_args_present) {
        return true;
    }
    const AbstractQoreFunctionVariant* variant = call.getVariant();
    const UserVariantBase* uvb = variant ? variant->getUserVariantBase() : nullptr;
    const UserSignature* callee_signature = uvb ? uvb->getUserSignature() : nullptr;
    // a call whose variant is chosen at run time has no signature here; its type arguments are checked against the
    // variant chosen then, as for the parsed call, which has no owner either (qore#5791)
    if (!method_ref.explicit_type_args_valid || (callee_signature
            && method_ref.explicit_type_arg_paths.size()
                != callee_signature->getTypeParameterCount())) {
        return false;
    }
    QoreTypeParamInstantiation inst;
    inst.owner = callee_signature;
    QoreAOTTypeResolver type_resolver(pgm);
    for (const std::string& path : method_ref.explicit_type_arg_paths) {
        std::string type_error;
        const QoreTypeInfo* type_arg = containing_signature
            ? type_resolver.resolveForSignature(path.c_str(), type_error,
                containing_signature)
            : type_resolver.resolve(path.c_str(), type_error);
        if (!type_arg || !type_error.empty()) {
            return false;
        }
        inst.type_args.push_back(type_arg);
    }
    call.setExplicitTypeParamInstantiation(std::move(inst));
    return true;
}

//! Records why the most recent expression-slot resolution failed.
/** Slot resolution reports failure as a bare 0, which surfaces to the user as an
    "unsupported AOT slot metadata" error naming only the enclosing function -- with no hint that the
    real cause is a symbol that could not be resolved.  This carries the detail from the resolution
    site to the error that is finally reported.

    Thread-local because several Programs can register AOT slots concurrently. */
namespace {
struct aot_slot_resolve_error_tag {};
//! not a thread_local object with a destructor, as code run at exit by the static objects can load modules and read AOT
//! code after exit() destroyed the thread-local objects of its thread (qore#8448)
using aot_slot_resolve_error_tls = QoreTeardownSafeTls<std::string, aot_slot_resolve_error_tag>;
//! returns the object of the current thread, which is created when the thread first uses it
DLLLOCAL std::string& aot_slot_resolve_error() {
    return aot_slot_resolve_error_tls::get();
}
}

//! Records the first error of the expressions read since it was last cleared (qore#6121)
/** A slot whose expression cannot be read leaves the reader at an unknown position in the slot map entry, so the
    reads after it fail for no reason of their own; this keeps the cause, which the reader of the slot map reports
    instead of what fails after it.

    Thread-local because several Programs can read AOT expressions concurrently. */
namespace {
struct aot_expr_read_error_tag {};
//! not a thread_local object with a destructor, as code run at exit by the static objects can load modules and read AOT
//! code after exit() destroyed the thread-local objects of its thread (qore#8448)
using aot_expr_read_error_tls = QoreTeardownSafeTls<std::string, aot_expr_read_error_tag>;
//! returns the object of the current thread, which is created when the thread first uses it
DLLLOCAL std::string& aot_expr_read_error() {
    return aot_expr_read_error_tls::get();
}
}

//! Describes an unresolvable AOT symbol, naming the modules that could have provided it
/** An AOT artifact only references symbols that resolved when it was compiled, so a symbol that
    cannot be resolved now means a module providing it is missing, or is older than the one compiled
    against.  Listing the modules actually loaded in this Program turns an opaque failure into a
    version/staleness comparison the caller can act on.

    @param what the kind of symbol, e.g. \c "function"
    @param sym the symbol name as recorded in the slot map
    @param pgm the Program the symbol was looked up in

    @return a description naming the symbol and the loaded modules */
static std::string describeUnresolvedAOTSymbol(const char* what, const char* sym, QoreProgram* pgm) {
    std::string msg = what;
    msg += " '";
    msg += sym ? sym : "(unnamed)";
    msg += "' could not be resolved; the AOT artifact was compiled against a build where it existed, so a "
        "module providing it is missing or older than the one compiled against";
    if (pgm) {
        ReferenceHolder<QoreListNode> features(qore_program_private::get(*pgm)->getFeatureList(), nullptr);
        if (features && !features->empty()) {
            msg += " (modules loaded here: ";
            ConstListIterator li(*features);
            bool first = true;
            while (li.next()) {
                // note: feature names can be held in inline short string storage (ex: "json"),
                // which has no QoreStringNode, so the data helper must be used to read the bytes
                QoreStringDataHelper f(li.getValue());
                if (!f) {
                    continue;
                }
                if (!first) {
                    msg += ", ";
                }
                first = false;
                msg += f.c_str();
            }
            msg += ")";
        }
    }
    return msg;
}

//! Records why an expression slot could not be resolved, naming the slot that failed
/** The slot loop reports failure only through the function-wide unsupported flag, so without this the
    caller sees "unsupported AOT slot metadata" naming the enclosing function and has no way to tell
    which slot -- of possibly hundreds -- could not be resolved, or why.

    The first failure in a function wins: it is the one that made the function unregisterable, and later
    slots are skipped once the flag is set, so their diagnostics would be less specific.

    @param slot the expression slot ordinal
    @param kind_name the slot's expression kind name, e.g. \c "STATIC_METHOD_CALL"
    @param detail why the slot could not be resolved */
static void setAOTExprSlotResolveError(int slot, const char* kind_name, const std::string& detail) {
    if (!aot_slot_resolve_error().empty()) {
        return;
    }
    std::string msg = "expr slot " + std::to_string(slot);
    if (kind_name && *kind_name) {
        msg += " (";
        msg += kind_name;
        msg += ")";
    }
    msg += ": ";
    msg += detail;
    aot_slot_resolve_error() = std::move(msg);
}

//! Attributes an expression slot's resolution failure to the slot, naming the symbol it references
/** Slot resolution records the unresolved symbol (see describeUnresolvedAOTSymbol()) for the kinds that reference
    one; this moves that detail under the slot's ordinal and kind.  A kind that records no detail is described by its
    serialized references, so a rejected function never reports a bare "unsupported AOT slot metadata" for a symbol
    that a module older than the one compiled against does not provide.

    @param slot the expression slot ordinal
    @param kind_name the slot's expression kind name
    @param ref1 the slot's first serialized reference, if any
    @param ref2 the slot's second serialized reference, if any */
static void recordUnresolvedAOTExprSlot(int slot, const char* kind_name, const char* ref1, const char* ref2) {
    std::string detail;
    detail.swap(aot_slot_resolve_error());
    if (detail.empty()) {
        detail = "the expression could not be resolved";
        if (ref1 && *ref1) {
            detail += " from reference '";
            detail += ref1;
            if (ref2 && *ref2) {
                detail += "', '";
                detail += ref2;
            }
            detail += "'";
        }
    }
    setAOTExprSlotResolveError(slot, kind_name, detail);
}

//! Renders a serialized static-call target as \c Class::method() for diagnostics
static std::string describeAOTStaticCallTarget(const char* class_path, const char* method_name) {
    std::string desc = class_path && *class_path ? class_path : "<unknown class>";
    desc += "::";
    desc += method_name && *method_name ? method_name : "<unknown method>";
    desc += "()";
    return desc;
}

static uint64_t resolveExprSlotIntern(AOTExprKind kind, const char* ref1, const char* ref2,
        QoreProgram* pgm, const UserSignature* containing_signature);

//! resolves an expression slot; the names of the arguments of a named call of a method or a static method resolved
//! at run time by parameter name are written before its reference (see qore_aot_named_call_arg_prefix()) and set on
//! the call node, which binds the arguments by name (see qore_rt_call_with_args_impl())
static uint64_t resolveExprSlot(AOTExprKind kind, const char* ref1, const char* ref2,
        QoreProgram* pgm, const UserSignature* containing_signature = nullptr) {
    if ((kind != AOTExprKind::STATIC_METHOD_CALL && kind != AOTExprKind::SELF_METHOD_CALL) || !ref2) {
        return resolveExprSlotIntern(kind, ref1, ref2, pgm, containing_signature);
    }
    std::string encoded_ref = ref2;
    QoreAOTNamedCallArgs named;
    // the compiled arguments of a call bound at parse time are passed at the positions of their parameters, so
    // only the names of a call resolved at run time are written
    if (qore_aot_parse_named_call_arg_prefix(encoded_ref, named) || named.has_map) {
        return 0;
    }
    uint64_t bits = resolveExprSlotIntern(kind, ref1, encoded_ref.c_str(), pgm, containing_signature);
    if (!bits || !named.has_names) {
        return bits;
    }
    QoreValue val;
    std::memcpy(&val, &bits, sizeof(val));
    AbstractQoreNode* node = val.getInternalNode();
    // a static method call can be resolved to a function call (see qore_aot_resolve_function_entry_for_static_call_
    // fallback()), which is of a class of its own when resolved at run time by parameter name
    if (FunctionCallNode* fcn = dynamic_cast<FunctionCallNode*>(node)) {
        fcn->setRuntimeArgNames(std::move(named.names));
        return toBitsNB(QoreValue(FunctionCallNode::makeRuntimeNamed(fcn)));
    }
    if (FunctionCallBase* call = node ? dynamic_cast<FunctionCallBase*>(node) : nullptr) {
        call->setRuntimeArgNames(std::move(named.names));
        return bits;
    }
    printd(0, "AOT v2: the named call '%s' of an expression slot is not a call\n", ref2);
    val.discard(nullptr);
    return 0;
}

static uint64_t resolveExprSlotIntern(AOTExprKind kind, const char* ref1, const char* ref2,
        QoreProgram* pgm, const UserSignature* containing_signature) {
    if (!pgm) {
        return 0;
    }

    switch (kind) {
        case AOTExprKind::FUNC_CALL: {
            if (!ref1 || !*ref1) {
                return 0;
            }
            // Look up function by name: a call left to another source object by the name of its source, every other
            // exactly by the identity of the function the compiler resolved
            const FunctionEntry* fe = ref2 && !strcmp(ref2, QORE_AOT_DEFERRED_SOURCE_CALL_SLOT)
                ? qore_aot_resolve_deferred_source_function_entry(pgm, ref1)
                : qore_aot_resolve_function_entry_for_slot(pgm, ref1);
            if (!fe) {
                printd(0, "AOT v2: cannot resolve function '%s' for expr slot\n", ref1);
                aot_slot_resolve_error() = describeUnresolvedAOTSymbol("function", ref1, pgm);
                return 0;
            }
            // Create a FunctionCallNode with no args (args handled by native code).
            // Leave FunctionCallNode::pgm unset like normal parsed calls do, so
            // builtins such as load_module() execute in the active runtime
            // program instead of the qmod shadow program used for deserialization.
            FunctionCallNode* fcn = new FunctionCallNode(
                &loc_builtin, fe, static_cast<QoreParseListNode*>(nullptr));
            std::string encoded_ref = ref2 ? ref2 : "";
            // a named call resolved at run time by parameter name: the names of its arguments, written first, before the
            // explicit type arguments
            QoreAOTNamedCallArgs named;
            if (qore_aot_parse_named_call_arg_prefix(encoded_ref, named) || named.has_map) {
                delete fcn;
                return 0;
            }
            if (named.has_names) {
                fcn->setRuntimeArgNames(std::move(named.names));
                fcn = FunctionCallNode::makeRuntimeNamed(fcn);
            }
            // the last marker: a default value in the signature text can have the marker too
            size_t type_arg_pos = encoded_ref.rfind(QORE_AOT_CALL_TYPE_ARGS_MARKER);
            std::string variant_ref = type_arg_pos == std::string::npos
                ? encoded_ref : encoded_ref.substr(0, type_arg_pos);
            const AbstractQoreFunctionVariant* variant = nullptr;
            if (variant_ref.compare(0, 4, "sig:") == 0) {
                if (const AbstractQoreFunctionVariant* v =
                        fe->getFunction()->findVariantBySignatureText(
                            variant_ref.c_str() + 4)) {
                    fcn->setVariant(v);
                    variant = v;
                }
            }
            if (type_arg_pos != std::string::npos) {
                const UserVariantBase* uvb = variant
                    ? variant->getUserVariantBase() : nullptr;
                QoreTypeParamInstantiation inst;
                if (!qore_aot_decode_call_type_args(pgm, encoded_ref.c_str() + type_arg_pos,
                        uvb ? uvb->getUserSignature() : nullptr, containing_signature, inst)) {
                    delete fcn;
                    return 0;
                }
                if (!inst.type_args.empty()) {
                    fcn->setExplicitTypeParamInstantiation(std::move(inst));
                }
            }
            return toBitsNB(QoreValue(fcn));
        }

        case AOTExprKind::STATIC_METHOD_CALL: {
            if (!ref1 || !ref2) {
                return 0;
            }
            QoreAOTStaticMethodRef method_ref(ref2);
            const char* method_name = method_ref.method_name;
            auto makeFunctionCallBits = [&](const FunctionEntry* fe) -> uint64_t {
                if (!fe) {
                    return 0;
                }
                FunctionCallNode* fcn = new FunctionCallNode(
                    &loc_builtin, fe, static_cast<QoreParseListNode*>(nullptr));
                QoreFunction* func = fe->getFunction();
                if (method_ref.sig_text) {
                    if (const AbstractQoreFunctionVariant* v = func
                            ? func->findVariantBySignatureText(method_ref.sig_text) : nullptr) {
                        fcn->setVariant(v);
                    }
                } else if (method_ref.arg_type_sig) {
                    QoreTypeParamInstantiation type_param_instantiation;
                    std::string variant_error;
                    if (const AbstractQoreFunctionVariant* v = qore_aot_resolve_variant_from_arg_type_signature(pgm,
                            func, method_ref.arg_type_sig, nullptr, nullptr, &type_param_instantiation,
                            variant_error)) {
                        fcn->setVariant(v);
                        fcn->setTypeParamInstantiation(std::move(type_param_instantiation));
                    }
                }
                if (!qore_aot_apply_explicit_type_args(*fcn, method_ref, pgm,
                        containing_signature)) {
                    delete fcn;
                    return 0;
                }
                return toBitsNB(QoreValue(fcn));
            };

            // Look up class, then find static method
            const QoreClass* qc = qore_aot_resolve_class_ref(pgm, ref1, false);
            if (!qc) {
                if (const FunctionEntry* fe = qore_aot_resolve_function_entry_for_static_call_fallback(
                        pgm, nullptr, ref1, method_name)) {
                    return makeFunctionCallBits(fe);
                }
                std::string class_desc = describeAOTClassRef(ref1);
                printd(0, "AOT v2: cannot resolve class '%s' for static method '%s'\n",
                    class_desc.c_str(), ref2);
                aot_slot_resolve_error() = describeUnresolvedAOTSymbol("class", class_desc.c_str(), pgm);
                return 0;
            }
            const QoreClass* self_cls = nullptr;
            if (containing_signature) {
                if (LocalVar* selfid = containing_signature->getSelfId()) {
                    self_cls = QoreTypeInfo::getUniqueReturnClass(selfid->getTypeInfo());
                }
            }
            const qore_class_private* call_class_ctx = self_cls
                ? qore_class_private::get(*const_cast<QoreClass*>(self_cls)) : nullptr;
            const QoreMethod* m = qore_aot_local_static_call(qc, method_ref);
            if (!m) {
                m = findAOTStaticMethod(qc, method_name);
            }
            if (!m) {
                if (call_class_ctx && qore_class_private::runtimeCheckSelfClassAccess(*qc, call_class_ctx)) {
                    m = findAOTInstanceMethod(qc, method_name, call_class_ctx);
                } else if (findAOTInstanceMethod(qc, method_name, call_class_ctx)) {
                    const char* caller_name = call_class_ctx ? call_class_ctx->name.c_str() : "<none>";
                    aot_slot_resolve_error() = "cannot call non-static method '" + std::string(qc->getName())
                        + "::" + method_name + "()' from class '" + caller_name + "': '"
                        + qc->getName() + "' is not a base class of '" + caller_name + "'";
                    return 0;
                }
            }
            if (!m) {
                if (const FunctionEntry* fe = qore_aot_resolve_function_entry_for_static_call_fallback(
                        pgm, qc, ref1, method_name)) {
                    return makeFunctionCallBits(fe);
                }
                printd(0, "AOT v2: cannot find class-qualified method '%s::%s'\n", ref1, method_name);
                return 0;
            }
            const AbstractQoreFunctionVariant* resolved_variant = nullptr;
            if (method_ref.sig_text) {
                resolved_variant = qore_aot_resolve_static_method_variant(pgm, m, method_ref, false);
            }
            if (!m->isStatic()) {
                std::string qualified_method_name = makeAOTQualifiedMethodName(ref1, method_name);
                SelfFunctionCallNode* sfcn = new SelfFunctionCallNode(&loc_builtin,
                    strdup(qualified_method_name.c_str()), nullptr, m, qc,
                    qore_class_private::get(*const_cast<QoreClass*>(qc)));
                if (resolved_variant) {
                    sfcn->setVariant(resolved_variant);
                } else if (method_ref.arg_type_sig) {
                    MethodFunctionBase* mfb = qore_method_private::get(*const_cast<QoreMethod*>(m))->getFunction();
                    QoreTypeParamInstantiation type_param_instantiation;
                    std::string variant_error;
                    if (const AbstractQoreFunctionVariant* v = qore_aot_resolve_variant_from_arg_type_signature(pgm,
                            mfb, method_ref.arg_type_sig, nullptr, nullptr, &type_param_instantiation,
                            variant_error)) {
                        sfcn->setVariant(v);
                        sfcn->setTypeParamInstantiation(std::move(type_param_instantiation));
                    }
                }
                if (!qore_aot_apply_explicit_type_args(*sfcn, method_ref, pgm,
                        containing_signature)) {
                    delete sfcn;
                    return 0;
                }
                return toBitsNB(QoreValue(sfcn));
            }
            // Create StaticMethodCallNode
            StaticMethodCallNode* smcn = new StaticMethodCallNode(&loc_builtin, m,
                static_cast<QoreParseListNode*>(nullptr));
            if (resolved_variant) {
                smcn->setVariant(resolved_variant);
            } else if (method_ref.arg_type_sig) {
                MethodFunctionBase* mfb = qore_method_private::get(*const_cast<QoreMethod*>(m))->getFunction();
                QoreTypeParamInstantiation type_param_instantiation;
                std::string variant_error;
                if (const AbstractQoreFunctionVariant* v = qore_aot_resolve_variant_from_arg_type_signature(pgm, mfb,
                        method_ref.arg_type_sig, nullptr, nullptr, &type_param_instantiation, variant_error)) {
                    smcn->setVariant(v);
                    smcn->setTypeParamInstantiation(std::move(type_param_instantiation));
                }
            }
            if (!qore_aot_apply_explicit_type_args(*smcn, method_ref, pgm,
                    containing_signature)) {
                delete smcn;
                return 0;
            }
            return toBitsNB(QoreValue(smcn));
        }

        case AOTExprKind::SELF_METHOD_CALL: {
            if (!ref2 || !*ref2) {
                return 0;
            }
            QoreAOTStaticMethodRef method_ref(ref2);
            if (!method_ref.method_name || !*method_ref.method_name) {
                return 0;
            }
            // ref2 may be qualified ("ClassName::methodName") for explicit base class calls
            // or unqualified ("methodName") for normal self calls — extract unqualified name
            // for method lookup while preserving the full name for NamedScope construction
            const char* method_full_name = method_ref.method_name;
            const char* method_name = method_full_name;
            const char* last_sep = strrchr(method_full_name, ':');
            if (last_sep && last_sep > method_full_name && *(last_sep - 1) == ':') {
                method_name = last_sep + 1;
            }
            // Look up class, then find method
            const QoreClass* qc = nullptr;
            if (ref1 && *ref1) {
                qc = qore_aot_resolve_class_ref(pgm, ref1, false);
            }
            if (!qc) {
                std::string class_desc = describeAOTClassRef(ref1);
                printd(1, "AOT SLOT: cannot resolve class '%s' for self method '%s'\n",
                    class_desc.c_str(), method_full_name);
                return 0;
            }
            if (!strcmp(method_full_name, "copy")) {
                return toBitsNB(QoreValue(new SelfFunctionCallNode(
                    &loc_builtin, strdup(method_full_name), nullptr, qc, true)));
            }
            qore_class_private* qcp = nullptr;
            const QoreMethod* m = resolveAOTSelfMethod(qc, method_name, qcp);
            if (!m) {
                printd(2, "AOT SLOT: deferring self method '%s::%s' to name-based dispatch\n",
                    ref1 ? ref1 : "", method_name);
                SelfFunctionCallNode* deferred = new SelfFunctionCallNode(&loc_builtin, strdup(method_full_name),
                    nullptr, qc, qcp);
                // the explicit type arguments of the call (qore#5818)
                if (!qore_aot_apply_explicit_type_args(*deferred, method_ref, pgm, containing_signature)) {
                    deferred->deref(nullptr);
                    return 0;
                }
                return toBitsNB(QoreValue(deferred));
            }
            const AbstractQoreFunctionVariant* resolved_variant = nullptr;
            QoreTypeParamInstantiation type_param_instantiation;
            if (method_ref.abstract_self_call) {
                // a call to an abstract method: looked up by name at run time, with no variant
            } else if (method_ref.sig_text) {
                resolved_variant = qore_aot_resolve_static_method_variant(pgm, m, method_ref, false);
            } else if (method_ref.arg_type_sig && *method_ref.arg_type_sig) {
                MethodFunctionBase* mfb = qore_method_private::get(*const_cast<QoreMethod*>(m))->getFunction();
                std::string variant_error;
                if (const AbstractQoreFunctionVariant* v = qore_aot_resolve_variant_from_arg_type_signature(pgm, mfb,
                        method_ref.arg_type_sig, qcp, nullptr, &type_param_instantiation, variant_error)) {
                    resolved_variant = v;
                }
            }
            printd(5, "AOT SLOT: resolved self method '%s::%s' -> %p\n", ref1, method_name, m);
            if (m->isStatic()) {
                StaticMethodCallNode* smcn = new StaticMethodCallNode(&loc_builtin, m, nullptr);
                if (resolved_variant) {
                    smcn->setVariant(resolved_variant);
                    if (!type_param_instantiation.type_args.empty()) {
                        smcn->setTypeParamInstantiation(std::move(type_param_instantiation));
                    }
                }
                // the explicit type arguments of the call (qore#5818)
                if (!qore_aot_apply_explicit_type_args(*smcn, method_ref, pgm, containing_signature)) {
                    delete smcn;
                    return 0;
                }
                return toBitsNB(QoreValue(smcn));
            }
            // Use the full ref2 for NamedScope: qualified names ("ClassName::method") produce
            // ns.size() > 1, making evalImpl use the method pointer directly (base class call);
            // unqualified names produce ns.size() == 1 for normal virtual dispatch
            SelfFunctionCallNode* sfcn = new SelfFunctionCallNode(&loc_builtin, strdup(method_full_name), nullptr, m,
                qc, qcp);
            if (method_ref.abstract_self_call) {
                // as SelfFunctionCallNode::parseInitCall() marked it: a call to an abstract method is resolved at run
                // time on the object's class, with no variant, also when it is qualified (Base::m())
                sfcn->setAbstractCall();
            } else if (resolved_variant && !static_cast<const MethodVariantBase*>(resolved_variant)->isAbstract()) {
                // an abstract variant is never bound to a call: parsing binds none
                sfcn->setVariant(resolved_variant);
                if (!type_param_instantiation.type_args.empty()) {
                    sfcn->setTypeParamInstantiation(std::move(type_param_instantiation));
                }
            }
            // the explicit type arguments of the call (qore#5818)
            if (!qore_aot_apply_explicit_type_args(*sfcn, method_ref, pgm, containing_signature)) {
                sfcn->deref(nullptr);
                return 0;
            }
            return toBitsNB(QoreValue(sfcn));
        }

        case AOTExprKind::NEW_OBJECT: {
            if (!ref1 || !*ref1) {
                return 0;
            }
            const QoreClass* qc = qore_aot_resolve_class_ref(pgm, ref1, false);
            if (!qc) {
                std::string class_desc = describeAOTClassRef(ref1);
                printd(0, "AOT v2: cannot resolve class '%s' for new object\n",
                    class_desc.c_str());
                aot_slot_resolve_error() = describeUnresolvedAOTSymbol("class", class_desc.c_str(), pgm);
                return 0;
            }
            const QoreMethod* cons = qc->getConstructor();
            printd(5, "AOT NEW_OBJECT: class='%s' id=%d constructor=%p hm_size=%d\n",
                qc->getName(), qc->getID(), (void*)cons,
                (int)qore_class_private::get(*qc)->hm.size());
            if (cons) {
                const QoreFunction* cf = qore_method_private::get(*cons)->getFunction();
                printd(5, "  constructor vlist=%d\n",
                    (int)cf->numVariants());
                if (cf->numVariants() > 0) {
                    auto* sig = cf->first()->getSignature();
                    printd(5, "  first variant sig='%s' numParams=%d minParams=%d\n",
                        sig->getSignatureText(), sig->numParams(), sig->getMinParamTypes());
                    for (unsigned i = 0; i < sig->numParams(); ++i) {
                        printd(5, "    param[%d] type='%s' hasDefault=%d\n",
                            i, QoreTypeInfo::getName(sig->getParamTypeInfo(i)),
                            sig->hasDefaultArg(i));
                    }
                }
            }
            std::string variant_err;
            const AbstractQoreFunctionVariant* variant = resolveAOTConstructorVariant(qc, nullptr, ref1,
                variant_err);
            if (!variant_err.empty()) {
                printd(0, "AOT v2: %s\n", variant_err.c_str());
                return 0;
            }
            NewObjectCallNode* nocn = new NewObjectCallNode(qc, nullptr);
            if (variant) {
                nocn->setVariant(variant);
            }
            printd(5, "  nocn variant=%p\n", (void*)nocn->getVariant());
            return toBitsNB(QoreValue(nocn));
        }

        case AOTExprKind::SCOPED_NEW_OBJECT: {
            if (!ref1 || !*ref1) {
                return 0;
            }
            const QoreClass* qc = qore_aot_resolve_class_ref(pgm, ref1, false);
            if (!qc) {
                std::string class_desc = describeAOTClassRef(ref1);
                printd(0, "AOT v2: cannot resolve class '%s' for scoped new object\n",
                    class_desc.c_str());
                aot_slot_resolve_error() = describeUnresolvedAOTSymbol("class", class_desc.c_str(), pgm);
                return 0;
            }
            std::string variant_err;
            const AbstractQoreFunctionVariant* variant = resolveAOTConstructorVariant(qc, nullptr, ref1,
                variant_err);
            if (!variant_err.empty()) {
                printd(0, "AOT v2: %s\n", variant_err.c_str());
                return 0;
            }
            ScopedObjectCallNode* socn = new ScopedObjectCallNode(&loc_builtin, qc, nullptr);
            if (variant) {
                socn->setVariant(variant);
            }
            return toBitsNB(QoreValue(socn));
        }

        case AOTExprKind::SELF_VARREF: {
            if (!ref1 || !*ref1) {
                return 0;
            }
            SelfVarrefNode* svn = new SelfVarrefNode(&loc_builtin, strdup(ref1));
            return toBitsNB(QoreValue(svn));
        }

        case AOTExprKind::GLOBAL_VARREF: {
            // Global variable references are normally handled in the loading code
            // (buildContextFromSlotMap) which has access to ctx->globals. This path is a
            // fallback for edge cases. Return 0 to indicate it should be handled elsewhere.
            return 0;
        }

        case AOTExprKind::CONST_NUMBER: {
            if (!ref1 || !*ref1) {
                return 0;
            }
            // ref2 is the precision the value was computed at, absent in artifacts written before
            // QORE_AOT_NUMBER_PRECISION_VERSION.  Rebuilding from digits alone derives a precision from the
            // string LENGTH, which produced a constant that compared unequal to the runtime value (#5461).
            unsigned prec = 0;
            if (ref2 && *ref2) {
                prec = static_cast<unsigned>(strtoul(ref2, nullptr, 10));
            }
            QoreNumberNode* num = prec ? new QoreNumberNode(ref1, prec) : new QoreNumberNode(ref1);
            return toBitsNB(QoreValue(num));
        }

        case AOTExprKind::CONST_STRING: {
            // String literal constant (e.g., "" passed as constructor arg)
            return toBitsNB(QoreValue::makeUtf8StringValue(ref1));
        }

        case AOTExprKind::CONST_BINARY: {
            if (!ref1) {
                return 0;
            }
            // Decode hex-encoded binary data
            size_t hex_len = strlen(ref1);
            size_t bin_len = hex_len / 2;
            SimpleRefHolder<BinaryNode> bin(new BinaryNode);
            if (bin_len > 0) {
                if (bin->preallocate(bin_len)) {
                    qore_throw_bad_alloc();
                }
                unsigned char* dst = static_cast<unsigned char*>(
                    const_cast<void*>(bin->getPtr()));
                for (size_t i = 0; i < bin_len; ++i) {
                    unsigned int byte;
                    sscanf(ref1 + i * 2, "%2x", &byte);
                    dst[i] = static_cast<unsigned char>(byte);
                }
            }
            return toBitsNB(QoreValue(bin.release()));
        }

        case AOTExprKind::CLOSURE_CREATE:
            // Closures require the full AST context — they can't be symbolically
            // resolved from just a name. Mark as resolvable so the function doesn't
            // get flagged as unsupported; the CreateClosure opcode delegates to AST
            // at runtime and will use the expr slot which stores the original
            // QoreClosureParseNode from the parsed source.
            // Return 0 to indicate no resolution needed — the slot will be filled
            // from the re-parsed source at runtime via buildContextForVariant().
            return 0;

        case AOTExprKind::STATIC_VARREF: {
            if (!ref1 || !ref2) {
                return 0;
            }
            const QoreClass* qc = qore_aot_resolve_class_ref(pgm, ref1, false);
            if (!qc) {
                DeferredStaticClassMemberRefNode* node = new DeferredStaticClassMemberRefNode(&loc_builtin, ref1,
                    ref2);
                return toBitsNB(QoreValue(node));
            }
            // Walk the class hierarchy to find the static member.  Source code like
            // `DbDataProvider::table_lookup` where `table_lookup` is defined on
            // `DbDataProviderBase` (a parent class) serializes ref1 as the class
            // in whose scope the reference was made (the derived class), but
            // `findLocalStaticMember` only looks at own-vars — not inherited.
            // Walk parents to match AST-side name resolution.
            const QoreClass* owner_qc = qc;
            const QoreExternalStaticMember* m = qc->findLocalStaticMember(ref2);
            if (!m) {
                QoreClassHierarchyIterator hi(*qc);
                while (hi.next()) {
                    const QoreClass& pqc = hi.get();
                    m = pqc.findLocalStaticMember(ref2);
                    if (m) {
                        owner_qc = &pqc;
                        break;
                    }
                }
            }
            if (!m) {
                DeferredStaticClassMemberRefNode* node = new DeferredStaticClassMemberRefNode(&loc_builtin, ref1,
                    ref2);
                return toBitsNB(QoreValue(node));
            }
            // QoreExternalStaticMember is the public API facade for QoreVarInfo
            QoreVarInfo* vi = const_cast<QoreVarInfo*>(
                reinterpret_cast<const QoreVarInfo*>(m));
            StaticClassVarRefNode* node = new StaticClassVarRefNode(&loc_builtin, ref2,
                *owner_qc, *vi);
            return toBitsNB(QoreValue(node));
        }

        case AOTExprKind::RUNTIME_CONST_REF: {
            if (!ref1 || !*ref1) {
                return 0;
            }
            bool resolved = false;
            QoreValue rv = qore_aot_resolve_constant_path_value(pgm, ref1, true, true, &resolved);
            if (!resolved) {
                printd(0, "AOT v2: cannot resolve constant '%s'\n", ref1);
                aot_slot_resolve_error() = describeUnresolvedAOTSymbol("constant", ref1, pgm);
                return 0;
            }
            return toBitsNB(rv);
        }

        case AOTExprKind::CALL_REF:
        case AOTExprKind::OBJ_METHOD_REF:
            // These need dedicated binary metadata for proper resolution.
            printd(1, "AOT v2: expression kind %d is not supported in serialized metadata\n", (int)kind);
            return 0;

        case AOTExprKind::EXPR_TREE:
            // Handled inline in buildContextFromSlotMap
            return 0;

        case AOTExprKind::HASHDECL_NEW: {
            if (!ref1 || !*ref1) {
                return 0;
            }
            const TypedHashDecl* hd = qore_aot_decode_expr_hashdecl_path(pgm, ref1);
            if (!hd) {
                // a hashdecl with type parameters is resolved with the instantiation of the call (qore#6173)
                if (strstr(ref1, "typeparam<")) {
                    return toBitsNB(QoreValue(new NewHashDeclNode(&loc_builtin, ref1, hashTypeInfo,
                        static_cast<QoreParseListNode*>(nullptr))));
                }
                printd(0, "AOT v2: cannot resolve hashdecl '%s' for new hashdecl\n", ref1);
                aot_slot_resolve_error() = describeUnresolvedAOTSymbol("hashdecl", ref1, pgm);
                return 0;
            }
            // Create a NewHashDeclNode with no args (args handled by native code)
            // the parse's key check is not serialized, so the keys are always checked when the hash is made
            NewHashDeclNode* nhd = new NewHashDeclNode(&loc_builtin, hd,
                static_cast<QoreParseListNode*>(nullptr), true);
            return toBitsNB(QoreValue(nhd));
        }

        // COMPLEX_HASH_NEW and COMPLEX_LIST_NEW are handled inline in the read path
        // (they use 'continue' to skip resolveExprSlot)

        case AOTExprKind::CONST_ENUM: {
            if (!ref1 || !ref2) {
                return 0;
            }
            const QoreNamespace* pns = nullptr;
            const QoreEnumDecl* ed = qore_program_private::get(*pgm)->findEnumCanonical(ref1, pns);
            if (!ed) {
                printd(0, "AOT v2: cannot resolve enum '%s' for const enum\n", ref1);
                aot_slot_resolve_error() = describeUnresolvedAOTSymbol("enum", ref1, pgm);
                return 0;
            }
            const QoreEnumMember* member = ed->findMember(ref2);
            if (!member) {
                printd(0, "AOT v2: cannot find enum member '%s::%s'\n", ref1, ref2);
                std::string member_path = ref1;
                member_path += "::";
                member_path += ref2;
                aot_slot_resolve_error() = describeUnresolvedAOTSymbol("enum member", member_path.c_str(), pgm);
                return 0;
            }
            QoreValue enum_val = QoreValue::makeEnum(member);
            uint64_t bits;
            memcpy(&bits, &enum_val, sizeof(bits));
            return bits;
        }

        case AOTExprKind::GENERIC_EVAL:
        default:
            // Unsupported expression metadata.
            return 0;
    }
}

// ---- Cast Expression Slot Resolver ----

//! Resolves a cast operator expression slot from its serialized representation
static uint64_t resolveCastExprSlot(AOTExprKind kind, const char* ref1, bool or_nothing,
        QoreProgram* pgm) {
    if (!ref1 || !*ref1) {
        return 0;
    }

    switch (kind) {
        case AOTExprKind::CAST_HASHDECL: {
            if (!strcmp(ref1, "hash")) {
                auto* node = new QoreHashDeclCastOperatorNode(&loc_builtin,
                    static_cast<const TypedHashDecl*>(nullptr), QoreValue(), or_nothing);
                return toBitsNB(QoreValue(node));
            }
            const TypedHashDecl* hd = qore_aot_decode_expr_hashdecl_path(pgm, ref1);
            if (!hd && (!ref1 || !*ref1)) {
                printd(0, "AOT v2: cannot resolve hashdecl '%s' for cast\n", ref1);
                return 0;
            }
            // Use empty hash as inner expression (default for top-level slot resolution)
            auto* node = hd
                ? new QoreHashDeclCastOperatorNode(&loc_builtin, hd, QoreValue(new QoreHashNode(autoTypeInfo)),
                    or_nothing)
                : new QoreHashDeclCastOperatorNode(&loc_builtin, ref1, QoreValue(new QoreHashNode(autoTypeInfo)),
                    or_nothing);
            return toBitsNB(QoreValue(node));
        }
        case AOTExprKind::CAST_COMPLEX_HASH: {
            std::string type_error;
            QoreAOTTypeResolver type_resolver(pgm);
            // a type parameter of the code's function is resolved as that function's (qore#6261)
            const QoreTypeInfo* ti = type_resolver.resolveForSignature(ref1, type_error,
                qore_aot_get_type_param_owner());
            if (!ti) {
                printd(0, "AOT v2: cannot resolve type '%s' for complex hash cast: %s\n",
                    ref1, type_error.c_str());
                return 0;
            }
            auto* node = new QoreComplexHashCastOperatorNode(&loc_builtin, ti, QoreValue(), or_nothing);
            return toBitsNB(QoreValue(node));
        }
        case AOTExprKind::CAST_COMPLEX_LIST: {
            if (!strcmp(ref1, "list")) {
                auto* node = new QoreComplexListCastOperatorNode(&loc_builtin, nullptr, QoreValue(), or_nothing);
                return toBitsNB(QoreValue(node));
            }
            std::string type_error;
            QoreAOTTypeResolver type_resolver(pgm);
            const QoreTypeInfo* ti = type_resolver.resolve(ref1, type_error);
            if (!ti) {
                printd(0, "AOT v2: cannot resolve type '%s' for complex list cast: %s\n",
                    ref1, type_error.c_str());
                return 0;
            }
            auto* node = new QoreComplexListCastOperatorNode(&loc_builtin, ti, QoreValue(), or_nothing);
            return toBitsNB(QoreValue(node));
        }
        case AOTExprKind::CAST_CLASS: {
            if (!strcmp(ref1, "object")) {
                auto* node = new QoreClassCastOperatorNode(&loc_builtin, nullptr, QoreValue(), or_nothing);
                return toBitsNB(QoreValue(node));
            }
            std::string type_path;
            ref1 = qore_aot_split_class_cast(ref1, type_path);
            const QoreTypeInfo* cast_type = nullptr;
            if (!type_path.empty()) {
                std::string type_error;
                QoreAOTTypeResolver type_resolver(pgm);
                // a type parameter of the code's function is resolved as that function's (qore#6261)
                cast_type = type_resolver.resolveForSignature(type_path.c_str(), type_error,
                    qore_aot_get_type_param_owner());
                if (!cast_type) {
                    printd(0, "AOT v2: cannot resolve type '%s' for class cast: %s\n", type_path.c_str(),
                        type_error.c_str());
                    return 0;
                }
            }
            const QoreClass* qc = qore_aot_resolve_class_ref(pgm, ref1, false);
            if (!qc) {
                std::string class_desc = describeAOTClassRef(ref1);
                printd(0, "AOT v2: cannot resolve class '%s' for cast\n",
                    class_desc.c_str());
                return 0;
            }
            auto* node = new QoreClassCastOperatorNode(&loc_builtin, qc, QoreValue(), or_nothing, cast_type);
            return toBitsNB(QoreValue(node));
        }
        case AOTExprKind::CAST_ENUM: {
            std::string type_error;
            QoreAOTTypeResolver type_resolver(pgm);
            const QoreTypeInfo* ti = type_resolver.resolve(ref1, type_error);
            if (!ti) {
                printd(0, "AOT v2: cannot resolve type '%s' for enum cast: %s\n",
                    ref1, type_error.c_str());
                return 0;
            }
            // the type of an "or nothing" cast (*Enum) is not an enum itself; as when the cast is parsed (qore#6125)
            const QoreEnumDecl* ed = or_nothing ? QoreTypeInfo::getReturnEnum(ti)
                : QoreTypeInfo::getUniqueReturnEnum(ti);
            if (!ed) {
                printd(0, "AOT v2: cannot extract enum from type '%s' for cast\n", ref1);
                return 0;
            }
            auto* node = new QoreEnumCastOperatorNode(&loc_builtin, ed, ti, QoreValue(), or_nothing);
            return toBitsNB(QoreValue(node));
        }
        case AOTExprKind::CAST_SCALAR: {
            std::string type_error;
            QoreAOTTypeResolver type_resolver(pgm);
            const QoreTypeInfo* ti = type_resolver.resolve(ref1, type_error);
            if (!ti || !QoreScalarCastOperatorNode::isSupportedCastType(ti)) {
                printd(0, "AOT v2: cannot resolve scalar type '%s' for cast: %s\n",
                    ref1, type_error.c_str());
                return 0;
            }
            auto* node = new QoreScalarCastOperatorNode(&loc_builtin, ti, QoreValue(), or_nothing);
            return toBitsNB(QoreValue(node));
        }
        default:
            return 0;
    }
}

// ---- Inline IR Expression Reader ----

//! Read one expression from inline closure/handler IR binary data.
/** Used by readExprCb lambdas in buildContextFromSlotMap to deserialize expressions
    stored inline in closure and handler IR bodies. The format is produced by
    classifyAndWriteExpr(): kind(u8) + kind-specific data (stringrefs, recursive exprs).

    For NEW_OBJECT/SCOPED_NEW_OBJECT: class_path(stringref)
    + [object_type_path(stringref)] + num_args(u8) + N×readOneExpr().

    @param rdr binary reader (for readStringRef)
    @param p current read pointer (advanced by reading)
    @param e end of valid data
    @param err set to error message on failure
    @param pgm the Qore program (for symbol resolution)
    @param locals LocalVar* array for LOCAL_VARREF resolution (may be null)
    @param num_locals number of entries in locals
    @param globals Var* array for GLOBAL_VARREF resolution (may be null)
    @param num_globals number of entries in globals
    @return reconstructed expression, or NOTHING on failure
*/
static constexpr const char* AOT_RUNTIME_CLASS_REF_MODULE_PREFIX = "@qore-module:";
static constexpr size_t AOT_RUNTIME_CLASS_REF_MODULE_PREFIX_LEN = 13;

struct AOTClassRef {
    const char* path = nullptr;
    const char* module = nullptr;
    std::string path_storage;
    std::string module_storage;
};

static AOTClassRef decodeAOTClassRef(const char* class_ref) {
    AOTClassRef ref;
    if (!class_ref) {
        return ref;
    }

    if (!strncmp(class_ref, AOT_RUNTIME_CLASS_REF_MODULE_PREFIX,
            AOT_RUNTIME_CLASS_REF_MODULE_PREFIX_LEN)) {
        const char* module_start = class_ref + AOT_RUNTIME_CLASS_REF_MODULE_PREFIX_LEN;
        const char* sep = strchr(module_start, '\n');
        if (sep) {
            ref.module_storage.assign(module_start, sep - module_start);
            ref.path_storage.assign(sep + 1);
            ref.module = ref.module_storage.c_str();
            ref.path = ref.path_storage.c_str();
            return ref;
        }
    }

    ref.path = class_ref;
    return ref;
}

static bool isAOTBareClassIdentifier(const char* class_path) {
    if (!class_path || !*class_path || !qore_isalpha(*class_path)
            && *class_path != '_') {
        return false;
    }
    for (const char* p = class_path + 1; *p; ++p) {
        if (!isAOTIdentifierChar(*p)) {
            return false;
        }
    }
    return true;
}

static bool isAOTNamespaceUnder(const qore_ns_private* ns, const qore_ns_private* root) {
    for (const qore_ns_private* cur = ns; cur; cur = cur->parent) {
        if (cur == root) {
            return true;
        }
    }
    return false;
}

static const QoreClass* resolveAOTBareClassRefByNamespacePriority(QoreProgram* pgm, const char* class_name) {
    if (!pgm || !isAOTBareClassIdentifier(class_name)) {
        return nullptr;
    }

    qore_program_private* pp = qore_program_private::get(*pgm);
    qore_ns_private* root = qore_ns_private::get(*pp->RootNS);
    qore_ns_private* qore_ns = nullptr;
    if (QoreNamespace* qore_ns_obj = root->parseFindLocalNamespace("Qore")) {
        qore_ns = qore_ns_private::get(*qore_ns_obj);
    }

    const QoreClass* best_qore = nullptr;
    unsigned best_qore_depth = 0;
    bool ambiguous_qore = false;
    const QoreClass* best_other = nullptr;
    unsigned best_other_depth = 0;
    bool ambiguous_other = false;

    QorePrivateNamespaceIterator nsi(root);
    while (nsi.next()) {
        qore_ns_private* ns = nsi.get();
        const QoreClass* qc = ns->parseFindLocalClass(class_name);
        if (!qc) {
            continue;
        }

        if (qore_ns && isAOTNamespaceUnder(ns, qore_ns)) {
            if (!best_qore || ns->depth < best_qore_depth) {
                best_qore = qc;
                best_qore_depth = ns->depth;
                ambiguous_qore = false;
            } else if (ns->depth == best_qore_depth && qc != best_qore) {
                ambiguous_qore = true;
            }
            continue;
        }

        if (!best_other || ns->depth < best_other_depth) {
            best_other = qc;
            best_other_depth = ns->depth;
            ambiguous_other = false;
        } else if (ns->depth == best_other_depth && qc != best_other) {
            ambiguous_other = true;
        }
    }

    if (best_qore) {
        return ambiguous_qore ? nullptr : best_qore;
    }
    return ambiguous_other ? nullptr : best_other;
}

static const QoreClass* resolveAOTClassRefInProgram(QoreProgram* pgm,
        const AOTClassRef& ref, bool pseudo) {
    const char* class_path = ref.path;
    if (!pgm || !class_path || !*class_path) {
        return nullptr;
    }

    qore_program_private* pp = qore_program_private::get(*pgm);
    // A module-tagged reference carries the declaration path. A single component denotes its root
    // namespace, even when unqualified source lookup would select a builtin with the same name (#7422).
    if (ref.module && *ref.module && !pseudo) {
        const char* path = !strncmp(class_path, "::", 2) ? class_path + 2 : class_path;
        if (*path && !strstr(path, "::")) {
            const auto* root = qore_root_ns_private::get(*pp->RootNS);
            qore_root_ns_private::RuntimeNamespaceReadLocker lock(root);
            return root->classList.find(path);
        }
    }
    const qore_ns_private* found_ns = nullptr;
    const QoreClass* qc = qore_root_ns_private::runtimeFindClassByPath(
        *pp->RootNS, class_path, found_ns);
    if (!qc && class_path[0] == ':' && class_path[1] == ':') {
        qc = qore_root_ns_private::runtimeFindClassByPath(*pp->RootNS,
            class_path + 2, found_ns);
    }
    if (!qc) {
        // AOT metadata is emitted from source parse, where private/internal
        // classes in the target Program are valid constructor/type targets.
        // Runtime lookup only sees public committed maps, and the current
        // thread can be executing another Program (for example a Qorus system
        // service calling into shared core code), so resolve against the target
        // Program's parse namespace directly.
        const char* req_path = class_path;
        if (req_path[0] == ':' && req_path[1] == ':') {
            req_path += 2;
        }
        if (*req_path) {
            // the parse lookup reads the parse options of the current Program, which is not set on a thread that
            // loads a compiled program, and can be another Program; the options of the target Program apply
            // (qore#6026); a lookup, which runs no code of the Program, so the Program is only made current, not
            // entered (qore#6185)
            QoreProgramContextHelper pch(pgm);
            qc = qore_root_ns_private::parseFindClass(*pp->RootNS, &loc_builtin, req_path);
        }
    }
    if (!qc && !pseudo) {
        qc = resolveAOTBareClassRefByNamespacePriority(pgm, class_path);
    }
    if (!qc && pseudo) {
        qc = qore_pseudo_find_class_by_path(class_path);
    }
    if (!qc) {
        const char* req_path = class_path;
        if (req_path[0] == ':' && req_path[1] == ':') {
            req_path += 2;
        }
        // the class that the path names has the last component of the path as its name: the path given to the
        // constructor of a builtin class can be the path of its namespace or of another class, which does not name
        // it (qore#8648)
        const char* class_name = req_path;
        for (const char* p = strstr(req_path, "::"); p; p = strstr(p + 2, "::")) {
            class_name = p + 2;
        }
        QorePrivateNamespaceIterator nsi(qore_ns_private::get(*pp->RootNS));
        while (nsi.next()) {
            ConstClassListIterator cli(nsi.get()->classList);
            while (cli.next()) {
                const QoreClass* c = cli.get();
                const char* cpath = c ? c->getPath() : nullptr;
                if (!cpath || !*cpath || strcmp(c->getName(), class_name)) {
                    continue;
                }
                if (!strcmp(cpath, class_path)) {
                    return c;
                }
                if (cpath[0] == ':' && cpath[1] == ':' && !strcmp(cpath + 2, req_path)) {
                    return c;
                }
            }
        }
    }
    return qc;
}

const QoreClass* qore_aot_select_module_class(const QoreClass* qc, const QoreClass* module_qc, const char* module) {
    // the class of the module's Program is refused only when it is another class than the consumer's and is not the
    // module's own: the class is the same when the private data is (not the wrapper: a binary module such as jni gives
    // each Program its own wrapper of a class that it creates once, sharing its private data, qore#7858); a class with
    // other private data (also one of the same name and path, or of another class loader) stays a different class
    if (module_qc && (!qc || qore_class_private::get(*module_qc) != qore_class_private::get(*qc))
            && (!module_qc->getModuleName() || strcmp(module, module_qc->getModuleName()))) {
        return nullptr;
    }
    return module_qc;
}

//! Returns true if the module was compiled into the executable whose Program is given
/** The declarations of such a module are in the executable's Program, and compiled code takes them only from there.
*/
static bool aotProgramContainsModule(QoreProgram* pgm, const char* module) {
    const std::unordered_set<std::string>& contained = qore_program_private::get(*pgm)->contained_aot_modules;
    return !contained.empty() && contained.find(module) != contained.end();
}

const QoreClass* qore_aot_resolve_class_ref(QoreProgram* pgm,
        const char* class_ref, bool pseudo) {
    AOTSlotResolutionCache* cache = current_aot_slot_resolution_cache;
    std::string cache_key;
    if (cache && cache->pgm == pgm && class_ref && *class_ref) {
        cache_key.reserve(strlen(class_ref) + 1);
        cache_key.push_back(pseudo ? 'P' : 'C');
        cache_key.append(class_ref);
        auto i = cache->classes.find(cache_key);
        if (i != cache->classes.end()) {
            qore_aot_trace_member_owner(i->second->getModuleName(), "resolved class slot");
            return i->second;
        }
    }

    AOTClassRef ref = decodeAOTClassRef(class_ref);
    const QoreClass* qc = resolveAOTClassRefInProgram(pgm, ref, pseudo);
    if (ref.module && *ref.module) {
        const char* owner = qc ? qc->getModuleName() : nullptr;
        if (!owner || ref.module_storage != owner) {
            // A transitive dependency need not re-export the class. The consumer
            // can even declare a different class with the same namespace path.
            // A class that several modules contribute (one that a binary module
            // creates on demand for each Program that imports it, such as a Java
            // class of the jni module) has the owner tag of the first one, which
            // depends on the order in which the modules were loaded: the class
            // that the module's Program has is the module's class whatever its
            // tag (issue #6971)
            if (pgm && aotProgramContainsModule(pgm, ref.module)) {
                // the class was read into the executable's Program without an owner tag: a class with the tag of
                // another module is not the class of this module
                if (owner) {
                    qc = nullptr;
                }
            } else if (QoreAbstractModule* module = QMM.findModule(ref.module)) {
                qc = qore_aot_select_module_class(qc, resolveAOTClassRefInProgram(module->getModuleProgram(), ref,
                    pseudo), ref.module);
            } else if (owner) {
                // the module is not loaded yet: the class is the module's own if the module is the one being loaded
                // into the Program (a compiled module referring to its own class, #6971)
                const char* loading = get_module_context_name();
                if (!loading || ref.module_storage != loading) {
                    qc = nullptr;
                }
            }
        }
    }
    if (qc && cache && cache->pgm == pgm) {
        cache->classes.emplace(std::move(cache_key), qc);
    }
    if (qc) {
        qore_aot_trace_member_owner(qc->getModuleName(), "resolved class slot");
    }
    return qc;
}

static std::string describeAOTClassRef(const char* class_ref) {
    AOTClassRef ref = decodeAOTClassRef(class_ref);
    if (!ref.module || !*ref.module) {
        return ref.path ? ref.path : "(null)";
    }
    std::string rv(ref.path ? ref.path : "(null)");
    rv += " [module ";
    rv += ref.module;
    rv += "]";
    return rv;
}

static std::string makeAOTQualifiedMethodName(const char* class_path, const char* method_name) {
    AOTClassRef ref = decodeAOTClassRef(class_path);
    std::string rv(ref.path && *ref.path ? ref.path : (class_path ? class_path : ""));
    if (!rv.empty()) {
        rv += "::";
    }
    rv += method_name ? method_name : "";
    return rv;
}

static void stripAOTLeadingScope(std::string& path) {
    if (path.size() >= 2 && path[0] == ':' && path[1] == ':') {
        path.erase(0, 2);
    }
}

static void addAOTFunctionCandidate(std::vector<std::string>& candidates,
        std::string ns_path, const char* method_name) {
    if (!method_name || !*method_name) {
        return;
    }
    stripAOTLeadingScope(ns_path);
    if (ns_path.empty()) {
        return;
    }
    ns_path += "::";
    ns_path += method_name;
    if (std::find(candidates.begin(), candidates.end(), ns_path) == candidates.end()) {
        candidates.push_back(std::move(ns_path));
    }
}

static bool aotFunctionPathMatchesSuffix(const std::string& full_path, const std::string& suffix) {
    if (full_path == suffix) {
        return true;
    }
    if (full_path.size() <= suffix.size()) {
        return false;
    }
    size_t pos = full_path.size() - suffix.size();
    return full_path.compare(pos, suffix.size(), suffix) == 0
        && pos >= 2 && full_path[pos - 1] == ':' && full_path[pos - 2] == ':';
}

static const FunctionEntry* findUniqueAOTFunctionBySuffix(QoreProgram* pgm,
        const char* terminal_name, const std::string& suffix) {
    if (!pgm || !terminal_name || !*terminal_name || suffix.empty()) {
        return nullptr;
    }

    qore_program_private* pp = qore_program_private::get(*pgm);
    qore_ns_private* root_ns = qore_ns_private::get(*pp->RootNS);
    const FunctionEntry* match = nullptr;
    unsigned matches = 0;
    size_t visited = 0;
    bool cancelled = false;

    std::function<void(qore_ns_private*)> walk = [&](qore_ns_private* ns) {
        if (!ns || cancelled || matches > 1) {
            return;
        }
        if (++visited % 100 == 0 && qore_check_cancel(nullptr, "AOT function suffix lookup")) {
            cancelled = true;
            return;
        }

        if (FunctionEntry* fe = ns->func_list.findNode(terminal_name)) {
            std::string full_path;
            ns->getPath(full_path);
            if (!full_path.empty()) {
                full_path += "::";
            }
            full_path += terminal_name;
            if (aotFunctionPathMatchesSuffix(full_path, suffix)) {
                match = fe;
                ++matches;
                if (matches > 1) {
                    return;
                }
            }
        }

        for (auto ni = ns->nsl.nsmap.begin(), ne = ns->nsl.nsmap.end(); ni != ne; ++ni) {
            if (ni->second) {
                walk(qore_ns_private::get(*ni->second));
                if (cancelled || matches > 1) {
                    return;
                }
            }
        }
    };

    walk(root_ns);
    return matches == 1 ? match : nullptr;
}

const FunctionEntry* qore_aot_resolve_function_entry_for_static_call_fallback(
        QoreProgram* pgm, const QoreClass* qc, const char* class_ref, const char* method_name) {
    if (!pgm || !method_name || !*method_name) {
        return nullptr;
    }

    AOTClassRef ref = decodeAOTClassRef(class_ref);
    std::vector<std::string> candidates;
    addAOTFunctionCandidate(candidates, ref.path ? ref.path : "", method_name);

    if (qc) {
        qore_class_private* qcp = qore_class_private::get(*const_cast<QoreClass*>(qc));
        // the path is read under the lock that is taken before the namespace is destroyed; no reference to the
        // Program that owns it is taken, as its release could delete the Program under a resolver lock (qore#8155)
        if (qcp) {
            std::string ns_path;
            bool found = false;
            qcp->withNamespaceLocked([&ns_path, &found](const qore_ns_private& cns) {
                cns.getPath(ns_path);
                found = true;
            });
            if (found) {
                addAOTFunctionCandidate(candidates, std::move(ns_path), method_name);
            }
        }
    }

    for (const std::string& candidate : candidates) {
        if (const FunctionEntry* fe = qore_aot_resolve_function_entry_for_slot(pgm, candidate.c_str())) {
            return fe;
        }
    }

    if (ref.module && *ref.module && !aotProgramContainsModule(pgm, ref.module)) {
        if (QoreProgram* module_pgm = MM.findUserModuleProgram(ref.module)) {
            for (const std::string& candidate : candidates) {
                if (const FunctionEntry* fe = qore_aot_resolve_function_entry_for_slot(
                        module_pgm, candidate.c_str())) {
                    return fe;
                }
            }
        }
    }

    std::string suffix(ref.path ? ref.path : "");
    stripAOTLeadingScope(suffix);
    if (!suffix.empty()) {
        suffix += "::";
        suffix += method_name;
        if (const FunctionEntry* fe = findUniqueAOTFunctionBySuffix(pgm, method_name, suffix)) {
            return fe;
        }
    }

    return nullptr;
}

struct AOTEncodedMethodRef {
    const char* method_name = nullptr;
    const char* variant_class_path = nullptr;
    const char* sig_text = nullptr;
    std::string method_name_storage;
    std::string variant_class_storage;

    AOTEncodedMethodRef(const char* encoded) : method_name(encoded) {
        if (!encoded) {
            return;
        }
        const char* first_sep = strchr(encoded, '\n');
        if (!first_sep) {
            return;
        }
        method_name_storage.assign(encoded, first_sep - encoded);
        method_name = method_name_storage.c_str();

        const char* payload = first_sep + 1;
        // the variant's class reference ends the payload's first line, or its second one for a class of a module;
        // the signature text that follows has the default values of the parameters, whose strings can have newlines
        // (qore#6026)
        const char* second_sep = qore_aot_find_class_ref_end(payload);
        if (!second_sep) {
            // Backward-compatible form: method_name + "\n" + signature.
            sig_text = payload;
            return;
        }

        variant_class_storage.assign(payload, second_sep - payload);
        if (!variant_class_storage.empty()) {
            variant_class_path = variant_class_storage.c_str();
        }
        sig_text = second_sep + 1;
    }
};

static const QoreClass* findAOTClassByPath(QoreProgram* pgm, const char* class_path, bool pseudo) {
    return qore_aot_resolve_class_ref(pgm, class_path, pseudo);
}

static bool isAOTUnqualifiedRelativeClassRef(const AOTClassRef& ref) {
    return (!ref.module || !*ref.module) && ref.path && *ref.path
        && !(ref.path[0] == ':' && ref.path[1] == ':') && !strstr(ref.path, "::");
}

static const QoreClass* findAOTClassByPathInContext(QoreProgram* pgm, const char* class_path,
        const qore_class_private* class_ctx, bool pseudo) {
    if (!pgm || !class_path || !*class_path) {
        return nullptr;
    }

    AOTClassRef ref = decodeAOTClassRef(class_path);
    if (class_ctx && isAOTUnqualifiedRelativeClassRef(ref)) {
        // the paths of the namespace of the class context and of its parents are read under the lock that is taken
        // before the namespace is destroyed, and used after it is released; no reference to the Program that owns it
        // is taken, as its release could delete the Program under a resolver lock (qore#8155)
        std::vector<std::string> ns_paths;
        class_ctx->withNamespaceLocked([&ns_paths](const qore_ns_private& ctx_ns) {
            for (const qore_ns_private* ns = &ctx_ns; ns; ns = ns->parent) {
                std::string ns_path;
                ns->getPath(ns_path);
                ns_paths.push_back(std::move(ns_path));
            }
        });
        for (std::string& ns_path : ns_paths) {
            if (qore_check_cancel(nullptr, "AOT contextual class lookup")) {
                return nullptr;
            }
            if (ns_path.empty()) {
                continue;
            }
            ns_path += "::";
            ns_path += ref.path;
            if (const QoreClass* qc = findAOTClassByPath(pgm, ns_path.c_str(), pseudo)) {
                return qc;
            }
        }
    }

    return findAOTClassByPath(pgm, class_path, pseudo);
}

//! Returns the method of the class that declares a recorded variant, as the parser bound it
/** A recorded variant names the class that declares it (variant_class_path), so the method is that class's own
    method of the name, with the static-ness of the call; only a class without one inherited it.  The class's own
    method may be private:internal: a lookup through the class hierarchy without a class context skips it and finds
    a base class method of the same name, whose variant with the same signature text (a method without parameters
    has an empty one) would then be called instead.
*/
static const QoreMethod* findAOTVariantClassLocalMethod(const QoreClass* qc, const char* method_name,
        bool is_static) {
    if (!qc || !method_name || !*method_name) {
        return nullptr;
    }
    const char* name = method_name;
    if (const char* last_sep = strrchr(method_name, ':')) {
        if (last_sep > method_name && *(last_sep - 1) == ':') {
            name = last_sep + 1;
        }
    }
    const qore_class_private* qcp = qore_class_private::get(*qc);
    return is_static ? qcp->parseFindLocalStaticMethod(name) : qcp->parseFindLocalMethod(name);
}

// documented in QoreAOT.h
const QoreMethod* qore_aot_find_named_method(const QoreClass* qc, const char* method_name) {
    if (!qc || !method_name || !*method_name) {
        return nullptr;
    }
    qore_class_private* qcp = qore_class_private::get(*const_cast<QoreClass*>(qc));
    if (const QoreMethod* method = findAOTInstanceMethod(qc, method_name, qcp)) {
        return method;
    }
    ClassAccess access = Public;
    return qcp->runtimeFindCommittedStaticMethodIntern(method_name, access, qcp);
}

// documented in QoreAOT.h
std::string qore_aot_object_method_ref_name(const ParseObjectMethodReferenceNode* omr) {
    if (omr->isBraceCall()) {
        return std::string(1, '\x03') + omr->getMethodName();
    }
    if (omr->isBraceReference()) {
        return std::string(1, omr->isDeclaredHashBraceReference() ? '\x05' : '\x04') + omr->getMethodName();
    }
    const QoreClass* qc = omr->getInheritedMethodClass();
    if (!qc) {
        return omr->getMethodName();
    }
    std::string rv(1, '\x02');
    rv += qore_aot_encode_class_ref(qc);
    rv += '\x01';
    rv += qore_aot_encode_class_ref(omr->getParseMethod()->getClass());
    rv += '\x01';
    rv += omr->getMethodName();
    return rv;
}

// documented in QoreAOT.h
bool qore_aot_decode_object_method_ref(QoreProgram* pgm, const char* ref, const char*& method_name,
        const QoreClass*& declared_class, const QoreMethod*& method) {
    declared_class = nullptr;
    method = nullptr;
    if (ref[0] != '\x02') {
        method_name = ref;
        return true;
    }
    const char* sep = strchr(ref + 1, '\x01');
    const char* end = sep ? strchr(sep + 1, '\x01') : nullptr;
    if (!end || !end[1]) {
        return false;
    }
    method_name = end + 1;
    if (!pgm) {
        return true;
    }
    std::string class_ref(ref + 1, sep - ref - 1);
    const QoreClass* qc = qore_aot_resolve_class_ref(pgm, class_ref.c_str());
    if (!qc) {
        return true;
    }
    class_ref.assign(sep + 1, end - sep - 1);
    const QoreClass* method_class = qore_aot_resolve_class_ref(pgm, class_ref.c_str());
    if (!method_class) {
        return true;
    }
    // the class's own normal method of the name, also while the class is being loaded
    const QoreMethod* m = method_class->findLocalMethod(method_name);
    if (!m) {
        m = qore_class_private::get(*method_class)->parseFindLocalMethod(method_name);
    }
    if (m && !m->isStatic()) {
        declared_class = qc;
        method = m;
    }
    return true;
}

// documented in QoreAOT.h
ParseObjectMethodReferenceNode* qore_aot_make_object_method_ref(QoreProgram* pgm, QoreValue target,
        const char* ref) {
    const bool brace_call = ref && ref[0] == '\x03';
    const bool brace_ref_hash = ref && ref[0] == '\x05';
    const bool brace_ref = brace_ref_hash || (ref && ref[0] == '\x04');
    if (brace_call || brace_ref) {
        ++ref;
    }
    const char* method_name;
    const QoreClass* declared_class;
    const QoreMethod* method;
    if (!ref || !qore_aot_decode_object_method_ref(pgm, ref, method_name, declared_class, method) || !*method_name) {
        target.discard(nullptr);
        return nullptr;
    }
    ParseObjectMethodReferenceNode* rv = new ParseObjectMethodReferenceNode(&loc_builtin, target,
        strdup(method_name));
    if (method) {
        rv->setParseResolution(declared_class, method);
    }
    if (brace_call) {
        rv->setBraceCall();
    } else if (brace_ref) {
        rv->setBraceReference(brace_ref_hash);
    }
    return rv;
}

static const QoreMethod* findAOTMethodByName(const QoreClass* qc, const char* method_name) {
    if (!qc || !method_name || !*method_name) {
        return nullptr;
    }
    const QoreMethod* method = qc->findMethod(method_name);
    if (!method) {
        method = findAOTStaticMethod(qc, method_name);
    }
    // a method whatever its access, which the compiler checked (qore#5975)
    return method ? method : qore_aot_find_named_method(qc, method_name);
}

static const AbstractQoreFunctionVariant* findAOTMethodVariantByRef(
        QoreProgram* pgm, const QoreMethod*& method, const AOTEncodedMethodRef& method_ref,
        bool pseudo) {
    if (!method || !method_ref.sig_text) {
        return nullptr;
    }

    const QoreMethod* variant_method = method;
    if (method_ref.variant_class_path && *method_ref.variant_class_path) {
        const QoreClass* variant_qc = findAOTClassByPath(pgm, method_ref.variant_class_path, pseudo);
        if (variant_qc) {
            const QoreMethod* m = findAOTVariantClassLocalMethod(variant_qc, method_ref.method_name,
                method->isStatic());
            if (!m) {
                m = findAOTMethodByName(variant_qc, method_ref.method_name);
            }
            if (m) {
                variant_method = m;
            }
        }
    }

    MethodFunctionBase* mfb = qore_method_private::get(
        *const_cast<QoreMethod*>(variant_method))->getFunction();
    const AbstractQoreFunctionVariant* variant = mfb
        ? mfb->findVariantBySignatureText(method_ref.sig_text) : nullptr;
    // the method found by name can be of the other kind than the one that the parser bound: a static method of a
    // base class found first for a call of a private:internal method of the variant's class of the same name, which
    // a lookup without the class's context does not see; the variant's class's own method of the other kind with the
    // recorded signature is the one bound (qore#6653)
    if (!variant && method_ref.variant_class_path && *method_ref.variant_class_path) {
        if (const QoreClass* variant_qc = findAOTClassByPath(pgm, method_ref.variant_class_path, pseudo)) {
            if (const QoreMethod* m = findAOTVariantClassLocalMethod(variant_qc, method_ref.method_name,
                    !method->isStatic())) {
                MethodFunctionBase* other_mfb = qore_method_private::get(*const_cast<QoreMethod*>(m))->getFunction();
                variant = other_mfb ? other_mfb->findVariantBySignatureText(method_ref.sig_text) : nullptr;
                if (variant) {
                    variant_method = m;
                }
            }
        }
    }
    if (variant) {
        method = variant_method;
    }
    return variant;
}

bool qore_aot_read_dot_target(const QoreAOTBinaryReader& reader, const uint8_t*& ptr, const uint8_t* end,
        QoreProgram* pgm, bool slot, QoreAOTDotTarget& target, std::string& error) {
    if (ptr > end || end - ptr < 9) {
        error = "truncated DOT_EVAL_TARGET identity";
        return false;
    }
    const char* receiver = reader.readStringRef(ptr);
    const char* encoded = reader.readStringRef(ptr);
    target.flags = reader.readU8(ptr);
    if (!receiver || !encoded || !qore_aot_valid_dot_target_flags(target.flags, slot)) {
        error = "invalid DOT_EVAL_TARGET identity or flags";
        return false;
    }
    const uint8_t family = target.flags & QORE_AOT_DOT_EVAL_TARGET_FAMILY;
    const char* owner = nullptr;
    if (family) {
        if (end - ptr < 4 || !(owner = reader.readStringRef(ptr)) || !*owner) {
            error = "invalid DOT_EVAL_TARGET declaring class reference";
            return false;
        }
    }
    std::string method_text(encoded);
    if (qore_aot_parse_named_call_arg_prefix(method_text, target.named)
            || (slot && (target.named.has_names || target.named.has_map))) {
        error = "invalid DOT_EVAL_TARGET parameter binding";
        return false;
    }
    if (const char* args = qore_aot_find_call_type_args(method_text.c_str())) {
        target.type_args = args;
        method_text.resize(args - method_text.c_str());
    }
    AOTEncodedMethodRef ref(method_text.c_str());
    target.name = ref.method_name;
    if (target.name.empty() || (!family && ref.sig_text)) {
        error = "invalid DOT_EVAL_TARGET method or unbound overload";
        return false;
    }
    const bool pseudo = target.flags & QORE_AOT_DOT_EVAL_TARGET_PSEUDO;
    target.receiver = *receiver ? findAOTClassByPath(pgm, receiver, pseudo) : nullptr;
    if (!family) {
        return true;
    }
    const bool is_static = family == QORE_AOT_DOT_EVAL_TARGET_STATIC;
    const QoreClass* declaration = findAOTClassByPath(pgm, owner, pseudo);
    ClassAccess access = Public;
    target.method = declaration ? findAOTVariantClassLocalMethod(declaration, ref.method_name, is_static) : nullptr;
    if (!target.receiver || !target.method
            || (!target.receiver->inHierarchy(*declaration, access)
                // A derived lexical class can bind its own private:internal method on a base-typed receiver.
                && !(qore_method_private::getAccess(*target.method) == Internal
                    && declaration->inHierarchy(*target.receiver, access)))) {
        error = "cannot resolve DOT_EVAL_TARGET declaration " + std::string(owner) + "::" + target.name;
        return false;
    }
    if (ref.sig_text) {
        const QoreMethod* variant_method = target.method;
        if (ref.variant_class_path) {
            const QoreClass* variant_class = findAOTClassByPath(pgm, ref.variant_class_path, pseudo);
            variant_method = findAOTVariantClassLocalMethod(variant_class, ref.method_name, is_static);
        }
        const MethodFunctionBase* variants = variant_method ? qore_method_private::get(*variant_method)->getFunction()
            : nullptr;
        target.variant = variants ? variants->findVariantBySignatureText(ref.sig_text) : nullptr;
        if (!target.variant || !qore_method_private::get(*target.method)->getFunction()
                ->findVariantOwnerFunction(target.variant)) {
            error = "cannot resolve DOT_EVAL_TARGET overload in " + std::string(owner) + "::" + target.name;
            return false;
        }
    }
    return true;
}

const AbstractQoreFunctionVariant* qore_aot_find_method_variant(QoreProgram* pgm, const QoreMethod*& method,
        const char* method_name, const char* variant_ref, bool pseudo) {
    if (!method || !method_name || !variant_ref || !*variant_ref) {
        return nullptr;
    }
    std::string encoded(method_name);
    encoded += "\n";
    encoded += variant_ref;
    AOTEncodedMethodRef method_ref(encoded.c_str());
    return findAOTMethodVariantByRef(pgm, method, method_ref, pseudo);
}

static const QoreMethod* findAOTStaticCallMethodByName(const QoreClass* qc, const char* method_name) {
    if (!qc || !method_name || !*method_name) {
        return nullptr;
    }
    if (const QoreMethod* method = findAOTStaticMethod(qc, method_name)) {
        return method;
    }
    return findAOTInstanceMethod(qc, method_name, nullptr);
}

const AbstractQoreFunctionVariant* qore_aot_resolve_static_method_variant(
        QoreProgram* pgm, const QoreMethod*& method, const QoreAOTStaticMethodRef& method_ref,
        bool pseudo) {
    if (!method || !method_ref.sig_text) {
        return nullptr;
    }

    const QoreMethod* variant_method = method;
    if (method_ref.variant_class_path && *method_ref.variant_class_path) {
        const QoreClass* variant_qc = findAOTClassByPath(pgm, method_ref.variant_class_path, pseudo);
        if (variant_qc) {
            // Re-resolve the method in the variant class while preserving the static-ness of the
            // original call.  findAOTStaticCallMethodByName() prefers a static overload, so for a
            // self/instance call it would wrongly rebind to a same-named static method (e.g.
            // Program::issueModuleCmd has both a static and a non-static variant with identical
            // signatures).  The static issueModuleCmd operates on getProgram() (the AOT module's
            // own program) instead of the receiver object, sending the command to the wrong
            // QoreProgram.  Match the original method kind: instance -> instance, static -> static.
            const QoreMethod* m = findAOTVariantClassLocalMethod(variant_qc, method_ref.method_name,
                method->isStatic());
            if (!m) {
                m = method->isStatic()
                    ? findAOTStaticCallMethodByName(variant_qc, method_ref.method_name)
                    : findAOTInstanceMethod(variant_qc, method_ref.method_name, nullptr);
            }
            if (m) {
                variant_method = m;
            }
        }
    }

    MethodFunctionBase* mfb = qore_method_private::get(
        *const_cast<QoreMethod*>(variant_method))->getFunction();
    const AbstractQoreFunctionVariant* variant = findAOTVariantBySignatureText(mfb, method_ref.sig_text);
    // the method found by name can be of the other kind than the one that the parser bound: a static method of a
    // base class found first for a self call of a private:internal method of the variant's class of the same name,
    // which a lookup without the class's context does not see; the variant's class's own method of the other kind
    // with the recorded signature is the one bound (qore#6653)
    if (!variant && method_ref.variant_class_path && *method_ref.variant_class_path) {
        if (const QoreClass* variant_qc = findAOTClassByPath(pgm, method_ref.variant_class_path, pseudo)) {
            if (const QoreMethod* m = findAOTVariantClassLocalMethod(variant_qc, method_ref.method_name,
                    !method->isStatic())) {
                MethodFunctionBase* other_mfb = qore_method_private::get(*const_cast<QoreMethod*>(m))->getFunction();
                variant = findAOTVariantBySignatureText(other_mfb, method_ref.sig_text);
                if (variant) {
                    variant_method = m;
                }
            }
        }
    }
    if (variant) {
        method = variant_method;
    }
    return variant;
}

static bool isNumericGlobalSlotRef(const char* ref) {
    if (!ref || !*ref) {
        return false;
    }
    for (const char* p = ref; *p; ++p) {
        if (*p < '0' || *p > '9') {
            return false;
        }
    }
    return true;
}

static Var* resolveGlobalVarRefPayload(const char* ref, QoreProgram* pgm,
        Var** globals, int num_globals) {
    if (!ref || !*ref) {
        return nullptr;
    }

    if (isNumericGlobalSlotRef(ref)) {
        int global_slot = std::atoi(ref);
        if (global_slot >= 0 && global_slot < num_globals && globals) {
            return globals[global_slot];
        }
        return nullptr;
    }

    constexpr const char* prefix = "name:";
    constexpr size_t prefix_len = 5;
    const char* name = !strncmp(ref, prefix, prefix_len) ? ref + prefix_len : ref;
    if (!pgm || !*name) {
        return nullptr;
    }

    qore_program_private* pp = qore_program_private::get(*pgm);
    const qore_ns_private* vns = nullptr;
    return qore_root_ns_private::runtimeFindGlobalVarByPath(*pp->RootNS, name, vns);
}

const QoreProgramLocation* qore_aot_read_source_location(const QoreAOTBinaryReader& reader, const uint8_t*& ptr,
        QoreProgram* pgm) {
    int start_line = qore_aot_valid_line(qore_aot_read_line(reader, ptr));
    int end_line = qore_aot_valid_line(qore_aot_read_line(reader, ptr));
    int offset = qore_aot_valid_source_offset(QoreAOTBinaryReader::readI64(ptr));
    const char* file = reader.readStringRef(ptr);
    const char* source = reader.readStringRef(ptr);
    if (start_line <= 0 || !file || !*file || !pgm) {
        return nullptr;
    }
    // interned in the Program, as the locations of parsed code; the Program's runtime metadata lock protects its
    // strings and locations, so that this can run when code is deserialized lazily, and they are never rolled back
    // with a failed parse, which did not add them (issue #6354)
    qore_program_private* pp = qore_program_private::get(*pgm);
    QoreProgramLocation tmp(file, start_line, end_line, source && *source ? source : nullptr, offset);
    return pp->getRuntimeLocation(tmp, start_line, end_line);
}

// Forward declaration for use by expression registry handlers (Phase 3.2)
QoreValue readOneExpr(
        const QoreAOTBinaryReader& rdr, const uint8_t*& p, const uint8_t* e,
        std::string& err, QoreProgram* pgm,
        LocalVar** locals, int num_locals,
        Var** globals, int num_globals,
        QoreProgram* local_owner_pgm) {
    // Deferred defaults can be reconstructed after the main load phases, even during a legacy source parse.
    LexicalParsePolicyHelper semantic_scope{LexicalSemanticPolicy()};
    uint8_t ekind = QoreAOTBinaryReader::readU8(p);

    // Dispatch via registry
    const auto* kinfo = getAOTExprKindInfo(ekind);
    if (!kinfo || !kinfo->is_supported || !kinfo->read_fn) {
        err = "unsupported expression kind " + std::to_string(ekind);
        if (aot_expr_read_error().empty()) {
            aot_expr_read_error() = err;
        }
        return QoreValue();
    }
    AOTExprReadCtx rctx{
        rdr, p, e, pgm, err, locals, num_locals, globals, num_globals, local_owner_pgm
    };
    QoreValue value = kinfo->read_fn(rctx);
    ParseNode::bindSemanticPolicy(value, LexicalSemanticPolicy());
    // the first error is the cause; an expression that contains the failed one reports it again (qore#6121)
    if (!err.empty() && aot_expr_read_error().empty()) {
        aot_expr_read_error() = err;
    }
    return value;
}

QoreValue readOneTopLevelIRExpr(
        const QoreAOTBinaryReader& rdr, const uint8_t*& p, const uint8_t* e,
        std::string& err, QoreProgram* pgm,
        LocalVar** locals, int num_locals,
        Var** globals, int num_globals,
        QoreProgram* local_owner_pgm) {
    const uint8_t* start = p;
    uint8_t kind_byte = QoreAOTBinaryReader::readU8(p);
    if (static_cast<AOTExprKind>(kind_byte) == AOTExprKind::GENERIC_EVAL) {
        return QoreValue();
    }
    p = start;
    return readOneExpr(rdr, p, e, err, pgm, locals, num_locals, globals, num_globals,
        local_owner_pgm);
}

// ---- Expression Tree Deserializer ----

//! Deserializes an AOT EXPR_TREE binary blob back into AST nodes
class ExprTreeDeserializer {
    const uint8_t* ptr;
    const uint8_t* end;
    QoreProgram* pgm;
    QoreAOTContext* ctx;
    bool failed = false;

    uint8_t readU8() {
        if (ptr >= end) {
            return 0;
        }
        return *ptr++;
    }

    uint16_t readU16() {
        if (ptr + 2 > end) {
            return 0;
        }
        uint16_t v = ptr[0] | (static_cast<uint16_t>(ptr[1]) << 8);
        ptr += 2;
        return v;
    }

    uint32_t readU32() {
        if (ptr + 4 > end) {
            return 0;
        }
        uint32_t v = ptr[0] | (static_cast<uint32_t>(ptr[1]) << 8)
            | (static_cast<uint32_t>(ptr[2]) << 16) | (static_cast<uint32_t>(ptr[3]) << 24);
        ptr += 4;
        return v;
    }

    int32_t readI32() {
        if (ptr + 4 > end) {
            return 0;
        }
        uint32_t v = ptr[0] | (ptr[1] << 8) | (ptr[2] << 16) | (ptr[3] << 24);
        ptr += 4;
        int32_t r;
        memcpy(&r, &v, sizeof(r));
        return r;
    }

    int64_t readI64() {
        if (ptr + 8 > end) {
            return 0;
        }
        uint64_t v = 0;
        for (int i = 0; i < 8; ++i) {
            v |= static_cast<uint64_t>(ptr[i]) << (i * 8);
        }
        ptr += 8;
        int64_t r;
        memcpy(&r, &v, sizeof(r));
        return r;
    }

    double readF64() {
        if (ptr + 8 > end) {
            return 0.0;
        }
        uint64_t v = 0;
        for (int i = 0; i < 8; ++i) {
            v |= static_cast<uint64_t>(ptr[i]) << (i * 8);
        }
        ptr += 8;
        double r;
        memcpy(&r, &v, sizeof(r));
        return r;
    }

    std::string readStr() {
        uint16_t len = readU16();
        if (len == 0 || end < ptr || len > static_cast<size_t>(end - ptr)) {
            if (len > 0) {
                failed = true;
                ptr = end; // mark exhausted
            }
            return {};
        }
        std::string s(reinterpret_cast<const char*>(ptr), len);
        ptr += len;
        return s;
    }

    //! Mark deserialization as failed and return nothing
    QoreValue fail() {
        failed = true;
        return QoreValue();
    }

    //! Resolve a class by name using the program's namespace tree
    const QoreClass* resolveClass(const std::string& name) {
        if (name.empty()) {
            return nullptr;
        }
        return qore_aot_resolve_class_ref(pgm, name.c_str(), false);
    }

    //! Deserialize a single QoreValue from the blob
    /** Returns QoreValue(). On error (corrupted data), returns nothing.
    */
    QoreValue deserializeValue() {
        if (ptr >= end) {
            return QoreValue();
        }

        uint8_t kind_byte = readU8();
        const auto* kinfo = getAOTExprNodeKindInfo(kind_byte);
        if (!kinfo || !kinfo->is_supported || !kinfo->read_fn) {
            printd(0, "AOT EXPR_TREE: unknown node kind %d\n", (int)kind_byte);
            failed = true;
            return QoreValue();
        }
        AOTExprNodeReadCtx rctx{ptr, end, pgm, ctx, failed,
            [this](AOTExprNodeReadCtx&) -> QoreValue { return deserializeValue(); }};
        return kinfo->read_fn(rctx);
    }

public:
    ExprTreeDeserializer(const uint8_t* data, uint32_t size, QoreProgram* p, QoreAOTContext* c)
        : ptr(data), end(data + size), pgm(p), ctx(c) {
    }

    //! Deserialize an expression tree from the blob and return NaN-boxed bits
    uint64_t deserialize() {
        LexicalParsePolicyHelper semantic_scope{LexicalSemanticPolicy()};
        QoreValue v = deserializeValue();
        if (failed) {
            v.discard(nullptr);
            return 0;
        }
        ParseNode::bindSemanticPolicy(v, LexicalSemanticPolicy());
        return toBitsNB(v);
    }

    //! Returns true if deserialization failed (distinct from a successful NOTHING result)
    bool hasFailed() const { return failed; }
};

QoreValue deserializeExprTreeFromBlob(const uint8_t* data, uint32_t size, QoreProgram* pgm,
        LocalVar** locals, int num_locals) {
    // Build a minimal QoreAOTContext for the deserializer with just local var slots.
    // We borrow the locals pointer, which is cleared before the context is released, as the context would free it
    struct BorrowedLocalsReleaser {
        void operator()(QoreAOTContext* ctx) const {
            ctx->locals = nullptr;
            ctx->num_locals = 0;
            QoreAOTContext::release(ctx);
        }
    };
    std::unique_ptr<QoreAOTContext, BorrowedLocalsReleaser> ctx(new QoreAOTContext);
    ctx->pgm = pgm;
    ctx->locals = locals;
    ctx->num_locals = num_locals;
    ExprTreeDeserializer deser(data, size, pgm, ctx.get());
    uint64_t bits = deser.deserialize();
    ctx.reset();
    if (!bits) {
        return QoreValue();
    }
    QoreValue v;
    memcpy(&v, &bits, sizeof(v));
    return v;
}

//! Marks a parameter or local variable of an AOT-compiled function as kept in native storage when the AOT metadata
//! does not tell whether it is (issue #5890)
/** A closure-bound variable is on the closure variable stack, and a reference variable reads and writes the lvalue
    that it refers to, so neither is marked; get_local_vars() then gives the others in a frame that runs native code
    as unavailable, and set_local_var_value() refuses them, instead of a value that the code does not use
*/
static void qore_aot_mark_unknown_native_local(LocalVar* lv) {
    if (lv && !lv->closureUse() && !lv->isTopLevel() && !lv->isSelf()
            && !QoreTypeInfo::isReference(lv->getTypeInfo())) {
        lv->setAOTNativeStorage(LocalVar::AOT_NATIVE_STORAGE | LocalVar::AOT_NATIVE_WRITES);
    }
}

// Forward declaration for hybrid closure resolution
static QoreAOTContext* buildContextForVariant(UserVariantBase* uvb, const char* name,
        QoreProgram* pgm, const QoreAOTFunc& aot_func);
static void finalizeDeserializedDebugIR(QoreIRFunction& ir, QoreProgram* pgm);

enum class AOTMetadataStorage {
    Copy,
    Borrow,
};

// Native descriptors are retained by lazy contexts, so their binary image must remain mapped for those
// contexts' lifetime.  Generated metadata in the same image has that lifetime too.  Qore's binary module
// loader never dlcloses loaded modules, even on reinjection or shutdown (see ~QoreBuiltinModule()).
// Check both ends of the blob: host APIs can also receive temporary heap buffers, which must be copied.
static AOTMetadataStorage getAOTMetadataStorage(const uint8_t* data, int size, const QoreAOTFunc* functions) {
#if defined(__linux__) || defined(__APPLE__)
    if (data && size > 0 && functions) {
        Dl_info start_info{}, end_info{}, functions_info{};
        if (dladdr(data, &start_info) && dladdr(data + size - 1, &end_info)
                && dladdr(functions, &functions_info)
                && start_info.dli_fbase == end_info.dli_fbase
                && start_info.dli_fbase == functions_info.dli_fbase) {
            return AOTMetadataStorage::Borrow;
        }
    }
#endif
    return AOTMetadataStorage::Copy;
}

struct QoreAOTDebugMetadata {
    std::vector<uint8_t> metadata;
    // Immutable input owned by the native binary image, never by a temporary deserializer/reader.
    const uint8_t* borrowed_data = nullptr;
    uint32_t borrowed_size = 0;
    mutable std::unique_ptr<QoreAOTBinaryReader> reader;
    mutable QoreForkSafeMutex reader_mutex;
    // Borrowed input: the open of the reader that this object is made from, whose decompressed metadata getReader()
    // reads instead of opening the input again while it is alive (qore#6702)
    QoreAOTBinaryReaderRef open_ref;
    const std::optional<const AbstractQoreZoneInfo*> ambient_literal_zone;

    // the sections that the reader of this object reads
    static constexpr QoreAOTSectionType retained_types[] = {
        QoreAOTSectionType::SLOT_MAPS,
        QoreAOTSectionType::DEBUG_IR,
        QoreAOTSectionType::PLUGIN_IMPORTS,
    };

    QoreAOTDebugMetadata(const QoreAOTBinaryReader& reader, const uint8_t* data, uint32_t size,
            AOTMetadataStorage storage = AOTMetadataStorage::Copy, bool keep_decoded = false)
            : ambient_literal_zone(reader.ambient_literal_zone) {
        if (!data || !size) {
            return;
        }
        if (storage == AOTMetadataStorage::Borrow) {
            borrowed_data = data;
            borrowed_size = size;
            if (reader.getInputData() == data) {
                open_ref.set(reader, keep_decoded, retained_types, std::size(retained_types));
            }
            return;
        }
        if (reader.getHeader().compression != QORE_AOT_COMPRESSION_NONE) {
            metadata.assign(data, data + size);
            return;
        }
        if (size < QORE_AOT_HEADER_SIZE || !reader.getStringPoolData()) {
            metadata.assign(data, data + size);
            return;
        }

        std::vector<const QoreAOTSectionHeader*> retained_sections;
        auto retainSection = [&reader, &retained_sections](QoreAOTSectionType type) {
            if (const QoreAOTSectionHeader* sec = reader.findSection(type)) {
                retained_sections.push_back(sec);
            }
        };
        retainSection(QoreAOTSectionType::SLOT_MAPS);
        retainSection(QoreAOTSectionType::DEBUG_IR);
        // Serialized plugin values resolve their module through this section.
        retainSection(QoreAOTSectionType::PLUGIN_IMPORTS);
        // the reader refuses an image without this section
        retainSection(QoreAOTSectionType::CONTAINED_MODULES);

        uint32_t pool_size = reader.getStringPoolSize();

        uint64_t compact_size = QORE_AOT_HEADER_SIZE + sizeof(uint32_t) + pool_size
            + retained_sections.size() * sizeof(QoreAOTSectionHeader);
        for (const QoreAOTSectionHeader* sec : retained_sections) {
            compact_size += sec->size;
        }
        if (compact_size > UINT32_MAX) {
            metadata.assign(data, data + size);
            return;
        }

        metadata.reserve(static_cast<size_t>(compact_size));
        metadata.insert(metadata.end(), data, data + QORE_AOT_HEADER_SIZE);
        uint32_t section_count = static_cast<uint32_t>(retained_sections.size());
        metadata[16] = static_cast<uint8_t>(section_count);
        metadata[17] = static_cast<uint8_t>(section_count >> 8);
        metadata[18] = static_cast<uint8_t>(section_count >> 16);
        metadata[19] = static_cast<uint8_t>(section_count >> 24);
        metadata[34] = QORE_AOT_COMPRESSION_NONE;
        metadata[35] = QORE_AOT_COMPRESSION_NONE;

        auto writeU16 = [this](uint16_t value) {
            metadata.push_back(static_cast<uint8_t>(value));
            metadata.push_back(static_cast<uint8_t>(value >> 8));
        };
        auto writeU32 = [this](uint32_t value) {
            metadata.push_back(static_cast<uint8_t>(value));
            metadata.push_back(static_cast<uint8_t>(value >> 8));
            metadata.push_back(static_cast<uint8_t>(value >> 16));
            metadata.push_back(static_cast<uint8_t>(value >> 24));
        };
        uint32_t offset = 0;
        for (const QoreAOTSectionHeader* sec : retained_sections) {
            writeU16(sec->type);
            writeU16(0);
            writeU32(offset);
            writeU32(sec->size);
            offset += sec->size;
        }
        writeU32(pool_size);
        const uint8_t* pool_data = reader.getStringPoolData();
        metadata.insert(metadata.end(), pool_data, pool_data + pool_size);
        for (const QoreAOTSectionHeader* sec : retained_sections) {
            const uint8_t* section_data = reader.getSectionData(*sec);
            if (!section_data) {
                metadata.assign(data, data + size);
                return;
            }
            metadata.insert(metadata.end(), section_data, section_data + sec->size);
        }
        assert(metadata.size() == compact_size);
        // the copy has the header of the metadata, so it has a checksum of its own (qore#6451)
        qore_aot_seal_metadata(metadata);

        auto retained_reader = std::make_unique<QoreAOTBinaryReader>();
        std::string open_error;
        // the copy is made from metadata that the reader of the module checked against its checksum (qore#6451)
        if (retained_reader->open(metadata.data(), static_cast<uint32_t>(metadata.size()), open_error, false)) {
            retained_reader->ambient_literal_zone = ambient_literal_zone;
            this->reader = std::move(retained_reader);
        }
    }

    const QoreAOTBinaryReader* getReader(std::string& error) const {
        std::lock_guard<QoreForkSafeMutex> lock(reader_mutex);
        if (reader) {
            return reader.get();
        }
        // a reader of the open of the load reads its decompressed metadata if it is still alive (qore#6702)
        std::unique_ptr<QoreAOTBinaryReader> retained_reader = open_ref.lock();
        if (!retained_reader) {
            retained_reader = std::make_unique<QoreAOTBinaryReader>();
            // the metadata, or a copy of it, was checked against its checksum by the reader of the module, whose
            // load it belongs to (qore#6451)
            if (!retained_reader->open(borrowed_data ? borrowed_data : metadata.data(),
                    borrowed_data ? borrowed_size : static_cast<uint32_t>(metadata.size()), error, false)) {
                return nullptr;
            }
        }
        retained_reader->ambient_literal_zone = ambient_literal_zone;
        // Force retained sections to decode before publishing the reader for
        // concurrent immutable access.
        for (QoreAOTSectionType type : retained_types) {
            const QoreAOTSectionHeader* sec = retained_reader->findSection(type);
            if (sec && !retained_reader->getSectionData(*sec)) {
                error = "could not decode retained AOT metadata section";
                return nullptr;
            }
        }
        reader = std::move(retained_reader);
        return reader.get();
    }
};

struct QoreAOTLazyClosureIR {
    std::shared_ptr<const QoreAOTDebugMetadata> metadata;
    uint32_t ir_offset = 0;
    uint32_t ir_size = 0;
    QoreProgram* pgm = nullptr;
    QoreProgram* local_owner_pgm = nullptr;
    std::vector<LocalVar*> parent_locals;
    std::vector<Var*> globals;
    std::unordered_map<std::string, LocalVar*> enclosing_locals;
    std::vector<LocalVar*> body_locals;
};

#ifdef DEBUG
std::atomic<int> qore_dbg_resolutions_renewed{0};
#endif

struct QoreAOTLazyFunctionIR {
    struct Entry {
        uint32_t slot_entry_offset = 0;
        const qore_class_private* class_ctx = nullptr;
        const QoreAOTFunc* aot_func = nullptr;
        std::string source_name;
    };

    //! the names that were resolved; a call that builds a context changes them in many steps
    struct Resolution {
        AOTSlotResolutionCache cache;
        QoreAOTTypeResolver type_resolver;
        //! in a child process of fork(): the state that a thread of the parent was changing, which is not used any
        //! more, also not destroyed
        Resolution* abandoned;

        explicit Resolution(QoreProgram* pgm, Resolution* abandoned = nullptr)
            : cache{pgm}, type_resolver(pgm), abandoned(abandoned) {
        }
    };

    explicit QoreAOTLazyFunctionIR(QoreProgram* pgm) : pgm(pgm), resolution(new Resolution(pgm)) {
    }

    ~QoreAOTLazyFunctionIR() {
        // a thread that was changing it in the parent process of fork() left it half changed: it is not destroyed
        std::lock_guard<QoreForkSafeMutex> lock(resolution_mutex);
        if (!resolution_mutex.wasAbandoned()) {
            delete resolution;
        }
    }

    QoreAOTLazyFunctionIR(const QoreAOTLazyFunctionIR&) = delete;
    QoreAOTLazyFunctionIR& operator=(const QoreAOTLazyFunctionIR&) = delete;

    //! returns the names that were resolved; called with \ref resolution_mutex held
    Resolution& getResolution() const {
        if (resolution_mutex.wasAbandoned()) {
            resolution = new Resolution(pgm, resolution);
            resolution_mutex.clearAbandoned();
#ifdef DEBUG
            ++qore_dbg_resolutions_renewed;
#endif
        }
        return *resolution;
    }

    std::shared_ptr<const QoreAOTDebugMetadata> metadata;
    QoreProgram* pgm;
    QoreProgram* local_owner_pgm = nullptr;
    std::vector<Entry> entries;
    //! serializes the building of the contexts, which use \ref resolution
    mutable QoreForkSafeMutex resolution_mutex;

private:
    //! see getResolution()
    mutable Resolution* resolution;
};

void qore_aot_note_code_without_debugging(QoreProgram* pgm, const char* label) {
    if (pgm) {
        qore_program_private::get(*pgm)->noteAotCodeWithoutDebugging(label);
    }
}

//! records the code of a binary registered into a Program for the warning of a debugger if the binary was compiled
//! without debugging (qore#7676)
static void qore_aot_note_registered_code(QoreProgram* pgm, const QoreAOTBinaryReader& reader) {
    if (!(reader.getHeader().flags & QORE_AOT_FLAG_DEBUGGING)) {
        qore_aot_note_code_without_debugging(pgm, reader.getLabel());
    }
}

static std::shared_ptr<const QoreAOTDebugMetadata> makeAOTDebugMetadata(
        const QoreAOTBinaryReader& reader, const uint8_t* metadata, int metadata_len,
        AOTMetadataStorage storage = AOTMetadataStorage::Copy, bool keep_decoded = false) {
    if ((reader.getHeader().version < QORE_AOT_LAZY_CONTEXT_FLAGS_VERSION
                && (reader.getHeader().feature_flags
                    & (QORE_AOT_FEAT_DEBUG_IR | QORE_AOT_FEAT_NATIVE_CLOSURE_BODY)) == 0)
            || !metadata || metadata_len <= 0) {
        return nullptr;
    }
    auto retained = std::make_shared<QoreAOTDebugMetadata>(
        reader, metadata, static_cast<uint32_t>(metadata_len), storage, keep_decoded);
    if (q_env_is_set("QORE_AOT_TRACE_RETAINED_METADATA")) {
        fprintf(stderr,
            "[aot-retained-metadata] label=%s blob=%d retained=%zu compression=%u borrowed=%u\n",
            reader.getLabel() ? reader.getLabel() : "<unknown>", metadata_len,
            retained->metadata.size(), reader.getHeader().compression, retained->borrowed_size);
    }
    return retained;
}

static std::unique_ptr<QoreIRFunction> deserializeDebugIRForContext(
        const QoreAOTBinaryReader& reader, const uint8_t* debug_ir_start,
        const uint8_t* debug_ir_end, QoreAOTContext* ctx, const char* name,
        std::string& error) {
    std::unordered_map<std::string, LocalVar*> debug_local_map;
    for (auto* lv : ctx->getDeclaredBodyLocals()) {
        if (lv && lv->getName() && *lv->getName()) {
            debug_local_map[lv->getName()] = lv;
            std::string tpath = getAOTTypePathForLValue(lv->getTypeInfoForLValue());
            if (!tpath.empty()) {
                std::string ck(lv->getName());
                ck += '\x1f';
                ck += tpath;
                debug_local_map[ck] = lv;
            }
        }
    }
    for (int i = 0; i < ctx->num_locals; ++i) {
        LocalVar* lv = ctx->locals[i];
        if (lv && lv->getName() && *lv->getName()) {
            debug_local_map[lv->getName()] = lv;
            std::string tpath = getAOTTypePathForLValue(lv->getTypeInfoForLValue());
            if (!tpath.empty()) {
                std::string ck(lv->getName());
                ck += '\x1f';
                ck += tpath;
                debug_local_map.emplace(std::move(ck), lv);
            }
        }
    }

    auto readExprCb = [ctx](const QoreAOTBinaryReader& rdr, const uint8_t*& p,
            const uint8_t* e, std::string& err) -> QoreValue {
        uint8_t kind_byte = QoreAOTBinaryReader::readU8(p);
        auto kind = static_cast<AOTExprKind>(kind_byte);
        if (kind == AOTExprKind::GENERIC_EVAL) {
            return QoreValue();
        }
        if (kind == AOTExprKind::EXPR_TREE) {
            uint32_t blob_size = QoreAOTBinaryReader::readU32(p);
            // the tree is read within the IR (qore#6451)
            if (e < p || blob_size > static_cast<size_t>(e - p)) {
                err = "truncated AOT IR expression tree";
                return QoreValue();
            }
            const uint8_t* blob_data = p;
            p += blob_size;
            ExprTreeDeserializer deser(blob_data, blob_size, ctx->pgm, ctx);
            uint64_t bits = deser.deserialize();
            if (bits) {
                QoreValue v;
                memcpy(&v, &bits, sizeof(v));
                return v;
            }
            return QoreValue();
        }
        --p;
        return readOneExpr(rdr, p, e, err, ctx->pgm,
            ctx->locals, ctx->num_locals, ctx->globals, ctx->num_globals,
            ctx->local_owner_pgm);
    };

    const uint8_t* ptr = debug_ir_start;
    std::unique_ptr<QoreIRFunction> debug_ir = deserializeIRFunction(reader, ptr, debug_ir_end,
        ctx->pgm, readExprCb, &debug_local_map, error, ctx->locals, ctx->num_locals,
        nullptr, true, &ctx->getDeclaredBodyLocals(), ctx->local_owner_pgm);
    if (!debug_ir) {
        if (error.empty()) {
            error = "debug IR deserialization failed";
        }
        printd(2, "AOT debug IR: '%s' lazy deserialization failed: %s\n",
            name ? name : "<unknown>", error.c_str());
        return nullptr;
    }
    finalizeDeserializedDebugIR(*debug_ir, ctx->pgm);
    return debug_ir;
}

std::unique_ptr<QoreIRFunction> QoreAOTContext::materializeDebugIR(
        const char* name, std::string& error) {
    if (!debug_metadata || !debug_ir_size) {
        error = "no serialized debug IR metadata is available";
        return nullptr;
    }

    std::string open_error;
    const QoreAOTBinaryReader* retained_reader = debug_metadata->getReader(open_error);
    if (!retained_reader) {
        error = "metadata open failed: " + open_error;
        return nullptr;
    }
    const QoreAOTBinaryReader& reader = *retained_reader;

    QoreAOTSectionType section_type = debug_ir_separate_section
        ? QoreAOTSectionType::DEBUG_IR : QoreAOTSectionType::SLOT_MAPS;
    const QoreAOTSectionHeader* sec = reader.findSection(section_type);
    if (!sec) {
        error = debug_ir_separate_section
            ? "metadata has no DEBUG_IR section" : "metadata has no SLOT_MAPS section";
        return nullptr;
    }
    const uint8_t* section_data = reader.getSectionData(*sec);
    if (!section_data) {
        error = debug_ir_separate_section
            ? "metadata has invalid DEBUG_IR section data"
            : "metadata has invalid SLOT_MAPS section data";
        return nullptr;
    }
    if (debug_ir_offset > sec->size || debug_ir_size > sec->size - debug_ir_offset) {
        error = debug_ir_separate_section
            ? "serialized debug IR range exceeds DEBUG_IR section"
            : "serialized debug IR range exceeds SLOT_MAPS section";
        return nullptr;
    }

    const uint8_t* debug_ir_start = section_data + debug_ir_offset;
    const uint8_t* debug_ir_end = debug_ir_start + debug_ir_size;
    const unsigned refusals = qore_get_type_stack_refusals();
    std::unique_ptr<QoreIRFunction> rv = deserializeDebugIRForContext(reader, debug_ir_start, debug_ir_end, this,
        name, error);
    qore_aot_check_stack_refusals(rv, refusals, error);
    return rv;
}

struct AOTClosureRuntimeBinding {
    UserVariantBase* uvb = nullptr;
    std::vector<LocalVar*> local_slots;
    const qore_class_private* class_ctx = nullptr;
};

using AOTClosureRuntimeBindingMap =
    std::unordered_map<std::string, AOTClosureRuntimeBinding>;

//! Build QoreAOTContext from deserialized slot map identities (no IR re-lowering needed)
/** Resolves local/global/expression slot identities by looking up objects
    in the program's namespace tree and the function's UserSignature.
    @param reader the binary reader
    @param func_data pointer to the function's slot data in the binary
    @param func_data_end pointer past end of valid data
    @param uvb the user variant base (provides UserSignature with LocalVar* for params)
    @param pgm the QoreProgram
    @param aot_func the AOT function descriptor (for slot counts)
    @param name the function name (for debug output)
    @return heap-allocated QoreAOTContext, or nullptr on failure
*/
static thread_local const UserSignature* qore_aot_type_param_owner = nullptr;

const UserSignature* qore_aot_get_type_param_owner() {
    return qore_aot_type_param_owner;
}

QoreAOTTypeParamOwnerHelper::QoreAOTTypeParamOwnerHelper(const UserSignature* owner)
        : old_owner(qore_aot_type_param_owner) {
    qore_aot_type_param_owner = owner;
}

QoreAOTTypeParamOwnerHelper::~QoreAOTTypeParamOwnerHelper() {
    qore_aot_type_param_owner = old_owner;
}

//! Test hook: the pattern of a regex switch case that cannot be compiled when its function is loaded
/** Set with \c QORE_AOT_TEST_FAIL_REGEX_CASE; a case whose pattern is the given text is compiled with an unmatched
    \c ")" appended, as a PCRE2 library that refuses a pattern that the compiling one accepted would do.  The
    regression test of the load of regex cases (#7642) uses it, as no pattern compiles at qcc time and fails at load
    time with the same library.
*/
static const char* aotTestFailRegexCase() {
    static constinit QoreLazyValue<QoreEnvironmentValue> pattern_setting([]() -> QoreEnvironmentValue {
        return QoreEnvironmentValue("QORE_AOT_TEST_FAIL_REGEX_CASE");
    });
    const char* pattern = pattern_setting.get().c_str();
    return pattern && *pattern ? pattern : nullptr;
}

static QoreAOTContext* buildContextFromSlotMap(
        const QoreAOTBinaryReader& reader,
        const uint8_t*& ptr, const uint8_t* end,
        UserVariantBase* uvb, QoreProgram* pgm,
        const QoreAOTFunc& aot_func, const char* name,
        const uint8_t* entry_end = nullptr,
        QoreAOTTypeResolver* shared_type_resolver = nullptr,
        std::string* build_error = nullptr,
        std::shared_ptr<const QoreAOTDebugMetadata> debug_metadata = nullptr,
        const uint8_t* slot_maps_start = nullptr,
        const qore_class_private* variant_class_ctx = nullptr,
        const std::vector<LocalVar*>* direct_local_slots = nullptr,
        AOTClosureRuntimeBindingMap* closure_bindings = nullptr,
        QoreProgram* local_owner_pgm = nullptr) {
    // the closures read in the context name the type parameters of the function (qore#5733)
    QoreAOTTypeParamOwnerHelper type_param_owner_helper(uvb ? uvb->getUserSignature()->getTypeParamOwner() : nullptr);
    // The slot-map roots are reconstructed here, outside the scopes used to read their nested expressions.
    LexicalParsePolicyHelper semantic_scope{LexicalSemanticPolicy()};
    const unsigned type_refusals = qore_get_type_stack_refusals();
    const uint8_t* entry_payload_start = ptr;
    // the first expression slot whose expression could not be read, with the cause (qore#6121)
    std::string slot_read_error;
    auto setBuildError = [name, build_error, &slot_read_error](const std::string& msg) {
        if (build_error && build_error->empty()) {
            *build_error = "AOT slot map registration failed for '";
            *build_error += name ? name : "<unknown>";
            *build_error += "': ";
            if (!slot_read_error.empty()) {
                // the reader is at an unknown position in the entry after a slot that it could not read, so what
                // fails after it is a consequence of it
                *build_error += "cannot read ";
                *build_error += slot_read_error;
                *build_error += " (and then: ";
                *build_error += msg;
                *build_error += ")";
            } else {
                *build_error += msg;
            }
        }
    };

    // Slot-resolution detail is only consumed when a function is rejected; a slot that resolves to 0
    // legitimately (CLOSURE_CREATE) leaves it set, so a stale message from an earlier, successfully
    // registered function would otherwise be reported against this one.  Start each function clean.
    aot_slot_resolve_error().clear();
    aot_expr_read_error().clear();

    // every read of the entry is checked against its end, or that of the section (qore#6265); the entry is read
    // here and in the readers of the expressions and the closure IR that it holds, which read only the entry
    const uint8_t* bound_end = entry_end ? entry_end : end;
    std::optional<QoreAOTSectionBounds> bounds;
    if (bound_end) {
        bounds.emplace(ptr, bound_end > ptr ? static_cast<uint32_t>(bound_end - ptr) : 0);
    }

    // Read the per-function slot map header
    // Format: name_ref(u32), num_locals(u16), num_globals(u16), num_exprs(u16),
    //         num_stmts(u16), num_regex_cases(u16), num_body_locals(u16), has_unsupported(u8),
    //         num_lv_path_insts(u8: the low byte of the count, ignored from QORE_AOT_SHARED_HANDLER_VERSION),
    //         num_lv_path_insts(u32, from QORE_AOT_SHARED_HANDLER_VERSION, #6127)
    // Note: caller has already positioned ptr after the 4-byte entry-size prefix
    /*const char* func_name =*/ reader.readStringRef(ptr);
    uint16_t num_locals = QoreAOTBinaryReader::readU16(ptr);
    uint16_t num_globals = QoreAOTBinaryReader::readU16(ptr);
    uint16_t num_exprs = QoreAOTBinaryReader::readU16(ptr);
    uint16_t num_stmts = QoreAOTBinaryReader::readU16(ptr);
    uint16_t num_regex_cases = QoreAOTBinaryReader::readU16(ptr);
    uint16_t num_body_locals = QoreAOTBinaryReader::readU16(ptr);
    uint8_t has_unsupported = QoreAOTBinaryReader::readU8(ptr);
    // the low byte of the count of LValuePath instructions, followed by the full count since the format of shared
    // handler functions (#6127)
    int num_lv_path_insts = QoreAOTBinaryReader::readU8(ptr); // was: padding byte
    if (reader.getHeader().version >= QORE_AOT_SHARED_HANDLER_VERSION) {
        const uint8_t* count_end = entry_end ? entry_end : end;
        if (!count_end || count_end < ptr || static_cast<size_t>(count_end - ptr) < sizeof(uint32_t)) {
            setBuildError("slot map entry ends before its count of LValuePath instructions");
            return nullptr;
        }
        uint32_t lv_path_count = QoreAOTBinaryReader::readU32(ptr);
        // an instruction has 7 bytes at least: a count that the entry cannot hold is refused before the context
        // allocates for it (qore#6265)
        if (lv_path_count > static_cast<uint32_t>(INT_MAX) || (bounds && !bounds->fits(lv_path_count, 7, ptr))) {
            setBuildError("truncated SLOT_MAPS entry: " + std::to_string(lv_path_count)
                + " LValuePath instructions");
            return nullptr;
        }
        num_lv_path_insts = static_cast<int>(lv_path_count);
    }
    int aot_num_regex_cases = qore_aot_func_num_regex_cases(aot_func);
    printd(5, "AOT buildCtx '%s': num_lv_path=%d (from binary)\n", name, num_lv_path_insts);
    QoreEnvironmentValue trace_slot_reg_env_holder("QORE_AOT_TRACE_SLOT_REG");
    const char* trace_slot_reg_env = trace_slot_reg_env_holder.c_str();
    const bool trace_slot_reg = trace_slot_reg_env
        && (!*trace_slot_reg_env || (name && std::strstr(name, trace_slot_reg_env)));
    if (trace_slot_reg) {
        fprintf(stderr, "[aot-slot-reg] buildCtx '%s': binary(locals=%u globals=%u exprs=%u stmts=%u "
            "regex=%u body_locals=%u lvpath=%d unsupported=%u) func(locals=%d globals=%d exprs=%d "
            "stmts=%d regex=%d)\n", name, num_locals, num_globals, num_exprs, num_stmts,
            num_regex_cases, num_body_locals, num_lv_path_insts, has_unsupported,
            aot_func.num_locals, aot_func.num_globals, aot_func.num_exprs, aot_func.num_stmts,
            aot_num_regex_cases);
    }

    if (debug > 1 && has_unsupported) {
        printd(5, "AOT buildCtx: '%s' has_unsupported=1 FROM BINARY (pre-flagged)\n", name);
    }

    // Validate slot counts match the AOT function descriptor
    if (num_locals != aot_func.num_locals || num_globals != aot_func.num_globals
            || num_exprs != aot_func.num_exprs || num_stmts != aot_func.num_stmts
            || num_regex_cases != aot_num_regex_cases) {
        std::string msg = "slot count mismatch: binary("
            + std::to_string(num_locals) + "," + std::to_string(num_globals) + ","
            + std::to_string(num_exprs) + "," + std::to_string(num_stmts) + ","
            + std::to_string(num_regex_cases) + ") vs function descriptor("
            + std::to_string(aot_func.num_locals) + "," + std::to_string(aot_func.num_globals) + ","
            + std::to_string(aot_func.num_exprs) + "," + std::to_string(aot_func.num_stmts) + ","
            + std::to_string(aot_num_regex_cases) + ")";
        setBuildError(msg);
        printd(0, "AOT v2: slot count mismatch for '%s': binary(%d,%d,%d,%d,%d) vs func(%d,%d,%d,%d,%d)\n",
            name, num_locals, num_globals, num_exprs, num_stmts, num_regex_cases,
            aot_func.num_locals, aot_func.num_globals, aot_func.num_exprs, aot_func.num_stmts,
            aot_num_regex_cases);
        if (trace_slot_reg) {
            fprintf(stderr, "[aot-slot-reg] slot count mismatch for '%s'\n", name);
        }
        return nullptr;
    }

    printd(2, "AOT v2: buildContextFromSlotMap '%s': locals=%d globals=%d exprs=%d stmts=%d regex_cases=%d "
        "body_locals=%d has_unsupported=%d uvb=%p\n", name, num_locals, num_globals, num_exprs, num_stmts,
        num_regex_cases, num_body_locals, has_unsupported, (void*)uvb);

    QoreAOTContextHolder ctx_owner(new QoreAOTContext());
    QoreAOTContext* ctx = ctx_owner.get();
    ctx->pgm = pgm;
    ctx->local_owner_pgm = local_owner_pgm;
    ctx->num_locals = num_locals;
    ctx->num_globals = num_globals;
    ctx->num_exprs = num_exprs;
    ctx->num_stmts = num_stmts;
    ctx->num_regex_cases = num_regex_cases;
    ctx->num_lv_path_insts = num_lv_path_insts;
    ctx->uses_argv = qore_aot_func_uses_argv(aot_func);
    ctx->uses_self = qore_aot_func_uses_self(aot_func);
    ctx->allocate();

    qore_program_private* pp = qore_program_private::get(*pgm);
    qore_program_private* local_pp = local_owner_pgm
        ? qore_program_private::get(*local_owner_pgm) : pp;

    // Get UserSignature for param resolution
    UserSignature* sig = uvb ? uvb->getUserSignature() : nullptr;
    printd(2, "AOT v2: '%s' sig=%p sig->lv.size()=%d\n", name,
        (void*)sig, sig ? (int)sig->lv.size() : -1);

    // For user function variants, collect all statement locals from the AST
    // so we can reuse the same LocalVar* that the compiled code expects.
    // This is critical: JIT code uses pointer identity to find locals on the
    // thread-local variable stack (ThreadLocalVariableData::find()).
    std::vector<LocalVar*> stmt_locals;
    if (uvb) {
        StatementBlock* statements = uvb->getStatementBlock();
        if (statements) {
            collectAllStatementLocals(statements, stmt_locals);
        }
    }
    // Build name→LocalVar* deque map for body local resolution
    // A deque is needed because nested scopes can have variables with the same name
    // (e.g., 'i' in nested for loops). Both AOT serialization and collectAllStatementLocals()
    // walk in the same depth-first order, so consuming front-to-back gives correct matches.
    std::unordered_map<std::string, std::deque<LocalVar*>> stmt_local_deque;
    for (LocalVar* slv : stmt_locals) {
        if (slv && slv->getName()) {
            stmt_local_deque[slv->getName()].push_back(slv);
        }
    }

    // Single type resolver across every local slot in this function.
    // When the caller hands us its own (typically the deserializer
    // session's resolver — already warmed by reading every variant
    // signature's type path), body-local resolutions for common types
    // hit a cache populated across the whole batch.  Falls back to a
    // function-scope resolver when the caller doesn't share one.
    QoreAOTTypeResolver local_type_resolver(pgm);
    QoreAOTTypeResolver* ctx_type_resolver = shared_type_resolver
        ? shared_type_resolver : &local_type_resolver;

    // Top-level `my` locals have program-wide lexical scope and thread-local
    // storage.  Methods and functions can reference them even though they do
    // not appear in that variant's statement-local list.  Reuse the Program
    // LVList entry instead of creating a fresh LocalVar, because local-stack
    // lookup uses LocalVar name pointer identity.
    std::unordered_map<std::string, std::vector<LocalVar*>> top_level_locals;
    if (const LVList* top_lvars = pp->sb.getLVList()) {
        for (unsigned i = 0; i < top_lvars->size(); ++i) {
            LocalVar* tlv = top_lvars->lv[i];
            if (tlv && tlv->getName()) {
                top_level_locals[tlv->getName()].push_back(tlv);
            }
        }
    }
    auto findTopLevelLocal = [&top_level_locals, ctx_type_resolver](
            const char* lname, const char* ltype) -> LocalVar* {
        if (!lname || !*lname) {
            return nullptr;
        }
        auto it = top_level_locals.find(lname);
        if (it == top_level_locals.end()) {
            return nullptr;
        }
        for (LocalVar* tlv : it->second) {
            if (aotLocalTypeMatches(tlv, ltype, ctx_type_resolver)) {
                return tlv;
            }
        }
        return nullptr;
    };
    // Returns the top-level local at the serialized index if it is the variable the slot names
    const LVList* top_level_lvars = pp->sb.getLVList();
    auto findTopLevelLocalAt = [top_level_lvars, ctx_type_resolver](uint32_t index, const char* lname,
            const char* ltype) -> LocalVar* {
        if (!top_level_lvars || index >= top_level_lvars->size() || !lname) {
            return nullptr;
        }
        LocalVar* tlv = top_level_lvars->lv[index];
        return tlv && tlv->getName() && !strcmp(tlv->getName(), lname)
            && aotLocalTypeMatches(tlv, ltype, ctx_type_resolver) ? tlv : nullptr;
    };

    // Read and resolve local slot identities
    bool has_local_decl_ordinal = (reader.getHeader().feature_flags & QORE_AOT_FEAT_LOCAL_DECL_ORDINAL) != 0;
    // From QORE_AOT_LOCAL_BINDING_VERSION, a slot bound to a top-level local is flagged as one; before it, a
    // top-level local is recognized as a slot that is neither a parameter nor a body local
    const bool has_local_binding = reader.getHeader().version >= QORE_AOT_LOCAL_BINDING_VERSION;
    // From QORE_AOT_NATIVE_LOCAL_FLAGS_VERSION, the records flag the variables kept in native storage
    const bool has_native_local_flags = reader.getHeader().version >= QORE_AOT_NATIVE_LOCAL_FLAGS_VERSION;
    for (int i = 0; i < num_locals; ++i) {
        const char* lname = reader.readStringRef(ptr);
        const char* ltype = reader.readStringRef(ptr);
        uint8_t lflags = QoreAOTBinaryReader::readU8(ptr);
        uint16_t param_idx = QoreAOTBinaryReader::readU16(ptr);
        uint32_t body_ordinal = has_local_decl_ordinal
            ? QoreAOTBinaryReader::readU32(ptr) : UINT32_MAX;

        LocalVar* lv = direct_local_slots && static_cast<size_t>(i) < direct_local_slots->size()
            ? (*direct_local_slots)[i] : nullptr;
        if (!lv && (lflags & 0x04)) {
            // is_self
            if (sig) {
                lv = sig->selfid;
            }
        } else if (!lv && (lflags & 0x08)) {
            // is_argv
            if (sig) {
                lv = sig->argvid;
            }
        } else if (!lv && (lflags & 0x01)) {
            // is_param — resolve by index first, fall back to name match
            if (sig && param_idx < sig->lv.size()) {
                lv = sig->lv[param_idx];
            }
            if (!lv && sig && lname && *lname) {
                // Index-based lookup failed; try name-based resolution as fallback.
                // This handles cases where the parameter count differs between
                // serialization and deserialization (e.g., type resolution changes).
                for (unsigned pi = 0; pi < sig->numParams() && pi < sig->lv.size(); ++pi) {
                    if (sig->lv[pi] && strcmp(sig->lv[pi]->getName(), lname) == 0) {
                        lv = sig->lv[pi];
                        printd(2, "AOT v2: '%s' local[%d] param '%s' resolved by name (idx %d != serialized %d)\n",
                            name, i, lname, pi, param_idx);
                        break;
                    }
                }
            }
        } else if (!lv) {
            // A local that is neither a parameter nor self/argv is either a Program top-level local or a local
            // declared in the function body.  The two must never be confused: a body local that shadows a
            // top-level local with the same name and type is a different variable, and binding it to the
            // top-level local makes the function's block scopes instantiate and release the top-level variable.
            const bool is_body_local = has_local_decl_ordinal && body_ordinal != UINT32_MAX
                && !(lflags & QORE_AOT_LOCAL_SLOT_TOP_LEVEL);
            const bool is_top_level = has_local_binding
                ? (lflags & QORE_AOT_LOCAL_SLOT_TOP_LEVEL) != 0
                : has_local_decl_ordinal && !is_body_local;
            if (is_top_level) {
                lv = findTopLevelLocalAt(body_ordinal, lname, ltype);
                if (!lv) {
                    lv = findTopLevelLocal(lname, ltype);
                }
            } else if (is_body_local || !has_local_decl_ordinal) {
                // Body local — try to find the actual LocalVar* from the function's AST first, then fall back
                // to creating a new one.  AOT records carry the source body-local ordinal so duplicate names
                // in sibling switch/if blocks resolve by identity instead of depending on local slot order
                // matching source walk order.
                if (is_body_local && body_ordinal < stmt_locals.size()) {
                    LocalVar* candidate = stmt_locals[body_ordinal];
                    if (candidate && candidate->getName()
                            && strcmp(candidate->getName(), lname ? lname : "") == 0
                            && aotLocalTypeMatches(candidate, ltype, ctx_type_resolver)) {
                        lv = candidate;
                        removeAOTLocalCandidate(stmt_local_deque, lname, lv);
                    }
                }
                // Fallback: match on both name and type when available, consuming in walk order
                if (!lv && lname && *lname && !stmt_local_deque.empty()) {
                    lv = popMatchingAOTLocal(stmt_local_deque, lname, ltype, ctx_type_resolver);
                }
                // Legacy blobs without QORE_AOT_FEAT_LOCAL_DECL_ORDINAL cannot tell a body local from a
                // top-level local
                if (!lv && !has_local_decl_ordinal) {
                    lv = findTopLevelLocal(lname, ltype);
                }
            }
            if (!lv) {
                // Toplevel or not found in AST — create a new LocalVar
                std::string type_error;
                const QoreTypeInfo* ti = nullptr;
                if (ltype && *ltype) {
                    // the type of a local of a generic function can name its type parameters, which only the
                    // function's signature resolves; resolved without it, the type is lost and the local accepts
                    // any value (qore#5885)
                    ti = ctx_type_resolver->resolveForSignature(ltype, type_error, qore_aot_get_type_param_owner());
                    if (!type_error.empty()) {
                        type_error.clear();
                    }
                }
                lv = local_pp->createLocalVar(lname ? lname : "", ti);
            }
        }

        if (lv) {
            // If compile-time flags say closure_use but resolved LocalVar doesn't have it,
            // propagate the flag (source-stripped binaries create new LocalVars without closure_use)
            if ((lflags & 0x02) && !lv->closureUse()) {
                printd(2, "AOT v2: '%s' local[%d] = '%s' closure_use mismatch: flags=0x%x, propagating\n",
                    name, i, lname ? lname : "", lflags);
                lv->setClosureUse();
            }
            if ((lflags & 0x10) && !lv->isReadOnly()) {
                lv->setReadOnly();
            }
            // a parameter or local variable that the native code keeps in native storage, which get_local_vars()
            // and set_local_var_value() refuse (issue #5890); a record of an older format does not tell, so every
            // parameter and local variable of the function is taken to be one (qore_aot_mark_unknown_native_local())
            if (has_native_local_flags) {
                uint8_t native = 0;
                if (lflags & QORE_AOT_LOCAL_SLOT_NATIVE_STORAGE) {
                    native |= LocalVar::AOT_NATIVE_STORAGE;
                }
                if (lflags & QORE_AOT_LOCAL_SLOT_NATIVE_WRITES) {
                    native |= LocalVar::AOT_NATIVE_WRITES;
                }
                if (native) {
                    lv->setAOTNativeStorage(native);
                }
            } else if (!(lflags & (0x04 | 0x08 | QORE_AOT_LOCAL_SLOT_TOP_LEVEL))) {
                qore_aot_mark_unknown_native_local(lv);
            }
            ctx->locals[i] = lv;
            if (trace_slot_reg) {
                fprintf(stderr, "[aot-slot-reg] '%s': local[%d] '%s' type '%s' flags=0x%x ordinal=%u -> %p\n",
                    name, i, lname ? lname : "", ltype ? ltype : "", lflags, body_ordinal, static_cast<void*>(lv));
            }
            printd(3, "AOT v2: '%s' local[%d] = '%s' (flags=0x%x param_idx=%d) -> %p\n",
                name, i, lname ? lname : "", lflags, param_idx, static_cast<void*>(lv));
        } else {
            printd(0, "AOT v2: '%s' unresolved local slot %d ('%s' flags=0x%x param_idx=%d)\n",
                name, i, lname ? lname : "", lflags, param_idx);
            // If this is a param and we have LValuePath instructions, mark unsupported
            // to prevent crash from null locals in LValuePath navigation
            if ((lflags & 0x01) && num_lv_path_insts > 0) {
                if (aot_slot_resolve_error().empty()) {
                    aot_slot_resolve_error() = "parameter slot " + std::to_string(i) + " ('"
                        + (lname && *lname ? lname : "<unnamed>")
                        + "') could not be bound to a local variable in the parsed signature";
                }
                has_unsupported = true;
            }
        }
    }

    // Read and resolve global slot identities
    // the names of the slots are the paths of the variables from the root namespace: "Qore::ENV" is the builtin
    // variable, "ENV" one that the program declares outside of a namespace (qore#10145)
    bool has_global_slot_flags = (reader.getHeader().feature_flags & QORE_AOT_FEAT_GLOBAL_SLOT_FLAGS) != 0;
    ctx->global_names.resize(num_globals);
    ctx->global_required_imports.resize(num_globals);
    for (int i = 0; i < num_globals; ++i) {
        const char* gname = reader.readStringRef(ptr);
        const char* gtype = reader.readStringRef(ptr);
        uint8_t is_tl = QoreAOTBinaryReader::readU8(ptr);
        uint8_t is_required_import = has_global_slot_flags ? QoreAOTBinaryReader::readU8(ptr) : 0;
        ctx->global_names[i] = gname ? gname : "";
        ctx->global_required_imports[i] = is_required_import;

        if (gname && *gname) {
            const qore_ns_private* vns = nullptr;
            Var* v = qore_root_ns_private::runtimeFindGlobalVarByPath(*pp->RootNS, gname, vns);
            if (v) {
                ctx->globals[i] = v;
            } else {
                printd(2, "AOT v2: unresolved global slot %d ('%s') for '%s'\n",
                    i, gname, name);
            }
        }
        (void)gtype;
        (void)is_tl;
    }

    // Read and resolve expression slot identities
    // Deferred EXPR_TREE blobs: processed after all other slots are resolved
    // (EXPR_TREE may reference CLOSURE_CREATE slots that come later in the stream)
    struct DeferredExprTree {
        int slot;
        const uint8_t* blob_data;
        uint32_t blob_size;
    };
    std::vector<DeferredExprTree> deferred_expr_trees;
    bool closure_ir_missing = false;
    std::string closure_ir_error;
    auto setClosureIRError = [&closure_ir_error](std::string msg) {
        if (closure_ir_error.empty()) {
            closure_ir_error = std::move(msg);
        }
    };
    struct ExprUnsupportedTraceGuard {
        bool enabled;
        const char* func_name;
        int slot;
        uint8_t kind_byte;
        const char* kind_name;
        uint8_t& has_unsupported;
        uint8_t initially_unsupported;
        std::string& slot_read_error;

        ~ExprUnsupportedTraceGuard() {
            if (enabled && !initially_unsupported && has_unsupported) {
                fprintf(stderr, "[aot-slot-reg] '%s': expr[%d] kind=%s(%u) marked unsupported\n",
                    func_name, slot, kind_name ? kind_name : "UNKNOWN", kind_byte);
            }
            // the first slot that fails because an expression in it could not be read is the cause of the failure
            // of the function (qore#6121)
            if (!initially_unsupported && has_unsupported && slot_read_error.empty()
                    && !aot_expr_read_error().empty()) {
                // a description of the failure recorded for this slot names the part of the expression that could
                // not be read; a description of another slot is stale
                std::string prefix = "expr slot " + std::to_string(slot) + " (";
                if (!aot_slot_resolve_error().compare(0, prefix.size(), prefix)) {
                    // "expr slot N (KIND): ..." -> "expression slot N (KIND): ..."
                    slot_read_error = "expression" + aot_slot_resolve_error().substr(4);
                } else {
                    slot_read_error = "expression slot " + std::to_string(slot) + " ("
                        + (kind_name ? kind_name : "UNKNOWN") + "): " + aot_expr_read_error();
                }
            }
        }
    };
    for (int i = 0; i < num_exprs; ++i) {
        // a slot whose value could not be read leaves the read pointer at the end of the data if the value was
        // malformed (QoreAOTBinaryReader::readValue()): the entry has no more slots to read (qore#5848)
        if (ptr >= end || (entry_end && ptr >= entry_end)) {
            setBuildError("slot map entry ends before expression slot " + std::to_string(i) + " of "
                + std::to_string(num_exprs));
            ctx_owner.reset();
            return nullptr;
        }
        uint8_t kind_byte = QoreAOTBinaryReader::readU8(ptr);
        AOTExprKind kind = static_cast<AOTExprKind>(kind_byte);
        const auto* expr_kind_info = getAOTExprKindInfo(kind_byte);
        const char* expr_kind_name = expr_kind_info && expr_kind_info->name
            ? expr_kind_info->name : "UNKNOWN";
        const char* ref1 = nullptr;
        const char* ref2 = nullptr;
        const char* ref3 = nullptr;

        // Validate expression kind through the registry instead of keeping a
        // second hard-coded max native opcode here.
        bool kind_is_valid = expr_kind_info && expr_kind_info->is_supported;
        if (!kind_is_valid) {
            printd(2, "AOT buildCtx '%s': unsupported kind_byte=%d at expr slot %d\n",
                name, kind_byte, i);
            if (trace_slot_reg) {
                fprintf(stderr, "[aot-slot-reg] '%s': unsupported expr kind byte %u (%s) at slot %d\n",
                    name, kind_byte, expr_kind_name, i);
            }
            setAOTExprSlotResolveError(i, expr_kind_name,
                "unsupported expression kind byte " + std::to_string(kind_byte)
                    + "; the artifact was written by a newer Qore than the one reading it");
            has_unsupported = true;
            break;
        }
        // an error of an expression read for an earlier slot that did not make that slot fail is not a cause
        if (!has_unsupported) {
            aot_expr_read_error().clear();
        }
        ExprUnsupportedTraceGuard unsupported_trace{
            trace_slot_reg, name, i, kind_byte, expr_kind_name, has_unsupported, has_unsupported, slot_read_error};

        switch (kind) {
            case AOTExprKind::NEW_OBJECT:
            case AOTExprKind::SCOPED_NEW_OBJECT: {
                // Fast AOT entries can retain an unrelated caller's implicit
                // class context. Deferred overload resolution must use the
                // lexical owner of this expression, including a null owner for
                // global functions, to enforce constructor access correctly.
                ctx->call_targets[i].class_ctx = variant_class_ctx
                    ? variant_class_ctx : getAOTVariantClassContext(uvb);
                // ref1 = class path, ref2 = variant signature (e.g. "(string)").
                // ref3 = instantiated object type path when present.
                // Constructor args are IR operands here, not inline AST values.
                // If no exact variant signature was serialized, leave the
                // variant unset so constructor overload resolution runs after
                // the operand values have been evaluated.
                ref1 = reader.readStringRef(ptr);
                ref2 = reader.readStringRef(ptr);
                if (reader.hasNewObjectTypeInfo()) {
                    ref3 = reader.readStringRef(ptr);
                }
                const QoreTypeInfo* object_type_info = nullptr;
                if (ref3 && *ref3) {
                    QoreAOTTypeResolver type_resolver(pgm);
                    std::string type_error;
                    // a type parameter of the generic function that the code is in (B<U> b() in sub f<U>()) is resolved as that
                    // function's, so that the call's type arguments replace it (qore#6261)
                    object_type_info = type_resolver.resolveForSignature(ref3, type_error,
                        qore_aot_get_type_param_owner());
                    if (!object_type_info || !type_error.empty()) {
                        std::string msg = "cannot resolve new-object type path '";
                        msg += ref3;
                        msg += "'";
                        if (!type_error.empty()) {
                            msg += ": ";
                            msg += type_error;
                        }
                        if (trace_slot_reg) {
                            fprintf(stderr, "[aot-slot-reg] '%s': expr[%d] %s cannot resolve "
                                "object type '%s'%s%s\n", name, i, expr_kind_name, ref3,
                                type_error.empty() ? "" : ": ", type_error.c_str());
                        }
                        setBuildError(msg);
                        has_unsupported = true;
                        ctx->exprs[i] = toBitsNB(QoreValue());
                        continue;
                    }
                }
                if (reader.hasConstructorArgs(true, ref2)) {
                    uint8_t num_args = QoreAOTBinaryReader::readU8(ptr);
                    QoreParseListNode* args = nullptr;
                    bool deferred_error = false;
                    if (num_args > 0) {
                        args = new QoreParseListNode(&loc_builtin);
                        for (uint8_t j = 0; j < num_args; ++j) {
                            std::string arg_err;
                            QoreValue arg = readOneExpr(reader, ptr, end, arg_err, pgm,
                                ctx->locals, ctx->num_locals, ctx->globals, ctx->num_globals,
                                local_owner_pgm);
                            if (!arg_err.empty()) {
                                if (trace_slot_reg) {
                                    fprintf(stderr, "[aot-slot-reg] '%s': expr[%d] %s cannot read "
                                        "deferred constructor arg %u for class '%s': %s\n",
                                        name, i, expr_kind_name, static_cast<unsigned>(j),
                                        ref1 ? ref1 : "", arg_err.c_str());
                                }
                                arg.discard(nullptr);
                                if (args) {
                                    args->deref();
                                }
                                setBuildError(arg_err);
                                has_unsupported = true;
                                ctx->exprs[i] = toBitsNB(QoreValue());
                                args = nullptr;
                                deferred_error = true;
                                break;
                            }
                            args->add(arg, &loc_builtin);
                        }
                    }
                    if (deferred_error) {
                        continue;
                    }
                    if (ref1 && *ref1) {
                        ctx->owned_call_target_strings.emplace_back(ref1);
                        ctx->call_targets[i].class_path = ctx->owned_call_target_strings.back().c_str();
                    }
                    ctx->call_targets[i].object_type_info = object_type_info;
                    QoreValue call = makeDeferredObjectSlotCall(pgm, ref1, args, object_type_info);
                    if (!call) {
                        std::string msg = "cannot create deferred constructor call for class '";
                        msg += ref1 ? ref1 : "";
                        msg += "'";
                        setBuildError(msg);
                        has_unsupported = true;
                        ctx->exprs[i] = toBitsNB(QoreValue());
                        continue;
                    }
                    if (trace_slot_reg) {
                        fprintf(stderr, "[aot-slot-reg] '%s': expr[%d] %s defers constructor class '%s' "
                            "to dynamic object resolution\n", name, i, expr_kind_name, ref1 ? ref1 : "");
                    }
                    ctx->exprs[i] = toBitsNB(call);
                    continue;
                }
                if (ref1 && *ref1) {
                    ctx->owned_call_target_strings.emplace_back(ref1);
                    ctx->call_targets[i].class_path = ctx->owned_call_target_strings.back().c_str();
                }
                if (ref2 && *ref2) {
                    ctx->owned_call_target_strings.emplace_back(ref2);
                    ctx->call_targets[i].variant_sig = ctx->owned_call_target_strings.back().c_str();
                }
                const QoreClass* qc = nullptr;
                const AbstractQoreFunctionVariant* resolved_variant = nullptr;
                if (ref1 && *ref1) {
                    qc = findAOTClassByPath(pgm, ref1, false);
                    if (qc && ref2 && *ref2) {
                        // Match variant by signature
                        const QoreMethod* cons = qc->getConstructor();
                        if (cons) {
                            MethodFunctionBase* cf = qore_method_private::get(*const_cast<QoreMethod*>(cons))
                                ->getFunction();
                            resolved_variant = findAOTVariantBySignatureText(cf, ref2);
                        }
                    }
                }
                if (!qc) {
                    std::string class_desc = describeAOTClassRef(ref1);
                    printd(0, "AOT v2: cannot resolve class '%s' for new object\n",
                        class_desc.c_str());
                    if (trace_slot_reg) {
                        fprintf(stderr, "[aot-slot-reg] '%s': expr[%d] %s cannot resolve class '%s' variant='%s'\n",
                            name, i, expr_kind_name, class_desc.c_str(), ref2 ? ref2 : "");
                        fprintf(stderr, "[aot-slot-reg] '%s': expr[%d] %s defers class resolution to runtime\n",
                            name, i, expr_kind_name);
                    }
                    ctx->exprs[i] = toBitsNB(QoreValue());
                    continue;
                }
                if (!resolved_variant && ref2 && *ref2) {
                    std::string class_desc = describeAOTClassRef(ref1);
                    printd(0, "AOT v2: cannot resolve constructor variant '%s' for class '%s'\n",
                        ref2, class_desc.c_str());
                    if (trace_slot_reg) {
                        fprintf(stderr, "[aot-slot-reg] '%s': expr[%d] %s cannot resolve constructor "
                            "variant '%s' for class '%s'; deferring overload resolution to runtime\n",
                            name, i, expr_kind_name, ref2, class_desc.c_str());
                    }
                    ctx->call_targets[i].qc = qc;
                    ctx->call_targets[i].object_type_info = object_type_info;
                    ctx->exprs[i] = toBitsNB(QoreValue());
                    continue;
                }
                if (!resolved_variant && trace_slot_reg) {
                    fprintf(stderr, "[aot-slot-reg] '%s': expr[%d] %s defers constructor variant "
                        "resolution for class '%s' variant='%s'\n",
                        name, i, expr_kind_name, ref1 ? ref1 : "", ref2 ? ref2 : "");
                }
                // Store in call_targets for LLVM to load qc/variant at runtime
                ctx->call_targets[i].qc = qc;
                ctx->call_targets[i].variant = resolved_variant;
                ctx->call_targets[i].object_type_info = object_type_info;
                // exprs[i] not used — LLVM uses call_targets directly
                ctx->exprs[i] = toBitsNB(QoreValue());
                continue;
            }
            case AOTExprKind::FUNC_CALL:
                ref1 = reader.readStringRef(ptr);
                if ((reader.getHeader().feature_flags & QORE_AOT_FEAT_FUNC_CALL_VARIANT) != 0) {
                    ref2 = reader.readStringRef(ptr);
                }
                break;
            case AOTExprKind::CONST_NUMBER:
                // digits, then the precision they were computed at (v18+); see #5461
                ref1 = reader.readStringRef(ptr);
                if (reader.hasNumberPrecision()) {
                    ref2 = reader.readStringRef(ptr);
                }
                break;
            case AOTExprKind::RUNTIME_CONST_REF:
            case AOTExprKind::LOCAL_VARREF:
            case AOTExprKind::GLOBAL_VARREF:
            case AOTExprKind::CONST_BINARY:
            case AOTExprKind::CONST_STRING:
            case AOTExprKind::SELF_VARREF:
                ref1 = reader.readStringRef(ptr);
                break;
            case AOTExprKind::COMPLEX_HASH_NEW: {
                // ref1 = type path, followed by serialized constructor args
                ref1 = reader.readStringRef(ptr);
                uint8_t num_args = QoreAOTBinaryReader::readU8(ptr);
                QoreListNode* call_args = nullptr;
                if (num_args > 0) {
                    call_args = qore_list_private::newList(true);
                    for (uint8_t j = 0; j < num_args; ++j) {
                        std::string arg_err;
                        QoreValue arg = readOneExpr(reader, ptr, end, arg_err, pgm,
                            ctx->locals, ctx->num_locals, ctx->globals, ctx->num_globals, local_owner_pgm);
                        if (!arg_err.empty()) {
                            printd(0, "AOT v2: error reading complex hash arg %d for '%s': %s\n",
                                j, ref1 ? ref1 : "", arg_err.c_str());
                            arg.discard(nullptr);
                            qore_list_private::pushCanonical(*call_args, QoreValue(), nullptr);
                            has_unsupported = true;
                        } else {
                            qore_list_private::pushCanonical(*call_args, arg, nullptr);
                        }
                    }
                }
                if (has_unsupported) {
                    if (call_args) {
                        call_args->deref(nullptr);
                    }
                    continue;
                }
                // Resolve type and create node with args
                if (ref1 && *ref1) {
                    std::string type_error;
                    QoreAOTTypeResolver type_resolver(pgm);
                    // a type parameter of the function (hash<string, T> in a generic function) is owned by its
                    // signature
                    const UserSignature* new_signature = uvb ? uvb->getUserSignature() : nullptr;
                    const QoreTypeInfo* ti = new_signature
                        ? type_resolver.resolveForSignature(ref1, type_error, new_signature)
                        : type_resolver.resolve(ref1, type_error);
                    if (ti) {
                        // Convert call_args to QoreParseListNode for NewComplexHashNode
                        QoreParseListNode* pln = nullptr;
                        if (call_args) {
                            pln = new QoreParseListNode(&loc_builtin);
                            ConstListIterator li(call_args);
                            while (li.next()) {
                                QoreValue v = li.getValue();
                                v.refSelf();
                                pln->add(v, &loc_builtin);
                            }
                            call_args->deref(nullptr);
                            call_args = nullptr;
                        }
                        NewComplexHashNode* nch = new NewComplexHashNode(&loc_builtin, ti, pln);
                        ctx->exprs[i] = toBitsNB(QoreValue(nch));
                    } else {
                        printd(0, "AOT v2: cannot resolve type '%s' for complex hash: %s\n",
                            ref1, type_error.c_str());
                        if (call_args) {
                            call_args->deref(nullptr);
                        }
                        has_unsupported = true;
                    }
                } else {
                    if (call_args) {
                        call_args->deref(nullptr);
                    }
                    has_unsupported = true;
                }
                continue;
            }
            case AOTExprKind::COMPLEX_LIST_NEW: {
                // ref1 = type path, followed by one serialized constructor value
                ref1 = reader.readStringRef(ptr);
                uint8_t num_args = QoreAOTBinaryReader::readU8(ptr);
                QoreValue arg_val;
                if (num_args > 0) {
                    std::string arg_err;
                    arg_val = readOneExpr(reader, ptr, end, arg_err, pgm,
                        ctx->locals, ctx->num_locals, ctx->globals, ctx->num_globals, local_owner_pgm);
                    if (!arg_err.empty()) {
                        printd(0, "AOT v2: error reading complex list arg for '%s': %s\n",
                            ref1 ? ref1 : "", arg_err.c_str());
                        arg_val.discard(nullptr);
                        arg_val = QoreValue();
                        has_unsupported = true;
                    }
                }
                if (has_unsupported) {
                    continue;
                }
                // Resolve type and create node with arg
                if (ref1 && *ref1) {
                    std::string type_error;
                    QoreAOTTypeResolver type_resolver(pgm);
                    // see COMPLEX_HASH_NEW
                    const UserSignature* new_signature = uvb ? uvb->getUserSignature() : nullptr;
                    const QoreTypeInfo* ti = new_signature
                        ? type_resolver.resolveForSignature(ref1, type_error, new_signature)
                        : type_resolver.resolve(ref1, type_error);
                    if (ti) {
                        NewComplexListNode* ncl = new NewComplexListNode(&loc_builtin, ti, arg_val);
                        ctx->exprs[i] = toBitsNB(QoreValue(ncl));
                    } else {
                        printd(0, "AOT v2: cannot resolve type '%s' for complex list: %s\n",
                            ref1, type_error.c_str());
                        arg_val.discard(nullptr);
                        has_unsupported = true;
                    }
                } else {
                    arg_val.discard(nullptr);
                    has_unsupported = true;
                }
                continue;
            }
            case AOTExprKind::COMPLEX_BUFFER_NEW: {
                // ref1 = [optional argmap prefix] + type path, followed by one serialized list initializer
                ref1 = reader.readStringRef(ptr);
                QoreComplexBufferInitKind init_kind = QoreComplexBufferInitKind::Constructor;
                if ((reader.getHeader().feature_flags & QORE_AOT_FEAT_COMPLEX_BUFFER_INIT_KIND) != 0) {
                    init_kind = static_cast<QoreComplexBufferInitKind>(QoreAOTBinaryReader::readU8(ptr));
                }
                uint8_t num_args = QoreAOTBinaryReader::readU8(ptr);
                QoreValue arg_val;
                if (num_args > 0) {
                    std::string arg_err;
                    arg_val = readOneExpr(reader, ptr, end, arg_err, pgm,
                        ctx->locals, ctx->num_locals, ctx->globals, ctx->num_globals, local_owner_pgm);
                    if (!arg_err.empty()) {
                        printd(0, "AOT v2: error reading complex buffer arg for '%s': %s\n",
                            ref1 ? ref1 : "", arg_err.c_str());
                        arg_val.discard(nullptr);
                        arg_val = QoreValue();
                        has_unsupported = true;
                    }
                }
                if (has_unsupported) {
                    continue;
                }
                if (ref1 && *ref1) {
                    std::string type_path(ref1);
                    QoreAOTNamedCallArgs named;
                    std::string map_err;
                    if (qore_aot_parse_named_call_arg_prefix(type_path, named) || type_path.empty()
                            || qore_aot_apply_list_call_arg_eval_map(arg_val, named, map_err)) {
                        printd(0, "AOT v2: invalid named-arg map for complex buffer '%s': %s\n",
                            ref1, map_err.c_str());
                        arg_val.discard(nullptr);
                        has_unsupported = true;
                        continue;
                    }
                    std::string type_error;
                    QoreAOTTypeResolver type_resolver(pgm);
                    const QoreTypeInfo* ti = type_resolver.resolve(type_path.c_str(), type_error);
                    if (ti) {
                        NewComplexBufferNode* ncb = new NewComplexBufferNode(&loc_builtin, ti, arg_val, init_kind);
                        ctx->exprs[i] = toBitsNB(QoreValue(ncb));
                    } else {
                        printd(0, "AOT v2: cannot resolve type '%s' for complex buffer: %s\n",
                            type_path.c_str(), type_error.c_str());
                        arg_val.discard(nullptr);
                        has_unsupported = true;
                    }
                } else {
                    arg_val.discard(nullptr);
                    has_unsupported = true;
                }
                continue;
            }
            case AOTExprKind::HASHDECL_NEW: {
                // ref1 = hashdecl path, followed by serialized constructor args
                ref1 = reader.readStringRef(ptr);
                uint8_t num_args = QoreAOTBinaryReader::readU8(ptr);
                QoreListNode* call_args = nullptr;
                if (num_args > 0) {
                    call_args = qore_list_private::newList(true);
                    for (uint8_t j = 0; j < num_args; ++j) {
                        std::string arg_err;
                        QoreValue arg = readOneExpr(reader, ptr, end, arg_err, pgm,
                            ctx->locals, ctx->num_locals, ctx->globals, ctx->num_globals, local_owner_pgm);
                        if (!arg_err.empty()) {
                            printd(0, "AOT v2: error reading hashdecl arg %d for '%s': %s\n",
                                j, ref1 ? ref1 : "", arg_err.c_str());
                            arg.discard(nullptr);
                            qore_list_private::pushCanonical(*call_args, QoreValue(), nullptr);
                            has_unsupported = true;
                        } else {
                            qore_list_private::pushCanonical(*call_args, arg, nullptr);
                        }
                    }
                }
                if (has_unsupported) {
                    if (call_args) {
                        call_args->deref(nullptr);
                    }
                    continue;
                }
                // Resolve hashdecl and create node with args
                if (ref1 && *ref1) {
                    const TypedHashDecl* hd = qore_aot_decode_expr_hashdecl_path(pgm, ref1);
                    // a hashdecl with type parameters is resolved with the instantiation of the call (qore#6173)
                    if (hd || strstr(ref1, "typeparam<")) {
                        // Convert call_args to QoreParseListNode for NewHashDeclNode
                        QoreParseListNode* pln = nullptr;
                        if (call_args) {
                            pln = new QoreParseListNode(&loc_builtin);
                            ConstListIterator li(call_args);
                            while (li.next()) {
                                QoreValue v = li.getValue();
                                v.refSelf();
                                pln->add(v, &loc_builtin);
                            }
                            call_args->deref(nullptr);
                            call_args = nullptr;
                        }
                        // the parse's key check is not serialized, so the keys are always checked when the
                        // hash is made
                        NewHashDeclNode* nhd = hd
                            ? new NewHashDeclNode(&loc_builtin, hd, pln, true)
                            : new NewHashDeclNode(&loc_builtin, ref1, hashTypeInfo, pln);
                        ctx->exprs[i] = toBitsNB(QoreValue(nhd));
                    } else {
                        printd(0, "AOT v2: cannot resolve hashdecl '%s' for new hashdecl\n", ref1);
                        if (call_args) {
                            call_args->deref(nullptr);
                        }
                        has_unsupported = true;
                    }
                } else {
                    if (call_args) {
                        call_args->deref(nullptr);
                    }
                    has_unsupported = true;
                }
                continue;
            }
            case AOTExprKind::DOT_EVAL_TARGET: {
                QoreAOTDotTarget target;
                std::string error;
                if (!qore_aot_read_dot_target(reader, ptr, end, pgm, true, target, error)) {
                    setBuildError(error);
                    ctx_owner.reset();
                    return nullptr;
                }
                auto& call = ctx->call_targets[i];
                call.check_qc = target.receiver;
                call.check_method = target.method;
                call.check_variant = target.variant;
                // CheckCallTarget uses the parsed declaration even if the subsequent invocation dispatches by name.
                if (!(target.flags & QORE_AOT_DOT_EVAL_TARGET_NAME_DISPATCH)) {
                    call.qc = target.receiver;
                    call.method = target.method;
                    call.variant = target.variant;
                    if (call.method && !call.variant) {
                        // A single local variant is the only candidate if no inherited variant can match.
                        auto* variants = qore_method_private::get(*call.method)->getFunction();
                        // a variant that takes all its parameters or none is not bound without a search: the call
                        // can give some of them, and the search, not the call, refuses it (qore#7990)
                        if (variants && variants->numVariants() == 1 && !variants->hasInheritedVariants()
                                && !(variants->first()->getFlags() & QCF_NO_PARTIAL_ARGS)) {
                            call.check_variant = call.variant = variants->first();
                        }
                    }
                }
                call.is_pseudo = target.flags & QORE_AOT_DOT_EVAL_TARGET_PSEUDO;
                ctx->owned_call_target_strings.emplace_back(std::move(target.name));
                call.method_name = ctx->owned_call_target_strings.back().c_str();
                if (!target.type_args.empty()) {
                    auto inst = std::make_shared<QoreTypeParamInstantiation>();
                    const UserSignature* signature = uvb ? uvb->getUserSignature() : nullptr;
                    if (!qore_aot_decode_call_type_args(pgm, target.type_args.c_str(), nullptr, signature, *inst)) {
                        setBuildError(std::string("cannot resolve type arguments of method ") + call.method_name);
                        ctx_owner.reset();
                        return nullptr;
                    }
                    if (!inst->type_args.empty()) {
                        ctx->owned_explicit_type_param_insts.push_back(inst);
                        call.explicit_type_param_instantiation = inst.get();
                    }
                }
                // Store NOTHING in exprs — slot-based dispatch uses call_targets
                ctx->exprs[i] = toBitsNB(QoreValue());
                continue;
            }
            case AOTExprKind::FUNC_CALL_REF: {
                // Function call reference: resolve function by name
                ref1 = reader.readStringRef(ptr);   // function_name
                if (ref1 && *ref1) {
                    if (LocalFunctionCallReferenceNode* fcr = qore_aot_make_function_ref(pgm, ref1,
                            uvb ? uvb->getUserSignature() : nullptr)) {
                        ctx->exprs[i] = toBitsNB(QoreValue(fcr));
                        continue;
                    }
                }
                printd(0, "AOT v2: cannot resolve function ref '%s'\n",
                    ref1 ? ref1 : "(null)");
                has_unsupported = true;
                continue;
            }
            case AOTExprKind::CALLREF_CALL:
            case AOTExprKind::CALLREF_CALL_NAMED: {
                std::string callee_err;
                QoreValue callee = readOneExpr(reader, ptr, end, callee_err, pgm,
                    ctx->locals, ctx->num_locals, ctx->globals, ctx->num_globals, local_owner_pgm);
                if (!callee_err.empty()) {
                    printd(0, "AOT v2: error reading callref callee for slot %d: %s\n",
                        i, callee_err.c_str());
                    callee.discard(nullptr);
                    has_unsupported = true;
                    continue;
                }
                uint8_t num_args = QoreAOTBinaryReader::readU8(ptr);
                QoreParseListNode* args = nullptr;
                // an argument of this call could not be read (the flag of the function can be set by another slot)
                bool arg_failed = false;
                if (num_args > 0) {
                    args = new QoreParseListNode(&loc_builtin);
                    for (uint8_t j = 0; j < num_args; ++j) {
                        std::string arg_err;
                        QoreValue arg = readOneExpr(reader, ptr, end, arg_err, pgm,
                            ctx->locals, ctx->num_locals, ctx->globals, ctx->num_globals, local_owner_pgm);
                        if (!arg_err.empty()) {
                            printd(0, "AOT v2: error reading callref arg %d for slot %d: %s\n",
                                j, i, arg_err.c_str());
                            delete args;
                            callee.discard(nullptr);
                            arg.discard(nullptr);
                            has_unsupported = true;
                            arg_failed = true;
                            args = nullptr;
                            break;
                        }
                        args->add(arg, &loc_builtin);
                    }
                }
                if (arg_failed) {
                    continue;
                }
                // a named call has the names of its arguments after them
                const name_vec_t* arg_names = nullptr;
                if (kind == AOTExprKind::CALLREF_CALL_NAMED) {
                    std::string names_err;
                    arg_names = qore_aot_read_callref_arg_names(reader, ptr, end, names_err);
                    if (!arg_names) {
                        printd(0, "AOT v2: error reading callref argument names for slot %d: %s\n", i,
                            names_err.c_str());
                        delete args;
                        callee.discard(nullptr);
                        has_unsupported = true;
                        continue;
                    }
                }
                auto* call = new CallReferenceCallNode(&loc_builtin, callee, args);
                call->resolveParseArgs();
                call->setRuntimeArgNames(arg_names);
                ctx->exprs[i] = toBitsNB(QoreValue(call));
                continue;
            }
            case AOTExprKind::BOUND_METHOD_REF: {
                // Bound method reference: resolve class + method
                ref1 = reader.readStringRef(ptr);   // class_path
                ref2 = reader.readStringRef(ptr);   // method_name
                const QoreMethod* method = nullptr;
                if (ref1 && *ref1) {
                    const QoreClass* qc = findAOTClassByPath(pgm, ref1, false);
                    if (qc && ref2 && *ref2) {
                        method = qc->findMethod(ref2);
                        if (!method) {
                            method = findAOTStaticMethod(qc, ref2);
                        }
                    }
                }
                if (method) {
                    ctx->exprs[i] = toBitsNB(QoreValue(
                        new LocalMethodCallReferenceNode(&loc_builtin, method)));
                } else {
                    printd(0, "AOT v2: cannot resolve bound method ref '%s::%s'\n",
                        ref1 ? ref1 : "", ref2 ? ref2 : "");
                    has_unsupported = true;
                }
                continue;
            }
            case AOTExprKind::STATIC_METHOD_REF: {
                // Static method reference: resolve class + static method
                ref1 = reader.readStringRef(ptr);   // class_path
                ref2 = reader.readStringRef(ptr);   // method_name
                const QoreMethod* method = nullptr;
                const QoreClass* qc = nullptr;
                if (ref1 && *ref1) {
                    qc = findAOTClassByPath(pgm, ref1, false);
                    if (qc && ref2 && *ref2) {
                        // the method that the image records with the class that declares it (qore#6679)
                        bool have_class;
                        method = qore_aot_resolve_static_method_ref_target(pgm, qc, ref2, have_class);
                        if (!have_class) {
                            method = findAOTStaticMethod(qc, ref2);
                            if (!method) {
                                method = qc->findMethod(ref2);
                            }
                        }
                    }
                }
                if (method) {
                    ctx->exprs[i] = toBitsNB(QoreValue(
                        new LocalStaticMethodCallReferenceNode(&loc_builtin, method, qc)));
                } else {
                    printd(0, "AOT v2: cannot resolve static method ref '%s::%s'\n",
                        ref1 ? ref1 : "", ref2 ? ref2 : "");
                    has_unsupported = true;
                }
                continue;
            }
            case AOTExprKind::DEFERRED_STATIC_METHOD_REF: {
                ref1 = reader.readStringRef(ptr);   // class_path
                ref2 = reader.readStringRef(ptr);   // method_name
                if (ref1 && *ref1 && ref2 && *ref2) {
                    ctx->exprs[i] = toBitsNB(QoreValue(
                        new DeferredStaticMethodCallReferenceNode(&loc_builtin, ref1, ref2)));
                } else {
                    printd(0, "AOT v2: empty deferred static method ref '%s::%s'\n",
                        ref1 ? ref1 : "", ref2 ? ref2 : "");
                    has_unsupported = true;
                }
                continue;
            }
            case AOTExprKind::SELF_METHOD_REF: {
                // Self method reference: just needs method name
                ref1 = reader.readStringRef(ptr);   // method_name
                if (ref1 && *ref1) {
                    ctx->exprs[i] = toBitsNB(QoreValue(
                        new ParseSelfMethodReferenceNode(&loc_builtin, strdup(ref1))));
                } else {
                    printd(0, "AOT v2: empty self method ref name\n");
                    has_unsupported = true;
                }
                continue;
            }
            case AOTExprKind::OBJ_METHOD_REF_EXPR: {
                // Object method reference with target expression
                ref1 = reader.readStringRef(ptr);   // method_name
                std::string child_err;
                QoreValue target = readOneExpr(reader, ptr, end, child_err, pgm,
                    ctx->locals, ctx->num_locals, ctx->globals, ctx->num_globals, local_owner_pgm);
                if (!child_err.empty()) {
                    printd(0, "AOT v2: error reading obj method ref target for '%s': %s\n",
                        ref1 ? ref1 : "", child_err.c_str());
                    target.discard(nullptr);
                    has_unsupported = true;
                } else if (ref1 && *ref1) {
                    // the method resolved when parsing is restored (qore#6680)
                    ParseObjectMethodReferenceNode* omr = qore_aot_make_object_method_ref(pgm, target, ref1);
                    if (omr) {
                        ctx->exprs[i] = toBitsNB(QoreValue(omr));
                    } else {
                        printd(0, "AOT v2: invalid obj method ref name\n");
                        has_unsupported = true;
                    }
                } else {
                    printd(0, "AOT v2: empty obj method ref name\n");
                    target.discard(nullptr);
                    has_unsupported = true;
                }
                continue;
            }
            case AOTExprKind::CAST_HASHDECL:
            case AOTExprKind::CAST_COMPLEX_HASH:
            case AOTExprKind::CAST_COMPLEX_LIST:
            case AOTExprKind::CAST_CLASS:
            case AOTExprKind::CAST_ENUM:
            case AOTExprKind::CAST_SCALAR: {
                // Slot-map cast payloads are compact: type path + flags.  The
                // evaluated input is carried by the native IR operand, unlike
                // inline nested expressions which also serialize an inner expr.
                ref1 = reader.readStringRef(ptr);
                uint8_t flags = QoreAOTBinaryReader::readU8(ptr);
                uint64_t bits = resolveCastExprSlot(kind, ref1, (flags & 1) != 0, pgm);
                if (bits) {
                    ctx->exprs[i] = bits;
                    continue;
                }
                printd(0, "AOT v2: cannot resolve cast slot kind %d type '%s'\n",
                    static_cast<int>(kind), ref1 ? ref1 : "(null)");
                // only the first failure is reported; before it, a recorded detail is stale
                if (!has_unsupported) {
                    aot_slot_resolve_error().clear();
                    setAOTExprSlotResolveError(i, expr_kind_name, describeUnresolvedAOTSymbol("cast type", ref1, pgm));
                }
                has_unsupported = true;
                continue;
            }
            case AOTExprKind::SELF_METHOD_CALL: {
                ref1 = reader.readStringRef(ptr);
                ref2 = reader.readStringRef(ptr);
                // When the producer carried slot args (QORE_AOT_FEAT_SELF_CALL_SLOT_ARGS), read
                // them here: the pointer MUST advance past them to stay in sync, and the
                // reconstructed self-call node needs them so AST/IR-interpreter fallback
                // evaluation dispatches the call with its arguments (native dispatch passes args
                // as separate operands and is unaffected).
                if (reader.hasSelfCallArgs(true)) {
                    uint8_t num_args = QoreAOTBinaryReader::readU8(ptr);
                    ReferenceHolder<QoreListNode> self_args(
                        num_args ? qore_list_private::newList(true) : nullptr, nullptr);
                    for (uint8_t j = 0; j < num_args; ++j) {
                        std::string arg_err;
                        QoreValue arg = readOneExpr(reader, ptr, end, arg_err, pgm,
                            ctx->locals, ctx->num_locals, ctx->globals, ctx->num_globals,
                            local_owner_pgm);
                        if (!arg_err.empty()) {
                            arg.discard(nullptr);
                            // A failed inline expression can leave ptr inside its payload.
                            setBuildError("cannot read argument " + std::to_string(j)
                                + " of self method call '" + (ref2 ? ref2 : "") + "': " + arg_err);
                            ctx_owner.reset();
                            return nullptr;
                        }
                        qore_list_private::pushCanonical(**self_args, arg, nullptr);
                    }
                    // Build the base (method/class/variant-resolved) self-call node, then wrap it
                    // with the args via the copy constructor (mirrors read_node_EN_SELF_CALL).
                    uint64_t base_bits = resolveExprSlot(kind, ref1, ref2, pgm,
                        uvb ? uvb->getUserSignature() : nullptr);
                    if (base_bits) {
                        QoreValue base_val = fromBits(base_bits);
                        const SelfFunctionCallNode* base_sfcn = qore_get_self_function_call_node(
                            base_val.getInternalNode());
                        if (base_sfcn && num_args) {
                            SelfFunctionCallNode* sfcn = new SelfFunctionCallNode(*base_sfcn,
                                self_args.release());
                            base_val.discard(nullptr);
                            ctx->exprs[i] = toBitsNB(QoreValue(sfcn));
                        } else {
                            // no args (or a static-method self call): keep base node
                            ctx->exprs[i] = base_bits;
                        }
                    }
                    continue;
                }
                break;
            }
            case AOTExprKind::STATIC_VARREF:
            case AOTExprKind::CONST_ENUM:
                ref1 = reader.readStringRef(ptr);
                ref2 = reader.readStringRef(ptr);
                break;
            case AOTExprKind::STATIC_METHOD_CALL: {
                // ref1 = class path, ref2 = method name, followed by serialized args
                ref1 = reader.readStringRef(ptr);
                ref2 = reader.readStringRef(ptr);
                const char* ref3 = nullptr;
                if ((reader.getHeader().feature_flags & QORE_AOT_FEAT_STATIC_CALL_RECEIVER_TYPE) != 0) {
                    ref3 = reader.readStringRef(ptr);
                }
                // a named call resolved at run time by parameter name: the names of its arguments precede the
                // reference (see resolveExprSlot()); a call bound at parse time has its arguments at the positions of
                // their parameters
                std::string static_ref2 = ref2 ? ref2 : "";
                QoreAOTNamedCallArgs static_named;
                bool static_named_invalid = qore_aot_parse_named_call_arg_prefix(static_ref2, static_named)
                    || static_named.has_map;
                if (ref2) {
                    ref2 = static_ref2.c_str();
                }
                QoreAOTStaticMethodRef method_ref(ref2);
                const char* method_name = method_ref.method_name;
                uint8_t num_args = QoreAOTBinaryReader::readU8(ptr);
                QoreListNode* call_args = nullptr;
                if (num_args > 0) {
                    call_args = qore_list_private::newList(true);
                    for (uint8_t j = 0; j < num_args; ++j) {
                        std::string arg_err;
                        QoreValue arg = readOneExpr(reader, ptr, end, arg_err, pgm,
                            ctx->locals, ctx->num_locals, ctx->globals, ctx->num_globals, local_owner_pgm);
                        if (!arg_err.empty()) {
                            printd(0, "AOT v2: error reading static method arg %d for '%s::%s': %s\n",
                                j, ref1 ? ref1 : "", ref2 ? ref2 : "", arg_err.c_str());
                            setAOTExprSlotResolveError(i, expr_kind_name,
                                "cannot read argument " + std::to_string(j) + " of the call to '"
                                    + describeAOTStaticCallTarget(ref1, method_name) + "': " + arg_err);
                            arg.discard(nullptr);
                            qore_list_private::pushCanonical(*call_args, QoreValue(), nullptr);
                            has_unsupported = true;
                        } else {
                            qore_list_private::pushCanonical(*call_args, arg, nullptr);
                        }
                    }
                }
                if (!has_unsupported && static_named_invalid) {
                    setAOTExprSlotResolveError(i, expr_kind_name, "invalid named call arguments of the call to '"
                        + describeAOTStaticCallTarget(ref1, method_name) + "'");
                    has_unsupported = true;
                }
                if (has_unsupported) {
                    if (call_args) {
                        call_args->deref(nullptr);
                    }
                    continue;
                }
                // Resolve class and method, create node with args
                const QoreClass* qc = nullptr;
                const qore_class_private* call_class_ctx = variant_class_ctx
                    ? variant_class_ctx : getAOTVariantClassContext(uvb);
                if (ref1 && method_name) {
                    if (trace_slot_reg) {
                        std::string ctx_ns_path;
                        // read under the lock that is taken before the namespace is destroyed (qore#8155)
                        if (call_class_ctx) {
                            call_class_ctx->withNamespaceLocked([&ctx_ns_path](const qore_ns_private& ctx_ns) {
                                ctx_ns.getPath(ctx_ns_path, true);
                            });
                        }
                        fprintf(stderr, "[aot-slot-reg] '%s': expr[%d] STATIC_METHOD_CALL context class='%s' "
                            "ns='%s' receiver='%s'\n", name, i,
                            call_class_ctx ? call_class_ctx->path.c_str() : "",
                            ctx_ns_path.c_str(), ref1 ? ref1 : "");
                    }
                    qc = findAOTClassByPathInContext(pgm, ref1, call_class_ctx, false);
                    if (qc) {
                        const QoreMethod* m = qore_aot_local_static_call(qc, method_ref);
                        if (!m) {
                            m = findAOTStaticMethod(qc, method_name);
                        }
                        if (!m) {
                            if (call_class_ctx && qore_class_private::runtimeCheckSelfClassAccess(*qc, call_class_ctx)) {
                                m = findAOTInstanceMethod(qc, method_name, call_class_ctx);
                            } else if (findAOTInstanceMethod(qc, method_name, call_class_ctx)) {
                                const char* caller_name = call_class_ctx ? call_class_ctx->name.c_str() : "<none>";
                                setAOTExprSlotResolveError(i, expr_kind_name,
                                    "cannot call non-static method '" + std::string(qc->getName())
                                        + "::" + method_name + "()' from class '" + caller_name + "': '"
                                        + qc->getName() + "' is not a base class of '" + caller_name + "'");
                                if (call_args) {
                                    call_args->deref(nullptr);
                                }
                                has_unsupported = true;
                                continue;
                            }
                        }
                        if (m) {
                            const QoreTypeInfo* receiver_type_info = nullptr;
                            if (ref3 && *ref3) {
                                QoreAOTTypeResolver type_resolver(pgm);
                                std::string type_error;
                                // the receiver of a call in a generic function can have its type parameters
                                // (B<U>::m() in sub f<U>()), which only the function's signature resolves (qore#6308)
                                receiver_type_info = type_resolver.resolveForSignature(ref3, type_error,
                                    qore_aot_get_type_param_owner());
                                if (!receiver_type_info || !type_error.empty()) {
                                    if (trace_slot_reg) {
                                        fprintf(stderr, "[aot-slot-reg] '%s': expr[%d] STATIC_METHOD_CALL cannot "
                                            "resolve receiver type '%s': %s\n", name, i, ref3,
                                            type_error.c_str());
                                    }
                                    setAOTExprSlotResolveError(i, expr_kind_name,
                                        "cannot resolve receiver type '" + std::string(ref3)
                                            + "' of the call to '"
                                            + describeAOTStaticCallTarget(ref1, method_name) + "'"
                                            + (type_error.empty() ? "" : ": " + type_error));
                                    if (call_args) {
                                        call_args->deref(nullptr);
                                    }
                                    has_unsupported = true;
                                    continue;
                                }
                            }
                            const AbstractQoreFunctionVariant* resolved_variant = nullptr;
                            if (method_ref.sig_text) {
                                resolved_variant = qore_aot_resolve_static_method_variant(pgm, m, method_ref, false);
                            }
                            QoreParseListNode* pln = makeAOTParseArgsFromList(call_args);
                            AbstractFunctionCallNode* call_node = nullptr;
                            if (m->isStatic()) {
                                ctx->call_targets[i].method = m;
                                ctx->call_targets[i].is_static_method = true;
                                ctx->call_targets[i].receiver_type_info = receiver_type_info;
                                StaticMethodCallNode* smcn = new StaticMethodCallNode(&loc_builtin, m, pln);
                                smcn->setReceiverTypeInfo(receiver_type_info);
                                call_node = smcn;
                            } else {
                                std::string qualified_method_name = makeAOTQualifiedMethodName(ref1, method_name);
                                SelfFunctionCallNode* sfcn = new SelfFunctionCallNode(&loc_builtin,
                                    strdup(qualified_method_name.c_str()), pln, m, qc, call_class_ctx);
                                call_node = sfcn;
                            }
                            if (resolved_variant) {
                                ctx->call_targets[i].variant = resolved_variant;
                                ctx->call_targets[i].uvb = resolved_variant->getUserVariantBase();
                                call_node->setVariant(resolved_variant);
                                if (trace_slot_reg) {
                                    fprintf(stderr, "[aot-slot-reg] '%s': expr[%d] STATIC_METHOD_CALL "
                                        "matched signature '%s' -> '%s'\n", name, i, method_ref.sig_text,
                                        makeAOTVariantSignature(resolved_variant).c_str());
                                }
                            } else if (method_ref.sig_text) {
                                if (trace_slot_reg) {
                                    fprintf(stderr, "[aot-slot-reg] '%s': expr[%d] STATIC_METHOD_CALL "
                                        "could not match signature '%s'\n", name, i, method_ref.sig_text);
                                }
                            } else if (method_ref.arg_type_sig) {
                                MethodFunctionBase* mfb = qore_method_private::get(
                                    *const_cast<QoreMethod*>(m))->getFunction();
                                QoreTypeParamInstantiation type_param_instantiation;
                                std::string variant_error;
                                if (const AbstractQoreFunctionVariant* v = qore_aot_resolve_variant_from_arg_type_signature(
                                            pgm, mfb, method_ref.arg_type_sig, nullptr, receiver_type_info,
                                            &type_param_instantiation, variant_error)) {
                                    ctx->call_targets[i].variant = v;
                                    call_node->setVariant(v);
                                    call_node->setTypeParamInstantiation(std::move(type_param_instantiation));
                                    if (trace_slot_reg) {
                                        fprintf(stderr, "[aot-slot-reg] '%s': expr[%d] STATIC_METHOD_CALL "
                                            "matched arg types '%s' -> '%s'\n", name, i, method_ref.arg_type_sig,
                                            makeAOTVariantSignature(v).c_str());
                                    }
                                } else if (trace_slot_reg) {
                                    fprintf(stderr, "[aot-slot-reg] '%s': expr[%d] STATIC_METHOD_CALL "
                                        "could not match arg types '%s': %s\n", name, i, method_ref.arg_type_sig,
                                        variant_error.c_str());
                                }
                            } else if (trace_slot_reg) {
                                fprintf(stderr, "[aot-slot-reg] '%s': expr[%d] STATIC_METHOD_CALL has no "
                                    "serialized variant signature or arg types for '%s::%s'\n",
                                    name, i, ref1 ? ref1 : "", method_name ? method_name : "");
                            }
                            if (!qore_aot_apply_explicit_type_args(*call_node, method_ref,
                                    pgm, uvb ? uvb->getUserSignature() : nullptr)) {
                                setAOTExprSlotResolveError(i, expr_kind_name,
                                    "cannot apply the explicit type arguments recorded for the call to '"
                                        + describeAOTStaticCallTarget(ref1, method_name) + "'");
                                delete call_node;
                                has_unsupported = true;
                                continue;
                            }
                            ctx->call_targets[i].explicit_type_param_instantiation =
                                call_node->getExplicitTypeParamInstantiation();
                            if (pln) {
                                call_node->resolveParseArgs();
                            }
                            if (static_named.has_names) {
                                call_node->setRuntimeArgNames(std::move(static_named.names));
                            }
                            ctx->exprs[i] = toBitsNB(QoreValue(call_node));
                            continue;
                        }
                    }
                }
                if (const FunctionEntry* fe = qore_aot_resolve_function_entry_for_static_call_fallback(
                        pgm, qc, ref1, method_name)) {
                    QoreParseListNode* pln = makeAOTParseArgsFromList(call_args);
                    FunctionCallNode* fcn = new FunctionCallNode(&loc_builtin, fe, pln);
                    QoreFunction* func = fe->getFunction();
                    ctx->call_targets[i].func = func;
                    if (method_ref.sig_text) {
                        if (const AbstractQoreFunctionVariant* v = func
                                ? func->findVariantBySignatureText(method_ref.sig_text) : nullptr) {
                            ctx->call_targets[i].variant = v;
                            ctx->call_targets[i].uvb = v->getUserVariantBase();
                            fcn->setVariant(v);
                        }
                    } else if (method_ref.arg_type_sig) {
                        QoreTypeParamInstantiation type_param_instantiation;
                        std::string variant_error;
                        if (const AbstractQoreFunctionVariant* v = qore_aot_resolve_variant_from_arg_type_signature(
                                pgm, func, method_ref.arg_type_sig, nullptr, nullptr,
                                &type_param_instantiation, variant_error)) {
                            ctx->call_targets[i].variant = v;
                            ctx->call_targets[i].uvb = v->getUserVariantBase();
                            fcn->setVariant(v);
                            fcn->setTypeParamInstantiation(std::move(type_param_instantiation));
                        }
                    }
                    // the explicit type arguments of the call (NS::f<T>() made by name in another source, when the
                    // name was not known as a function there) belong to the function call, as when it is parsed
                    // (qore#10164)
                    if (!qore_aot_apply_explicit_type_args(*fcn, method_ref, pgm,
                            uvb ? uvb->getUserSignature() : nullptr)) {
                        setAOTExprSlotResolveError(i, expr_kind_name,
                            "cannot apply the explicit type arguments recorded for the call to '"
                                + describeAOTStaticCallTarget(ref1, method_name) + "'");
                        ctx->call_targets[i].func = nullptr;
                        ctx->call_targets[i].variant = nullptr;
                        ctx->call_targets[i].uvb = nullptr;
                        delete fcn;
                        has_unsupported = true;
                        continue;
                    }
                    if (pln) {
                        fcn->resolveParseArgs();
                    }
                    if (static_named.has_names) {
                        fcn->setRuntimeArgNames(std::move(static_named.names));
                        ctx->exprs[i] = toBitsNB(QoreValue(FunctionCallNode::makeRuntimeNamed(fcn)));
                        continue;
                    }
                    // the type arguments are kept in fcn, so they are recorded only for a call that keeps it as its
                    // node (makeRuntimeNamed() above releases fcn)
                    ctx->call_targets[i].explicit_type_param_instantiation =
                        fcn->getExplicitTypeParamInstantiation();
                    ctx->exprs[i] = toBitsNB(QoreValue(fcn));
                    continue;
                }
                if (trace_slot_reg) {
                    fprintf(stderr, "[aot-slot-reg] '%s': expr[%d] STATIC_METHOD_CALL cannot resolve "
                        "class='%s' method='%s' signature='%s' arg_types='%s'\n",
                        name, i, ref1 ? ref1 : "", method_name ? method_name : "",
                        method_ref.sig_text ? method_ref.sig_text : "",
                        method_ref.arg_type_sig ? method_ref.arg_type_sig : "");
                }
                // Name the call that could not be bound.  An artifact only references call targets that
                // resolved when it was written, so one that cannot be resolved now means the declaration
                // is missing from this Program: in split AOT builds a sibling `.qo` absent from the `-L`
                // preload set, or one older than the source that referenced it; otherwise a missing or
                // stale module.  None of that is recoverable from the enclosing function's name alone.
                {
                    std::string detail = "cannot resolve the call to '"
                        + describeAOTStaticCallTarget(ref1, method_name) + "': ";
                    if (qc) {
                        detail += "class '";
                        detail += ref1 ? ref1 : "";
                        detail += "' was found but has no such method";
                    } else {
                        detail += "class '";
                        detail += ref1 && *ref1 ? ref1 : "<unknown>";
                        detail += "' is not declared in this Program";
                    }
                    detail += "; the artifact was compiled against a build where it existed, so the "
                        "sibling object or module providing it is missing here or is older than the one "
                        "compiled against";
                    setAOTExprSlotResolveError(i, expr_kind_name, detail);
                }
                if (call_args) {
                    call_args->deref(nullptr);
                }
                has_unsupported = true;
                continue;
            }
            case AOTExprKind::EXPR_TREE: {
                // Defer EXPR_TREE deserialization until after all other slots
                // (especially CLOSURE_CREATE) are resolved, since EXPR_TREEs
                // may reference closure slots that appear later in the stream
                uint32_t blob_size = QoreAOTBinaryReader::readU32(ptr);
                // the tree is read later from the entry (qore#6451)
                if (bound_end && (bound_end < ptr || blob_size > static_cast<size_t>(bound_end - ptr))) {
                    aot_slot_resolve_error() = "truncated expression tree in SLOT_MAPS entry";
                    has_unsupported = true;
                    ptr = bound_end;
                    continue;
                }
                const uint8_t* blob_data = ptr;
                ptr += blob_size;
                deferred_expr_trees.push_back({i, blob_data, blob_size});
                continue;
            }
            case AOTExprKind::HASH_LITERAL: {
                // num_pairs(u8) + [key_str(stringref) + value(readOneExpr)] * N
                uint8_t num_pairs = QoreAOTBinaryReader::readU8(ptr);
                QoreParseHashNode* phn = new QoreParseHashNode(&loc_builtin);
                bool hash_ok = true;
                for (uint8_t j = 0; j < num_pairs; ++j) {
                    const char* key_str = reader.readStringRef(ptr);
                    std::string val_err;
                    // readOneExpr reads its own ekind byte from ptr
                    QoreValue val = readOneExpr(reader, ptr, end, val_err, pgm,
                        ctx->locals, num_locals, ctx->globals, num_globals, local_owner_pgm);
                    if (!hash_ok) {
                        val.discard(nullptr);
                    } else if (!val_err.empty()) {
                        printd(2, "AOT v2: HASH_LITERAL value error for expr slot %d of '%s': %s\n",
                            i, name, val_err.c_str());
                        val.discard(nullptr);
                        hash_ok = false;
                    } else {
                        phn->add(new QoreStringNode(key_str ? key_str : ""), val, &loc_builtin);
                    }
                }
                if (hash_ok) {
                    ctx->exprs[i] = toBitsNB(QoreValue(phn));
                } else {
                    phn->deref(nullptr);
                    has_unsupported = true;
                }
                continue;
            }
            case AOTExprKind::PARSE_HASH: {
                uint8_t num_pairs = QoreAOTBinaryReader::readU8(ptr);
                QoreParseHashNode* phn = new QoreParseHashNode(&loc_builtin);
                bool hash_ok = true;
                for (uint8_t j = 0; j < num_pairs; ++j) {
                    std::string key_err;
                    QoreValue key = readOneExpr(reader, ptr, end, key_err, pgm,
                        ctx->locals, num_locals, ctx->globals, num_globals, local_owner_pgm);
                    std::string val_err;
                    QoreValue val = readOneExpr(reader, ptr, end, val_err, pgm,
                        ctx->locals, num_locals, ctx->globals, num_globals, local_owner_pgm);
                    if (!hash_ok) {
                        key.discard(nullptr);
                        val.discard(nullptr);
                    } else if (!key_err.empty() || !val_err.empty()) {
                        printd(2, "AOT v2: PARSE_HASH error for expr slot %d of '%s': %s\n",
                            i, name, !key_err.empty() ? key_err.c_str() : val_err.c_str());
                        key.discard(nullptr);
                        val.discard(nullptr);
                        hash_ok = false;
                    } else {
                        phn->add(key, val, &loc_builtin);
                    }
                }
                if (hash_ok) {
                    ctx->exprs[i] = toBitsNB(QoreValue(phn));
                } else {
                    phn->deref(nullptr);
                    has_unsupported = true;
                }
                continue;
            }
            case AOTExprKind::LIST_LITERAL: {
                // count(u8) + [value(readOneExpr)] * N
                uint8_t count = QoreAOTBinaryReader::readU8(ptr);
                QoreParseListNode* pln = new QoreParseListNode(&loc_builtin);
                bool list_ok = true;
                for (uint8_t j = 0; j < count; ++j) {
                    std::string val_err;
                    QoreValue val = readOneExpr(reader, ptr, end, val_err, pgm,
                        ctx->locals, num_locals, ctx->globals, num_globals, local_owner_pgm);
                    if (!list_ok) {
                        val.discard(nullptr);
                    } else if (!val_err.empty()) {
                        printd(2, "AOT v2: LIST_LITERAL value error for expr slot %d of '%s': %s\n",
                            i, name, val_err.c_str());
                        val.discard(nullptr);
                        list_ok = false;
                    } else {
                        pln->add(val, &loc_builtin);
                    }
                }
                if (list_ok) {
                    ctx->exprs[i] = toBitsNB(QoreValue(pln));
                } else {
                    pln->deref();
                    has_unsupported = true;
                }
                continue;
            }
            case AOTExprKind::PARSE_REF: {
                // \var lvalue reference: optional type path + inner lvalue expression.
                const char* ref_type_path = nullptr;
                if ((reader.getHeader().feature_flags & QORE_AOT_FEAT_PARSE_REF_TYPE) != 0) {
                    ref_type_path = reader.readStringRef(ptr);
                }
                if (trace_slot_reg) {
                    fprintf(stderr, "[aot-slot-reg] '%s': PARSE_REF expr[%d] type='%s'\n",
                        name, i, ref_type_path ? ref_type_path : "");
                }
                std::string inner_err;
                QoreValue inner = readOneExpr(reader, ptr, end, inner_err, pgm,
                    ctx->locals, num_locals, ctx->globals, num_globals, local_owner_pgm);
                AOTQoreValueRootGuard inner_guard(inner);
                if (!inner_err.empty()) {
                    printd(2, "AOT v2: PARSE_REF inner error for expr slot %d of '%s': %s\n",
                        i, name, inner_err.c_str());
                    if (trace_slot_reg) {
                        fprintf(stderr, "[aot-slot-reg] '%s': PARSE_REF expr[%d] inner error: %s\n",
                            name, i, inner_err.c_str());
                    }
                    has_unsupported = true;
                } else {
                    qore_aot_normalize_parse_ref_lvalue(inner);
                    const QoreTypeInfo* ref_ti = referenceTypeInfo;
                    if (ref_type_path && *ref_type_path) {
                        std::string type_error;
                        QoreAOTTypeResolver type_resolver(pgm);
                        // the type of a reference to a local of a generic function can name its type parameters
                        // (qore#5885)
                        ref_ti = type_resolver.resolveForSignature(ref_type_path, type_error,
                            qore_aot_get_type_param_owner());
                        if (!ref_ti) {
                            printd(0, "AOT v2: cannot resolve PARSE_REF type '%s' for expr slot %d of '%s': %s\n",
                                ref_type_path, i, name, type_error.c_str());
                            if (trace_slot_reg) {
                                fprintf(stderr, "[aot-slot-reg] '%s': PARSE_REF expr[%d] type resolve error: %s\n",
                                    name, i, type_error.c_str());
                            }
                            has_unsupported = true;
                            continue;
                        }
                        if (!QoreTypeInfo::isReference(ref_ti)) {
                            printd(0, "AOT v2: resolved PARSE_REF type '%s' for expr slot %d of '%s' "
                                "is not a reference type\n", ref_type_path, i, name);
                            if (trace_slot_reg) {
                                fprintf(stderr, "[aot-slot-reg] '%s': PARSE_REF expr[%d] type is not a reference: %s\n",
                                    name, i, ref_type_path);
                            }
                            has_unsupported = true;
                            continue;
                        }
                    }
#ifdef DEBUG
                    if (qore_dbg_aot_parse_ref_alloc_fails()) {
                        throw std::bad_alloc();
                    }
#endif
                    ParseReferenceNode* prn = new ParseReferenceNode(&loc_builtin, inner, ref_ti);
                    inner_guard.release();
                    ctx->exprs[i] = toBitsNB(QoreValue(prn));
                }
                continue;
            }
            case AOTExprKind::HASH_DEREF: {
                // left (base expr) + right (key expr) — uses readOneExpr to consume both sub-expressions
                const QoreTypeInfo* result_type_info = nullptr;
                if ((reader.getHeader().feature_flags & QORE_AOT_FEAT_HASH_DEREF_TYPEINFO) != 0) {
                    const char* type_path = reader.readStringRef(ptr);
                    if (type_path && *type_path) {
                        QoreAOTTypeResolver type_resolver(pgm);
                        std::string type_error;
                        // the type can name the type parameters of the generic function (qore#6121)
                        result_type_info = type_resolver.resolveForSignature(type_path, type_error,
                            qore_aot_get_type_param_owner());
                        if (!result_type_info || !type_error.empty()) {
                            if (trace_slot_reg) {
                                fprintf(stderr, "[aot-slot-reg] '%s': HASH_DEREF expr[%d] cannot resolve "
                                    "result type '%s': %s\n", name, i, type_path, type_error.c_str());
                            }
                            // the operands are not read, so the reader is at an unknown position in the entry
                            if (slot_read_error.empty()) {
                                slot_read_error = "expression slot " + std::to_string(i) + " (HASH_DEREF): "
                                    "cannot resolve hash-dereference result type '" + type_path + "'";
                                if (!type_error.empty()) {
                                    slot_read_error += ": " + type_error;
                                }
                            }
                            has_unsupported = true;
                            continue;
                        }
                    }
                }
                std::string left_err;
                QoreValue left = readOneExpr(reader, ptr, end, left_err, pgm,
                    ctx->locals, num_locals, ctx->globals, num_globals, local_owner_pgm);
                std::string right_err;
                QoreValue right = readOneExpr(reader, ptr, end, right_err, pgm,
                    ctx->locals, num_locals, ctx->globals, num_globals, local_owner_pgm);
                if (!left_err.empty() || !right_err.empty()) {
                    left.discard(nullptr);
                    right.discard(nullptr);
                    has_unsupported = true;
                } else {
                    ctx->exprs[i] = toBitsNB(QoreValue(
                        new QoreHashObjectDereferenceOperatorNode(&loc_builtin, left, right, result_type_info)));
                }
                continue;
            }
            case AOTExprKind::PLUS: {
                // the timeout flags of the operator (qore#9000)
                uint8_t timeout_flags = ptr < end ? QoreAOTBinaryReader::readU8(ptr) : 0xff;
                if (timeout_flags & ~QORE_AOT_TIMEOUT_FLAGS_KNOWN) {
                    // the rest of the entry cannot be read: leave the read pointer at the end of the data, as a
                    // malformed value does (qore#5848)
                    setAOTExprSlotResolveError(i, expr_kind_name, "missing or unknown timeout flags");
                    has_unsupported = true;
                    ptr = end;
                    continue;
                }
                std::string left_err;
                QoreValue left = readOneExpr(reader, ptr, end, left_err, pgm,
                    ctx->locals, num_locals, ctx->globals, num_globals, local_owner_pgm);
                std::string right_err;
                QoreValue right = readOneExpr(reader, ptr, end, right_err, pgm,
                    ctx->locals, num_locals, ctx->globals, num_globals, local_owner_pgm);
                if (!left_err.empty() || !right_err.empty()) {
                    left.discard(nullptr);
                    right.discard(nullptr);
                    has_unsupported = true;
                } else {
                    QorePlusOperatorNode* op = new QorePlusOperatorNode(&loc_builtin, left, right);
                    qore_aot_set_timeout_flags(*op, timeout_flags);
                    ctx->exprs[i] = toBitsNB(QoreValue(op));
                }
                continue;
            }
            case AOTExprKind::RANGE: {
                std::string left_err;
                QoreValue left = readOneExpr(reader, ptr, end, left_err, pgm,
                    ctx->locals, num_locals, ctx->globals, num_globals, local_owner_pgm);
                std::string right_err;
                QoreValue right = readOneExpr(reader, ptr, end, right_err, pgm,
                    ctx->locals, num_locals, ctx->globals, num_globals, local_owner_pgm);
                if (!left_err.empty() || !right_err.empty()) {
                    left.discard(nullptr);
                    right.discard(nullptr);
                    has_unsupported = true;
                } else {
                    ctx->exprs[i] = toBitsNB(QoreValue(
                        new QoreRangeOperatorNode(&loc_builtin, left, right)));
                }
                continue;
            }
            case AOTExprKind::SQUARE_BRACKET: {
                std::string left_err;
                QoreValue left = readOneExpr(reader, ptr, end, left_err, pgm,
                    ctx->locals, num_locals, ctx->globals, num_globals, local_owner_pgm);
                std::string right_err;
                QoreValue right = readOneExpr(reader, ptr, end, right_err, pgm,
                    ctx->locals, num_locals, ctx->globals, num_globals, local_owner_pgm);
                if (!left_err.empty() || !right_err.empty()) {
                    left.discard(nullptr);
                    right.discard(nullptr);
                    has_unsupported = true;
                } else {
                    // compiled code is %modern: its operator has negative offsets (qore#6294)
                    QoreSquareBracketsOperatorNode* node = new QoreSquareBracketsOperatorNode(&loc_builtin, left,
                        right);
                    node->setCompiledCodeOptions();
                    ctx->exprs[i] = toBitsNB(QoreValue(node));
                }
                continue;
            }
            case AOTExprKind::SQUARE_BRACKET_RANGE: {
                std::string src_err;
                QoreValue src = readOneExpr(reader, ptr, end, src_err, pgm,
                    ctx->locals, num_locals, ctx->globals, num_globals, local_owner_pgm);
                std::string start_err;
                QoreValue start = readOneExpr(reader, ptr, end, start_err, pgm,
                    ctx->locals, num_locals, ctx->globals, num_globals, local_owner_pgm);
                std::string stop_err;
                QoreValue stop = readOneExpr(reader, ptr, end, stop_err, pgm,
                    ctx->locals, num_locals, ctx->globals, num_globals, local_owner_pgm);
                if (!src_err.empty() || !start_err.empty() || !stop_err.empty()) {
                    src.discard(nullptr);
                    start.discard(nullptr);
                    stop.discard(nullptr);
                    has_unsupported = true;
                } else {
                    ctx->exprs[i] = toBitsNB(QoreValue(
                        new QoreSquareBracketsRangeOperatorNode(&loc_builtin, src, start, stop)));
                }
                continue;
            }
            case AOTExprKind::EXISTS: {
                std::string operand_err;
                QoreValue operand = readOneExpr(reader, ptr, end, operand_err, pgm,
                    ctx->locals, num_locals, ctx->globals, num_globals, local_owner_pgm);
                if (!operand_err.empty()) {
                    operand.discard(nullptr);
                    has_unsupported = true;
                } else {
                    ctx->exprs[i] = toBitsNB(QoreValue(
                        new QoreExistsOperatorNode(&loc_builtin, operand)));
                }
                continue;
            }
            case AOTExprKind::IMPLICIT_ARG: {
                int64_t offset = QoreAOTBinaryReader::readI64(ptr);
                int ctor_offset;
                if (!qore_aot_implicit_arg_ctor_offset(offset, ctor_offset)) {
                    aot_slot_resolve_error() = "invalid implicit argument offset " + std::to_string(offset);
                    has_unsupported = true;
                    continue;
                }
                ctx->exprs[i] = toBitsNB(QoreValue(
                    new QoreImplicitArgumentNode(&loc_builtin, ctor_offset)));
                continue;
            }
            case AOTExprKind::MINUS: {
                // the timeout flags of the operator (qore#9000)
                uint8_t timeout_flags = ptr < end ? QoreAOTBinaryReader::readU8(ptr) : 0xff;
                if (timeout_flags & ~QORE_AOT_TIMEOUT_FLAGS_KNOWN) {
                    // the rest of the entry cannot be read: leave the read pointer at the end of the data, as a
                    // malformed value does (qore#5848)
                    setAOTExprSlotResolveError(i, expr_kind_name, "missing or unknown timeout flags");
                    has_unsupported = true;
                    ptr = end;
                    continue;
                }
                std::string left_err;
                QoreValue left = readOneExpr(reader, ptr, end, left_err, pgm,
                    ctx->locals, num_locals, ctx->globals, num_globals, local_owner_pgm);
                std::string right_err;
                QoreValue right = readOneExpr(reader, ptr, end, right_err, pgm,
                    ctx->locals, num_locals, ctx->globals, num_globals, local_owner_pgm);
                if (!left_err.empty() || !right_err.empty()) {
                    left.discard(nullptr);
                    right.discard(nullptr);
                    has_unsupported = true;
                } else {
                    QoreMinusOperatorNode* op = new QoreMinusOperatorNode(&loc_builtin, left, right);
                    qore_aot_set_timeout_flags(*op, timeout_flags);
                    ctx->exprs[i] = toBitsNB(QoreValue(op));
                }
                continue;
            }
            case AOTExprKind::MULTIPLY: {
                std::string left_err;
                QoreValue left = readOneExpr(reader, ptr, end, left_err, pgm,
                    ctx->locals, num_locals, ctx->globals, num_globals, local_owner_pgm);
                std::string right_err;
                QoreValue right = readOneExpr(reader, ptr, end, right_err, pgm,
                    ctx->locals, num_locals, ctx->globals, num_globals, local_owner_pgm);
                if (!left_err.empty() || !right_err.empty()) {
                    left.discard(nullptr);
                    right.discard(nullptr);
                    has_unsupported = true;
                } else {
                    ctx->exprs[i] = toBitsNB(QoreValue(
                        new QoreMultiplicationOperatorNode(&loc_builtin, left, right)));
                }
                continue;
            }
            case AOTExprKind::DIVIDE: {
                std::string left_err;
                QoreValue left = readOneExpr(reader, ptr, end, left_err, pgm,
                    ctx->locals, num_locals, ctx->globals, num_globals, local_owner_pgm);
                std::string right_err;
                QoreValue right = readOneExpr(reader, ptr, end, right_err, pgm,
                    ctx->locals, num_locals, ctx->globals, num_globals, local_owner_pgm);
                if (!left_err.empty() || !right_err.empty()) {
                    left.discard(nullptr);
                    right.discard(nullptr);
                    has_unsupported = true;
                } else {
                    ctx->exprs[i] = toBitsNB(QoreValue(
                        new QoreDivisionOperatorNode(&loc_builtin, left, right)));
                }
                continue;
            }
            case AOTExprKind::MODULO: {
                std::string left_err;
                QoreValue left = readOneExpr(reader, ptr, end, left_err, pgm,
                    ctx->locals, num_locals, ctx->globals, num_globals, local_owner_pgm);
                std::string right_err;
                QoreValue right = readOneExpr(reader, ptr, end, right_err, pgm,
                    ctx->locals, num_locals, ctx->globals, num_globals, local_owner_pgm);
                if (!left_err.empty() || !right_err.empty()) {
                    left.discard(nullptr);
                    right.discard(nullptr);
                    has_unsupported = true;
                } else {
                    ctx->exprs[i] = toBitsNB(QoreValue(
                        new QoreModuloOperatorNode(&loc_builtin, left, right)));
                }
                continue;
            }
            case AOTExprKind::BIT_AND:
            case AOTExprKind::BIT_OR:
            case AOTExprKind::BIT_XOR:
            case AOTExprKind::SHIFT_LEFT:
            case AOTExprKind::SHIFT_RIGHT: {
                std::string left_err;
                QoreValue left = readOneExpr(reader, ptr, end, left_err, pgm,
                    ctx->locals, num_locals, ctx->globals, num_globals, local_owner_pgm);
                std::string right_err;
                QoreValue right = readOneExpr(reader, ptr, end, right_err, pgm,
                    ctx->locals, num_locals, ctx->globals, num_globals, local_owner_pgm);
                if (!left_err.empty() || !right_err.empty()) {
                    left.discard(nullptr);
                    right.discard(nullptr);
                    has_unsupported = true;
                } else if (kind == AOTExprKind::BIT_AND) {
                    ctx->exprs[i] = toBitsNB(QoreValue(
                        new QoreBinaryAndOperatorNode(&loc_builtin, left, right)));
                } else if (kind == AOTExprKind::BIT_OR) {
                    ctx->exprs[i] = toBitsNB(QoreValue(
                        new QoreBinaryOrOperatorNode(&loc_builtin, left, right)));
                } else if (kind == AOTExprKind::BIT_XOR) {
                    ctx->exprs[i] = toBitsNB(QoreValue(
                        new QoreBinaryXorOperatorNode(&loc_builtin, left, right)));
                } else if (kind == AOTExprKind::SHIFT_LEFT) {
                    ctx->exprs[i] = toBitsNB(QoreValue(
                        new QoreShiftLeftOperatorNode(&loc_builtin, left, right)));
                } else {
                    ctx->exprs[i] = toBitsNB(QoreValue(
                        new QoreShiftRightOperatorNode(&loc_builtin, left, right)));
                }
                continue;
            }
            case AOTExprKind::KEYS: {
                std::string operand_err;
                QoreValue operand = readOneExpr(reader, ptr, end, operand_err, pgm,
                    ctx->locals, num_locals, ctx->globals, num_globals, local_owner_pgm);
                if (!operand_err.empty()) {
                    operand.discard(nullptr);
                    has_unsupported = true;
                } else {
                    ctx->exprs[i] = toBitsNB(QoreValue(
                        new QoreKeysOperatorNode(&loc_builtin, operand)));
                }
                continue;
            }
            case AOTExprKind::IMPLICIT_ELEM: {
                ctx->exprs[i] = toBitsNB(QoreValue(new QoreImplicitElementNode(&loc_builtin)));
                continue;
            }
            case AOTExprKind::INSTANCEOF: {
                const char* type_path = reader.readStringRef(ptr);
                std::string operand_err;
                QoreValue operand = readOneExpr(reader, ptr, end, operand_err, pgm,
                    ctx->locals, num_locals, ctx->globals, num_globals, local_owner_pgm);
                if (!operand_err.empty()) {
                    operand.discard(nullptr);
                    has_unsupported = true;
                    continue;
                }
                if (!type_path || !*type_path) {
                    operand.discard(nullptr);
                    has_unsupported = true;
                    continue;
                }
                std::string type_error;
                QoreAOTTypeResolver resolver(pgm);
                // a type parameter of the code's function is resolved as that function's (qore#6261)
                const QoreTypeInfo* ti = resolver.resolveForSignature(type_path, type_error,
                    qore_aot_get_type_param_owner());
                if (!ti) {
                    printd(0, "AOT v2: cannot resolve type '%s' for INSTANCEOF: %s\n",
                        type_path, type_error.c_str());
                    operand.discard(nullptr);
                    has_unsupported = true;
                } else {
                    ctx->exprs[i] = toBitsNB(QoreValue(
                        new QoreInstanceOfOperatorNode(&loc_builtin, operand, ti)));
                }
                continue;
            }
            case AOTExprKind::REGEX_MATCH:
            case AOTExprKind::REGEX_NMATCH:
            case AOTExprKind::REGEX_EXTRACT: {
                const char* pattern = reader.readStringRef(ptr);
                int64_t options = QoreAOTBinaryReader::readI64(ptr);
                std::string operand_err;
                QoreValue operand = readOneExpr(reader, ptr, end, operand_err, pgm,
                    ctx->locals, num_locals, ctx->globals, num_globals, local_owner_pgm);
                if (!operand_err.empty() || !pattern) {
                    operand.discard(nullptr);
                    has_unsupported = true;
                    continue;
                }
                ExceptionSink xsink;
                QoreRegex* re = new QoreRegex(pattern, options, &xsink);
                if (xsink) {
                    printd(0, "AOT v2: regex compile error for pattern '%s'\n", pattern);
                    delete re;
                    operand.discard(nullptr);
                    has_unsupported = true;
                    continue;
                }
                if (kind == AOTExprKind::REGEX_NMATCH) {
                    ctx->exprs[i] = toBitsNB(QoreValue(
                        new QoreRegexNMatchOperatorNode(&loc_builtin, operand, re)));
                } else if (kind == AOTExprKind::REGEX_EXTRACT) {
                    ctx->exprs[i] = toBitsNB(QoreValue(
                        new QoreRegexExtractOperatorNode(&loc_builtin, operand, re)));
                } else {
                    ctx->exprs[i] = toBitsNB(QoreValue(
                        new QoreRegexMatchOperatorNode(&loc_builtin, operand, re)));
                }
                continue;
            }
            case AOTExprKind::PRE_INC:
            case AOTExprKind::PRE_DEC:
            case AOTExprKind::POST_INC:
            case AOTExprKind::POST_DEC: {
                std::string operand_err;
                QoreValue operand = readOneExpr(reader, ptr, end, operand_err, pgm,
                    ctx->locals, num_locals, ctx->globals, num_globals, local_owner_pgm);
                if (!operand_err.empty()) {
                    operand.discard(nullptr);
                    has_unsupported = true;
                    continue;
                }
                if (kind == AOTExprKind::PRE_INC) {
                    ctx->exprs[i] = toBitsNB(QoreValue(
                        new QorePreIncrementOperatorNode(&loc_builtin, operand)));
                } else if (kind == AOTExprKind::PRE_DEC) {
                    ctx->exprs[i] = toBitsNB(QoreValue(
                        new QorePreDecrementOperatorNode(&loc_builtin, operand)));
                } else if (kind == AOTExprKind::POST_INC) {
                    ctx->exprs[i] = toBitsNB(QoreValue(
                        new QorePostIncrementOperatorNode(&loc_builtin, operand)));
                } else {
                    ctx->exprs[i] = toBitsNB(QoreValue(
                        new QorePostDecrementOperatorNode(&loc_builtin, operand)));
                }
                continue;
            }
            case AOTExprKind::LOG_EQ:
            case AOTExprKind::LOG_NE:
            case AOTExprKind::LOG_AEQ:
            case AOTExprKind::LOG_ANE:
            case AOTExprKind::LOG_LT:
            case AOTExprKind::LOG_GT:
            case AOTExprKind::LOG_LE:
            case AOTExprKind::LOG_GE:
            case AOTExprKind::LOG_AND:
            case AOTExprKind::LOG_OR:
            case AOTExprKind::NULL_COAL:
            case AOTExprKind::VALUE_COAL:
            case AOTExprKind::FOLDL:
            case AOTExprKind::FOLDR:
            case AOTExprKind::MAP:
            case AOTExprKind::SELECT:
            case AOTExprKind::PLUS_EQ:
            case AOTExprKind::MINUS_EQ:
            case AOTExprKind::MULTIPLY_EQ:
            case AOTExprKind::DIVIDE_EQ:
            case AOTExprKind::MODULO_EQ:
            case AOTExprKind::AND_EQ:
            case AOTExprKind::OR_EQ:
            case AOTExprKind::XOR_EQ:
            case AOTExprKind::SHL_EQ:
            case AOTExprKind::SHR_EQ:
            case AOTExprKind::ASSIGN: {
                std::string left_err;
                QoreValue left = readOneExpr(reader, ptr, end, left_err, pgm,
                    ctx->locals, num_locals, ctx->globals, num_globals, local_owner_pgm);
                std::string right_err;
                QoreValue right = readOneExpr(reader, ptr, end, right_err, pgm,
                    ctx->locals, num_locals, ctx->globals, num_globals, local_owner_pgm);
                if (!left_err.empty() || !right_err.empty()) {
                    left.discard(nullptr);
                    right.discard(nullptr);
                    has_unsupported = true;
                } else if (kind == AOTExprKind::NULL_COAL) {
                    ctx->exprs[i] = toBitsNB(QoreValue(
                        new QoreNullCoalescingOperatorNode(&loc_builtin, left, right)));
                } else if (kind == AOTExprKind::VALUE_COAL) {
                    ctx->exprs[i] = toBitsNB(QoreValue(
                        new QoreValueCoalescingOperatorNode(&loc_builtin, left, right)));
                } else if (kind == AOTExprKind::FOLDL) {
                    ctx->exprs[i] = toBitsNB(QoreValue(
                        new QoreFoldlOperatorNode(&loc_builtin, left, right)));
                } else if (kind == AOTExprKind::FOLDR) {
                    ctx->exprs[i] = toBitsNB(QoreValue(
                        new QoreFoldrOperatorNode(&loc_builtin, left, right)));
                } else if (kind == AOTExprKind::MAP) {
                    ctx->exprs[i] = toBitsNB(QoreValue(
                        new QoreMapOperatorNode(&loc_builtin, left, right)));
                } else if (kind == AOTExprKind::SELECT) {
                    ctx->exprs[i] = toBitsNB(QoreValue(
                        new QoreSelectOperatorNode(&loc_builtin, left, right)));
                } else if (kind == AOTExprKind::ASSIGN) {
                    ctx->exprs[i] = toBitsNB(QoreValue(
                        new QoreAssignmentOperatorNode(&loc_builtin, left, right)));
                } else if (kind == AOTExprKind::LOG_NE) {
                    ctx->exprs[i] = toBitsNB(QoreValue(
                        new QoreLogicalNotEqualsOperatorNode(&loc_builtin, left, right)));
                } else if (kind == AOTExprKind::LOG_AEQ) {
                    ctx->exprs[i] = toBitsNB(QoreValue(
                        new QoreLogicalAbsoluteEqualsOperatorNode(&loc_builtin, left, right)));
                } else if (kind == AOTExprKind::LOG_ANE) {
                    ctx->exprs[i] = toBitsNB(QoreValue(
                        new QoreLogicalAbsoluteNotEqualsOperatorNode(&loc_builtin, left, right)));
                } else if (kind == AOTExprKind::LOG_LT) {
                    ctx->exprs[i] = toBitsNB(QoreValue(
                        new QoreLogicalLessThanOperatorNode(&loc_builtin, left, right)));
                } else if (kind == AOTExprKind::LOG_GT) {
                    ctx->exprs[i] = toBitsNB(QoreValue(
                        new QoreLogicalGreaterThanOperatorNode(&loc_builtin, left, right)));
                } else if (kind == AOTExprKind::LOG_LE) {
                    ctx->exprs[i] = toBitsNB(QoreValue(
                        new QoreLogicalLessThanOrEqualsOperatorNode(&loc_builtin, left, right)));
                } else if (kind == AOTExprKind::LOG_GE) {
                    ctx->exprs[i] = toBitsNB(QoreValue(
                        new QoreLogicalGreaterThanOrEqualsOperatorNode(&loc_builtin, left, right)));
                } else if (kind == AOTExprKind::LOG_AND) {
                    ctx->exprs[i] = toBitsNB(QoreValue(
                        new QoreLogicalAndOperatorNode(&loc_builtin, left, right)));
                } else if (kind == AOTExprKind::LOG_OR) {
                    ctx->exprs[i] = toBitsNB(QoreValue(
                        new QoreLogicalOrOperatorNode(&loc_builtin, left, right)));
                } else if (kind == AOTExprKind::PLUS_EQ) {
                    ctx->exprs[i] = toBitsNB(QoreValue(
                        new QorePlusEqualsOperatorNode(&loc_builtin, left, right)));
                } else if (kind == AOTExprKind::MINUS_EQ) {
                    ctx->exprs[i] = toBitsNB(QoreValue(
                        new QoreMinusEqualsOperatorNode(&loc_builtin, left, right)));
                } else if (kind == AOTExprKind::MULTIPLY_EQ) {
                    ctx->exprs[i] = toBitsNB(QoreValue(
                        new QoreMultiplyEqualsOperatorNode(&loc_builtin, left, right)));
                } else if (kind == AOTExprKind::DIVIDE_EQ) {
                    ctx->exprs[i] = toBitsNB(QoreValue(
                        new QoreDivideEqualsOperatorNode(&loc_builtin, left, right)));
                } else if (kind == AOTExprKind::MODULO_EQ) {
                    ctx->exprs[i] = toBitsNB(QoreValue(
                        new QoreModuloEqualsOperatorNode(&loc_builtin, left, right)));
                } else if (kind == AOTExprKind::AND_EQ) {
                    ctx->exprs[i] = toBitsNB(QoreValue(
                        new QoreAndEqualsOperatorNode(&loc_builtin, left, right)));
                } else if (kind == AOTExprKind::OR_EQ) {
                    ctx->exprs[i] = toBitsNB(QoreValue(
                        new QoreOrEqualsOperatorNode(&loc_builtin, left, right)));
                } else if (kind == AOTExprKind::XOR_EQ) {
                    ctx->exprs[i] = toBitsNB(QoreValue(
                        new QoreXorEqualsOperatorNode(&loc_builtin, left, right)));
                } else if (kind == AOTExprKind::SHL_EQ) {
                    ctx->exprs[i] = toBitsNB(QoreValue(
                        new QoreShiftLeftEqualsOperatorNode(&loc_builtin, left, right)));
                } else if (kind == AOTExprKind::SHR_EQ) {
                    ctx->exprs[i] = toBitsNB(QoreValue(
                        new QoreShiftRightEqualsOperatorNode(&loc_builtin, left, right)));
                } else {
                    ctx->exprs[i] = toBitsNB(QoreValue(
                        new QoreLogicalEqualsOperatorNode(&loc_builtin, left, right)));
                }
                continue;
            }
            case AOTExprKind::ITERATE: {
                std::string source_err;
                QoreValue source = readOneExpr(reader, ptr, end, source_err, pgm,
                    ctx->locals, num_locals, ctx->globals, num_globals, local_owner_pgm);
                if (!source_err.empty()) {
                    source.discard(nullptr);
                    has_unsupported = true;
                } else {
                    ctx->exprs[i] = toBitsNB(QoreValue(
                        new QoreIterateOperatorNode(&loc_builtin, source)));
                }
                continue;
            }
            case AOTExprKind::FIND: {
                uint8_t mode_byte = QoreAOTBinaryReader::readU8(ptr);
                QoreValue operands[3];
                std::string err;
                for (unsigned j = 0; j < 3 && err.empty(); ++j) {
                    operands[j] = readOneExpr(reader, ptr, end, err, pgm, ctx->locals, num_locals, ctx->globals,
                        num_globals, local_owner_pgm);
                }
                if (!err.empty() || mode_byte > static_cast<uint8_t>(FindNode::One)) {
                    for (auto& v : operands) {
                        v.discard(nullptr);
                    }
                    has_unsupported = true;
                } else {
                    ctx->exprs[i] = toBitsNB(QoreValue(new FindNode(&loc_builtin, operands[0], operands[1],
                        operands[2], static_cast<FindNode::Mode>(mode_byte))));
                }
                continue;
            }
            case AOTExprKind::STREAMING: {
                auto streaming_kind = static_cast<QoreStreamingOperatorNode::Kind>(
                    QoreAOTBinaryReader::readU8(ptr));
                std::string predicate_err;
                QoreValue predicate = readOneExpr(reader, ptr, end, predicate_err, pgm,
                    ctx->locals, num_locals, ctx->globals, num_globals, local_owner_pgm);
                std::string source_err;
                QoreValue source = readOneExpr(reader, ptr, end, source_err, pgm,
                    ctx->locals, num_locals, ctx->globals, num_globals, local_owner_pgm);
                if (!predicate_err.empty() || !source_err.empty()) {
                    predicate.discard(nullptr);
                    source.discard(nullptr);
                    has_unsupported = true;
                } else {
                    ctx->exprs[i] = toBitsNB(QoreValue(
                        new QoreStreamingOperatorNode(&loc_builtin, streaming_kind, predicate, source)));
                }
                continue;
            }
            case AOTExprKind::MAP_SELECT: {
                std::string map_err;
                QoreValue map_expr = readOneExpr(reader, ptr, end, map_err, pgm,
                    ctx->locals, num_locals, ctx->globals, num_globals, local_owner_pgm);
                std::string source_err;
                QoreValue source = readOneExpr(reader, ptr, end, source_err, pgm,
                    ctx->locals, num_locals, ctx->globals, num_globals, local_owner_pgm);
                std::string where_err;
                QoreValue where_expr = readOneExpr(reader, ptr, end, where_err, pgm,
                    ctx->locals, num_locals, ctx->globals, num_globals, local_owner_pgm);
                if (!map_err.empty() || !source_err.empty() || !where_err.empty()) {
                    map_expr.discard(nullptr);
                    source.discard(nullptr);
                    where_expr.discard(nullptr);
                    has_unsupported = true;
                } else {
                    ctx->exprs[i] = toBitsNB(QoreValue(
                        new QoreMapSelectOperatorNode(&loc_builtin, map_expr, source, where_expr)));
                }
                continue;
            }
            case AOTExprKind::HASH_MAP_OP:
            case AOTExprKind::HASH_MAP_SELECT_OP: {
                std::string key_err;
                QoreValue key_expr = readOneExpr(reader, ptr, end, key_err, pgm,
                    ctx->locals, num_locals, ctx->globals, num_globals, local_owner_pgm);
                std::string val_err;
                QoreValue val_expr = readOneExpr(reader, ptr, end, val_err, pgm,
                    ctx->locals, num_locals, ctx->globals, num_globals, local_owner_pgm);
                std::string source_err;
                QoreValue source = readOneExpr(reader, ptr, end, source_err, pgm,
                    ctx->locals, num_locals, ctx->globals, num_globals, local_owner_pgm);
                if (kind == AOTExprKind::HASH_MAP_OP) {
                    if (!key_err.empty() || !val_err.empty() || !source_err.empty()) {
                        key_expr.discard(nullptr);
                        val_expr.discard(nullptr);
                        source.discard(nullptr);
                        has_unsupported = true;
                    } else {
                        ctx->exprs[i] = toBitsNB(QoreValue(
                            new QoreHashMapOperatorNode(&loc_builtin, key_expr, val_expr, source)));
                    }
                    continue;
                }
                std::string where_err;
                QoreValue where_expr = readOneExpr(reader, ptr, end, where_err, pgm,
                    ctx->locals, num_locals, ctx->globals, num_globals, local_owner_pgm);
                if (!key_err.empty() || !val_err.empty() || !source_err.empty() || !where_err.empty()) {
                    key_expr.discard(nullptr);
                    val_expr.discard(nullptr);
                    source.discard(nullptr);
                    where_expr.discard(nullptr);
                    has_unsupported = true;
                } else {
                    ctx->exprs[i] = toBitsNB(QoreValue(
                        new QoreHashMapSelectOperatorNode(&loc_builtin,
                            key_expr, val_expr, source, where_expr)));
                }
                continue;
            }
            case AOTExprKind::LOG_NOT: {
                std::string operand_err;
                QoreValue operand = readOneExpr(reader, ptr, end, operand_err, pgm,
                    ctx->locals, num_locals, ctx->globals, num_globals, local_owner_pgm);
                if (!operand_err.empty()) {
                    operand.discard(nullptr);
                    has_unsupported = true;
                } else {
                    ctx->exprs[i] = toBitsNB(QoreValue(
                        new QoreLogicalNotOperatorNode(&loc_builtin, operand)));
                }
                continue;
            }
            case AOTExprKind::UNARY_MINUS: {
                std::string operand_err;
                QoreValue operand = readOneExpr(reader, ptr, end, operand_err, pgm,
                    ctx->locals, num_locals, ctx->globals, num_globals, local_owner_pgm);
                if (!operand_err.empty()) {
                    operand.discard(nullptr);
                    has_unsupported = true;
                } else {
                    ctx->exprs[i] = toBitsNB(QoreValue(
                        new QoreUnaryMinusOperatorNode(&loc_builtin, operand)));
                }
                continue;
            }
            case AOTExprKind::UNARY_PLUS: {
                std::string operand_err;
                QoreValue operand = readOneExpr(reader, ptr, end, operand_err, pgm,
                    ctx->locals, num_locals, ctx->globals, num_globals, local_owner_pgm);
                if (!operand_err.empty()) {
                    operand.discard(nullptr);
                    has_unsupported = true;
                } else {
                    ctx->exprs[i] = toBitsNB(QoreValue(
                        new QoreUnaryPlusOperatorNode(&loc_builtin, operand)));
                }
                continue;
            }
            // a read through a reference element (qore#6662)
            case AOTExprKind::READ_REFERENCE: {
                std::string operand_err;
                QoreValue operand = readOneExpr(reader, ptr, end, operand_err, pgm,
                    ctx->locals, num_locals, ctx->globals, num_globals, local_owner_pgm);
                if (!operand_err.empty()) {
                    operand.discard(nullptr);
                    has_unsupported = true;
                } else {
                    ctx->exprs[i] = toBitsNB(QoreValue(
                        new QoreReadReferenceOperatorNode(&loc_builtin, operand)));
                }
                continue;
            }
            case AOTExprKind::BIT_NOT: {
                std::string operand_err;
                QoreValue operand = readOneExpr(reader, ptr, end, operand_err, pgm,
                    ctx->locals, num_locals, ctx->globals, num_globals, local_owner_pgm);
                if (!operand_err.empty()) {
                    operand.discard(nullptr);
                    has_unsupported = true;
                } else {
                    ctx->exprs[i] = toBitsNB(QoreValue(
                        new QoreBinaryNotOperatorNode(&loc_builtin, operand)));
                }
                continue;
            }
            case AOTExprKind::BACKQUOTE: {
                const char* cmd = reader.readStringRef(ptr);
                ctx->exprs[i] = toBitsNB(QoreValue(new BackquoteNode(&loc_builtin, strdup(cmd ? cmd : ""))));
                continue;
            }
            case AOTExprKind::LOG_CMP:
            case AOTExprKind::LIST_ASSIGN: {
                std::string left_err;
                QoreValue left = readOneExpr(reader, ptr, end, left_err, pgm,
                    ctx->locals, num_locals, ctx->globals, num_globals, local_owner_pgm);
                std::string right_err;
                QoreValue right = readOneExpr(reader, ptr, end, right_err, pgm,
                    ctx->locals, num_locals, ctx->globals, num_globals, local_owner_pgm);
                if (!left_err.empty() || !right_err.empty()
                        || (kind == AOTExprKind::LIST_ASSIGN && left.getType() != NT_PARSE_LIST)) {
                    left.discard(nullptr);
                    right.discard(nullptr);
                    has_unsupported = true;
                } else if (kind == AOTExprKind::LOG_CMP) {
                    ctx->exprs[i] = toBitsNB(QoreValue(
                        new QoreLogicalComparisonOperatorNode(&loc_builtin, left, right)));
                } else {
                    ctx->exprs[i] = toBitsNB(QoreValue(
                        new QoreListAssignmentOperatorNode(&loc_builtin, left, right)));
                }
                continue;
            }
            case AOTExprKind::QUESTION: {
                std::string cond_err;
                QoreValue cond = readOneExpr(reader, ptr, end, cond_err, pgm,
                    ctx->locals, num_locals, ctx->globals, num_globals, local_owner_pgm);
                std::string true_err;
                QoreValue true_expr = readOneExpr(reader, ptr, end, true_err, pgm,
                    ctx->locals, num_locals, ctx->globals, num_globals, local_owner_pgm);
                std::string false_err;
                QoreValue false_expr = readOneExpr(reader, ptr, end, false_err, pgm,
                    ctx->locals, num_locals, ctx->globals, num_globals, local_owner_pgm);
                if (!cond_err.empty() || !true_err.empty() || !false_err.empty()) {
                    cond.discard(nullptr);
                    true_expr.discard(nullptr);
                    false_expr.discard(nullptr);
                    has_unsupported = true;
                } else {
                    ctx->exprs[i] = toBitsNB(QoreValue(
                        new QoreQuestionMarkOperatorNode(&loc_builtin, cond, true_expr, false_expr)));
                }
                continue;
            }
            case AOTExprKind::TRIM:
            case AOTExprKind::CHOMP:
            case AOTExprKind::POP:
            case AOTExprKind::SHIFT:
            case AOTExprKind::ELEMENTS:
            case AOTExprKind::DELETE:
            case AOTExprKind::REMOVE:
            case AOTExprKind::BACKGROUND: {
                std::string operand_err;
                QoreValue operand = readOneExpr(reader, ptr, end, operand_err, pgm,
                    ctx->locals, num_locals, ctx->globals, num_globals, local_owner_pgm);
                if (!operand_err.empty()) {
                    operand.discard(nullptr);
                    has_unsupported = true;
                } else if (kind == AOTExprKind::TRIM) {
                    ctx->exprs[i] = toBitsNB(QoreValue(
                        new QoreTrimOperatorNode(&loc_builtin, operand)));
                } else if (kind == AOTExprKind::CHOMP) {
                    ctx->exprs[i] = toBitsNB(QoreValue(
                        new QoreChompOperatorNode(&loc_builtin, operand)));
                } else if (kind == AOTExprKind::POP) {
                    ctx->exprs[i] = toBitsNB(QoreValue(
                        new QorePopOperatorNode(&loc_builtin, operand)));
                } else if (kind == AOTExprKind::SHIFT) {
                    ctx->exprs[i] = toBitsNB(QoreValue(
                        new QoreShiftOperatorNode(&loc_builtin, operand)));
                } else if (kind == AOTExprKind::ELEMENTS) {
                    ctx->exprs[i] = toBitsNB(QoreValue(
                        new QoreElementsOperatorNode(&loc_builtin, operand)));
                } else if (kind == AOTExprKind::DELETE) {
                    ctx->exprs[i] = toBitsNB(QoreValue(
                        new QoreDeleteOperatorNode(&loc_builtin, operand)));
                } else if (kind == AOTExprKind::REMOVE) {
                    ctx->exprs[i] = toBitsNB(QoreValue(
                        new QoreRemoveOperatorNode(&loc_builtin, operand)));
                } else {
                    ctx->exprs[i] = toBitsNB(QoreValue(
                        new QoreBackgroundOperatorNode(&loc_builtin, operand)));
                }
                continue;
            }
            case AOTExprKind::REGEX_SUBST:
            case AOTExprKind::TRANSLIT: {
                // issue #5947
                const char* s1 = reader.readStringRef(ptr);
                const char* s2 = reader.readStringRef(ptr);
                int64_t options = 0;
                bool global = false;
                if (kind == AOTExprKind::REGEX_SUBST) {
                    options = QoreAOTBinaryReader::readI64(ptr);
                    global = QoreAOTBinaryReader::readU8(ptr) != 0;
                }
                std::string err;
                QoreValue operand = readOneExpr(reader, ptr, end, err, pgm, ctx->locals, num_locals, ctx->globals,
                    num_globals, local_owner_pgm);
                if (!err.empty()) {
                    operand.discard(nullptr);
                    has_unsupported = true;
                    continue;
                }
                QoreValue node = kind == AOTExprKind::REGEX_SUBST
                    ? qore_aot_make_regex_subst(s1, s2, options, global, operand, err)
                    : qore_aot_make_transliteration(s1, s2, operand);
                if (!err.empty()) {
                    has_unsupported = true;
                    continue;
                }
                ctx->exprs[i] = toBitsNB(node);
                continue;
            }
            case AOTExprKind::SPLICE:
            case AOTExprKind::EXTRACT: {
                // lvalue, offset, length, new value (issue #5947)
                QoreValue v[4];
                bool read_error = false;
                for (unsigned j = 0; j < 4; ++j) {
                    std::string err;
                    v[j] = readOneExpr(reader, ptr, end, err, pgm, ctx->locals, num_locals, ctx->globals,
                        num_globals, local_owner_pgm);
                    if (!err.empty()) {
                        read_error = true;
                    }
                }
                if (read_error) {
                    for (QoreValue& x : v) {
                        x.discard(nullptr);
                    }
                    has_unsupported = true;
                } else if (kind == AOTExprKind::SPLICE) {
                    ctx->exprs[i] = toBitsNB(QoreValue(new QoreSpliceOperatorNode(&loc_builtin, v[0], v[1], v[2],
                        v[3])));
                } else {
                    ctx->exprs[i] = toBitsNB(QoreValue(new QoreExtractOperatorNode(&loc_builtin, v[0], v[1], v[2],
                        v[3])));
                }
                continue;
            }
            case AOTExprKind::PUSH:
            case AOTExprKind::UNSHIFT: {
                std::string left_err;
                QoreValue left = readOneExpr(reader, ptr, end, left_err, pgm,
                    ctx->locals, num_locals, ctx->globals, num_globals, local_owner_pgm);
                std::string right_err;
                QoreValue right = readOneExpr(reader, ptr, end, right_err, pgm,
                    ctx->locals, num_locals, ctx->globals, num_globals, local_owner_pgm);
                if (!left_err.empty() || !right_err.empty()) {
                    left.discard(nullptr);
                    right.discard(nullptr);
                    has_unsupported = true;
                } else if (kind == AOTExprKind::PUSH) {
                    ctx->exprs[i] = toBitsNB(QoreValue(
                        new QorePushOperatorNode(&loc_builtin, left, right)));
                } else {
                    ctx->exprs[i] = toBitsNB(QoreValue(
                        new QoreUnshiftOperatorNode(&loc_builtin, left, right)));
                }
                continue;
            }
            case AOTExprKind::AST_EXPR: {
                std::string dot_err;
                QoreValue dot_expr = readOneExpr(reader, ptr, end, dot_err, pgm,
                    ctx->locals, num_locals, ctx->globals, num_globals, local_owner_pgm);
                if (!dot_err.empty()) {
                    dot_expr.discard(nullptr);
                    has_unsupported = true;
                } else {
                    ctx->exprs[i] = toBitsNB(dot_expr);
                }
                continue;
            }
            case AOTExprKind::CONTEXT_REF: {
                const char* member = reader.readStringRef(ptr);
                ctx->exprs[i] = toBitsNB(QoreValue(
                    new ContextrefNode(&loc_builtin, strdup(member ? member : ""))));
                continue;
            }
            case AOTExprKind::CONTEXT_ROW: {
                ctx->exprs[i] = toBitsNB(QoreValue(new ContextRowNode(&loc_builtin)));
                continue;
            }
            case AOTExprKind::COMPLEX_CONTEXT_REF: {
                const char* ctx_name = reader.readStringRef(ptr);
                const char* member = reader.readStringRef(ptr);
                int64_t stack_offset = QoreAOTBinaryReader::readI64(ptr);
                if (!qore_aot_valid_context_stack_offset(stack_offset)) {
                    aot_slot_resolve_error() = "invalid context stack offset " + std::to_string(stack_offset);
                    has_unsupported = true;
                    continue;
                }

                std::string spec = ctx_name ? ctx_name : "";
                spec += ":";
                spec += member ? member : "";
                auto* node = new ComplexContextrefNode(&loc_builtin, strdup(spec.c_str()));
                node->stack_offset = static_cast<int>(stack_offset);
                ctx->exprs[i] = toBitsNB(QoreValue(node));
                continue;
            }
            case AOTExprKind::CLOSURE_CREATE: {
                // Establish a current-Program context for the whole closure record: the types and default values
                // of its parameters (a default can be an expression tree that calls a function of the Program,
                // qore#5827), the class-ref resolution below and the closure constructor are all resolved in the
                // closure's Program, which the value reader takes from the current one.  Class resolution can fall
                // back to parseFindClass() (for private/internal classes that are not in the committed runtime
                // maps), which reads the parse options of the *current* Program; without this context
                // getProgram() is null and the lookup dereferences it — crashing, e.g., for a closure inside a
                // method capturing a parameter, where the method's class is resolved here at load time.
                //
                // A plain current-Program context (not a parse lock) is used: this AOT slot-map reconstruction can
                // run while the global AOT init lock is held, and taking a Program parse lock here can invert lock
                // order with another loader thread that already holds the Program parse lock and is waiting for AOT
                // init.
                // The record is only read and the closure constructed: no code of the Program runs, so the Program is
                // only made current, not entered (qore#6185).
                QoreProgramContextHelper closure_pch(pgm);

                // Read flags
                const char* flags_str = reader.readStringRef(ptr);
                const char* class_type_path = reader.readStringRef(ptr);
                const char* native_body_key = nullptr;
                if ((reader.getHeader().feature_flags & QORE_AOT_FEAT_NATIVE_CLOSURE_BODY) != 0) {
                    native_body_key = reader.readStringRef(ptr);
                }
                // the locations of the closure's block (see v26), which its debug block gets, and of its signature
                // (see v54), which its signature gets (qore#7787)
                const QoreProgramLocation* closure_loc = nullptr;
                const QoreProgramLocation* closure_sig_loc = nullptr;
                if (reader.getHeader().version >= QORE_AOT_SOURCE_LOCATIONS_VERSION) {
                    closure_loc = qore_aot_read_source_location(reader, ptr, pgm);
                }
                if (reader.getHeader().version >= QORE_AOT_CLOSURE_SIGNATURE_LOCATION_VERSION) {
                    closure_sig_loc = qore_aot_read_source_location(reader, ptr, pgm);
                }

                bool is_lambda = false, is_in_method = false, closure_needs_type_context = false,
                    defaults_need_object = false;
                if (flags_str) {
                    is_lambda = (flags_str[0] == '1');
                    is_in_method = (strlen(flags_str) >= 3 && flags_str[2] == '1');
                    closure_needs_type_context = (strlen(flags_str) >= 5 && flags_str[4] == '1');
                    // the fourth flag: the default values use the closure's object (issue #5931)
                    defaults_need_object = (strlen(flags_str) >= 7 && flags_str[6] == '1');
                }

                // Read return type
                const char* ret_type_path = reader.readStringRef(ptr);
                std::string type_error;
                QoreAOTTypeResolver type_resolver(pgm);
                // the closure's types name the type parameters of the function that creates it (qore#5733)
                const UserSignature* closure_type_param_owner = uvb
                    ? uvb->getUserSignature()->getTypeParamOwner() : nullptr;
                const QoreTypeInfo* ret_type = (ret_type_path && *ret_type_path)
                    ? type_resolver.resolveForSignature(ret_type_path, type_error, closure_type_param_owner)
                    : nullptr;

                // Read params
                uint16_t closure_num_params = QoreAOTBinaryReader::readU16(ptr);
                std::vector<std::string> param_names(closure_num_params);
                std::vector<const QoreTypeInfo*> param_types(closure_num_params);
                std::vector<QoreValue> defaults(closure_num_params);
                for (uint16_t p = 0; p < closure_num_params; ++p) {
                    const char* pname = reader.readStringRef(ptr);
                    param_names[p] = pname ? pname : "";
                    const char* ptype = reader.readStringRef(ptr);
                    param_types[p] = (ptype && *ptype)
                        ? type_resolver.resolveForSignature(ptype, type_error, closure_type_param_owner) : nullptr;
                    uint8_t has_default = QoreAOTBinaryReader::readU8(ptr);
                    if (has_default) {
                        // a closure in the default value binds to the variables of this context, as the closure's
                        // own captures do (issue #5903)
                        QoreAOTValueLocalsHelper value_locals(ctx->locals, ctx->num_locals, ctx->globals,
                            ctx->num_globals, local_owner_pgm);
                        std::string val_error;
                        defaults[p] = reader.readValue(ptr, end, val_error, pgm);
                        if (!val_error.empty()) {
                            // a closure without the default would run with another value: the function is not
                            // registered; the record is not read further, as the read pointer can be at the end of
                            // the data after a malformed value (qore#5848)
                            for (QoreValue& v : defaults) {
                                v.discard(nullptr);
                            }
                            setBuildError("closure expression slot " + std::to_string(i) + " parameter '"
                                + param_names[p] + "' default: " + val_error);
                            ctx_owner.reset();
                            return nullptr;
                        }
                    }
                }
                bool closure_sig_has_varargs = false;
                bool closure_synced = false;
                bool closure_reads_implicit_args = false;
                bool closure_parse_options_vary = false;
                QoreParseOptions closure_parse_options;
                int64 closure_code_flags = QCF_NO_FLAGS;
                const char* closure_deprecation_msg = nullptr;
                const uint8_t* slot_boundary = entry_end ? entry_end : end;
                auto slotHave = [&](size_t n) -> bool {
                    return ptr <= slot_boundary && n <= static_cast<size_t>(slot_boundary - ptr);
                };
                // an older form of the record, without flags, has no parse options
                static_assert(QORE_AOT_BINARY_MIN_VERSION >= QORE_AOT_BODY_PARSE_OPTIONS_VERSION,
                    "the reader requires the parse options in each closure record");
                if (!(reader.getHeader().feature_flags & QORE_AOT_FEAT_CLOSURE_VARARGS_FLAGS)) {
                    for (QoreValue& v : defaults) {
                        v.discard(nullptr);
                    }
                    setBuildError("closure expression slot " + std::to_string(i) + " no closure flags");
                    ctx_owner.reset();
                    return nullptr;
                }
                if (!slotHave(2)) {
                    for (QoreValue& v : defaults) {
                        v.discard(nullptr);
                    }
                    setBuildError("closure expression slot " + std::to_string(i) + " truncated closure flags");
                    ctx_owner.reset();
                    return nullptr;
                }
                uint16_t closure_flags = QoreAOTBinaryReader::readU16(ptr);
                if (closure_flags & ~QORE_AOT_CLOSURE_FLAG_VALID_MASK) {
                    for (QoreValue& v : defaults) {
                        v.discard(nullptr);
                    }
                    setBuildError("closure expression slot " + std::to_string(i)
                        + " unknown closure flags");
                    ctx_owner.reset();
                    return nullptr;
                }
                if ((closure_flags & QORE_AOT_CLOSURE_FLAG_HAS_DEPRECATION_MSG)
                        && !(closure_flags & QORE_AOT_CLOSURE_FLAG_DEPRECATED)) {
                    for (QoreValue& v : defaults) {
                        v.discard(nullptr);
                    }
                    setBuildError("closure expression slot " + std::to_string(i)
                        + " deprecation message on non-deprecated closure");
                    ctx_owner.reset();
                    return nullptr;
                }
                if (closure_flags & QORE_AOT_CLOSURE_FLAG_USES_EXTRA_ARGS) {
                    closure_code_flags |= QCF_USES_EXTRA_ARGS;
                }
                closure_sig_has_varargs = (closure_flags & QORE_AOT_CLOSURE_FLAG_SIG_VARARGS) != 0;
                closure_synced = (closure_flags & QORE_AOT_CLOSURE_FLAG_SYNCHRONIZED) != 0;
                closure_reads_implicit_args = (closure_flags & QORE_AOT_CLOSURE_FLAG_READS_IMPLICIT_ARGS) != 0;
                if (closure_flags & QORE_AOT_CLOSURE_FLAG_DEPRECATED) {
                    closure_code_flags |= QCF_DEPRECATED;
                }
                if (closure_flags & QORE_AOT_CLOSURE_FLAG_HAS_DEPRECATION_MSG) {
                    if (!slotHave(4)) {
                        for (QoreValue& v : defaults) {
                            v.discard(nullptr);
                        }
                        setBuildError("closure expression slot " + std::to_string(i)
                            + " truncated closure deprecation message");
                        ctx_owner.reset();
                        return nullptr;
                    }
                    closure_deprecation_msg = reader.readStringRef(ptr);
                    if (!closure_deprecation_msg) {
                        for (QoreValue& v : defaults) {
                            v.discard(nullptr);
                        }
                        setBuildError("closure expression slot " + std::to_string(i)
                            + " invalid closure deprecation message string ref");
                        ctx_owner.reset();
                        return nullptr;
                    }
                }
                const bool closure_has_parse_options = (closure_flags & QORE_AOT_CLOSURE_FLAG_PARSE_OPTIONS) != 0;
                closure_parse_options_vary = (closure_flags & QORE_AOT_CLOSURE_FLAG_PARSE_OPTIONS_VARY) != 0;
                // without them, the closure would run with the options of its Program
                if (!closure_has_parse_options || !slotHave(16)) {
                    for (QoreValue& v : defaults) {
                        v.discard(nullptr);
                    }
                    setBuildError("closure expression slot " + std::to_string(i)
                        + (closure_has_parse_options ? " truncated closure parse options"
                            : " no closure parse options"));
                    ctx_owner.reset();
                    return nullptr;
                }
                int64_t po_lo = QoreAOTBinaryReader::readI64(ptr);
                int64_t po_hi = QoreAOTBinaryReader::readI64(ptr);
                closure_parse_options = QoreParseOptions(po_lo, po_hi);

                // Read captured variable names and parent slot indices
                uint16_t num_captured = QoreAOTBinaryReader::readU16(ptr);
                std::vector<std::string> captured_names(num_captured);
                std::vector<int32_t> captured_parent_slots(num_captured, -1);
                for (uint16_t c = 0; c < num_captured; ++c) {
                    const char* cname = reader.readStringRef(ptr);
                    captured_names[c] = cname ? cname : "";
                    // a top-level local that a default argument's closure captures is written as "top:<index>:<name>"
                    // (qore#5998; see read_expr_closure_create()): here the variable is found by its name, as before
                    if (cname && !strncmp(cname, "top:", 4)) {
                        const char* colon = strchr(cname + 4, ':');
                        if (colon && colon[1]) {
                            captured_names[c] = colon + 1;
                        }
                    }
                    captured_parent_slots[c] = static_cast<int32_t>(QoreAOTBinaryReader::readU32(ptr));
                }

                // Read closure body IR
                uint8_t has_ir = QoreAOTBinaryReader::readU8(ptr);
                if (!has_ir) {
                    // No IR: invalid for source-fallback-free AOT.
                    std::string msg = "closure expression slot " + std::to_string(i)
                        + " has no serialized IR";
                    setClosureIRError(msg);
                    if (trace_slot_reg) {
                        fprintf(stderr, "[aot-slot-reg] '%s': %s\n", name, msg.c_str());
                    }
                    closure_ir_missing = true;
                    for (QoreValue& v : defaults) {
                        v.discard(nullptr);
                    }
                    continue;
                }

                uint32_t ir_size = QoreAOTBinaryReader::readU32(ptr);
                const uint8_t* ir_start_ptr = ptr;
                const uint8_t* ir_boundary = entry_end ? entry_end : end;
                if (ptr > ir_boundary
                        || ir_size > static_cast<size_t>(ir_boundary - ptr)) {
                    std::string msg = "closure expression slot " + std::to_string(i)
                        + " IR range exceeds slot map entry boundary";
                    setClosureIRError(msg);
                    closure_ir_missing = true;
                    ptr = ir_boundary;
                    for (QoreValue& v : defaults) {
                        v.discard(nullptr);
                    }
                    continue;
                }
                const uint8_t* ir_end_ptr = ptr + ir_size;

                // Resolve class for method context (in the closure's Program; see closure_pch above)
                const QoreClass* closure_class = nullptr;
                if (class_type_path && *class_type_path) {
                    closure_class = qore_aot_resolve_class_ref(pgm, class_type_path, false);
                }
                // the class of a closure that is not in a method is the class it runs in, not a class type with
                // self (issue #5907)
                const QoreClass* static_class = nullptr;
                if (flags_str && !is_in_method && class_type_path && *class_type_path) {
                    static_class = QoreTypeInfo::getUniqueReturnClass(type_resolver.resolve(class_type_path,
                        type_error));
                    closure_class = nullptr;
                }

                // Construct UserClosureFunction + UserClosureVariant FIRST
                // so signature locals are available for IR deserialization.
                auto* ucf = new UserClosureFunction(nullptr, 0, 0, QoreValue(), nullptr,
                    closure_synced, closure_code_flags);
                auto* closure_variant = static_cast<UserClosureVariant*>(
                    const_cast<AbstractQoreFunctionVariant*>(ucf->first()));
                if (closure_deprecation_msg && (closure_code_flags & QCF_DEPRECATED)) {
                    closure_variant->setDeprecationMessage(new QoreStringNode(closure_deprecation_msg));
                }
                // keeps the closure off the call paths that do not set its implicit arguments, as when parsed
                // (qore#8613)
                if (closure_reads_implicit_args) {
                    closure_variant->setReadsImplicitArgs();
                }
                closure_variant->setAOTParseOptions(closure_parse_options, closure_parse_options_vary);
                UserSignature* closure_sig = closure_variant->getUserSignature();
                // the closure names the type parameters of the function that creates it (qore#5733)
                closure_sig->enclosing_signature = closure_type_param_owner;
                closure_sig->setupFromAOTMetadata(
                    pgm, ret_type,
                    std::move(param_names), std::move(param_types), std::move(defaults),
                    closure_sig_has_varargs, closure_class,
                    closure_sig_loc ? closure_sig_loc->getFile() : (closure_loc ? closure_loc->getFile() : nullptr),
                    closure_sig_loc ? closure_sig_loc->start_line : (closure_loc ? closure_loc->start_line : 0),
                    closure_sig_loc ? closure_sig_loc->end_line : (closure_loc ? closure_loc->end_line : 0),
                    std::vector<uint8_t>(), local_owner_pgm);
                closure_variant->setAOTBlockLocation(closure_loc);
                // the text of the signature is made when the closure is read
                closure_sig->getSignatureText();

                // Build enclosing locals map so IR deserialization reuses the same
                // LocalVar* objects that the parent function and closure signature use.
                // This is critical: closure variable lookup uses pointer identity.
                std::unordered_map<std::string, LocalVar*> enclosing_locals;
                // 1. Parent function's body locals from ctx->locals[]
                for (int l = 0; l < num_locals; ++l) {
                    if (ctx->locals[l] && ctx->locals[l]->getName()) {
                        enclosing_locals[ctx->locals[l]->getName()] = ctx->locals[l];
                    }
                }
                // 1b. Override with slot-indexed captured variables for disambiguation
                // of same-named variables in different scopes. The captured_parent_slots
                // array has the correct parent slot index for each captured variable.
                for (uint16_t ci = 0; ci < num_captured; ++ci) {
                    int32_t parent_slot = captured_parent_slots[ci];
                    if (parent_slot >= 0 && parent_slot < num_locals
                            && ctx->locals[parent_slot]) {
                        enclosing_locals[captured_names[ci]] = ctx->locals[parent_slot];
                    }
                }
                // 1c. Top-level locals live in the program LVList, not in the
                // enclosing method/function context.
                if (const LVList* top_lvars = qore_program_private::get(*pgm)->sb.getLVList()) {
                    for (unsigned tl = 0; tl < top_lvars->size(); ++tl) {
                        LocalVar* lv = top_lvars->lv[tl];
                        if (lv && lv->getName() && !enclosing_locals.count(lv->getName())) {
                            enclosing_locals[lv->getName()] = lv;
                        }
                    }
                }
                // 2. Parent function's parameter locals from the parent variant's
                // signature — these are NOT in ctx->locals[] when the parameter
                // is only used inside the closure body (not in the parent's AOT code)
                if (sig) {
                    for (unsigned p = 0; p < sig->numParams(); ++p) {
                        if (sig->lv[p] && sig->lv[p]->getName()) {
                            // Don't overwrite if already present from ctx->locals[]
                            enclosing_locals.emplace(sig->lv[p]->getName(), sig->lv[p]);
                        }
                    }
                    if (sig->argvid) {
                        enclosing_locals.emplace("argv", sig->argvid);
                    }
                    if (sig->selfid) {
                        enclosing_locals.emplace("self", sig->selfid);
                    }
                }
                // 3. Closure's own parameter locals from its signature
                for (unsigned p = 0; p < closure_sig->numParams(); ++p) {
                    const char* pname = closure_sig->getName(p);
                    if (pname && *pname) {
                        enclosing_locals[pname] = closure_sig->lv[p];
                    }
                }
                // 4. Closure's own argv and self from its signature
                if (closure_sig->argvid) {
                    enclosing_locals["argv"] = closure_sig->argvid;
                }
                LocalVar* captured_selfid = nullptr;
                auto captured_self_it = enclosing_locals.find("self");
                if (captured_self_it != enclosing_locals.end()) {
                    captured_selfid = captured_self_it->second;
                }
                if (closure_sig->selfid) {
                    if (captured_selfid) {
                        enclosing_locals["self"] = captured_selfid;
                    } else {
                        enclosing_locals["self"] = closure_sig->selfid;
                    }
                }

                // Build the locals array used by EXPR_TREE blob deserialization.
                // Closure body expressions are serialized against the closure IR
                // local slot table; deserializeIRFunction() fills this vector by
                // slot ID after reading that table and before reading instruction
                // expression fields.
                std::vector<LocalVar*> closure_locals_vec;

                // Deserialize closure body IR.  Capture closure_locals_vec by
                // reference so deserializeIRFunction's local-slot-table fill is
                // visible to readExprCb when instruction reading fires readExpr
                // calls.
                std::string ir_error;
                auto readExprCb = [pgm, ctx, num_globals, &closure_locals_vec, local_owner_pgm]
                        (const QoreAOTBinaryReader& rdr, const uint8_t*& p,
                        const uint8_t* e, std::string& err) -> QoreValue {
                    LocalVar** arr = closure_locals_vec.empty()
                        ? nullptr : closure_locals_vec.data();
                    int cnt = static_cast<int>(closure_locals_vec.size());
                    return readOneTopLevelIRExpr(rdr, p, e, err, pgm,
                        arr, cnt, ctx->globals, num_globals, local_owner_pgm);
                };
                const bool native_metadata_only = closure_bindings
                    && native_body_key && *native_body_key
                    && !q_env_is_set("QORE_DISABLE_AOT_NATIVE_CLOSURES");
                const bool lazy_fallback = !native_metadata_only
                    && debug_metadata && slot_maps_start
                    && ir_start_ptr >= slot_maps_start
                    && !q_env_is_set("QORE_DISABLE_AOT_LAZY_CLOSURE_IR");
                // a closure with a native body in code compiled with debugging keeps its serialized IR, which runs
                // while a debugger is attached, also when native code created the closure (qore#7752)
                const bool native_debug_ir = native_metadata_only
                    && (reader.getHeader().flags & QORE_AOT_FLAG_DEBUGGING)
                    && debug_metadata && slot_maps_start && ir_start_ptr >= slot_maps_start;
                auto closure_ir = deserializeIRFunction(reader, ptr, ir_end_ptr, pgm,
                    readExprCb, &enclosing_locals, ir_error,
                    ctx->locals, num_locals, &closure_locals_vec,
                    false, nullptr, local_owner_pgm,
                    native_metadata_only || lazy_fallback);
                ptr = ir_end_ptr;  // Ensure we advance past IR data

                if (!closure_ir) {
                    std::string msg = "closure expression slot " + std::to_string(i)
                        + " IR deserialization failed";
                    if (!ir_error.empty()) {
                        msg += ": ";
                        msg += ir_error;
                    }
                    setClosureIRError(msg);
                    printd(2, "AOT: %s for '%s'\n", msg.c_str(), name);
                    if (trace_slot_reg) {
                        fprintf(stderr, "[aot-slot-reg] '%s': %s\n", name, msg.c_str());
                    }
                    delete ucf;
                    closure_ir_missing = true;
                    continue;
                }

                // Set up captured variables in LVarSet and ensure closureUse
                // is set on parent-scope LocalVars.  This is critical: setupCall()
                // uses closureUse to decide whether to instantiate a parameter on
                // the cvstack (closure variable stack) vs lvstack.  Without this,
                // thread_find_closure_var() returns null at closure creation time.
                //
                // Use the closure IR's local_var_slots to find the correct LocalVar*
                // for each captured variable. This handles same-named variables in
                // different scopes correctly, since the IR deserialization already
                // resolved variables using the enclosing_locals map (which was
                // updated by deserializeIRFunction for non-duplicate entries).
                LVarSet* closure_vlist = ucf->getVList();
                for (uint16_t ci = 0; ci < num_captured; ++ci) {
                    const std::string& cap_name = captured_names[ci];
                    int32_t parent_slot = captured_parent_slots[ci];
                    LocalVar* lv = nullptr;

                    // Use parent slot index for disambiguation when available
                    if (parent_slot >= 0 && parent_slot < num_locals
                            && ctx->locals[parent_slot]) {
                        lv = ctx->locals[parent_slot];
                    } else {
                        // Fall back to name-based lookup
                        auto it = enclosing_locals.find(cap_name);
                        if (it != enclosing_locals.end()) {
                            lv = it->second;
                        }
                    }

                    // The lexical self of a closure created in a method is not a captured variable: the
                    // closure reaches its object through its object context, which holds no strong reference
                    // to the object, as in every other execution mode.  Binding self as a closure variable
                    // made the closure keep the object alive (and return it after it would otherwise have
                    // been destroyed); it is bound only as the closure's selfid below.
                    if (lv && !(lv->isSelf() || (lv->getName() && !strcmp(lv->getName(), "self")))) {
                        closure_vlist->add(lv);
                        if (!lv->closureUse()) {
                            lv->setClosureUse();
                        }
                    } else if (lv) {
                        // a closure that uses the self of the method that it is in takes the object when it is
                        // created, as a closure of the method does (issue #5931)
                        is_in_method = true;
                        defaults_need_object = true;
                    }
                }

                LocalVar* closure_selfid = captured_selfid ? captured_selfid : closure_sig->selfid;
                if (!closure_selfid) {
                    auto self_it = enclosing_locals.find("self");
                    if (self_it != enclosing_locals.end()) {
                        closure_selfid = self_it->second;
                    }
                }
                if (closure_selfid && !closure_sig->selfid) {
                    closure_sig->setSelfId(closure_selfid);
                }

                if (lazy_fallback || native_debug_ir) {
                    auto lazy_ir = std::make_shared<QoreAOTLazyClosureIR>();
                    lazy_ir->metadata = debug_metadata;
                    lazy_ir->ir_offset = static_cast<uint32_t>(ir_start_ptr - slot_maps_start);
                    lazy_ir->ir_size = ir_size;
                    lazy_ir->pgm = pgm;
                    lazy_ir->local_owner_pgm = local_owner_pgm;
                    if (num_locals) {
                        lazy_ir->parent_locals.assign(ctx->locals, ctx->locals + num_locals);
                    }
                    if (num_globals) {
                        lazy_ir->globals.assign(ctx->globals, ctx->globals + num_globals);
                    }
                    lazy_ir->enclosing_locals = std::move(enclosing_locals);
                    lazy_ir->body_locals = closure_ir->all_body_locals;
                    if (lazy_fallback) {
                        closure_variant->setLazyAOTClosureIR(std::move(lazy_ir));
                    } else {
                        closure_variant->setAOTClosureDebugIR(std::move(lazy_ir));
                    }
                } else if (!native_metadata_only) {
                    // Restore the parameter mapping used by IR analysis.
                    // setCachedIR() derives the pre-instantiated local sets once
                    // after this mapping is complete.
                    bool parameter_restore_cancelled = false;
                    for (unsigned p = 0; p < closure_sig->numParams(); ++p) {
                        if (p && !(p % 100)
                                && qore_check_cancel(nullptr,
                                    "AOT closure parameter metadata restoration")) {
                            parameter_restore_cancelled = true;
                            break;
                        }
                        if (closure_sig->lv[p]) {
                            closure_ir->param_local_vars[static_cast<int>(p)] = closure_sig->lv[p];
                        }
                    }
                    if (parameter_restore_cancelled) {
                        setClosureIRError("closure parameter metadata restoration was cancelled");
                        delete ucf;
                        closure_ir_missing = true;
                        continue;
                    }

                    // Set cached IR on variant and promote to TIER_IR
                    makeRuntimeDeserializedClosureIRNameUnique(*closure_ir, closure_variant);
                    closure_ir->computeSlotIdsAndEmbed();
                    closure_variant->setCachedIR(closure_ir.release());
                }
                closure_variant->setProgram(pgm);

                if (closure_bindings && native_body_key && *native_body_key) {
                    AOTClosureRuntimeBinding binding;
                    binding.uvb = closure_variant;
                    binding.local_slots = closure_locals_vec;
                    const QoreClass* binding_class = closure_class ? closure_class : static_class;
                    binding.class_ctx = binding_class
                        ? qore_class_private::get(*const_cast<QoreClass*>(binding_class)) : nullptr;
                    (*closure_bindings)[native_body_key] = std::move(binding);
                    if (q_env_is_set("QORE_AOT_DEBUG_NATIVE_CLOSURES")) {
                        fprintf(stderr, "AOT: resolved native closure '%s'\n", native_body_key);
                    }
                }

                // Set class type if in a method context
                if (!static_class && class_type_path && *class_type_path) {
                    ucf->setClassType(type_resolver.resolve(class_type_path, type_error));
                }

                // Create QoreClosureParseNode
                auto* closure_node = new QoreClosureParseNode(nullptr, ucf, is_lambda, is_in_method);
                closure_node->setNeedsTypeContext(closure_needs_type_context);
                if (defaults_need_object) {
                    closure_node->setDefaultsNeedObject();
                }
                if (static_class) {
                    closure_node->setStaticClass(qore_class_private::get(*static_class));
                }
                ctx->exprs[i] = toBitsNB(QoreValue(closure_node));
                continue;
            }
            case AOTExprKind::CONST_INT: {
                const char* sv = reader.readStringRef(ptr);
                ctx->exprs[i] = toBitsNB(QoreValue(strtoll(sv ? sv : "0", nullptr, 10)));
                continue;
            }
            case AOTExprKind::CONST_FLOAT: {
                const char* sv = reader.readStringRef(ptr);
                // the text is that of q_concat_float_g() with "%.17g" in the C locale (qore#8421); the sign of a
                // NaN or an infinity is read without the C library, which can drop it (musl: "-nan", qore#8408)
                ctx->exprs[i] = toBitsNB(QoreValue(q_parse_float_g(sv)));
                continue;
            }
            case AOTExprKind::CONST_BOOL: {
                const char* sv = reader.readStringRef(ptr);
                ctx->exprs[i] = toBitsNB(QoreValue((bool)(sv && sv[0] == '1')));
                continue;
            }
            case AOTExprKind::CONST_VALUE: {
                std::string value_error;
                // the Program resolves the hashdecls and types of typed container values (#5895); reading the value
                // runs no code of the Program, so it is only made current, not entered (qore#6185)
                QoreValue value;
                {
                    QoreProgramContextHelper value_pch(pgm);
                    value = reader.readValue(ptr, end, value_error, pgm);
                }
                if (!value_error.empty() && (ptr >= end || (entry_end && ptr >= entry_end))) {
                    // a malformed value: the read pointer is at the end of the data, and the rest of the entry
                    // cannot be read (qore#5848)
                    setBuildError("expression slot " + std::to_string(i) + ": " + value_error);
                    ctx_owner.reset();
                    return nullptr;
                }
                if (!value_error.empty()) {
                    printd(0, "AOT v2: error reading const value for '%s' expr slot %d: %s\n",
                        name, i, value_error.c_str());
                    has_unsupported = true;
                    continue;
                }
                ctx->exprs[i] = toBitsNB(value);
                continue;
            }
            case AOTExprKind::CONST_NOTHING:
                ctx->exprs[i] = toBitsNB(QoreValue());
                continue;
            case AOTExprKind::CONST_NULL:
                ctx->exprs[i] = toBitsNB(QoreValue(null()));
                continue;
            case AOTExprKind::CALL_REF:
            case AOTExprKind::OBJ_METHOD_REF:
            case AOTExprKind::GENERIC_EVAL:
            default:
                break;
        }

        // Handle LOCAL_VARREF directly since it needs ctx->locals
        if (kind == AOTExprKind::LOCAL_VARREF && ref1) {
            int local_slot = std::atoi(ref1);
            if (local_slot >= 0 && local_slot < ctx->num_locals && ctx->locals[local_slot]) {
                // Create a VarRefNode pointing to the local variable
                // NOTE: always use false for in_closure — VT_LOCAL type calls ref.id->eval() which
                // internally checks closure_use and uses the correct lookup.
                LocalVar* lv = ctx->locals[local_slot];
                VarRefNode* vrn = new VarRefNode(&loc_builtin, lv->getName(), lv, false);
                ctx->exprs[i] = toBitsNB(QoreValue(vrn));
                continue;
            } else {
                printd(0, "AOT v2: invalid local slot %d for LOCAL_VARREF expr slot %d (num_locals=%d)\n",
                    local_slot, i, ctx->num_locals);
                has_unsupported = true;
            }
        }

        // Handle GLOBAL_VARREF directly since it needs ctx->globals
        if (kind == AOTExprKind::GLOBAL_VARREF && ref1) {
            Var* gvar = resolveGlobalVarRefPayload(ref1, pgm, ctx->globals, ctx->num_globals);
            if (gvar) {
                GlobalVarRefNode* vrn = new GlobalVarRefNode(&loc_builtin, strdup(gvar->getName()), gvar);
                ctx->exprs[i] = toBitsNB(QoreValue(vrn));
                continue;
            } else {
                printd(0, "AOT v2: invalid global ref '%s' for GLOBAL_VARREF expr slot %d (num_globals=%d)\n",
                    ref1, i, ctx->num_globals);
                has_unsupported = true;
            }
        }

        // while no slot has failed, a recorded detail is stale (a slot that resolved after recording one, or a slot
        // that resolves to 0 legitimately); only the first failure is reported, so only it is attributed below
        const bool first_failure = !has_unsupported;
        if (first_failure) {
            aot_slot_resolve_error().clear();
        }
        uint64_t bits = resolveExprSlot(kind, ref1, ref2, pgm,
            uvb ? uvb->getUserSignature() : nullptr);
        if (bits) {
            ctx->exprs[i] = bits;
        } else if (kind != AOTExprKind::GENERIC_EVAL) {
            printd(2, "AOT buildCtx: '%s' unresolved expr[%d] kind=%d ref1='%s' ref2='%s'\n",
                name, i, (int)kind, ref1 ? ref1 : "", ref2 ? ref2 : "");
            if (trace_slot_reg) {
                fprintf(stderr, "[aot-slot-reg] '%s': unresolved expr[%d] kind=%d ref1='%s' ref2='%s'\n",
                    name, i, static_cast<int>(kind), ref1 ? ref1 : "", ref2 ? ref2 : "");
            }
            if (kind == AOTExprKind::RUNTIME_CONST_REF) {
                std::string msg = "cannot resolve runtime constant reference '";
                msg += ref1 ? ref1 : "";
                msg += "' in expression slot ";
                msg += std::to_string(i);
                msg += "; if this reference came from qcc --stub, the runtime host must inject the external "
                    "constant before loading the AOT binary";
                setBuildError(msg);
            }
            if (first_failure) {
                recordUnresolvedAOTExprSlot(i, expr_kind_name, ref1, ref2);
            }
            has_unsupported = true;
        }

        // Phase 1 validation: detect pointer overrun (indicates serializer bug)
        if (ptr > end) {
            printd(0, "AOT buildCtx: '%s' expr slot %d overran section boundary by %d bytes\n",
                name, i, (int)(ptr - end));
            has_unsupported = true;
            break;
        }
    }

    // Phase 1 validation: ensure we didn't read past the section boundary
    assert(ptr <= end && "buildContextFromSlotMap overran section boundary");

    // Process deferred EXPR_TREE blobs now that all CLOSURE_CREATE slots are resolved
    // Init functions (__const_init::, __svar_init::) use LLVM-compiled code that
    // dispatches via invoke_opcode + operands for binary/unary ops. Their EXPR_TREE
    // slots are only used for call target resolution, which tolerates empty slots.
    // Constant references in init function EXPR_TREE blobs may evaluate to NOTHING
    // because the referenced constant's own init hasn't run yet (init order dependency).
    // Tolerating this is safe because the LLVM code doesn't use the slot for the
    // binary-op path (it uses qore_rt_binary_op directly).
    bool is_init_func = isAOTInitFunctionName(name);
    for (auto& dt : deferred_expr_trees) {
        ExprTreeDeserializer deser(dt.blob_data, dt.blob_size, pgm, ctx);
        uint64_t bits = deser.deserialize();
        if (bits || !deser.hasFailed()) {
            ctx->exprs[dt.slot] = bits;
        } else if (is_init_func) {
            // Init function: tolerate EXPR_TREE failure (init order dependency)
            printd(3, "AOT v2: EXPR_TREE slot %d of init func '%s' failed (tolerated)\n",
                dt.slot, name);
        } else {
            printd(2, "AOT v2: EXPR_TREE deserialization failed for expr slot %d of '%s'\n",
                dt.slot, name);
            has_unsupported = true;
        }
    }

    // Pre-resolve call targets for expr slots to avoid per-call dynamic_cast overhead
    // in qore_rt_call_direct_aot, qore_rt_call_static_method_direct_aot, etc.
    for (int i = 0; i < num_exprs; ++i) {
        if (!ctx->exprs[i]) {
            continue;
        }
        QoreValue expr_val;
        std::memcpy(&expr_val, &ctx->exprs[i], sizeof(expr_val));
        if (!expr_val.hasNode()) {
            continue;
        }
        const AbstractQoreNode* node = expr_val.getInternalNode();
        // a named call resolved at run time by parameter name (of a function, a method of an object, a self call
        // or a static method) is evaluated through its node, which binds its arguments by name (see
        // qore_rt_call_with_args_impl())
        {
            const QoreDotEvalOperatorNode* dot = dynamic_cast<const QoreDotEvalOperatorNode*>(node);
            const FunctionCallBase* call = dot ? dot->getMethodCall() : dynamic_cast<const FunctionCallBase*>(node);
            if (call && call->getRuntimeArgNames()) {
                ctx->call_targets[i].runtime_arg_names = true;
                continue;
            }
            // a named call through a call reference or closure (CallReferenceCallNode::evalRuntimeNamedWithArgs())
            const CallReferenceCallNode* crc = dynamic_cast<const CallReferenceCallNode*>(node);
            if (crc && crc->getRuntimeArgNames()) {
                ctx->call_targets[i].runtime_arg_names = true;
                continue;
            }
        }
        // Function call
        const auto* fcn = qore_get_function_call_node(node);
        if (fcn && fcn->getFunction()) {
            ctx->call_targets[i].func = fcn->getFunction();
            ctx->call_targets[i].pgm = fcn->getProgram();
            ctx->call_targets[i].explicit_type_param_instantiation =
                fcn->getExplicitTypeParamInstantiation();
            // Only use variant if it was resolved at parse time (requires args for overload
            // resolution). Do NOT fall back to first() — for overloaded builtins like int(),
            // picking the wrong variant causes CodeEvaluationHelper to discard args during
            // re-dispatch, resulting in "got no value" errors. Leave variant=nullptr so the
            // call path uses dynamic dispatch (evalDynamic) which resolves correctly.
            const AbstractQoreFunctionVariant* v = fcn->getVariant();
            if (v) {
                ctx->call_targets[i].variant = v;
                ctx->call_targets[i].uvb = v->getUserVariantBase();
            }
            continue;
        }
        // Static method call
        const auto* smc = qore_get_static_method_call_node(node);
        if (smc && smc->getMethod()) {
            ctx->call_targets[i].method = smc->getMethod();
            ctx->call_targets[i].is_static_method = true;
            ctx->call_targets[i].receiver_type_info = smc->getReceiverTypeInfo();
            ctx->call_targets[i].explicit_type_param_instantiation =
                smc->getExplicitTypeParamInstantiation();
            const AbstractQoreFunctionVariant* v = smc->getVariant();
            if (v) {
                ctx->call_targets[i].variant = v;
                ctx->call_targets[i].uvb = v->getUserVariantBase();
            }
            continue;
        }
        // Self method call
        const auto* self_call = qore_get_self_function_call_node(node);
        if (self_call && self_call->getMethod()) {
            ctx->call_targets[i].method = self_call->getMethod();
            ctx->call_targets[i].qc = self_call->getClass();
            // the name of the method without a class qualifier, by which unqualified and abstract calls are
            // dispatched (issue #5933: a qualified call of an abstract method was dispatched by the qualified name)
            ctx->call_targets[i].method_name = self_call->getMethodName();
            ctx->call_targets[i].variant = self_call->getVariant();
            if (ctx->call_targets[i].variant) {
                ctx->call_targets[i].uvb = ctx->call_targets[i].variant->getUserVariantBase();
            }
            ctx->call_targets[i].class_ctx = self_call->getClassContext();
            ctx->call_targets[i].is_self_method = true;
            // the explicit type arguments of the call (qore#5818)
            ctx->call_targets[i].explicit_type_param_instantiation = self_call->getExplicitTypeParamInstantiation();
            ctx->call_targets[i].self_ns_single = self_call->hasSingleName();
            ctx->call_targets[i].self_is_copy = self_call->isCopyCall();
            ctx->call_targets[i].self_is_abstract = self_call->isAbstractCall();
            continue;
        }
        // Dot-eval method call (obj.method())
        const auto* dot_eval = dynamic_cast<const QoreDotEvalOperatorNode*>(node);
        if (dot_eval) {
            auto* mc = dot_eval->getMethodCall();
            if (mc) {
                ctx->call_targets[i].method = mc->getMethod();
                ctx->call_targets[i].qc = mc->getClass();
                ctx->call_targets[i].is_pseudo = mc->isPseudo();
                ctx->call_targets[i].method_name = mc->getName();
                // Resolve variant from method only when the method has exactly
                // ONE variant — in that case, picking first() is safe and enables
                // the fast-dispatch path. For overloaded methods, leave variant
                // null so the runtime does proper arg-type-based overload
                // resolution via evalTmpArgs. Falling back to first() for
                // overloaded methods is UNSAFE: try_dispatch_method_fast uses
                // the variant's signature directly to bind args, so a 2-arg
                // call against a 1-arg first() variant binds the first arg to
                // the wrong parameter slot (e.g. `pipe.append(id, elem)` got
                // routed to `append(Processor)` with id standing in for
                // processor — a plain integer — producing
                // `append(integer, integer)` overload errors).
                if (ctx->call_targets[i].method) {
                    MethodFunctionBase* mfb = qore_method_private::get(
                        *ctx->call_targets[i].method)->getFunction();
                    if (mfb && mfb->numVariants() == 1) {
                        // the method's own single variant stands in for a missing parse-time variant only if no
                        // inherited variant can match the call instead
                        const AbstractQoreFunctionVariant* v = mc->getVariant();
                        if (v) {
                            ctx->call_targets[i].variant = v;
                        } else if (!mfb->hasInheritedVariants()
                                && !(mfb->first()->getFlags() & QCF_NO_PARTIAL_ARGS)) {
                            // (a variant that takes all its parameters or none is left to the search, which refuses
                            // a call that gives some of them: qore#7990)
                            ctx->call_targets[i].variant = mfb->first();
                        }
                    }
                }
            }
            continue;
        }
    }

    // Reuse LocalVars from ctx->locals[] where possible so all_body_locals
    // (pre-instantiated by evalTiered) and ctx->locals[] (loaded/stored by AOT
    // code) share LocalVar/name.c_str() identity.  If a body local has no AOT
    // local slot, fall back to the matching AST statement local for callbacks.
    //
    // CRITICAL: params/self/argv must be EXCLUDED from the reuse pool — they
    // are already instantiated by the caller (setupCall / signature
    // instantiation), so reusing a param's LocalVar for a body local that
    // happens to share the same name would double-instantiate the param and
    // leave the real body-local slot dangling off the lvstack.
    std::unordered_set<const LocalVar*> sig_like_locals;
    if (sig) {
        for (unsigned p = 0; p < sig->lv.size(); ++p) {
            if (sig->lv[p]) {
                sig_like_locals.insert(sig->lv[p]);
            }
        }
        if (sig->selfid) {
            sig_like_locals.insert(sig->selfid);
        }
        if (sig->argvid) {
            sig_like_locals.insert(sig->argvid);
        }
    }

    std::unordered_map<std::string, std::deque<LocalVar*>> local_name_map;
    for (int i = 0; i < num_locals; ++i) {
        LocalVar* slot_lv = ctx->locals[i];
        if (!slot_lv || sig_like_locals.count(slot_lv)) {
            continue;
        }
        local_name_map[slot_lv->getName()].push_back(slot_lv);
    }

    std::unordered_map<std::string, std::deque<LocalVar*>> stmt_body_local_map;
    for (LocalVar* slv : stmt_locals) {
        if (slv && slv->getName()) {
            stmt_body_local_map[slv->getName()].push_back(slv);
        }
    }

    for (int i = 0; i < num_body_locals; ++i) {
        const char* blname = reader.readStringRef(ptr);
        const char* bltype = reader.readStringRef(ptr);
        uint8_t bl_flags = QoreAOTBinaryReader::readU8(ptr);
        uint32_t bl_slot_id = UINT32_MAX;
        if ((reader.getHeader().feature_flags & QORE_AOT_FEAT_BODY_LOCAL_SLOT) != 0) {
            bl_slot_id = QoreAOTBinaryReader::readU32(ptr);
        }

        LocalVar* slot_lv = (bl_slot_id != UINT32_MAX && bl_slot_id < num_locals)
            ? ctx->locals[bl_slot_id] : nullptr;
        if (!slot_lv) {
            slot_lv = popMatchingAOTLocal(local_name_map, blname, bltype, ctx_type_resolver);
        }
        LocalVar* stmt_lv = popMatchingAOTLocal(stmt_body_local_map, blname, bltype, ctx_type_resolver);
        LocalVar* lv = slot_lv ? slot_lv : stmt_lv;
        if (!lv) {
            std::string type_error;
            const QoreTypeInfo* ti = nullptr;
            if (bltype && *bltype) {
                // a type that names the type parameters of a generic function (qore#5885)
                ti = ctx_type_resolver->resolveForSignature(bltype, type_error, qore_aot_get_type_param_owner());
                if (!type_error.empty()) {
                    type_error.clear();
                }
            }

            lv = local_pp->createLocalVar(blname ? blname : "", ti);
        }
        if ((bl_flags & 0x01) && !lv->closureUse()) {
            lv->setClosureUse();
        }
        if ((bl_flags & 0x02) && !lv->isReadOnly()) {
            lv->setReadOnly();
        }
        if ((bl_flags & QORE_AOT_BODY_LOCAL_NATIVE_ONLY) && !lv->closureUse()
                && bl_slot_id < num_locals && ctx->locals[bl_slot_id] == lv && (lv->getAOTNativeStorage() & LocalVar::AOT_NATIVE_WRITES)) {
            if (!ctx->native_body_locals) {
                ctx->native_body_locals = std::make_unique<QoreAOTContext::NativeBodyLocals>();
                ctx->native_body_locals->declarations = ctx->runtime_body_locals;
            }
            ctx->native_body_locals->omitted.push_back(lv);
        } else {
            ctx->runtime_body_locals.push_back(lv);
        }
        if (ctx->native_body_locals) {
            ctx->native_body_locals->declarations.push_back(lv);
        }
    }

    // Deserialize regex cases
    if (num_regex_cases > 0) {
        for (int i = 0; i < num_regex_cases; ++i) {
            const char* pattern = reader.readStringRef(ptr);
            int64_t options = QoreAOTBinaryReader::readI64(ptr);
            bool is_negated = QoreAOTBinaryReader::readU8(ptr) != 0;
            std::string test_pattern;
            if (const char* fail_pattern = aotTestFailRegexCase(); fail_pattern && pattern
                    && !strcmp(pattern, fail_pattern)) {
                test_pattern = std::string(pattern) + ")";
                pattern = test_pattern.c_str();
            }
            // each case has a sink of its own, whose exception is the cause reported for the function: left in a
            // shared sink, it was printed as an unhandled exception each time the context was built, and the error
            // named no cause
            ExceptionSink xsink;
            QoreRegex* re = new QoreRegex(pattern, options, &xsink);
            if (xsink) {
                delete re;
                // only the first failure is reported; before it, a recorded detail is stale
                if (!has_unsupported) {
                    aot_slot_resolve_error() = "regex case slot " + std::to_string(i);
                    for (const QoreValue& v : {xsink.getExceptionErr(), xsink.getExceptionDesc()}) {
                        if (v.getType() == NT_STRING) {
                            aot_slot_resolve_error() += ": ";
                            QoreStringDataHelper str(v);
                            aot_slot_resolve_error().append(str.c_str(), str.size());
                        }
                    }
                }
                xsink.clear();
                has_unsupported = true;
                continue;
            }
            ctx->regex_cases[i] = is_negated
                ? new CaseNodeNegRegex(&loc_builtin, re, nullptr)
                : new CaseNodeRegex(&loc_builtin, re, nullptr);
        }
    }

    // Deserialize LValuePath instructions
    if (num_lv_path_insts > 0) {
        for (int i = 0; i < num_lv_path_insts; ++i) {
            uint16_t opcode = QoreAOTBinaryReader::readU16(ptr);
            auto pi = std::make_unique<QoreIRLValuePathInstruction>(
                static_cast<QoreIROpcode>(opcode));
            pi->mode = static_cast<AssignmentMode>(QoreAOTBinaryReader::readU8(ptr));
            pi->compound_op = static_cast<LVCompoundOp>(QoreAOTBinaryReader::readU8(ptr));
            pi->unary_op = static_cast<LVUnaryOp>(QoreAOTBinaryReader::readU8(ptr));
            pi->binary_mut_op = static_cast<LVBinaryMutOp>(QoreAOTBinaryReader::readU8(ptr));
            pi->setTernaryByte(QoreAOTBinaryReader::readU8(ptr));
            pi->ref_rv = QoreAOTBinaryReader::readU8(ptr) != 0;
            // the defining write of a read-only local (a typed local const); an older image has no such write
            // (QORE_AOT_LVPATH_INITIAL_ASSIGNMENT_VERSION, qore#9952)
            if (reader.getHeader().version >= QORE_AOT_LVPATH_INITIAL_ASSIGNMENT_VERSION) {
                pi->initial_assignment = QoreAOTBinaryReader::readU8(ptr) != 0;
            }
            if ((reader.getHeader().feature_flags & QORE_AOT_FEAT_LVPATH_DELETE_EXPR) != 0) {
                if (QoreAOTBinaryReader::readU8(ptr)) {
                    std::string expr_error;
                    QoreValue legacy_delete_lvalue_expr = readOneExpr(reader, ptr, end, expr_error, pgm,
                        ctx->locals, ctx->num_locals, ctx->globals, ctx->num_globals, local_owner_pgm);
                    legacy_delete_lvalue_expr.discard(nullptr);
                    if (!expr_error.empty()) {
                        printd(2, "AOT buildCtx: '%s' LValuePath delete expr deser failed: %s\n",
                            name, expr_error.c_str());
                        ctx_owner.reset();
                        return nullptr;
                    }
                }
            }
            // Pattern info for RegexSubst / Transliterate binary_mut ops.
            // The writer always emits a present_flag u8, followed by the pattern
            // data when present.  Reconstructs the matching Qore runtime node
            // and attaches it via pattern_expr so the RegexSubst/Transliterate
            // runtime helper can dynamic_cast it out and execute the regex.
            uint8_t pattern_present = QoreAOTBinaryReader::readU8(ptr);
            if (pattern_present) {
                const char* pattern_str = reader.readStringRef(ptr);
                const char* newstr_str = reader.readStringRef(ptr);
                int64_t pat_options = QoreAOTBinaryReader::readI64(ptr);
                uint8_t pat_global = QoreAOTBinaryReader::readU8(ptr);
                if (pi->binary_mut_op == LVBinaryMutOp::RegexSubst) {
                    // Use the default constructor (allocates str + newstr) and
                    // then feed the pattern/replacement/options via the concat /
                    // setGlobal helpers, mirroring what the parser does.  The
                    // runtime constructor taking a C-string expects newstr to be
                    // provided separately via the concatTarget API but does NOT
                    // allocate a newstr buffer, so using it here would crash the
                    // destructor.
                    auto* rs = new QoreRegexSubst();
                    if (pattern_str) {
                        for (const char* p = pattern_str; *p; ++p) {
                            rs->concatSource(*p);
                        }
                    }
                    // Apply options bits (combined with PCRE2_UTF already set by ctor)
                    rs->addOptions(static_cast<int>(pat_options));
                    if (pat_global) {
                        rs->setGlobal();
                    }
                    if (newstr_str) {
                        for (const char* p = newstr_str; *p; ++p) {
                            rs->concatTarget(*p);
                        }
                    }
                    if (rs->parse() == 0) {
                        // Construct the operator node that wraps the regex; the
                        // runtime helper dynamic_cast's inst->pattern_expr to this
                        // type, then calls getRegexSubst().
                        auto* op_node = new QoreRegexSubstOperatorNode(&loc_builtin,
                            QoreValue(), rs);
                        const_cast<QoreValue&>(pi->pattern_expr) = op_node;
                        ctx->owned_regex_subst_nodes.push_back(op_node);
                    } else {
                        rs->deref();
                    }
                } else if (pi->binary_mut_op == LVBinaryMutOp::Transliterate) {
                    auto* tr = new QoreTransliteration(&loc_builtin);
                    if (pattern_str) {
                        for (const char* p = pattern_str; *p; ++p) {
                            tr->concatSource(*p);
                        }
                    }
                    tr->finishSource();
                    if (newstr_str) {
                        for (const char* p = newstr_str; *p; ++p) {
                            tr->concatTarget(*p);
                        }
                    }
                    tr->finishTarget();
                    auto* op_node = new QoreTransliterationOperatorNode(&loc_builtin,
                        QoreValue(), tr);
                    const_cast<QoreValue&>(pi->pattern_expr) = op_node;
                    ctx->owned_transliteration_nodes.push_back(op_node);
                }
            }
            uint8_t num_steps = QoreAOTBinaryReader::readU8(ptr);
            for (uint8_t s = 0; s < num_steps; ++s) {
                LVPathStep step;
                step.kind = static_cast<LVPathStepKind>(QoreAOTBinaryReader::readU8(ptr));
                step.slot_id = QoreAOTBinaryReader::readU32(ptr);
                const char* sname = reader.readStringRef(ptr);
                step.name = sname ? sname : "";
                // a constant hash key of an image is in UTF-8; the code uses it in the process encoding (qore#6840)
                if (step.kind == LVPathStepKind::HashKeyConst) {
                    qore_aot_key_to_process_encoding(step.name);
                }
                step.operand_idx = QoreAOTBinaryReader::readU32(ptr);
                // Slice steps carry an SSA id vector (HashKeySlice /
                // ListIndexSlice / ListRangeSlice) — matches writer's wire format.
                if (step.kind == LVPathStepKind::HashKeySlice
                        || step.kind == LVPathStepKind::ListIndexSlice
                        || step.kind == LVPathStepKind::ListRangeSlice) {
                    uint32_t num_slice_ops = QoreAOTBinaryReader::readU32(ptr);
                    step.slice_operand_ids.reserve(num_slice_ops);
                    for (uint32_t k = 0; k < num_slice_ops; ++k) {
                        step.slice_operand_ids.push_back(
                                QoreAOTBinaryReader::readU32(ptr));
                    }
                    // which selectors of a list of selectors are ranges (qore#5736, QORE_AOT_SLICE_RANGES_VERSION); an
                    // older step takes each as a range, as before
                    if (step.kind == LVPathStepKind::ListIndexSlice) {
                        pi->slice_ranges.clear();
                        if (reader.getHeader().version >= QORE_AOT_SLICE_RANGES_VERSION) {
                            pi->slice_ranges.reserve(num_slice_ops);
                            for (uint32_t k = 0; k < num_slice_ops; ++k) {
                                pi->slice_ranges.push_back(QoreAOTBinaryReader::readU8(ptr) != 0);
                            }
                        } else {
                            pi->slice_ranges.assign(num_slice_ops, true);
                        }
                    }
                }
                // Resolve ref_ptr from context locals/globals
                if ((step.kind == LVPathStepKind::LocalVar
                        || step.kind == LVPathStepKind::ClosureVar)
                        && step.slot_id != UINT32_MAX
                        && step.slot_id < static_cast<uint32_t>(num_locals)) {
                    step.ref_ptr = ctx->locals[step.slot_id];
                } else if ((step.kind == LVPathStepKind::GlobalVar
                        || step.kind == LVPathStepKind::ThreadLocalVar)
                        && !step.name.empty()) {
                    // a name that the parse left to the link can be that of a constant: no variable is bound then, also
                    // not a builtin one with the name, and LValueHelper::navigatePath() refuses the change
                    const ConstantEntry* ce = nullptr;
                    step.ref_ptr = qore_root_ns_private::runtimeFindGlobalVarOrConstant(
                        *pp->RootNS, step.name.c_str(), ce);
                } else if (step.kind == LVPathStepKind::StaticVar
                        && !step.name.empty()) {
                    // Keep the symbolic path. Standalone-compiled fragments can
                    // reference static vars or scoped globals provided by sibling
                    // .qo files that are not registered yet when this context is
                    // built. LValueHelper::navigatePath() resolves the path when
                    // the assignment actually runs.
                    step.ref_ptr = nullptr;
                    // Also resolve the static in the program that owns this code, if it can be resolved
                    // there now.  navigatePath() prefers the symbolic path, so a public module class
                    // merged into an importing program still resolves to that program's static; this is
                    // the only way to reach a class that is private to its module, which never appears in
                    // the namespace of the program that loaded the module.
                    if (QoreProgram* owner_pgm = local_owner_pgm ? local_owner_pgm : pgm) {
                        std::string sv_name;
                        step.aot_static_var_info = qore_find_static_var_by_path(*owner_pgm, step.name,
                            sv_name);
                    }
                } else if (step.kind == LVPathStepKind::Cast) {
                    // the cast operator is the expression slot that the step names
                    if (step.slot_id < static_cast<uint32_t>(num_exprs)) {
                        step.cast_node = dynamic_cast<const QoreCastOperatorNode*>(
                            fromBits(ctx->exprs[step.slot_id]).getInternalNode());
                    }
                    if (!step.cast_node) {
                        setBuildError("lvalue path cast step " + std::to_string(s) + " has no cast operator in "
                            "expression slot " + std::to_string(step.slot_id));
                        ctx_owner.reset();
                        return nullptr;
                    }
                }
                pi->path.push_back(std::move(step));
            }
            ctx->lv_path_insts[i] = pi.get();
            ctx->owned_lv_path_insts.push_back(std::move(pi));
        }
    }

    // on_block_exit handlers are native functions of the function (see QoreIRToLLVM::lowerNestedFunction()); since
    // QORE_AOT_BACKGROUND_HELPER_VERSION there are no statement slots, which held their IR for the IR interpreter
    if (num_stmts > 0) {
        setBuildError("the function has " + std::to_string(num_stmts) + " on_block_exit statement slot(s), which "
            "this version of Qore no longer supports; recompile the code");
        ctx_owner.reset();
        return nullptr;
    }

    // the context would keep a type that accepts no value; no type is made after this
    bool types_refused = type_refusals != qore_get_type_stack_refusals();
#ifdef DEBUG
    types_refused = types_refused || aotTestRefuseContext(name);
#endif
    if (types_refused) {
        setBuildError(AOT_TYPE_STACK_ERROR);
        ctx_owner.reset();
        return nullptr;
    }

    // the statement location table follows, read only if there's data remaining in the entry; before
    // QORE_AOT_NO_LOCATION_TABLE_VERSION, a location table that nothing reads any more precedes it and is skipped
    const uint8_t* loc_boundary = entry_end ? entry_end : end;
    const bool wide_loc_tables = (reader.getHeader().feature_flags & QORE_AOT_FEAT_WIDE_LOC_TABLES) != 0;
    const size_t loc_count_size = wide_loc_tables ? sizeof(uint32_t) : sizeof(uint16_t);
    auto readLocTableCount = [wide_loc_tables](const uint8_t*& p) -> uint32_t {
        return wide_loc_tables
            ? QoreAOTBinaryReader::readU32(p)
            : static_cast<uint32_t>(QoreAOTBinaryReader::readU16(p));
    };
    if (reader.getHeader().version < QORE_AOT_NO_LOCATION_TABLE_VERSION && ptr + loc_count_size <= loc_boundary) {
        uint32_t num_loc_entries = readLocTableCount(ptr);
        if (trace_slot_reg) {
            fprintf(stderr, "[aot-slot-reg] '%s': skipping loc entries=%u off=%zu\n",
                name, num_loc_entries, static_cast<size_t>(ptr - entry_payload_start));
        }
        for (uint32_t i = 0; i < num_loc_entries && ptr < loc_boundary; ++i) {
            qore_aot_read_line(reader, ptr);
            qore_aot_read_line(reader, ptr);
            reader.readStringRef(ptr);
        }
    }

    if ((reader.getHeader().feature_flags & QORE_AOT_FEAT_STMT_LOC_TABLE) != 0
            && ptr + loc_count_size <= loc_boundary) {
        uint32_t num_stmt_locs = readLocTableCount(ptr);
        if (trace_slot_reg) {
            fprintf(stderr, "[aot-slot-reg] '%s': stmt loc entries=%u off=%zu\n",
                name, num_stmt_locs, static_cast<size_t>(ptr - entry_payload_start));
        }
        // Statement-location records exist only for ProgramControl/debugger
        // lookup.  Every public lookup checks PO_ALLOW_DEBUGGER first, so
        // materializing statement objects for programs that cannot be debugged
        // creates unreachable state and substantial startup allocation cost.
        // Keep an eager diagnostic mode for same-build performance and
        // compatibility comparisons.
        static constinit QoreEnvFlag eager_stmt_locs_env("QORE_DISABLE_AOT_LAZY_STMT_LOCS");
        const bool eager_stmt_locs = eager_stmt_locs_env.get();
        bool materialize_stmt_locs = pgm
            && (eager_stmt_locs || (pgm->getParseOptions() & PO_ALLOW_DEBUGGER));
        // Two lines, two columns, a source offset and two string-pool references per v53 entry.
        constexpr size_t entry_size = 4 * sizeof(uint32_t) + 2 * sizeof(uint16_t) + sizeof(int64_t);
        if (num_stmt_locs > static_cast<size_t>(loc_boundary - ptr) / entry_size) {
            setBuildError("statement locations exceed the slot map entry");
            ctx_owner.reset();
            ptr = loc_boundary;
            return nullptr;
        }
        if (num_stmt_locs > 0 && materialize_stmt_locs) {
            qore_program_private* pp = qore_program_private::get(*pgm);
            AutoLocker al(&pp->plock);
            for (uint32_t i = 0; i < num_stmt_locs; ++i) {
                int start_line = qore_aot_valid_line(qore_aot_read_line(reader, ptr));
                int end_line = qore_aot_valid_line(qore_aot_read_line(reader, ptr));
                int start_column = QoreAOTBinaryReader::readU16(ptr);
                int end_column = QoreAOTBinaryReader::readU16(ptr);
                int offset = qore_aot_valid_source_offset(QoreAOTBinaryReader::readI64(ptr));
                const char* loc_file = reader.readStringRef(ptr);
                const char* loc_source = reader.readStringRef(ptr);
                // a non-positive start line carries no usable statement location
                if (start_line <= 0 || !loc_file) {
                    continue;
                }

                // never rolled back (issue #6354)
                const char* interned_file = pp->addRuntimeString(loc_file);
                const char* interned_source = loc_source && *loc_source
                    ? pp->addRuntimeString(loc_source) : nullptr;
                QoreProgramLocation tmp(interned_file, start_line, end_line, interned_source, offset);
                tmp.start_column = QoreProgramLineLocation::normalizeColumn(start_column);
                tmp.end_column = QoreProgramLineLocation::normalizeColumn(end_column);
                if (pp->findIndexedStatementForLocation(tmp)) {
                    continue;
                }
                const QoreProgramLocation* loc = pp->getRuntimeLocation(tmp, start_line, end_line);
                pp->addAOTDebugStatement(loc);
            }
        } else {
            ptr += num_stmt_locs * entry_size;
        }
    }

    if ((reader.getHeader().feature_flags & QORE_AOT_FEAT_DEBUG_IR) != 0) {
        if (reader.getHeader().version >= QORE_AOT_SPLIT_DEBUG_IR_VERSION) {
            if (ptr + 8 > loc_boundary) {
                setBuildError("missing split debug IR range");
                ctx_owner.reset();
                ptr = loc_boundary;
                return nullptr;
            }
            uint32_t debug_ir_offset = QoreAOTBinaryReader::readU32(ptr);
            uint32_t debug_ir_size = QoreAOTBinaryReader::readU32(ptr);
            if (debug_ir_size) {
                const QoreAOTSectionHeader* debug_sec =
                    reader.findSection(QoreAOTSectionType::DEBUG_IR);
                if (!debug_sec || debug_ir_offset < sizeof(uint32_t)
                        || debug_ir_offset > debug_sec->size
                        || debug_ir_size > debug_sec->size - debug_ir_offset) {
                    setBuildError("split debug IR range exceeds DEBUG_IR section");
                    ctx_owner.reset();
                    ptr = loc_boundary;
                    return nullptr;
                }
                if (debug_metadata) {
                    ctx->debug_metadata = std::move(debug_metadata);
                    ctx->debug_ir_offset = debug_ir_offset;
                    ctx->debug_ir_size = debug_ir_size;
                    ctx->debug_ir_separate_section = true;
                }
            }
            if (trace_slot_reg) {
                fprintf(stderr,
                    "[aot-slot-reg] '%s': split debug IR offset=%u size=%u\n",
                    name, debug_ir_offset, debug_ir_size);
            }
        } else if (ptr + 1 <= loc_boundary) {
            uint8_t has_debug_ir = QoreAOTBinaryReader::readU8(ptr);
            if (trace_slot_reg) {
                fprintf(stderr, "[aot-slot-reg] '%s': debug IR present=%u off=%zu\n",
                    name, has_debug_ir, static_cast<size_t>(ptr - entry_payload_start));
            }
            if (has_debug_ir && ptr + 4 <= loc_boundary) {
                uint32_t debug_ir_size = QoreAOTBinaryReader::readU32(ptr);
                const uint8_t* debug_ir_end = ptr + debug_ir_size;
                if (trace_slot_reg) {
                    fprintf(stderr, "[aot-slot-reg] '%s': debug IR size=%u payload_off=%zu end_off=%zu\n",
                        name, debug_ir_size, static_cast<size_t>(ptr - entry_payload_start),
                        static_cast<size_t>(debug_ir_end - entry_payload_start));
                }
                if (debug_ir_end <= loc_boundary) {
                    if (debug_metadata && slot_maps_start && ptr >= slot_maps_start) {
                        size_t debug_ir_offset = static_cast<size_t>(ptr - slot_maps_start);
                        if (debug_ir_offset <= UINT32_MAX) {
                            ctx->debug_metadata = std::move(debug_metadata);
                            ctx->debug_ir_offset = static_cast<uint32_t>(debug_ir_offset);
                            ctx->debug_ir_size = debug_ir_size;
                            if (trace_slot_reg) {
                                fprintf(stderr,
                                    "[aot-slot-reg] '%s': stored lazy debug IR offset=%u size=%u\n",
                                    name, ctx->debug_ir_offset, ctx->debug_ir_size);
                            }
                        } else {
                            printd(2, "AOT buildCtx: '%s' debug IR offset too large: %zu\n",
                                name, debug_ir_offset);
                            if (trace_slot_reg) {
                                fprintf(stderr,
                                    "[aot-slot-reg] '%s': debug IR offset too large: %zu\n",
                                    name, debug_ir_offset);
                            }
                        }
                    }
                    if (!ctx->debug_ir_size && trace_slot_reg) {
                        fprintf(stderr, "[aot-slot-reg] '%s': debug IR present but lazy metadata unavailable\n",
                            name);
                    }
                    ptr = debug_ir_end;
                } else {
                    printd(2, "AOT buildCtx: '%s' malformed debug IR size %u\n",
                        name, debug_ir_size);
                    std::string msg = "malformed debug IR size " + std::to_string(debug_ir_size)
                        + " exceeds slot map entry boundary";
                    setBuildError(msg);
                    ctx_owner.reset();
                    ptr = loc_boundary;
                    return nullptr;
                }
            }
        }
    }

    printd(2, "AOT v2: built context from slot map for '%s' "
        "(locals=%d, globals=%d, exprs=%d, stmts=%d, regex_cases=%d, body_locals=%d, unsupported=%d, closure_ir_missing=%d)\n",
        name, num_locals, num_globals, num_exprs, num_stmts, num_regex_cases, num_body_locals, has_unsupported,
        closure_ir_missing);

    // If any expression slots have unsupported types, skip AOT
    // registration for this function — it will fall through to JIT at runtime
    if (has_unsupported) {
        printd(2, "AOT buildCtx: SKIP '%s' (unsupported expr slots)\n", name);
        if (trace_slot_reg) {
            fprintf(stderr, "[aot-slot-reg] SKIP '%s': unsupported expr slots\n", name);
        }
        // name the symbol that failed to resolve when one was recorded; without it the caller sees only
        // "unsupported AOT slot metadata" and has no way to tell a stale module from a real metadata problem
        std::string msg = "unsupported AOT slot metadata";
        if (!slot_read_error.empty()) {
            // setBuildError() reports the slot that could not be read
            aot_slot_resolve_error().clear();
        } else if (!aot_slot_resolve_error().empty()) {
            msg += ": ";
            msg += aot_slot_resolve_error();
            aot_slot_resolve_error().clear();
        }
        msg += "; source fallback is disabled";
        setBuildError(msg);
        ctx_owner.reset();
        return nullptr;
    }

    // Closure IR errors are hard failures (Phase 2: no source fallback)
    if (closure_ir_missing) {
        printd(2, "AOT buildCtx: '%s' failed (%s)\n", name,
            closure_ir_error.empty() ? "closure IR missing" : closure_ir_error.c_str());
        if (trace_slot_reg) {
            fprintf(stderr, "[aot-slot-reg] SKIP '%s': %s\n", name,
                closure_ir_error.empty() ? "closure IR missing" : closure_ir_error.c_str());
        }
        setBuildError((closure_ir_error.empty() ? std::string("closure IR missing") : closure_ir_error)
            + "; source fallback is disabled");
        ctx_owner.reset();
        return nullptr;
    }

    // a read past the end of the entry gave 0: the context is not used (qore#6265)
    if (bounds && bounds->overrun()) {
        setBuildError("truncated SLOT_MAPS entry");
        ctx_owner.reset();
        return nullptr;
    }

    return ctx_owner.release();
}

// ---- IR Function Deserialization (Phase 5) ----

//! Returns the target that an instruction read from an AOT module always branches to and does not have, or nullptr
/** The interpreter and the JIT take the targets of a branch, a conditional branch, a switch, an iterator step and the
    blocks of the incoming values of a phi without a check (qore#6468)
*/
static const char* qore_aot_ir_missing_target(const QoreIRInstruction& inst) {
    if (auto* br = qore_ir_inst_cast<const QoreIRBranchInstruction*>(&inst)) {
        return br->target ? nullptr : "branch target";
    }
    if (auto* brif = qore_ir_inst_cast<const QoreIRBranchIfInstruction*>(&inst)) {
        return brif->true_target && brif->false_target ? nullptr : "conditional branch target";
    }
    if (auto* fused = qore_ir_inst_cast<const QoreIRBranchIfLtLocalIntInstruction*>(&inst)) {
        return fused->true_target && fused->false_target ? nullptr : "conditional branch target";
    }
    if (auto* next = qore_ir_inst_cast<const QoreIRIteratorNextInstruction*>(&inst)) {
        return next->done_target && next->continue_target ? nullptr : "iterator step target";
    }
    if (auto* phi = qore_ir_inst_cast<const QoreIRPhiInstruction*>(&inst)) {
        for (const QoreIRPhiIncoming& in : phi->incoming) {
            if (!in.block) {
                return "block for an incoming value of a phi";
            }
        }
        return nullptr;
    }
    if (auto* sw = qore_ir_inst_cast<const QoreIRSwitchIntInstruction*>(&inst)) {
        if (!sw->default_target) {
            return "switch default target";
        }
        for (const QoreIRSwitchCase& c : sw->cases) {
            if (!c.target) {
                return "switch case target";
            }
        }
        return nullptr;
    }
    if (auto* sw = qore_ir_inst_cast<const QoreIRSwitchStringInstruction*>(&inst)) {
        if (!sw->default_target) {
            return "switch default target";
        }
        for (const QoreIRSwitchStringCase& c : sw->cases) {
            if (!c.target) {
                return "switch case target";
            }
        }
        return nullptr;
    }
    return nullptr;
}

//! Deserialize a single IR instruction from binary data
/** @return the deserialized instruction, or nullptr on error */
//! The statement location table of an IR function being read (QORE_AOT_STATEMENT_LOCATIONS_VERSION)
struct QoreAOTStmtLocReadTable {
    //! the locations of the table, by index
    std::vector<const QoreProgramLocation*> entries;
    //! the runtime location of the instruction read last
    const QoreProgramLocation* prev = nullptr;
};

//! Reads the runtime location of an IR instruction written by qore_aot_write_stmt_loc() (see QoreAOTStmtLocTag)
/** @param inst_loc the instruction's own location (null for a local unwind location), taken for a new entry with the same
    lines and file, so that no location is made for it
    @param inst_file the file of the instruction's own location as read from the string pool of the image, which
    gives a string once: a new entry in the same file has the same pointer, and takes the file of the instruction's
    location, which is interned in the Program already, without comparing or interning the string again
    @return false if the location is malformed, with \a error set
*/
static bool qore_aot_read_stmt_loc(const QoreAOTBinaryReader& reader, const uint8_t*& ptr, QoreProgram* pgm,
        QoreIRFunction* owner_func, QoreAOTStmtLocReadTable& table, const QoreProgramLocation* inst_loc,
        const char* inst_file, std::string& error) {
    uint8_t tag = QoreAOTBinaryReader::readU8(ptr);
    switch (static_cast<QoreAOTStmtLocTag>(tag)) {
        case QoreAOTStmtLocTag::None:
            table.prev = nullptr;
            break;
        case QoreAOTStmtLocTag::Previous:
            if (!table.prev) {
                error = "malformed IR: an instruction has the runtime location of an instruction before it that has "
                    "none";
                return false;
            }
            break;
        case QoreAOTStmtLocTag::Entry: {
            uint32_t index = QoreAOTBinaryReader::readU32(ptr);
            if (index >= table.entries.size()) {
                error = "malformed IR: runtime location " + std::to_string(index) + " is beyond the "
                    + std::to_string(table.entries.size()) + " location(s) of the function";
                return false;
            }
            table.prev = table.entries[index];
            break;
        }
        case QoreAOTStmtLocTag::New: {
            int start_line = qore_aot_valid_line(qore_aot_read_line(reader, ptr));
            int end_line = qore_aot_valid_line(qore_aot_read_line(reader, ptr));
            const char* file = reader.readStringRef(ptr);
            if (start_line <= 0) {
                error = "malformed IR: a runtime location has no line";
                return false;
            }
            const QoreProgramLocation* loc = nullptr;
            const bool inst_file_same = inst_loc && file == inst_file;
            // deserializeIRFunction() reads every instruction for the function that owns its locations
            assert(owner_func);
            // Only the lines are recorded here. A debug step on the same line can have a different source span.
            if (inst_file_same && inst_loc->start_column < 0 && inst_loc->end_column < 0
                    && inst_loc->start_line == start_line && inst_loc->end_line == end_line) {
                loc = inst_loc;
            } else {
                // the file is interned in the Program, as the instruction's own (see deserializeIRInstruction())
                const char* interned_file = inst_file_same
                    ? inst_loc->getFile()
                    : (file && pgm)
                        ? qore_program_private::get(*pgm)->addRuntimeString(file)
                        : (file ? file : "");
                auto* new_loc = new QoreProgramLocation(interned_file, start_line, end_line);
                owner_func->owned_locations.push_back(new_loc);
                loc = new_loc;
            }
            table.entries.push_back(loc);
            table.prev = loc;
            break;
        }
        default:
            error = "malformed IR: invalid runtime location tag " + std::to_string(tag);
            return false;
    }
    return true;
}

static std::unique_ptr<QoreIRInstruction> deserializeIRInstruction(
        const QoreAOTBinaryReader& reader,
        const uint8_t*& ptr, const uint8_t* end,
        const std::vector<std::unique_ptr<QoreIRBasicBlock>>& blocks,
        const std::unordered_map<std::string, LocalVar*>& local_map,
        QoreIRFunction* owner_func,
        const std::unordered_map<uint32_t, LocalVar*>* slot_to_local,
        const AOTExprReadFunc& readExpr,
        QoreProgram* pgm,
        QoreProgram* local_owner_pgm,
        std::string& error,
        LocalVar** parent_locals_arr,
        int num_parent_locals,
        const std::vector<LocalVar*>* enclosing_body_locals,
        QoreAOTStmtLocReadTable* stmt_locs) {
    auto need = [&ptr, end, &error](size_t bytes, const char* field) -> bool {
        if (end < ptr || static_cast<size_t>(end - ptr) < bytes) {
            error = "truncated instruction while reading ";
            error += field ? field : "<unknown field>";
            error += ": need ";
            error += std::to_string(bytes);
            error += " byte(s), have ";
            error += end >= ptr ? std::to_string(static_cast<size_t>(end - ptr)) : "0";
            return false;
        }
        return true;
    };

    // Read opcode and group tag
    if (!need(2, "opcode")) {
        return nullptr;
    }
    uint16_t opcode_raw = QoreAOTBinaryReader::readU16(ptr);
    if (!validateAOTIROpcode(opcode_raw, error)) {
        return nullptr;
    }
    if (!need(1, "instruction group")) {
        return nullptr;
    }
    uint8_t group_byte = QoreAOTBinaryReader::readU8(ptr);
    if (!qore_aot_validate_ir_layout(opcode_raw, group_byte, error)) {
        return nullptr;
    }

    // Read base fields: result, operands, exception_target
    if (!need(4, "result id")) {
        return nullptr;
    }
    uint32_t result_id = QoreAOTBinaryReader::readU32(ptr);
    uint32_t num_operands;
    if ((reader.getHeader().feature_flags & QORE_AOT_FEAT_WIDE_IR_OPERANDS) != 0) {
        if (!need(2, "operand count")) {
            return nullptr;
        }
        num_operands = QoreAOTBinaryReader::readU16(ptr);
    } else {
        if (!need(1, "operand count")) {
            return nullptr;
        }
        num_operands = QoreAOTBinaryReader::readU8(ptr);
    }
    if (!qore_aot_validate_ir_operands(opcode_raw, num_operands, result_id != 0, error)) {
        return nullptr;
    }
    if (num_operands > 0 && !need(static_cast<size_t>(num_operands) * 4, "operands")) {
        return nullptr;
    }
    std::vector<QoreIRValue> operands;
    operands.reserve(num_operands);
    for (uint32_t j = 0; j < num_operands; ++j) {
        uint32_t op_id = QoreAOTBinaryReader::readU32(ptr);
        if (!QoreIRValue(op_id).isValid()) {
            error = "invalid AOT IR operand value id";
            return nullptr;
        }
        operands.push_back(QoreIRValue(op_id));
    }
    if (!need(2, "exception target")) {
        return nullptr;
    }
    uint16_t exc_target_idx = QoreAOTBinaryReader::readU16(ptr);
    // an index beyond the blocks of the function is refused, not read as no handler (qore#6468)
    if (exc_target_idx != 0xFFFF && exc_target_idx >= blocks.size()) {
        error = "malformed IR: exception target block index " + std::to_string(exc_target_idx)
            + " is beyond the " + std::to_string(blocks.size()) + " block(s) of the function";
        return nullptr;
    }
    QoreIRBasicBlock* exc_target = exc_target_idx != 0xFFFF ? blocks[exc_target_idx].get() : nullptr;

    std::unique_ptr<QoreIRInstruction> inst;

    // Dispatch via registry
    const auto* ginfo = getAOTInstGroupInfo(group_byte);
    if (!ginfo || !ginfo->is_serializable || !ginfo->read_fn) {
        const OpcodeInfo* oi = getOpcodeInfo(opcode_raw);
        error = "unsupported instruction group " + std::to_string(group_byte)
            + " while deserializing opcode "
            + (oi && oi->name ? oi->name : "<unknown>")
            + " (" + std::to_string(opcode_raw) + ")";
        if (!ginfo) {
            error += "; group is not registered";
        } else if (!ginfo->is_serializable) {
            error += "; group '";
            error += ginfo->name ? ginfo->name : "<unnamed>";
            error += "' is not AOT-serializable";
        } else {
            error += "; group has no reader";
        }
        error += "; this usually means qcc emitted malformed or schema-incompatible IR";
        return nullptr;
    }
    AOTInstReadCtx rctx{
        reader, ptr, end, blocks, local_map, readExpr, pgm, local_owner_pgm, error, slot_to_local
    };
    // a nested handler runs against the same enclosing AOT context as the function containing it
    rctx.parent_locals_arr = parent_locals_arr;
    rctx.num_parent_locals = num_parent_locals;
    rctx.enclosing_body_locals = enclosing_body_locals;
    inst = ginfo->read_fn(opcode_raw, exc_target, operands, result_id, rctx);
    // a block index beyond the blocks of the function, and a missing target of an instruction that always branches
    // to it, are refused: the interpreter takes such a target without a check (qore#6468)
    if (inst && rctx.bad_block_index) {
        error = "malformed IR: a block index is beyond the " + std::to_string(blocks.size())
            + " block(s) of the function";
        inst.reset();
    } else if (inst) {
        const char* missing = qore_aot_ir_missing_target(*inst);
        if (missing) {
            error = std::string("malformed IR: the instruction has no ") + missing;
            inst.reset();
        }
    }
    if (!inst) {
        const OpcodeInfo* oi = getOpcodeInfo(opcode_raw);
        error = std::string("opcode ") + (oi && oi->name ? oi->name : "<unknown>")
            + " (" + std::to_string(opcode_raw) + "), group "
            + (ginfo->name ? ginfo->name : "<unknown>") + " ("
            + std::to_string(group_byte) + "): " + error;
        return nullptr;
    }

    // Set base fields
    inst->result = QoreIRValue(result_id);
    inst->operands = std::move(operands);
    inst->exception_target = exc_target;

    // Read source location (AOT location table).
    //
    // readStringRef() returns a pointer INTO the binary reader's decompressed
    // string pool, whose storage dies when the enclosing
    // QoreAOTBinaryDeserializer goes out of scope at the end of its parent
    // function (qore_aot_module_init_v3, etc.).  `QoreProgramLocation::file`
    // is a raw `const char*` that does not copy — so without interning, the
    // file pointer dangles the moment deserialization returns and any later
    // exception throw reports garbage bytes for `ex.file` / callstack[*].file.
    //
    // Intern via qore_program_private::addRuntimeString() so the string lives
    // in the program's runtime pool for the program's lifetime; it is never
    // rolled back with a failed parse, which did not add it (issue #6354).
    int start_line = qore_aot_valid_line(qore_aot_read_line(reader, ptr));
    int end_line = qore_aot_valid_line(qore_aot_read_line(reader, ptr));
    const char* loc_file = reader.readStringRef(ptr);
    int start_column = -1, end_column = -1;
    if (group_byte == static_cast<uint8_t>(QoreIRInstGroup::DebugStatement)) {
        if (!need(2 * sizeof(uint16_t), "debug statement columns")) {
            return nullptr;
        }
        start_column = QoreAOTBinaryReader::readU16(ptr);
        end_column = QoreAOTBinaryReader::readU16(ptr);
    }
    if (start_line > 0 && owner_func) {
        const char* interned_file = (loc_file && pgm)
            ? qore_program_private::get(*pgm)->addRuntimeString(loc_file)
            : (loc_file ? loc_file : "");
        auto* loc = new QoreProgramLocation(interned_file, start_line, end_line);
        loc->start_column = QoreProgramLineLocation::normalizeColumn(start_column);
        loc->end_column = QoreProgramLineLocation::normalizeColumn(end_column);
        owner_func->owned_locations.push_back(loc);
        inst->loc = loc;
    }
    // the runtime location (QORE_AOT_STATEMENT_LOCATIONS_VERSION, qore#6646); an earlier image has none, and the
    // function takes the instructions' own (qore_ir_set_deserialized_statement_locations())
    if (stmt_locs) {
        if (!qore_aot_read_stmt_loc(reader, ptr, pgm, owner_func, *stmt_locs, inst->loc, loc_file, error)) {
            return nullptr;
        }
        inst->stmt_loc = stmt_locs->prev;
    }
    // the temp scopes (QORE_AOT_TEMP_SCOPES_VERSION, qore#6742); an earlier image has none (see
    // QoreIRFunction::temp_scope_ids_unknown)
    if (reader.getHeader().version >= QORE_AOT_TEMP_SCOPES_VERSION) {
        if (!qore_aot_read_varu32(ptr, end, inst->temp_scope_id)
                || !qore_aot_read_varu32(ptr, end, inst->unwind_inner_temp_scope_id)) {
            error = "truncated or invalid temp scope of an IR instruction";
            return nullptr;
        }
    } else if (owner_func) {
        owner_func->temp_scope_ids_unknown = true;
    }

    return inst;
}

// The answers of qore_aot_ir_handle_definers().  Never destroyed: code run by static destructors and atexit handlers
// can still use them (qore#8424); not function-local statics, see "One-time initialization" in design/fork-handlers.md
using qore_aot_opcodes_t = QoreNeverDestroyed<std::vector<QoreIROpcode>>;
static const qore_aot_opcodes_t aot_iterator_definers(std::initializer_list<QoreIROpcode>{QoreIROpcode::IteratorCreate,
    QoreIROpcode::IteratorCreateIterate, QoreIROpcode::IteratorCreateSelectors, QoreIROpcode::IteratorCreateSource,
    QoreIROpcode::IteratorCreateReverse});
static const qore_aot_opcodes_t aot_selector_iterator_definers(
    std::initializer_list<QoreIROpcode>{QoreIROpcode::IteratorCreateSelectors});
static const qore_aot_opcodes_t aot_context_definers(std::initializer_list<QoreIROpcode>{QoreIROpcode::Context});
static const qore_aot_opcodes_t aot_ref_foreach_definers(
    std::initializer_list<QoreIROpcode>{QoreIROpcode::RefForeachInit});
static const qore_aot_opcodes_t aot_exception_definers(
    std::initializer_list<QoreIROpcode>{QoreIROpcode::ExceptionSuspend});

//! Returns the opcodes of the instructions that may define the value that \a opcode takes as the handle of an object
/** The interpreter keeps the address of an iterator, a context, the state of a reference foreach or a suspended
    exception in a value slot (see QoreIRPointerSlot.h), which the instructions that use it take as an address; such a
    value of IR read from an AOT module must be defined by the instruction that creates the object (qore#6451)
*/
static const std::vector<QoreIROpcode>* qore_aot_ir_handle_definers(QoreIROpcode opcode) {
    switch (opcode) {
        case QoreIROpcode::IteratorNext:
        case QoreIROpcode::IteratorNextSelectors:
        case QoreIROpcode::IteratorElementType:
        case QoreIROpcode::IteratorRelease:
            return &aot_iterator_definers.value;
        case QoreIROpcode::SelectorIteratorPending:
        case QoreIROpcode::SelectorIteratorFeed:
            return &aot_selector_iterator_definers.value;
        case QoreIROpcode::ContextMaxPos:
        case QoreIROpcode::ContextSetPos:
        case QoreIROpcode::ContextDestroy:
            return &aot_context_definers.value;
        case QoreIROpcode::RefForeachSize:
        case QoreIROpcode::RefForeachGetEntry:
        case QoreIROpcode::RefForeachRecord:
        case QoreIROpcode::RefForeachFinalize:
        case QoreIROpcode::RefForeachCleanup:
            return &aot_ref_foreach_definers.value;
        case QoreIROpcode::ExceptionResume:
            return &aot_exception_definers.value;
        default:
            return nullptr;
    }
}

//! Checks the value ids of IR read from an AOT module before it is used (qore#6451)
/** The interpreter allocates its frame for the highest value id that a result or a base operand gives, or for 128
    values if there is none (QoreIRFunction::computeSlotIdsAndEmbed(), QoreIRInterpreter), and indexes it with every
    value id of the instructions, also with those that an instruction holds in fields of its own; a value id beyond
    the frame, a value defined twice, or the handle of an object that is not defined by the instruction that creates
    the object (see qore_aot_ir_handle_definers()) is refused.
*/
static bool qore_aot_check_ir_value_ids(const QoreIRFunction& func, std::string& error) {
    size_t check_count = 0;
    auto cancelled = [&]() -> bool {
        if (!(++check_count % 100) && qore_check_cancel(nullptr, "AOT IR value id check")) {
            error = "AOT IR value id check cancelled";
            return true;
        }
        return false;
    };
    // the definitions of the values and the highest id of a result or a base operand
    std::unordered_map<uint32_t, const QoreIRInstruction*> definers;
    uint32_t max_id = 0;
    for (const auto& block : func.blocks) {
        for (const auto& inst : block->instructions) {
            if (cancelled()) {
                return false;
            }
            if (inst->result.isValid()) {
                if (!definers.emplace(inst->result.id, inst.get()).second) {
                    error = "IR value " + std::to_string(inst->result.id) + " is defined more than once";
                    return false;
                }
                max_id = std::max(max_id, inst->result.id);
            }
            for (const QoreIRValue& op : inst->operands) {
                if (op.isValid()) {
                    max_id = std::max(max_id, op.id);
                }
            }
        }
    }
    // the interpreter's frame holds 128 values if no value has an id (QoreIRInterpreter)
    const uint32_t limit = max_id ? max_id : 127;
    auto idError = [&](uint32_t id, const QoreIRInstruction& inst, const char* field, const char* what) {
        const OpcodeInfo* oi = getOpcodeInfo(static_cast<uint16_t>(inst.opcode));
        error = std::string("IR instruction ") + (oi && oi->name ? oi->name : "<unknown>") + " has " + field
            + " value id " + std::to_string(id) + what;
    };
    // an id of 0 is no value; UINT32_MAX is no value only where \a sentinel says so (LVPathStep::operand_idx)
    auto checkId = [&](uint32_t id, const QoreIRInstruction& inst, const char* field, bool sentinel = false) -> bool {
        if (id != 0 && !(sentinel && id == UINT32_MAX) && id > limit) {
            idError(id, inst, field, (" beyond the highest value id " + std::to_string(limit)).c_str());
            return false;
        }
        return true;
    };
    // a value that the instruction reads in every execution
    auto checkRequiredId = [&](uint32_t id, const QoreIRInstruction& inst, const char* field) -> bool {
        if (!id) {
            idError(id, inst, field, ", which is no value");
            return false;
        }
        return checkId(id, inst, field);
    };
    // returns true if the value is defined by one of the opcodes, directly or by phis of such values; the phis are
    // walked without recursion, each once per walk, and the values found defined so are kept for the next walks
    std::set<std::pair<const std::vector<QoreIROpcode>*, uint32_t>> defined_handles;
    auto definedBy = [&](uint32_t root, const std::vector<QoreIROpcode>& opcodes) -> bool {
        std::vector<uint32_t> stack = {root};
        std::unordered_set<uint32_t> seen;
        while (!stack.empty()) {
            if (cancelled()) {
                return false;
            }
            uint32_t id = stack.back();
            stack.pop_back();
            if (!seen.insert(id).second || defined_handles.count({&opcodes, id})) {
                // a phi that reaches itself adds no definition
                continue;
            }
            auto it = definers.find(id);
            if (it == definers.end()) {
                return false;
            }
            const QoreIRInstruction* def = it->second;
            if (std::find(opcodes.begin(), opcodes.end(), def->opcode) != opcodes.end()) {
                continue;
            }
            const auto* phi = qore_ir_inst_cast<const QoreIRPhiInstruction*>(def);
            if (!phi || phi->incoming.empty()) {
                return false;
            }
            for (const QoreIRPhiIncoming& in : phi->incoming) {
                if (!in.value.isValid()) {
                    return false;
                }
                stack.push_back(in.value.id);
            }
        }
        for (uint32_t id : seen) {
            defined_handles.insert({&opcodes, id});
        }
        return true;
    };
    for (const auto& block : func.blocks) {
        for (const auto& inst : block->instructions) {
            if (cancelled()) {
                return false;
            }
            bool ok = true;
            qore_ir_visit_value_operands(*inst, [&](QoreIRValue v) {
                if (ok && v.isValid()) {
                    ok = checkId(v.id, *inst, "an operand");
                }
            });
            if (!ok) {
                return false;
            }
            // the values that the instruction always reads
            if (const auto* br = qore_ir_inst_cast<const QoreIRBranchIfInstruction*>(inst.get())) {
                if (!checkRequiredId(br->condition.id, *inst, "a condition")) {
                    return false;
                }
            } else if (const auto* sw = qore_ir_inst_cast<const QoreIRSwitchIntInstruction*>(inst.get())) {
                if (!checkRequiredId(sw->switch_val.id, *inst, "a switch")) {
                    return false;
                }
            } else if (const auto* sws = qore_ir_inst_cast<const QoreIRSwitchStringInstruction*>(inst.get())) {
                if (!checkRequiredId(sws->switch_val.id, *inst, "a switch")) {
                    return false;
                }
            } else if (const auto* ret = qore_ir_inst_cast<const QoreIRReturnInstruction*>(inst.get())) {
                if (ret->has_value && !checkRequiredId(ret->value.id, *inst, "a returned")) {
                    return false;
                }
            }
            // the value ids that instructions hold in fields of their own
            if (const auto* phi = qore_ir_inst_cast<const QoreIRPhiInstruction*>(inst.get())) {
                for (const QoreIRPhiIncoming& in : phi->incoming) {
                    if (!checkId(in.value.id, *inst, "an incoming")) {
                        return false;
                    }
                }
            }
            const auto* next = qore_ir_inst_cast<const QoreIRIteratorNextInstruction*>(inst.get());
            if (next) {
                if (!checkId(next->iterator.id, *inst, "an iterator") || !checkId(next->index.id, *inst, "an index")
                        || !checkId(next->limit.id, *inst, "a limit")) {
                    return false;
                }
                for (const QoreIRValue& v : next->release_values) {
                    if (!checkId(v.id, *inst, "a released")) {
                        return false;
                    }
                }
            }
            // the values that the frame's exit releases before an iterator (qore#7930), and the temporaries of a
            // fold's expression, which it releases before them (qore#7976)
            if (const auto* create = qore_ir_inst_cast<const QoreIRIteratorCreateInstruction*>(inst.get())) {
                for (const QoreIRValue& v : create->exit_release_values) {
                    if (!checkRequiredId(v.id, *inst, "an exit-released")) {
                        return false;
                    }
                }
                // an invalid value (id 0) separates their temp scopes
                for (const QoreIRValue& v : create->exit_release_temps) {
                    if (v.id && !checkRequiredId(v.id, *inst, "an exit-released temporary")) {
                        return false;
                    }
                }
            }
            if (const auto* path = qore_ir_inst_cast<const QoreIRLValuePathInstruction*>(inst.get())) {
                for (const LVPathStep& step : path->path) {
                    if (!checkId(step.operand_idx, *inst, "a path", true)) {
                        return false;
                    }
                    for (uint32_t id : step.slice_operand_ids) {
                        if (!checkId(id, *inst, "a slice")) {
                            return false;
                        }
                    }
                }
            }
            if (const std::vector<QoreIROpcode>* opcodes = qore_aot_ir_handle_definers(inst->opcode)) {
                // the iterator of an IteratorNext is a field of its own, the handle of the others the first operand
                QoreIRValue handle = (next && (inst->opcode == QoreIROpcode::IteratorNext
                        || inst->opcode == QoreIROpcode::IteratorNextSelectors))
                    ? next->iterator
                    : (inst->operands.empty() ? QoreIRValue() : inst->operands.front());
                if (!handle.isValid() || !definedBy(handle.id, *opcodes)) {
                    const OpcodeInfo* oi = getOpcodeInfo(static_cast<uint16_t>(inst->opcode));
                    error = std::string("IR instruction ") + (oi && oi->name ? oi->name : "<unknown>")
                        + " takes value " + std::to_string(handle.id)
                        + ", which is not defined by an instruction that creates its object";
                    return false;
                }
            }
        }
    }
    return true;
}

// documented in QoreAOTBinary.h
bool qore_aot_read_ir_catch_tables(const uint8_t*& ptr, const uint8_t* end, QoreIRFunction& func,
        std::string& error) {
    // the instruction at each written position: a PushTempMarkPair is written as two instructions, the first of which
    // stands for it (the reader makes two PushTempMarks of them)
    size_t total = 0;
    for (const auto& block : func.blocks) {
        total += block->instructions.size();
    }
    // every read is checked against the end of the data, as the reader of the function checks its other fields: a
    // table cut short is refused before it is read (qore#7379)
    auto need = [&ptr, end, &error](size_t bytes, const char* what, const char* field) -> bool {
        size_t remaining = end >= ptr ? static_cast<size_t>(end - ptr) : 0;
        if (remaining < bytes) {
            error = std::string("truncated IR function while reading the ") + what + " table " + field + ": need "
                + std::to_string(bytes) + " byte(s), have " + std::to_string(remaining);
            return false;
        }
        return true;
    };
    auto readTable = [&](std::unordered_map<const QoreIRInstruction*, uint32_t>& table, const char* what) -> bool {
        if (!need(4, what, "count")) {
            return false;
        }
        uint32_t count = QoreAOTBinaryReader::readU32(ptr);
        if (count > total) {
            error = std::string("the ") + what + " table has more entries than the function has instructions";
            return false;
        }
        // each entry is a u16 block, a u16 instruction and a u32 value
        if (!need(static_cast<size_t>(count) * 8, what, "entries")) {
            return false;
        }
        for (uint32_t i = 0; i < count; ++i) {
            uint16_t block = QoreAOTBinaryReader::readU16(ptr);
            uint16_t inst = QoreAOTBinaryReader::readU16(ptr);
            uint32_t value = QoreAOTBinaryReader::readU32(ptr);
            if (block >= func.blocks.size() || inst >= func.blocks[block]->instructions.size()) {
                error = std::string("an entry of the ") + what + " table is beyond the instructions of the function";
                return false;
            }
            if (!table.emplace(func.blocks[block]->instructions[inst].get(), value).second) {
                error = std::string("the ") + what + " table gives an instruction twice";
                return false;
            }
        }
        return true;
    };
    if (!readTable(func.catch_exit_depths, "catch-exit depth")
            || !readTable(func.catch_cleanup_results, "catch-cleanup result")) {
        return false;
    }
    // the implicit contexts that the frame's exit on an exception restores (see QORE_AOT_EXIT_RESTORE_VERSION,
    // qore#7379): only an instruction that sets one, and the restoration after the handlers only for the element of a
    // foreach statement
    std::unordered_map<const QoreIRInstruction*, uint32_t> exit_restores;
    if (!readTable(exit_restores, "exit restoration")) {
        return false;
    }
    for (const auto& block : func.blocks) {
        for (auto& inst : block->instructions) {
            auto i = exit_restores.find(inst.get());
            if (i == exit_restores.end()) {
                continue;
            }
            bool sets_context = false;
            switch (inst->opcode) {
                case QoreIROpcode::PushImplicitArg:
                case QoreIROpcode::SetImplicitArgv:
                case QoreIROpcode::PushImplicitElement:
                // the implicit-argument context of a loop and its element (qore#7917)
                case QoreIROpcode::PushImplicitLoopContext:
                case QoreIROpcode::SetImplicitLoopElement:
                case QoreIROpcode::IteratorCreate:
                case QoreIROpcode::IteratorCreateReverse:
                case QoreIROpcode::IteratorCreateIterate:
                case QoreIROpcode::IteratorCreateSelectors:
                case QoreIROpcode::IteratorCreateSource:
                    sets_context = true;
                    break;
                default:
                    break;
            }
            if (!sets_context) {
                error = "an entry of the exit restoration table is an instruction that sets no implicit context";
                return false;
            }
            if (i->second == static_cast<uint32_t>(QoreIRExceptionExitRestore::BeforeHandlers)) {
                inst->restore_on_exception_exit = QoreIRExceptionExitRestore::BeforeHandlers;
            } else if (i->second == static_cast<uint32_t>(QoreIRExceptionExitRestore::AfterHandlers)
                    && inst->opcode == QoreIROpcode::PushImplicitElement) {
                inst->restore_on_exception_exit = QoreIRExceptionExitRestore::AfterHandlers;
            } else {
                error = "an entry of the exit restoration table has an invalid kind";
                return false;
            }
        }
    }
    // the values that the frame's exit releases before the iterator of a fold (see
    // QORE_AOT_EXIT_RELEASE_VALUES_VERSION, qore#7930), which the reader requires: only for an iterator that the exit
    // releases before the handlers; their ids are checked with those of the instructions (qore_aot_check_ir_value_ids())
    static_assert(QORE_AOT_EXIT_RELEASE_VALUES_VERSION <= QORE_AOT_BINARY_MIN_VERSION,
        "the reader requires the exit releases of a serialized IR function");
    if (!need(4, "exit release", "count")) {
        return false;
    }
    uint32_t count = QoreAOTBinaryReader::readU32(ptr);
    if (count > total) {
        error = "the exit release table has more entries than the function has instructions";
        return false;
    }
    std::unordered_set<const QoreIRInstruction*> released;
    for (uint32_t i = 0; i < count; ++i) {
        // a u16 block, a u16 instruction and a u16 value count, then the values, and a u16 count of the temporaries
        // of a fold's expression, then the temporaries (qore#7976)
        if (!need(6, "exit release", "entry")) {
            return false;
        }
        uint16_t block = QoreAOTBinaryReader::readU16(ptr);
        uint16_t inst = QoreAOTBinaryReader::readU16(ptr);
        uint16_t nvalues = QoreAOTBinaryReader::readU16(ptr);
        if (block >= func.blocks.size() || inst >= func.blocks[block]->instructions.size()) {
            error = "an entry of the exit release table is beyond the instructions of the function";
            return false;
        }
        auto* create = qore_ir_inst_cast<QoreIRIteratorCreateInstruction*>(
            func.blocks[block]->instructions[inst].get());
        if (!create || create->restore_on_exception_exit != QoreIRExceptionExitRestore::BeforeHandlers) {
            error = "an entry of the exit release table is not an iterator that the frame's exit releases";
            return false;
        }
        if (!released.insert(create).second) {
            error = "the exit release table gives an iterator twice";
            return false;
        }
        if (!need(static_cast<size_t>(nvalues) * 4 + 2, "exit release", "values")) {
            return false;
        }
        create->exit_release_values.reserve(nvalues);
        for (uint16_t v = 0; v < nvalues; ++v) {
            create->exit_release_values.push_back(QoreIRValue(QoreAOTBinaryReader::readU32(ptr)));
        }
        uint16_t ntemps = QoreAOTBinaryReader::readU16(ptr);
        if (!nvalues && !ntemps) {
            error = "the exit release table gives an iterator with no values";
            return false;
        }
        if (!need(static_cast<size_t>(ntemps) * 4, "exit release", "temporaries")) {
            return false;
        }
        create->exit_release_temps.reserve(ntemps);
        for (uint16_t v = 0; v < ntemps; ++v) {
            create->exit_release_temps.push_back(QoreIRValue(QoreAOTBinaryReader::readU32(ptr)));
        }
    }
    // the releases of the exception cleanup of functional operators (see QORE_AOT_EXCEPTION_CLEANUP_RELEASE_VERSION,
    // qore#7975), which the reader requires: only a ReleaseOwnedTemp
    static_assert(QORE_AOT_EXCEPTION_CLEANUP_RELEASE_VERSION <= QORE_AOT_BINARY_MIN_VERSION,
        "the reader requires the exception cleanup releases of a serialized IR function");
    std::unordered_map<const QoreIRInstruction*, uint32_t> cleanup_releases;
    if (!readTable(cleanup_releases, "exception cleanup release")) {
        return false;
    }
    for (const auto& i : cleanup_releases) {
        if (i.first->opcode != QoreIROpcode::ReleaseOwnedTemp || i.second != 1) {
            error = "an entry of the exception cleanup release table is not a release of a temporary";
            return false;
        }
        const_cast<QoreIRInstruction*>(i.first)->exception_cleanup_release = true;
    }
    return true;
}

//! Sets the runtime locations of the instructions of IR deserialized from an image of a format before
//! QORE_AOT_STATEMENT_LOCATIONS_VERSION (QoreIRInstruction::stmt_loc)
/** The IR of such an image does not record the statements of its instructions: each instruction takes its own
    location, the location of the instruction before it in its block where both have the same lines, so that the
    runtime location is stored when the lines change (qore#6646)
*/
static void qore_ir_set_deserialized_statement_locations(QoreIRFunction& func) {
    for (auto& block : func.blocks) {
        const QoreProgramLocation* prev = nullptr;
        for (auto& inst : block->instructions) {
            const QoreProgramLocation* loc = inst->loc;
            if (!loc) {
                continue;
            }
            if (prev && prev->start_line == loc->start_line && prev->end_line == loc->end_line
                    && prev->getFile() == loc->getFile()) {
                inst->stmt_loc = prev;
            } else {
                inst->stmt_loc = loc;
                prev = loc;
            }
        }
    }
}

std::unique_ptr<QoreIRFunction> deserializeIRFunction(
        const QoreAOTBinaryReader& reader,
        const uint8_t*& ptr,
        const uint8_t* end,
        QoreProgram* pgm,
        const AOTExprReadFunc& readExpr,
        const std::unordered_map<std::string, LocalVar*>* enclosing_locals,
        std::string& error,
        LocalVar** parent_locals_arr,
        int num_parent_locals,
        std::vector<LocalVar*>* extended_closure_locals,
        bool use_parent_locals_for_all_slots,
        const std::vector<LocalVar*>* direct_body_locals,
        QoreProgram* local_owner_pgm,
        bool metadata_only,
        ExceptionSink* cancel_xsink,
        const std::vector<LocalVar*>* enclosing_body_locals,
        const std::unordered_map<uint32_t, LocalVar*>* container_slot_locals) {
    // the handler functions read in the IR of the function (#6087)
    QoreAOTSharedHandlerScope shared_handler_scope;
    // every read of the IR, also by the readers of its instructions and expressions, which read the IR inline, is
    // checked against its end (qore#6265)
    QoreAOTSectionBounds ir_bounds(ptr, end > ptr ? static_cast<uint32_t>(end - ptr) : 0);
    const uint8_t* func_start = ptr;
    auto remaining = [&ptr, end]() -> size_t {
        return end >= ptr ? static_cast<size_t>(end - ptr) : 0;
    };
    auto need = [&remaining, &error](size_t bytes, const char* field) -> bool {
        if (remaining() < bytes) {
            error = "truncated IR function while reading ";
            error += field ? field : "<unknown field>";
            error += ": need ";
            error += std::to_string(bytes);
            error += " byte(s), have ";
            error += std::to_string(remaining());
            return false;
        }
        return true;
    };
    size_t cancel_ordinal = 0;
    auto checkCancel = [&cancel_ordinal, cancel_xsink, &error]() -> bool {
        if (!cancel_xsink || ++cancel_ordinal % 100
                || !qore_check_cancel(cancel_xsink, "AOT lazy closure IR materialization")) {
            return false;
        }
        error = "lazy closure IR materialization was cancelled";
        return true;
    };

    // 1. Function header
    if (!need(4, "function name")) {
        return nullptr;
    }
    const char* func_name = reader.readStringRef(ptr);
    if (!need(4, "max_value_id")) {
        return nullptr;
    }
    uint32_t max_value_id = QoreAOTBinaryReader::readU32(ptr);
    if (!need(4, "max_local_slot_id")) {
        return nullptr;
    }
    uint32_t max_local_slot_id = QoreAOTBinaryReader::readU32(ptr);
    // the interpreter allocates its frames for the ids: an id that the IR cannot hold is refused (qore#6265)
    {
        size_t ir_size = end > func_start ? static_cast<size_t>(end - func_start) : 0;
        if (max_value_id >= UINT32_MAX || max_value_id > ir_size) {
            error = "invalid IR function maximum value id " + std::to_string(max_value_id);
            return nullptr;
        }
        if (max_local_slot_id >= UINT32_MAX || max_local_slot_id > ir_size) {
            error = "invalid IR function maximum local slot id " + std::to_string(max_local_slot_id);
            return nullptr;
        }
    }
    if (!need(4, "num_guards")) {
        return nullptr;
    }
    uint32_t num_guards = QoreAOTBinaryReader::readU32(ptr);
    if (!need(4, "return type")) {
        return nullptr;
    }
    const char* return_type_path = reader.readStringRef(ptr);
    // Phase C: Deserialize parent_slot_count for handler IR functions
    if (!need(4, "parent_slot_count")) {
        return nullptr;
    }
    uint32_t parent_slot_count = QoreAOTBinaryReader::readU32(ptr);
    if (!need(2, "block count")) {
        return nullptr;
    }
    uint16_t num_blocks = QoreAOTBinaryReader::readU16(ptr);
    if (!need(2, "local slot count")) {
        return nullptr;
    }
    uint16_t num_local_slots = QoreAOTBinaryReader::readU16(ptr);
    if (!need(2, "body local count")) {
        return nullptr;
    }
    uint16_t num_body_locals = QoreAOTBinaryReader::readU16(ptr);

    const char* display_func_name = func_name && *func_name ? func_name : "<unnamed>";
    if (!num_blocks) {
        error = "malformed IR function '";
        error += display_func_name;
        error += "': block count is zero";
        return nullptr;
    }
    bool has_local_decl_ordinal = (reader.getHeader().feature_flags & QORE_AOT_FEAT_LOCAL_DECL_ORDINAL) != 0;
    // from QORE_AOT_LOCAL_BINDING_VERSION, each slot record also names the variable it binds to
    const bool has_local_binding = reader.getHeader().version >= QORE_AOT_LOCAL_BINDING_VERSION;
    const size_t local_record_bytes = (has_local_decl_ordinal ? 16 : 12) + (has_local_binding ? 5 : 0);
    const size_t min_local_bytes = static_cast<size_t>(num_local_slots) * local_record_bytes;
    const size_t min_body_local_bytes = static_cast<size_t>(num_body_locals)
        * (((reader.getHeader().feature_flags & QORE_AOT_FEAT_BODY_LOCAL_SLOT) != 0) ? 12 : 8);
    const size_t min_block_bytes = static_cast<size_t>(num_blocks) * 7;
    if (min_local_bytes > remaining()
            || min_body_local_bytes > remaining() - std::min(min_local_bytes, remaining())
            || min_block_bytes > remaining() - std::min(min_local_bytes + min_body_local_bytes, remaining())) {
        error = "malformed IR function '";
        error += display_func_name;
        error += "': header counts exceed remaining payload";
        error += " (blocks=" + std::to_string(num_blocks);
        error += ", local_slots=" + std::to_string(num_local_slots);
        error += ", body_locals=" + std::to_string(num_body_locals);
        error += ", remaining=" + std::to_string(remaining());
        error += ")";
        return nullptr;
    }

    auto func = std::make_unique<QoreIRFunction>(func_name ? func_name : "");
    func->max_value_id = max_value_id;
    func->max_local_slot_id = max_local_slot_id;
    func->num_guards = num_guards;
    func->parent_slot_count = parent_slot_count;

    // Resolve return type
    if (return_type_path && *return_type_path) {
        std::string type_error;
        QoreAOTTypeResolver type_resolver(pgm);
        func->return_type_info = type_resolver.resolve(return_type_path, type_error);
    }
    QoreAOTTypeResolver local_type_resolver(pgm);

    // 2. Read local variable slot table and build name→LocalVar* map.
    //
    // The serialized slot table is authoritative for local identity.  Multiple
    // block-scoped locals can legitimately have the same name and type in one
    // function (for example two separate `string sql` declarations in if/else
    // branches).  Only locals supplied by the enclosing scope may be reused by
    // name; function-owned locals from the slot table must remain distinct by
    // slot ID.
    std::unordered_map<std::string, LocalVar*> local_map;
    std::unordered_set<LocalVar*> enclosing_local_set;
    if (enclosing_locals) {
        local_map = *enclosing_locals;
        for (const auto& i : *enclosing_locals) {
            if (checkCancel()) {
                return nullptr;
            }
            if (i.second) {
                enclosing_local_set.insert(i.second);
            }
        }
    }
    std::unordered_map<std::string, std::vector<LocalVar*>> created_slot_locals;
    auto makeLocalKey = [](const char* lname, const char* ltype) -> std::string {
        std::string key(lname ? lname : "");
        if (ltype && *ltype) {
            key += '\x1f';
            key += ltype;
        }
        return key;
    };
    auto rememberCreatedSlotLocal = [&created_slot_locals, &makeLocalKey](
            const char* lname, const char* ltype, LocalVar* lv) {
        if (!lv || !lname || !*lname) {
            return;
        }
        created_slot_locals[makeLocalKey(lname, ltype)].push_back(lv);
        created_slot_locals[lname].push_back(lv);
    };
    auto findEnclosingLocal = [&local_map, &enclosing_local_set, &makeLocalKey, &local_type_resolver](
            const char* lname, const char* ltype) -> LocalVar* {
        if (!lname || !*lname) {
            return nullptr;
        }
        if (ltype && *ltype) {
            auto cit = local_map.find(makeLocalKey(lname, ltype));
            if (cit != local_map.end() && enclosing_local_set.count(cit->second)) {
                return cit->second;
            }
            auto it = local_map.find(lname);
            if (it != local_map.end() && enclosing_local_set.count(it->second)) {
                if (aotLocalTypeMatches(it->second, ltype, &local_type_resolver)) {
                    return it->second;
                }
                if (aotLocalTypeKnownMismatch(it->second, ltype, &local_type_resolver)) {
                    return nullptr;
                }
                // Reference parameters are serialized as their lvalue slot type
                // (for example auto) while the signature local keeps the declared
                // reference type. Other source-stripped type paths can also fail
                // equality checks despite referring to the same source local.
                // Reuse only after excluding a provable concrete type mismatch.
                return it->second;
            }
            return nullptr;
        }
        auto it = local_map.find(lname);
        return it != local_map.end() && enclosing_local_set.count(it->second)
            ? it->second : nullptr;
    };
    auto createLocal = [pgm, local_owner_pgm](const char* lname, const char* ltype) -> LocalVar* {
        if (!pgm) {
            printd(5, "AOT IR deser: local '%s' not found in enclosing scope and no pgm\n", lname);
            return nullptr;
        }
        std::string type_error;
        QoreAOTTypeResolver type_resolver(pgm);
        // a type that names the type parameters of a generic function (qore#5885)
        const QoreTypeInfo* ti = (ltype && *ltype)
            ? type_resolver.resolveForSignature(ltype, type_error, qore_aot_get_type_param_owner()) : nullptr;
        qore_program_private* pp = qore_program_private::get(
            *(local_owner_pgm ? local_owner_pgm : pgm));
        return pp->createLocalVar(lname, ti);
    };
    for (int i = 0; i < num_local_slots; ++i) {
        if (checkCancel()) {
            return nullptr;
        }
        if (!need(local_record_bytes, "local slot table entry")) {
            return nullptr;
        }
        const char* lname = reader.readStringRef(ptr);
        const char* ltype = reader.readStringRef(ptr);
        uint32_t slot_id = QoreAOTBinaryReader::readU32(ptr);
        uint32_t body_ordinal = has_local_decl_ordinal
            ? QoreAOTBinaryReader::readU32(ptr) : UINT32_MAX;
        AOTIRLocalBinding binding = AOTIRLocalBinding::NONE;
        uint32_t binding_index = UINT32_MAX;
        if (has_local_binding) {
            binding = static_cast<AOTIRLocalBinding>(QoreAOTBinaryReader::readU8(ptr));
            binding_index = QoreAOTBinaryReader::readU32(ptr);
        }
        // the frames and the closure locals are allocated for the maximum local slot id (qore#6265)
        if (slot_id > max_local_slot_id) {
            error = "malformed IR function '";
            error += display_func_name;
            error += "': local slot " + std::to_string(slot_id) + " is beyond the maximum local slot id "
                + std::to_string(max_local_slot_id);
            return nullptr;
        }

        if (!lname || !*lname) {
            continue;
        }

        if (use_parent_locals_for_all_slots) {
            if (!parent_locals_arr || num_parent_locals <= 0) {
                error = "malformed IR function '";
                error += display_func_name;
                error += "': local slot table entry ";
                error += std::to_string(i);
                error += " ('";
                error += lname;
                error += "') requires parent local slots but none are available";
                return nullptr;
            }
            if (slot_id >= static_cast<uint32_t>(num_parent_locals) || !parent_locals_arr[slot_id]) {
                error = "malformed IR function '";
                error += display_func_name;
                error += "': local slot table entry ";
                error += std::to_string(i);
                error += " ('";
                error += lname;
                if (ltype && *ltype) {
                    error += "' type '";
                    error += ltype;
                }
                error += "') has slot id ";
                error += std::to_string(slot_id);
                error += " outside parent local slot count ";
                error += std::to_string(num_parent_locals);
                error += "; debug/source-stripped IR must round-trip exact AOT local slots";
                return nullptr;
            }
            LocalVar* parent_lv = parent_locals_arr[slot_id];
            func->local_var_slots[parent_lv] = slot_id;
            local_map[lname] = parent_lv;
            if (ltype && *ltype) {
                local_map[makeLocalKey(lname, ltype)] = parent_lv;
            }
            enclosing_local_set.insert(parent_lv);
            continue;
        }

        // binds this slot to a variable owned by the enclosing scope
        auto bindParentLocal = [&](LocalVar* parent_lv) {
            func->local_var_slots[parent_lv] = slot_id;
            local_map[lname] = parent_lv;
            if (ltype && *ltype) {
                local_map[makeLocalKey(lname, ltype)] = parent_lv;
            }
            enclosing_local_set.insert(parent_lv);
        };

        // A nested handler's parent slots (slot_id < parent_slot_count) are the slots of the IR function that
        // contains it, with the same slot ids; the containing function has already resolved them.
        if (container_slot_locals && slot_id < parent_slot_count) {
            auto cit = container_slot_locals->find(slot_id);
            if (cit != container_slot_locals->end() && cit->second) {
                bindParentLocal(cit->second);
                continue;
            }
        }

        // For handler parent slots (slot_id < parent_slot_count), use direct
        // slot-indexed access to the parent locals array to avoid name-collision
        // ambiguity when the parent function has same-named variables.  Full
        // source-stripped debug IR is serialized against the enclosing AOT
        // context's complete local slot table, so allow the same direct mapping
        // for every slot on that path.  A nested handler's parent slots are not
        // the AOT context's slots (see above).
        if (parent_locals_arr && !container_slot_locals
                && (use_parent_locals_for_all_slots || slot_id < parent_slot_count)
                && num_parent_locals > 0
                && slot_id < static_cast<uint32_t>(num_parent_locals)
                && parent_locals_arr[slot_id]) {
            bindParentLocal(parent_locals_arr[slot_id]);
            continue;
        }

        // The variable the writer identified for this slot (QORE_AOT_LOCAL_BINDING_VERSION).  Each binding is
        // checked against the slot's name and type, so a table that does not match falls back to the lookups
        // below rather than binding a different variable.
        if (binding != AOTIRLocalBinding::NONE) {
            LocalVar* bound_lv = nullptr;
            switch (binding) {
                case AOTIRLocalBinding::ENCLOSING_SLOT:
                    if (parent_locals_arr && binding_index < static_cast<uint32_t>(std::max(num_parent_locals, 0))) {
                        bound_lv = parent_locals_arr[binding_index];
                    }
                    break;
                case AOTIRLocalBinding::ENCLOSING_BODY_LOCAL:
                    if (enclosing_body_locals && binding_index < enclosing_body_locals->size()) {
                        bound_lv = (*enclosing_body_locals)[binding_index];
                    }
                    break;
                case AOTIRLocalBinding::TOP_LEVEL:
                    bound_lv = findAOTTopLevelLocal(pgm, binding_index, lname, ltype, &local_type_resolver);
                    break;
                default:
                    break;
            }
            if (bound_lv && bound_lv->getName() && !strcmp(bound_lv->getName(), lname)
                    && !aotLocalTypeKnownMismatch(bound_lv, ltype, &local_type_resolver)) {
                bindParentLocal(bound_lv);
                continue;
            }
        }

        // A declaration ordinal proves that this slot belongs to the current
        // function.  Resolve it before the enclosing-name lookup so a closure
        // body local cannot alias a same-named, same-typed parent local.
        if (body_ordinal != UINT32_MAX) {
            LocalVar* body_lv = nullptr;
            if (direct_body_locals
                    && body_ordinal < static_cast<uint32_t>(direct_body_locals->size())) {
                LocalVar* direct_lv = (*direct_body_locals)[body_ordinal];
                if (direct_lv && direct_lv->getName()
                        && strcmp(direct_lv->getName(), lname) == 0
                        && aotLocalTypeMatches(direct_lv, ltype, &local_type_resolver)) {
                    body_lv = direct_lv;
                }
            }
            if (!body_lv) {
                body_lv = createLocal(lname, ltype);
            }
            if (!body_lv) {
                error = "cannot reconstruct body local '";
                error += lname;
                error += "' in IR function '";
                error += display_func_name;
                error += "'";
                return nullptr;
            }
            func->local_var_slots[body_lv] = slot_id;
            local_map.emplace(lname, body_lv);
            if (ltype && *ltype) {
                local_map.emplace(makeLocalKey(lname, ltype), body_lv);
            }
            rememberCreatedSlotLocal(lname, ltype, body_lv);
            continue;
        }

        if (LocalVar* enclosing_lv = findEnclosingLocal(lname, ltype)) {
            func->local_var_slots[enclosing_lv] = slot_id;
            continue;
        }

        // Create a new local variable (handler-specific local not in enclosing scope)
        if (LocalVar* lv = createLocal(lname, ltype)) {
            func->local_var_slots[lv] = slot_id;
            local_map.emplace(lname, lv);
            if (ltype && *ltype) {
                local_map.emplace(makeLocalKey(lname, ltype), lv);
            }
            rememberCreatedSlotLocal(lname, ltype, lv);
        }
    }

    // the handler-own local slots (QORE_AOT_HANDLER_OWN_LOCALS_VERSION): the locals that a handler declares itself
    // (closure-bound ones; since #6002 all of them), which restoreHandlerPreInstantiatedLocals() does not mark
    // pre-instantiated
    if (reader.getHeader().version >= QORE_AOT_HANDLER_OWN_LOCALS_VERSION) {
        if (!need(4, "handler-own local slot count")) {
            return nullptr;
        }
        uint32_t num_own_slots = QoreAOTBinaryReader::readU32(ptr);
        if (num_own_slots > remaining() / 4) {
            error = "malformed IR function '";
            error += display_func_name;
            error += "': handler-own local slot count " + std::to_string(num_own_slots)
                + " exceeds remaining payload";
            return nullptr;
        }
        std::unordered_map<uint32_t, const LocalVar*> slot_locals;
        if (num_own_slots) {
            for (const auto& [lv, slot_id] : func->local_var_slots) {
                slot_locals.emplace(slot_id, lv);
            }
        }
        for (uint32_t i = 0; i < num_own_slots; ++i) {
            uint32_t slot_id = QoreAOTBinaryReader::readU32(ptr);
            auto it = slot_locals.find(slot_id);
            if (slot_id >= parent_slot_count || it == slot_locals.end()) {
                error = "malformed IR function '";
                error += display_func_name;
                error += "': handler-own local slot " + std::to_string(slot_id)
                    + " is not a parent slot with a local";
                return nullptr;
            }
            func->handler_own_locals.insert(it->second);
        }
        func->handler_own_locals_known = true;
    }

    if (extended_closure_locals) {
        for (const auto& i : func->local_var_slots) {
            if (checkCancel()) {
                return nullptr;
            }
            if (extended_closure_locals->size() <= i.second) {
                extended_closure_locals->resize(i.second + 1, nullptr);
            }
            (*extended_closure_locals)[i.second] = const_cast<LocalVar*>(i.first);
        }
    }

    std::unordered_map<uint32_t, LocalVar*> body_slot_to_local;
    for (auto& [lv, sid] : func->local_var_slots) {
        if (checkCancel()) {
            return nullptr;
        }
        body_slot_to_local[sid] = const_cast<LocalVar*>(lv);
    }

    // 3. Read body locals
    for (int i = 0; i < num_body_locals; ++i) {
        if (checkCancel()) {
            return nullptr;
        }
        const char* blname = reader.readStringRef(ptr);
        const char* bltype = reader.readStringRef(ptr);
        uint32_t bl_slot_id = UINT32_MAX;
        if ((reader.getHeader().feature_flags & QORE_AOT_FEAT_BODY_LOCAL_SLOT) != 0) {
            bl_slot_id = QoreAOTBinaryReader::readU32(ptr);
        }

        if (blname && *blname) {
            LocalVar* lv = nullptr;
            if (direct_body_locals && i < static_cast<int>(direct_body_locals->size())) {
                lv = (*direct_body_locals)[i];
            }
            if (!lv && bl_slot_id != UINT32_MAX) {
                auto slot_it = body_slot_to_local.find(bl_slot_id);
                if (slot_it != body_slot_to_local.end()) {
                    lv = slot_it->second;
                }
            }
            if (!lv) {
                auto key = makeLocalKey(blname, bltype);
                auto cit = created_slot_locals.find(key);
                if (cit == created_slot_locals.end() || cit->second.empty()) {
                    cit = created_slot_locals.find(blname);
                }
                if (cit != created_slot_locals.end() && !cit->second.empty()) {
                    lv = cit->second.front();
                    cit->second.erase(cit->second.begin());
                } else if (LocalVar* enclosing_lv = findEnclosingLocal(blname, bltype)) {
                    lv = enclosing_lv;
                } else {
                    auto it = local_map.find(blname);
                    if (it != local_map.end()) {
                        lv = it->second;
                    }
                }
            }
            if (lv) {
                func->all_body_locals.push_back(lv);
            }
        }
    }

    // 4. Build slot_id -> LocalVar* map for slot-indexed instruction resolution.
    // This avoids name-collision ambiguity when the enclosing function has
    // multiple variables with the same name in different scopes.
    std::unordered_map<uint32_t, LocalVar*> slot_to_local;
    for (auto& [lv, sid] : func->local_var_slots) {
        if (checkCancel()) {
            return nullptr;
        }
        slot_to_local[sid] = const_cast<LocalVar*>(lv);
    }

    // 4b. For handler/closure IR expressions: always delegate to the caller's
    // readExpr, which routes through the enclosing (parent) AOT context.
    //
    // The writer side (classifyAndWriteExpr + its EXPR_TREE fallback) resolves
    // local/global variable references against the PARENT function's
    // parent_locals / parent_globals identity vectors (see QoreAOTBinary.cpp —
    // LOCAL_VARREF writes `parent_locals` index as a string, GLOBAL_VARREF
    // writes `parent_globals` index, EXPR_TREE blobs seed their temp_slots
    // from parent_locals). All slot references in this function's serialized
    // expression fields therefore live in the PARENT's AOT slot space.
    //
    // Using a locals array built from this function's own IR slot ids would
    // mis-index those references — so we keep `effectiveReadExpr = &readExpr`
    // and rely on the caller (typically the handler-specific readExprCb in
    // buildContextFromSlotMap) to resolve through the parent ctx.
    const AOTExprReadFunc* effectiveReadExpr = &readExpr;

    if (metadata_only) {
        ptr = end;
        return func;
    }

    // 5. Pre-create all blocks (needed for forward references)
    func->blocks.reserve(num_blocks);
    for (int i = 0; i < num_blocks; ++i) {
        if (checkCancel()) {
            return nullptr;
        }
        func->blocks.push_back(std::make_unique<QoreIRBasicBlock>(""));
    }

    // 6. Read blocks and instructions, with the statement location table of the function
    // (QORE_AOT_STATEMENT_LOCATIONS_VERSION): the IR functions read in its instructions have tables of their own
    const bool has_stmt_locs = reader.getHeader().version >= QORE_AOT_STATEMENT_LOCATIONS_VERSION;
    QoreAOTStmtLocReadTable stmt_locs;
    // the trace setting is copied (a concurrent change to the environment could free the string getenv() returns);
    // with QORE_DISABLE_AOT_IR_TRACE_CACHE, it is read again for each instruction
    const bool disable_trace_cache = q_env_is_set("QORE_DISABLE_AOT_IR_TRACE_CACHE");
    const QoreEnvironmentValue cached_trace_holder("QORE_AOT_TRACE_IR_DESER");
    const char* cached_trace = disable_trace_cache ? nullptr : cached_trace_holder.c_str();
    for (int i = 0; i < num_blocks; ++i) {
        if (checkCancel()) {
            return nullptr;
        }
        const char* block_name = reader.readStringRef(ptr);
        // bit 0: is_loop_header; bits 1-3: loop_cancel; bit 4 (from format version QORE_AOT_DEBUG_FLOW_VERSION):
        // debug_flow (see serializeIRFunction())
        uint8_t block_flags = QoreAOTBinaryReader::readU8(ptr);
        const bool debug_flow_flags = reader.getHeader().version >= QORE_AOT_DEBUG_FLOW_VERSION;
        uint8_t loop_cancel = static_cast<uint8_t>(debug_flow_flags ? (block_flags >> 1) & 0x7 : block_flags >> 1);
        if (debug_flow_flags && (block_flags & ~0x1f)) {
            error = "invalid flags " + std::to_string(block_flags) + " of block " + std::to_string(i)
                + " of function " + func->name;
            return nullptr;
        }
        if (loop_cancel > QORE_IR_LOOP_CANCEL_MAX) {
            error = "invalid loop cancellation kind " + std::to_string(loop_cancel) + " in block "
                + std::to_string(i) + " of function " + func->name;
            return nullptr;
        }
        uint16_t num_insts = QoreAOTBinaryReader::readU16(ptr);

        func->blocks[i]->name = block_name ? block_name : "";
        func->blocks[i]->is_loop_header = (block_flags & 1) != 0;
        func->blocks[i]->loop_cancel = static_cast<QoreIRLoopCancel>(loop_cancel);
        func->blocks[i]->debug_flow = debug_flow_flags && (block_flags & 0x10);

        for (int j = 0; j < num_insts; ++j) {
            if (checkCancel()) {
                return nullptr;
            }
            const uint8_t* inst_start = ptr;
            std::optional<QoreEnvironmentValue> live_trace;
            if (const char* trace = disable_trace_cache
                    ? live_trace.emplace("QORE_AOT_TRACE_IR_DESER").c_str() : cached_trace) {
                bool match = !*trace || (func->name.find(trace) != std::string::npos);
                if (match && ptr + 3 <= end) {
                    uint16_t peek_opcode = static_cast<uint16_t>(ptr[0] | (static_cast<uint16_t>(ptr[1]) << 8));
                    uint8_t peek_group = ptr[2];
                    const OpcodeInfo* oi = getOpcodeInfo(peek_opcode);
                    const auto* gi = getAOTInstGroupInfo(peek_group);
                    fprintf(stderr,
                        "[aot-ir-deser] func=%s block=%d inst=%d off=%zu meta_off=%zd opcode=%s(%u) group=%s(%u)\n",
                        func->name.c_str(), i, j, static_cast<size_t>(inst_start - func_start),
                        reader.getDataOffset(inst_start) == SIZE_MAX
                            ? static_cast<ssize_t>(-1) : static_cast<ssize_t>(reader.getDataOffset(inst_start)),
                        oi && oi->name ? oi->name : "<unknown>", peek_opcode,
                        gi && gi->name ? gi->name : "<unknown>", peek_group);
                }
            }
            auto inst = deserializeIRInstruction(reader, ptr, end, func->blocks, local_map,
                func.get(), &slot_to_local, *effectiveReadExpr, pgm, local_owner_pgm, error,
                parent_locals_arr, num_parent_locals, enclosing_body_locals,
                has_stmt_locs ? &stmt_locs : nullptr);
            if (!inst) {
                error = "failed to deserialize instruction " + std::to_string(j)
                    + " in block " + std::to_string(i)
                    + " at offset " + std::to_string(static_cast<size_t>(inst_start - func_start))
                    + ": " + error;
                return nullptr;
            }
            // the interpreter indexes its frame by the value ids of the instruction; its frame holds the values up to
            // the maximum value id, or 128 values if the IR gives none (QoreIRInterpreter) (qore#6265)
            {
                uint32_t max_id = func->max_value_id ? func->max_value_id : 127;
                bool ids_ok = !inst->result.isValid() || inst->result.id <= max_id;
                for (const QoreIRValue& op : inst->operands) {
                    if (op.isValid() && op.id > max_id) {
                        ids_ok = false;
                        break;
                    }
                }
                if (!ids_ok) {
                    error = "instruction " + std::to_string(j) + " in block " + std::to_string(i)
                        + " has a value id beyond the maximum value id " + std::to_string(max_id);
                    return nullptr;
                }
            }
            if (const char* trace = disable_trace_cache
                    ? live_trace.emplace("QORE_AOT_TRACE_IR_DESER").c_str() : cached_trace) {
                bool match = !*trace || (func->name.find(trace) != std::string::npos);
                if (match) {
                    fprintf(stderr,
                        "[aot-ir-deser] func=%s block=%d inst=%d consumed=%zu next_off=%zu\n",
                        func->name.c_str(), i, j, static_cast<size_t>(ptr - inst_start),
                        static_cast<size_t>(ptr - func_start));
                }
            }
            func->blocks[i]->instructions.push_back(std::move(inst));
        }
    }

    // the catch-exit depths and catch-cleanup results of the function (qore#6733); a module of an earlier format has
    // none
    if (reader.getHeader().version >= QORE_AOT_CATCH_TABLES_VERSION
            && !qore_aot_read_ir_catch_tables(ptr, end, *func, error)) {
        error = "malformed IR function '" + func->name + "': " + error;
        return nullptr;
    }

    if (reader.getHeader().version >= QORE_AOT_LOCAL_UNWIND_LOCATIONS_VERSION) {
        if (!need(2, "local unwind location count")) {
            return nullptr;
        }
        uint16_t count = QoreAOTBinaryReader::readU16(ptr);
        if (count > slot_to_local.size()) {
            error = "malformed IR: local unwind location count exceeds the local slot table";
            return nullptr;
        }
        uint32_t previous = 0;
        for (unsigned i = 0; i < count; ++i) {
            if (checkCancel() || !need(5, "local unwind slot and location tag")) {
                return nullptr;
            }
            uint32_t slot = QoreAOTBinaryReader::readU32(ptr);
            auto lv = slot_to_local.find(slot);
            if (slot > func->max_local_slot_id || lv == slot_to_local.end() || (i && slot <= previous)) {
                error = "malformed IR: unknown or unordered local unwind slot " + std::to_string(slot);
                return nullptr;
            }
            if (!qore_aot_read_stmt_loc(reader, ptr, pgm, func.get(), stmt_locs, nullptr, nullptr, error)) {
                return nullptr;
            }
            func->local_unwind_locations.emplace(lv->second, stmt_locs.prev);
            previous = slot;
        }
    }

    // a read past the end of the IR gave 0: the function is not used (qore#6265)
    if (ir_bounds.overrun()) {
        error = "truncated IR function";
        return nullptr;
    }
    // the interpreter indexes its frame with the value ids of the IR (qore#6451)
    if (!qore_aot_check_ir_value_ids(*func, error)) {
        error = "malformed IR function '" + func->name + "': " + error;
        return nullptr;
    }
    // the control flow and the SSA form that the interpreter and the JIT take from the IR without a check (qore#6468)
    if (!QoreIRVerifier::verifyModuleIR(*func, error)) {
        error = "AOT IR verification failed in '" + func->name + "': " + error;
        return nullptr;
    }
    if (!has_stmt_locs) {
        qore_ir_set_deserialized_statement_locations(*func);
    }
    return func;
}

std::unique_ptr<QoreIRFunction> qore_aot_materialize_lazy_closure_ir(
        const QoreAOTLazyClosureIR& lazy_ir, UserVariantBase* uvb,
        ExceptionSink* /* xsink: building the IR raises no exception */, std::string& error) {
    if (!lazy_ir.metadata || !lazy_ir.pgm || !uvb) {
        error = "incomplete lazy closure metadata";
        return nullptr;
    }
    auto* closure_variant = dynamic_cast<UserClosureVariant*>(uvb);
    if (!closure_variant) {
        error = "lazy closure IR is attached to a non-closure variant";
        return nullptr;
    }
    // the IR is built when the closure is first called, out of the context build that names the type parameters of
    // the generic function that the closure is in (qore#5885)
    QoreAOTTypeParamOwnerHelper type_param_owner_helper(uvb->getUserSignature()
        ? uvb->getUserSignature()->getTypeParamOwner() : nullptr);

    std::string open_error;
    const QoreAOTBinaryReader* retained_reader = lazy_ir.metadata->getReader(open_error);
    if (!retained_reader) {
        error = "metadata open failed: " + open_error;
        return nullptr;
    }
    const QoreAOTBinaryReader& reader = *retained_reader;
    const QoreAOTSectionHeader* sec = reader.findSection(QoreAOTSectionType::SLOT_MAPS);
    const uint8_t* section_data = sec ? reader.getSectionData(*sec) : nullptr;
    if (!sec || !section_data) {
        error = "metadata has no valid SLOT_MAPS section";
        return nullptr;
    }
    if (lazy_ir.ir_offset > sec->size || lazy_ir.ir_size > sec->size - lazy_ir.ir_offset) {
        error = "serialized closure IR range exceeds SLOT_MAPS section";
        return nullptr;
    }

    std::vector<LocalVar*> closure_locals;
    auto read_expr = [&lazy_ir, &closure_locals](
            const QoreAOTBinaryReader& rdr, const uint8_t*& ptr,
            const uint8_t* end, std::string& expr_error) -> QoreValue {
        LocalVar** locals = closure_locals.empty() ? nullptr : closure_locals.data();
        Var** globals = lazy_ir.globals.empty()
            ? nullptr : const_cast<Var**>(lazy_ir.globals.data());
        return readOneTopLevelIRExpr(rdr, ptr, end, expr_error, lazy_ir.pgm,
            locals, static_cast<int>(closure_locals.size()),
            globals, static_cast<int>(lazy_ir.globals.size()), lazy_ir.local_owner_pgm);
    };

    const uint8_t* ptr = section_data + lazy_ir.ir_offset;
    const uint8_t* end = ptr + lazy_ir.ir_size;
    LocalVar** parent_locals = lazy_ir.parent_locals.empty()
        ? nullptr : const_cast<LocalVar**>(lazy_ir.parent_locals.data());
    const unsigned refusals = qore_get_type_stack_refusals();
    // The IR is built on the closure's first call, which can come from any code the closure was passed to; the
    // variants resolved while building it are checked against the closure's own parse options, as the parser checks
    // them for the same source, never against those of the caller (#5556)
    LoadTimeParseOptionsHelper closure_poh(uvb->getParseOptions(lazy_ir.pgm->getParseOptions()));
    auto ir = deserializeIRFunction(reader, ptr, end, lazy_ir.pgm,
        read_expr, &lazy_ir.enclosing_locals, error,
        parent_locals, static_cast<int>(lazy_ir.parent_locals.size()),
        // no cancellation sink: the call of the closure is no cancellation point in the AST interpreter, and the
        // IR is bounded by the closure's code (issue #5641)
        &closure_locals, false, &lazy_ir.body_locals, lazy_ir.local_owner_pgm,
        false, nullptr);
    qore_aot_check_stack_refusals(ir, refusals, error);
    if (!ir) {
        return nullptr;
    }

    UserSignature* sig = uvb->getUserSignature();
    for (unsigned p = 0; p < sig->numParams(); ++p) {
        if (sig->lv[p]) {
            ir->param_local_vars[static_cast<int>(p)] = sig->lv[p];
        }
    }

    makeRuntimeDeserializedClosureIRNameUnique(*ir, closure_variant);
    ir->computeSlotIdsAndEmbed();
    return ir;
}

QoreAOTContext* qore_aot_materialize_lazy_function_context(
        const QoreAOTLazyFunctionIR& lazy_ir, uint32_t entry_index, UserVariantBase* uvb,
        ExceptionSink* xsink, std::string& error) {
    if (!lazy_ir.metadata || !lazy_ir.pgm || !uvb || entry_index >= lazy_ir.entries.size()) {
        error = "incomplete lazy function metadata";
        return nullptr;
    }
    const QoreAOTLazyFunctionIR::Entry& lazy_entry = lazy_ir.entries[entry_index];
    const char* expected_name = lazy_entry.aot_func
        ? lazy_entry.aot_func->name : lazy_entry.source_name.c_str();

    std::string open_error;
    const QoreAOTBinaryReader* retained_reader = lazy_ir.metadata->getReader(open_error);
    if (!retained_reader) {
        error = "metadata open failed: " + open_error;
        return nullptr;
    }
    const QoreAOTBinaryReader& reader = *retained_reader;
    const QoreAOTSectionHeader* sec = reader.findSection(QoreAOTSectionType::SLOT_MAPS);
    const uint8_t* section_data = sec ? reader.getSectionData(*sec) : nullptr;
    if (!sec || !section_data) {
        error = "metadata has no valid SLOT_MAPS section";
        return nullptr;
    }
    if (lazy_entry.slot_entry_offset > sec->size
            || sec->size - lazy_entry.slot_entry_offset < sizeof(uint32_t)) {
        error = "serialized function slot entry exceeds SLOT_MAPS section";
        return nullptr;
    }

    const uint8_t* entry_start = section_data + lazy_entry.slot_entry_offset;
    const uint8_t* ptr = entry_start;
    uint32_t entry_size = QoreAOTBinaryReader::readU32(ptr);
    if (entry_size > static_cast<uint32_t>(sec->size - lazy_entry.slot_entry_offset - sizeof(uint32_t))) {
        error = "serialized function slot entry size exceeds SLOT_MAPS section";
        return nullptr;
    }
    const uint8_t* entry_end = ptr + entry_size;
    // name_ref + six slot counts + unsupported/lvalue-path bytes, and the u32 count of LValuePath instructions from
    // QORE_AOT_SHARED_HANDLER_VERSION (#6127)
    if (entry_size < sizeof(uint32_t) + 6 * sizeof(uint16_t) + 2
            + (reader.getHeader().version >= QORE_AOT_SHARED_HANDLER_VERSION ? sizeof(uint32_t) : 0)) {
        error = "serialized function slot entry has a truncated header";
        return nullptr;
    }

    const uint8_t* counts = ptr;
    const char* serialized_name = reader.readStringRef(counts);
    uint16_t num_locals = QoreAOTBinaryReader::readU16(counts);
    uint16_t num_globals = QoreAOTBinaryReader::readU16(counts);
    uint16_t num_exprs = QoreAOTBinaryReader::readU16(counts);
    uint16_t num_stmts = QoreAOTBinaryReader::readU16(counts);
    uint16_t num_regex_cases = QoreAOTBinaryReader::readU16(counts);
    (void)QoreAOTBinaryReader::readU16(counts);  // body-local count
    if (!serialized_name || !expected_name || strcmp(expected_name, serialized_name)) {
        error = "serialized function slot entry name does not match its binding";
        return nullptr;
    }

    QoreAOTFunc aot_func = lazy_entry.aot_func
        ? *lazy_entry.aot_func
        : QoreAOTFunc{serialized_name, nullptr, num_locals, num_globals,
            num_exprs, num_stmts, num_regex_cases};

    ExceptionSink local_xsink;
    ExceptionSink* build_xsink = xsink ? xsink : &local_xsink;
    std::lock_guard<QoreForkSafeMutex> resolution_lock(lazy_ir.resolution_mutex);
    QoreAOTLazyFunctionIR::Resolution& resolution = lazy_ir.getResolution();
    const bool use_resolution_cache = !q_env_is_set("QORE_DISABLE_AOT_RESOLUTION_CACHE");
    AOTSlotResolutionCacheScope resolution_cache_scope(
        use_resolution_cache ? &resolution.cache : nullptr);
    // A first runtime call is a namespace reader, even though it builds private slot metadata.
    // Taking parse ownership here deadlocks against a module initializer waiting for this call.
    // The resolution mutex protects the shared resolver, and the Program's metadata lock protects
    // its local/string/location arenas; neither requires serializing arbitrary module execution.
    ProgramRuntimeParseAccessHelper pch(build_xsink, lazy_ir.pgm);
    if (*build_xsink) {
        if (!xsink) {
            local_xsink.clear();
        }
        error = "could not access the function's Program";
        return nullptr;
    }
    qore_root_ns_private::RuntimeNamespaceReadLocker rnl(qore_root_ns_private::get(*lazy_ir.pgm->getRootNS()));
#ifdef DEBUG
    qore_dbg_prepare_point("aot_context");
#endif
    // The context is built on the function's first call, in the caller's context; the variants resolved while
    // building it are checked against the function's own parse options, as the parser checks them for the same
    // source, never against those of the caller (#5556)
    LoadTimeParseOptionsHelper function_poh(uvb->getParseOptions(lazy_ir.pgm->getParseOptions()));
    std::string build_error;
    QoreAOTContext* ctx = buildContextFromSlotMap(reader, ptr, entry_end,
        uvb, lazy_ir.pgm, aot_func, serialized_name, entry_end, &resolution.type_resolver,
        &build_error, lazy_ir.metadata, section_data, lazy_entry.class_ctx,
        nullptr, nullptr, lazy_ir.local_owner_pgm ? lazy_ir.local_owner_pgm : lazy_ir.pgm);
    if (!ctx) {
        error = build_error.empty() ? "could not reconstruct the AOT slot context" : build_error;
        return nullptr;
    }
    if (lazy_entry.aot_func && q_env_is_set("QORE_AOT_LAZY_CONTEXT_TRACE")) {
        fprintf(stderr, "[aot-lazy-context] materialized %s\n", serialized_name);
    }
    return ctx;
}

std::unique_ptr<QoreIRFunction> qore_aot_materialize_lazy_function_ir(
        const QoreAOTLazyFunctionIR& lazy_ir, uint32_t entry_index, UserVariantBase* uvb,
        ExceptionSink* xsink, QoreAOTContext*& context, std::string& error) {
    context = qore_aot_materialize_lazy_function_context(
        lazy_ir, entry_index, uvb, xsink, error);
    if (!context) {
        return nullptr;
    }

    const QoreAOTLazyFunctionIR::Entry& lazy_entry = lazy_ir.entries[entry_index];
    const char* name = lazy_entry.aot_func
        ? lazy_entry.aot_func->name : lazy_entry.source_name.c_str();
    // the types of the IR can name the type parameters of the function (qore#5885)
    QoreAOTTypeParamOwnerHelper type_param_owner_helper(uvb && uvb->getUserSignature()
        ? uvb->getUserSignature()->getTypeParamOwner() : nullptr);
    std::unique_ptr<QoreIRFunction> ir = context->materializeDebugIR(name, error);
    if (!ir) {
        QoreAOTContext::release(context);
        context = nullptr;
        return nullptr;
    }
    return ir;
}

bool QoreAOTBinaryDeserializer::installSourceParseIRFallbacks(std::string& error) {
    if (!has_slot_map_section || slot_variant_bindings.empty()) {
        return true;
    }
    const QoreAOTSectionHeader* sec = reader.findSection(QoreAOTSectionType::SLOT_MAPS);
    const uint8_t* section_data = sec ? reader.getSectionData(*sec) : nullptr;
    if (!sec || !section_data || sec->size < sizeof(uint32_t)) {
        error = "invalid SLOT_MAPS section while installing source-parse IR fallbacks";
        return false;
    }
    if (!reader.getInputData() || !reader.getInputSize()) {
        error = "AOT input metadata is unavailable while installing source-parse IR fallbacks";
        return false;
    }

    auto metadata = std::make_shared<QoreAOTDebugMetadata>(
        reader, reader.getInputData(), reader.getInputSize());
    const uint8_t* ptr = section_data;
    const uint8_t* end = section_data + sec->size;
    uint32_t count = QoreAOTBinaryReader::readU32(ptr);
    for (uint32_t i = 0; i < count; ++i) {
        if (i && !(i % 100)
                && qore_check_cancel(nullptr, "AOT source-parse IR fallback installation")) {
            error = "operation cancelled during AOT source-parse IR fallback installation";
            return false;
        }
        if (end - ptr < static_cast<ptrdiff_t>(sizeof(uint32_t))) {
            error = "truncated SLOT_MAPS entry size while installing source-parse IR fallbacks";
            return false;
        }
        const uint8_t* entry_start = ptr;
        uint32_t entry_size = QoreAOTBinaryReader::readU32(ptr);
        if (entry_size > static_cast<uint32_t>(end - ptr)) {
            error = "SLOT_MAPS entry exceeds its section while installing source-parse IR fallbacks";
            return false;
        }
        const uint8_t* entry_end = ptr + entry_size;
        if (entry_size < sizeof(uint32_t)) {
            error = "SLOT_MAPS entry has no function name while installing source-parse IR fallbacks";
            return false;
        }
        const char* name = reader.readStringRef(ptr);
        ptr = entry_end;
        if (!name || !*name || !strcmp(name, "_toplevel")
                || isAOTInitFunctionName(name)
                || !strncmp(name, "__aot_closure::", sizeof("__aot_closure::") - 1)) {
            continue;
        }

        const qore_class_private* class_ctx = nullptr;
        UserVariantBase* uvb = findSlotMapVariant(name, class_ctx);
        if (!uvb || uvb->getStatementBlock() || uvb->getCachedIR() || uvb->hasCachedFunction()) {
            continue;
        }
        auto lazy_ir = std::make_shared<QoreAOTLazyFunctionIR>(pgm);
        lazy_ir->metadata = metadata;
        QoreAOTLazyFunctionIR::Entry lazy_entry;
        lazy_entry.slot_entry_offset = static_cast<uint32_t>(entry_start - section_data);
        lazy_entry.class_ctx = class_ctx;
        lazy_entry.source_name = name;
        lazy_ir->entries.push_back(std::move(lazy_entry));
        uvb->setLazyAOTFunctionIR(std::move(lazy_ir));
    }
    return true;
}

static void finalizeDeserializedDebugIR(QoreIRFunction& ir, QoreProgram* pgm) {
    ir.computeSlotIdsAndEmbed();
    ir.computeIROnlyLocals();

    for (LocalVar* lv : ir.all_body_locals) {
        ir.pre_instantiated_locals.insert(reinterpret_cast<const void*>(lv));
        ir.pre_instantiated_cache.insert(lv);
    }

    if (pgm && (pgm->getParseOptions() & PO_ALLOW_DEBUGGER)) {
        ir.ir_only_locals.clear();
        ir.reference_slot_locals.clear();
        ir.real_reference_locals.clear();
        ir.real_reference_ir_only_locals.clear();
        ir.remove_slot_locals.clear();
        ir.ast_visible_body_locals = ir.all_body_locals;
    }

    // the set replaces the previous one (setCachedPreInstantiated())
    auto* cached_pre_inst = new std::unordered_set<const LocalVar*>();
    std::unordered_set<const void*> body_local_set;
    for (LocalVar* lv : ir.all_body_locals) {
        body_local_set.insert(reinterpret_cast<const void*>(lv));
    }
    for (const void* lv : ir.pre_instantiated_locals) {
        if (!body_local_set.count(lv)) {
            cached_pre_inst->insert(reinterpret_cast<const LocalVar*>(lv));
        }
    }
    for (LocalVar* lv : ir.ast_visible_body_locals) {
        if (!lv->closureUse()) {
            cached_pre_inst->insert(lv);
        }
    }
    ir.setCachedPreInstantiated(cached_pre_inst);
}

//! Re-lower a user function variant to IR and build an AOT context.
/** @param uvb the user variant
    @param name the function name
    @param pgm the QoreProgram
    @param aot_func the AOT function descriptor (for slot counts)
    @return heap-allocated context (caller passes ownership to variant), or nullptr on failure
*/
static QoreAOTContext* buildContextForVariant(UserVariantBase* uvb, const char* name,
        QoreProgram* pgm, const QoreAOTFunc& aot_func) {
    LexicalParsePolicyHelper semantic_scope{LexicalSemanticPolicy()};
    StatementBlock* statements = uvb->getStatementBlock();
    if (!statements) {
        printd(1, "AOT: buildContextForVariant '%s': no statement block\n", name);
        return nullptr;
    }

    // Re-lower to IR (fresh AST from re-parsed source → same IR → same walk order)
    std::unique_ptr<QoreIRFunction> ir_func(new QoreIRFunction(name));
    ir_func->source_variant = uvb->getAbstractFunctionVariant();

    // Record pre-instantiated locals from signature
    UserSignature* sig = uvb->getUserSignature();
    if (sig) {
        for (unsigned i = 0; i < sig->numParams(); ++i) {
            ir_func->pre_instantiated_locals.insert(reinterpret_cast<const void*>(sig->lv[i]));
        }
        if (sig->argvid) {
            ir_func->pre_instantiated_locals.insert(reinterpret_cast<const void*>(sig->argvid));
        }
        if (sig->selfid) {
            ir_func->pre_instantiated_locals.insert(reinterpret_cast<const void*>(sig->selfid));
        }
    }

    QoreIRBuilder builder(ir_func.get());
    auto* entry = ir_func->createBlock("entry");
    builder.setBlock(entry);

    QoreParseContext parse_context(pgm);
    QoreIRLowering lowering(builder, &parse_context);
    // the object of the calls through self, as tryLowerFunction() lowers them, so that the expression slots are
    // walked in the same order (issue #5823)
    if (const UserSignature* self_sig = uvb->getUserSignature()) {
        lowering.setSelfLocal(self_sig->selfid);
    }
    std::string lower_error;
    if (!lowering.lowerStatementBlock(statements, lower_error)) {
        printd(1, "AOT: buildContextForVariant '%s': IR lowering failed: %s\n", name, lower_error.c_str());
        return nullptr;
    }
    // Ensure terminator
    if (ir_func->blocks.back()->instructions.empty() ||
            (ir_func->blocks.back()->instructions.back()->opcode != QoreIROpcode::Return &&
             ir_func->blocks.back()->instructions.back()->opcode != QoreIROpcode::ReturnNothing &&
             ir_func->blocks.back()->instructions.back()->opcode != QoreIROpcode::Br &&
             ir_func->blocks.back()->instructions.back()->opcode != QoreIROpcode::Rethrow)) {
        builder.createReturnNothing();
    }

    std::string verify_error;
    if (!QoreIRVerifier::verify(*ir_func, verify_error)) {
        printd(1, "AOT: buildContextForVariant '%s': verification failed: %s\n", name, verify_error.c_str());
        return nullptr;
    }

    // Collect ALL body locals from the statement tree (includes nested blocks from
    // for/while/if/try/switch statements) so they can be instantiated at runtime.
    collectAllStatementLocals(statements, ir_func->all_body_locals);
    removeSignatureLocalsFromBodyLocals(ir_func->all_body_locals, sig);

    // Build the context from the fresh IR (same walk order → same slot indices)
    QoreAOTContextHolder ctx(buildAOTContext(*ir_func, aot_func.num_locals,
        aot_func.num_globals, aot_func.num_exprs, aot_func.num_stmts,
        qore_aot_func_num_regex_cases(aot_func)));
    if (ctx) {
        ctx->pgm = pgm;
        ctx->uses_argv = qore_aot_func_uses_argv(aot_func);
        ctx->uses_self = qore_aot_func_uses_self(aot_func);
        // the variables that the native code keeps in native storage are not known for a context built from the
        // source: every parameter and local variable of the function is taken to be one (issue #5890)
        if (sig) {
            for (unsigned i = 0; i < sig->numParams() && i < sig->lv.size(); ++i) {
                qore_aot_mark_unknown_native_local(sig->lv[i]);
            }
        }
        for (LocalVar* lv : ir_func->all_body_locals) {
            qore_aot_mark_unknown_native_local(lv);
        }
    }
    if (ctx && ctx->num_lv_path_insts > 0) {
        // Keep IR function alive — LValuePath instructions reference path data in it
        ctx->lv_path_ir_func = std::move(ir_func);
    }

    return ctx.release();
}

//! Skip a single slot map entry (header + all variable-length fields)
/** Used when an entry doesn't match a target function and must be skipped.
    @param reader the binary reader for string pool lookups
    @param ptr current read position (advanced past the entry)
*/
static void skipSlotMapEntry(const QoreAOTBinaryReader& reader, const uint8_t*& ptr,
        const uint8_t* end) {
    // Read the entry size prefix and jump directly to the next entry.
    // The entry_size encodes the complete byte length of this slot map entry
    // (not including the 4-byte size prefix itself), so we can skip the entry
    // without parsing individual fields.  Previous versions parsed each field
    // in turn, but this is fragile — if any field format changes or new fields
    // are added (e.g. LValuePath instructions appended after statement slots),
    // the skip logic must be kept in sync with buildContextFromSlotMap, and a
    // mismatch causes ptr to drift and eventually SEGV.
    uint32_t entry_size = QoreAOTBinaryReader::readU32(ptr);
    ptr += entry_size;
}

//! Collected init function context for later execution
struct AOTInitFuncExecInfo {
    QoreAOTContext* ctx;
    AotFunctionPtr fn_ptr;
    std::string name;
};

//! Strip root-absolute namespace prefixes (leading ::) from type paths in a signature
/** Compile-time type paths may include leading :: (root-absolute) but runtime paths don't.
    e.g. "(hash<::DataProvider::Foo>,*hash<auto>)" → "(hash<DataProvider::Foo>,*hash<auto>)"
*/
static std::string normalizeTypePaths(const std::string& sig) {
    std::string out;
    out.reserve(sig.size());
    for (size_t i = 0; i < sig.size(); ++i) {
        if (sig[i] == ':' && i + 1 < sig.size() && sig[i + 1] == ':') {
            // Check if this :: is at the start of a type name (after <, (, ,, or *)
            if (i > 0 && (sig[i - 1] == '<' || sig[i - 1] == '(' || sig[i - 1] == ','
                    || sig[i - 1] == '*')) {
                // Skip the leading ::
                i += 1;  // loop will advance past second :
                continue;
            }
        }
        out.push_back(sig[i]);
    }

    // Canonicalize parser/type-info aliases before comparing serialized AOT
    // slot-map signatures to deserialized runtime signatures.  In particular,
    // hash<auto!> is stored internally as a no-narrow marker over auto; nested
    // forms such as reference<hash<auto!>> can be serialized as
    // reference<hash<string, auto>> while the runtime parser reconstructs
    // reference<hash<auto>>.  The no-narrow marker affects lvalue narrowing,
    // not overload identity, so registration matching must compare the
    // canonical type spelling instead of raw QoreTypeInfo::getPath() output.
    auto replaceAll = [&out](const char* from, const char* to) {
        size_t from_len = strlen(from);
        size_t to_len = strlen(to);
        for (size_t pos = out.find(from); pos != std::string::npos;
                pos = out.find(from, pos + to_len)) {
            out.replace(pos, from_len, to);
        }
    };
    replaceAll("auto!", "auto");
    replaceAll("hash<string, auto>", "hash<auto>");

    return out;
}

//! Navigate a namespace path like "Ns1::Ns2" from root to find the target namespace
static qore_ns_private* findNamespaceByPath(qore_ns_private* root, const std::string& path);

//! Return the namespace-qualified key used for AOT free-function entries.
static std::string getAOTQualifiedFunctionName(qore_ns_private* ns, const char* fname) {
    std::string rv;
    ns->getPath(rv);
    if (!rv.empty()) {
        rv += "::";
    }
    rv += fname;
    return rv;
}

//! Register AOT functions using slot maps from deserialized metadata (V2 — no IR re-lowering)
/** Walks the SLOT_MAPS section, finds matching functions in the namespace tree,
    and builds context from slot identities.
    If init_func_contexts is non-null, init functions (names starting with "__const_init::"
    or "__svar_init::") are collected instead of being discarded.
*/
static void registerAOTFunctionsFromSlotMaps(
        const QoreAOTBinaryReader& reader,
        qore_ns_private* root_ns,
        QoreProgram* pgm,
        std::unordered_map<std::string, const QoreAOTFunc*>& func_map,
        int& registered,
        std::vector<AOTInitFuncExecInfo>* init_func_contexts = nullptr,
        QoreAOTTypeResolver* shared_type_resolver = nullptr,
        std::vector<std::string>* registration_errors = nullptr,
        std::shared_ptr<const QoreAOTDebugMetadata> debug_metadata = nullptr,
        bool allow_unlinked_native_inputs = false,
        int* ignored_unlinked_functions = nullptr,
        AOTClosureRuntimeBindingMap* external_closure_bindings = nullptr,
        const QoreAOTBinaryDeserializer* deserialized_variants = nullptr,
        QoreProgram* local_owner_pgm = nullptr) {
    const bool use_resolution_cache = !q_env_is_set("QORE_DISABLE_AOT_RESOLUTION_CACHE");
    AOTSlotResolutionCache resolution_cache{pgm};
    AOTSlotResolutionCacheScope resolution_cache_scope(use_resolution_cache ? &resolution_cache : nullptr);

    const QoreAOTSectionHeader* sec = reader.findSection(QoreAOTSectionType::SLOT_MAPS);
    if (!sec) {
        printd(0, "AOT v2: no SLOT_MAPS section found\n");
        if (registration_errors) {
            registration_errors->push_back("missing SLOT_MAPS section");
        }
        return;
    }
    const uint8_t* ptr = reader.getSectionData(*sec);
    if (!ptr) {
        printd(0, "AOT v2: invalid SLOT_MAPS section data\n");
        if (registration_errors) {
            registration_errors->push_back("invalid SLOT_MAPS section data");
        }
        return;
    }
    const uint8_t* slot_maps_start = ptr;
    const uint8_t* end = ptr + sec->size;

    // every read of the section is checked against its end (qore#6265): an entry has at least its size and the
    // reference of its name
    if (sec->size < 4) {
        if (registration_errors) {
            registration_errors->push_back("truncated SLOT_MAPS section: no function count");
        }
        return;
    }
    uint32_t num_funcs = QoreAOTBinaryReader::readU32(ptr);
    if (num_funcs > static_cast<size_t>(end - ptr) / 8) {
        if (registration_errors) {
            registration_errors->push_back("truncated SLOT_MAPS section: " + std::to_string(num_funcs)
                + " functions do not fit in the section");
        }
        return;
    }
    const bool lazy_contexts = reader.getHeader().version >= QORE_AOT_LAZY_CONTEXT_FLAGS_VERSION
        && debug_metadata
        && !(pgm->getParseOptions() & PO_ALLOW_DEBUGGER)
        && !q_env_is_set("QORE_DISABLE_AOT_LAZY_FUNCTION_CONTEXTS");
    std::shared_ptr<QoreAOTLazyFunctionIR> lazy_context_table;
    if (lazy_contexts) {
        lazy_context_table = std::make_shared<QoreAOTLazyFunctionIR>(pgm);
        lazy_context_table->metadata = debug_metadata;
        lazy_context_table->local_owner_pgm = local_owner_pgm;
        lazy_context_table->entries.reserve(num_funcs);
    }

    // Keep init-function registration diagnostics behind the slot-registration trace switch.
    if (init_func_contexts) {
        int init_count = 0;
        for (auto& kv : func_map) {
            if (isAOTInitFunctionName(kv.first.c_str())) {
                ++init_count;
                if (init_count <= 5) {
                    printd(5, "  init func in func_map: '%s'\n", kv.first.c_str());
                }
            }
        }
        printd(5, "AOT registerFromSlotMaps: num_funcs=%d, func_map.size=%d, init_funcs_in_map=%d\n",
            num_funcs, (int)func_map.size(), init_count);
    }

    // Per-blob cache: slot-map entries are emitted in class-grouped order,
    // so consecutive entries repeatedly hit the same class path.  Cache the
    // last resolved class so ~5 entries per class skip the runtimeFindClass
    // namespace walk.
    std::string last_class_name;
    const QoreClass* last_qc = nullptr;
    QoreEnvironmentValue trace_slot_reg_env_holder("QORE_AOT_TRACE_SLOT_REG");
    const char* trace_slot_reg_env = trace_slot_reg_env_holder.c_str();
    AOTClosureRuntimeBindingMap local_closure_bindings;
    AOTClosureRuntimeBindingMap& closure_bindings = external_closure_bindings
        ? *external_closure_bindings : local_closure_bindings;
    const bool use_slot_prefix_index = !q_env_is_set("QORE_DISABLE_AOT_SLOT_PREFIX_INDEX");
    std::unordered_map<std::string, std::vector<const QoreAOTFunc*>> slot_prefix_index;
    if (use_slot_prefix_index) {
        slot_prefix_index.reserve(func_map.size());
        size_t index_count = 0;
        for (const auto& fi : func_map) {
            if (index_count && !(index_count % 100)
                    && qore_check_cancel(nullptr, "AOT slot prefix index build")) {
                return;
            }
            slot_prefix_index[getAOTFunctionKeyPrefix(fi.first)].push_back(fi.second);
            ++index_count;
        }
    }

    for (uint32_t f = 0; f < num_funcs; ++f) {
        const uint8_t* entry_start = ptr;
        if (static_cast<size_t>(end - ptr) < 4) {
            if (registration_errors) {
                registration_errors->push_back("truncated SLOT_MAPS section: entry " + std::to_string(f)
                    + " has no size");
            }
            return;
        }
        // Read entry size prefix to know where next entry should end
        uint32_t entry_size = QoreAOTBinaryReader::readU32(ptr);
        if (entry_size < 4 || entry_size > static_cast<size_t>(end - ptr)) {
            std::string msg = "malformed SLOT_MAPS entry ";
            msg += std::to_string(f);
            msg += ": size ";
            msg += std::to_string(entry_size);
            msg += " exceeds section boundary";
            printd(0, "AOT v2: %s\n", msg.c_str());
            if (registration_errors) {
                registration_errors->push_back(std::move(msg));
            }
            return;
        }
        const uint8_t* entry_end = ptr + entry_size;
        const unsigned refusals = qore_get_type_stack_refusals();

        // Peek at function name (comes after size prefix)
        const char* func_name = reader.readStringRef(ptr);
        // Reset to after size field for buildContextFromSlotMap which reads the full entry
        ptr = entry_start + 4;

        if (!func_name || !*func_name) {
            // Skip this entry by reading through it
            printd(2, "AOT v2: skipping unnamed slot map entry\n");
            ptr = entry_start;  // reset: before size prefix for skipSlotMapEntry
            skipSlotMapEntry(reader, ptr, end);
            continue;
        }
        const bool trace_slot_reg = trace_slot_reg_env
            && (!*trace_slot_reg_env || std::strstr(func_name, trace_slot_reg_env));

        // Trace init-function slot-map entries when requested.
        if (init_func_contexts && isAOTInitFunctionName(func_name)) {
            printd(5, "  slot map entry: '%s' (in func_map: %s)\n",
                func_name, func_map.count(func_name) ? "YES" : "NO");
        }

        // Find matching AOT function
        auto it = func_map.find(func_name);
        if (it == func_map.end()) {
            const QoreAOTFunc* compatible_func = nullptr;
            std::string compatible_func_name;
            bool ambiguous_compatible_func = false;
            std::string slot_key(func_name);
            std::string slot_prefix = getAOTFunctionKeyPrefix(slot_key);
            auto check_compatible = [&](const std::string& candidate_name,
                    const QoreAOTFunc* candidate_func) {
                if (!aotSignatureStringsCompatible(slot_key.substr(slot_prefix.size()),
                        candidate_name.substr(slot_prefix.size()))) {
                    return false;
                }
                if (compatible_func && compatible_func != candidate_func) {
                    ambiguous_compatible_func = true;
                    return true;
                }
                compatible_func = candidate_func;
                compatible_func_name = candidate_name;
                return false;
            };
            if (use_slot_prefix_index) {
                auto pi = slot_prefix_index.find(slot_prefix);
                if (pi != slot_prefix_index.end()) {
                    size_t candidate_count = 0;
                    for (const QoreAOTFunc* candidate_func : pi->second) {
                        if (candidate_count && !(candidate_count % 100)
                                && qore_check_cancel(nullptr, "AOT slot compatibility lookup")) {
                            return;
                        }
                        const std::string candidate_name(candidate_func->name);
                        if (func_map.find(candidate_name) != func_map.end()
                                && check_compatible(candidate_name, candidate_func)) {
                            break;
                        }
                        ++candidate_count;
                    }
                }
            } else {
                for (auto fi = func_map.begin(); fi != func_map.end(); ++fi) {
                    if (getAOTFunctionKeyPrefix(fi->first) != slot_prefix) {
                        continue;
                    }
                    if (check_compatible(fi->first, fi->second)) {
                        break;
                    }
                }
            }
            if (compatible_func && !ambiguous_compatible_func) {
                if (trace_slot_reg) {
                    fprintf(stderr, "[aot-slot-reg] slot entry '%s' matched native table entry '%s'\n",
                        func_name, compatible_func_name.c_str());
                }
                it = func_map.find(compatible_func_name);
            }
        }
        if (it == func_map.end()) {
            if (trace_slot_reg) {
                fprintf(stderr, "[aot-slot-reg] slot entry '%s' has no native function table entry\n",
                    func_name);
            }
            // No AOT function for this entry — skip it
            // ptr is already positioned after the size field, so reset to entry_start
            ptr = entry_start;
            skipSlotMapEntry(reader, ptr, end);
            continue;
        }
        const QoreAOTFunc* aot_func = it->second;
        const bool is_native_closure = !strncmp(func_name, "__aot_closure::", 15);

        // Find the UserVariantBase in the namespace tree
        // Function names can be "funcName(types)" or "ClassName::methodName(types)"
        // We need to extract just the function name for lookup
        UserVariantBase* uvb = nullptr;
        const qore_class_private* variant_class_ctx = nullptr;
        if (deserialized_variants) {
            uvb = deserialized_variants->findSlotMapVariant(func_name,
                variant_class_ctx);
        }
        std::string fname_str;
        size_t sep = std::string::npos;
        bool qualified_method_found = false;
        if (!uvb) {
            fname_str = func_name;

            // Strip signature suffix if present (e.g., "add(int,int)" -> "add")
            size_t paren = fname_str.find('(');
            if (paren != std::string::npos) {
                fname_str.resize(paren);
            }
            sep = fname_str.rfind("::");
        }

        if (!uvb && sep != std::string::npos) {
            // Method: Namespace::ClassName::methodName — use last :: as class/method separator
            std::string class_name = fname_str.substr(0, sep);
            std::string method_name = fname_str.substr(sep + 2);

            // Handle the static-method marker used in variant keys for classes
            // with overloaded static+instance methods of the same name. The
            // compile-time key format is "ClassPath::_static_methodName(...)".
            // Strip the prefix and remember whether to search the static map
            // first.
            bool key_is_static = false;
            static const char kStaticPrefix[] = "_static_";
            if (method_name.size() > sizeof(kStaticPrefix) - 1
                    && method_name.compare(0, sizeof(kStaticPrefix) - 1,
                        kStaticPrefix) == 0) {
                key_is_static = true;
                method_name = method_name.substr(sizeof(kStaticPrefix) - 1);
            }

            // All special methods (constructor, destructor, copy) are registered
            // from slot maps.  The deserializer creates proper variant types
            // (UserConstructorVariant, UserDestructorVariant, UserCopyVariant)
            // and each dispatch path (evalConstructor/evalDestructor/evalCopy →
            // evalIntern) correctly invokes the registered AOT function through
            // the tiered cache.  Without registration, evalIntern silently
            // no-ops on source-stripped AOT because statements=nullptr AND
            // cached_aot_fn=nullptr — causing destructors to not run and copy
            // methods to produce empty objects.
            bool skip_special_method = false;

            const QoreClass* qc;
            if (last_qc && class_name == last_class_name) {
                qc = last_qc;
            } else {
                qore_program_private* pp = qore_program_private::get(*pgm);
                const qore_ns_private* found_ns = nullptr;
                qc = qore_root_ns_private::runtimeFindClassByPath(
                    *pp->RootNS, class_name.c_str(), found_ns);
                last_qc = qc;
                last_class_name = class_name;
            }
            printd(5, "AOT slot-reg: method '%s'::'%s' class=%p\n",
                class_name.c_str(), method_name.c_str(), (void*)qc);
            if (trace_slot_reg) {
                fprintf(stderr, "[aot-slot-reg] lookup method func='%s' class='%s' method='%s' "
                    "key_static=%s class_ptr=%p\n", func_name, class_name.c_str(),
                    method_name.c_str(), key_is_static ? "true" : "false",
                    static_cast<const void*>(qc));
            }
            if (qc && !skip_special_method) {
                // Use parse-time lookup instead of findMethod/findStaticMethod;
                // runtime lookup checks committedEmpty(), which returns true for
                // deserialized pending variants.  Slot-map entries can refer to
                // self/private methods, so resolve in the class context instead
                // of only checking the local method map.
                qore_class_private* qcp = nullptr;
                // Collect both normal and static methods — a class can have both
                // a non-static and a static method with the same name (e.g.,
                // getDisplayName() and static getDisplayName(string)).
                // We search both to find the variant matching the target signature.
                // When key_is_static, search static first and fall back to
                // instance only if no static variant is present.
                const QoreMethod* m = nullptr;
                const QoreMethod* m_static = nullptr;
                variant_class_ctx = qore_class_private::get(*const_cast<QoreClass*>(qc));
                if (key_is_static) {
                    qcp = const_cast<qore_class_private*>(variant_class_ctx);
                    m = qcp->parseFindLocalStaticMethod(method_name.c_str());
                    if (!m) {
                        m = findAOTStaticMethod(qc, method_name.c_str());
                    }
                } else if (method_name == "constructor" || method_name == "destructor" || method_name == "copy") {
                    // the body of a special method is the class's own method of any access: the lookups of calls
                    // (resolveAOTSelfMethod()) never return a special method, and the run-time lookup that they
                    // fall back to has no class context here and so hides a private:internal one, whose native
                    // body was then never bound, and the variant ran as an empty body (qore#9307); a static method
                    // named copy is not one: the key of a static method always has the _static_ prefix and takes
                    // the branch above
                    qcp = const_cast<qore_class_private*>(variant_class_ctx);
                    m = qcp->parseFindLocalMethod(method_name.c_str());
                } else {
                    m = resolveAOTSelfMethod(qc, method_name.c_str(), qcp);
                    m_static = qcp->parseFindLocalStaticMethod(method_name.c_str());
                    if (!m_static) {
                        m_static = findAOTStaticMethod(qc, method_name.c_str());
                    }
                }
                if (!m) {
                    m = m_static;
                    m_static = nullptr;
                }
                printd(5, "AOT slot-reg: method lookup '%s' m=%p\n",
                    method_name.c_str(), (void*)m);
                if (trace_slot_reg) {
                    fprintf(stderr, "[aot-slot-reg] method lookup func='%s' primary=%p secondary_static=%p\n",
                        func_name, static_cast<const void*>(m), static_cast<const void*>(m_static));
                }
                if (m) {
                    qualified_method_found = true;
                    // Extract signature from the full func_name to match the correct
                    // overloaded variant.  The func_name format is:
                    //   ClassName::methodName(type1,type2,...)
                    // We need the "(type1,type2,...)" part to match against each variant.
                    std::string target_sig;
                    {
                        size_t p = std::string(func_name).find('(');
                        if (p != std::string::npos) {
                            target_sig = normalizeTypePaths(std::string(func_name).substr(p));
                        } else {
                            target_sig = "()";
                        }
                    }
                    MethodFunctionBase* mfb = qore_method_private::get(*m)->getFunction();
                    QoreFunctionIterator vi(*mfb);
                    int var_count = 0;
                    while (vi.next()) {
                        const AbstractQoreFunctionVariant* v = vi.getVariant();
                        auto* candidate = const_cast<UserVariantBase*>(
                            dynamic_cast<const UserVariantBase*>(v));
                        ++var_count;
                        if (!candidate) {
                            continue;
                        }

                        // Build the signature key for this variant in the same format
                        // as getVariantKey() uses during compilation
                        std::string var_sig("(");
                        AbstractFunctionSignature* sig = v->getSignature();
                        if (sig) {
                            const type_vec_t& types = sig->getTypeList();
                            for (size_t ti = 0; ti < types.size(); ++ti) {
                                if (ti > 0) {
                                    var_sig.append(",");
                                }
                                var_sig.append(qore_get_aot_serializable_type_path(types[ti]));
                            }
                        }
                        var_sig.append(")");

                        if (trace_slot_reg) {
                            fprintf(stderr, "[aot-slot-reg] candidate func='%s' variant[%d] sig='%s' "
                                "normalized='%s' target='%s' candidate=%p\n",
                                func_name, var_count, var_sig.c_str(),
                                normalizeTypePaths(var_sig).c_str(), target_sig.c_str(),
                                static_cast<const void*>(candidate));
                        }
                        if (aotVariantSignatureMatches(v, target_sig, shared_type_resolver, class_name.c_str())) {
                            uvb = candidate;
                            if (trace_slot_reg) {
                                fprintf(stderr, "[aot-slot-reg] matched func='%s' variant[%d]\n",
                                    func_name, var_count);
                            }
                            break;
                        }
                    }
                    // If no match found and there's a same-named static method, try that
                    if (!uvb && m_static) {
                        MethodFunctionBase* mfb_s = qore_method_private::get(*m_static)->getFunction();
                        QoreFunctionIterator vi_s(*mfb_s);
                        while (vi_s.next()) {
                            const AbstractQoreFunctionVariant* v = vi_s.getVariant();
                            auto* candidate = const_cast<UserVariantBase*>(
                                dynamic_cast<const UserVariantBase*>(v));
                            if (!candidate) {
                                continue;
                            }
                            std::string var_sig("(");
                            AbstractFunctionSignature* sig = v->getSignature();
                            if (sig) {
                                const type_vec_t& types = sig->getTypeList();
                                for (size_t ti = 0; ti < types.size(); ++ti) {
                                    if (ti > 0) {
                                        var_sig.append(",");
                                    }
                                    var_sig.append(qore_get_aot_serializable_type_path(types[ti]));
                                }
                            }
                            var_sig.append(")");
                            if (trace_slot_reg) {
                                fprintf(stderr, "[aot-slot-reg] secondary static candidate func='%s' sig='%s' "
                                    "normalized='%s' target='%s' candidate=%p\n",
                                    func_name, var_sig.c_str(), normalizeTypePaths(var_sig).c_str(),
                                    target_sig.c_str(), static_cast<const void*>(candidate));
                            }
                            if (aotVariantSignatureMatches(v, target_sig, shared_type_resolver, class_name.c_str())) {
                                uvb = candidate;
                                if (trace_slot_reg) {
                                    fprintf(stderr, "[aot-slot-reg] matched func='%s' static variant\n",
                                        func_name);
                                }
                                break;
                            }
                        }
                    }
                    if (!uvb) {
                        printd(2, "AOT slot-reg: no matching variant for '%s' "
                            "sig='%s' in %d variants\n",
                            func_name, target_sig.c_str(), var_count);
                        if (trace_slot_reg) {
                            fprintf(stderr, "[aot-slot-reg] no matching variant func='%s' target='%s' "
                                "primary_variants=%d\n", func_name, target_sig.c_str(), var_count);
                        }
                    }
                }
            } else if (trace_slot_reg && !qc) {
                fprintf(stderr, "[aot-slot-reg] class lookup failed for func='%s' class='%s'\n",
                    func_name, class_name.c_str());
            }
        }

        if (!uvb && fname_str != "_toplevel" && (sep == std::string::npos || !qualified_method_found)) {
            // Regular function — search the module's own namespace tree (not system
            // builtins) to find the correct UserFunctionVariant.  We must avoid
            // runtimeFindFunction() because it checks Qore:: namespace first and may
            // return a builtin function that shadows the module's user function.
            //
            // **Module filter**: the slot map was emitted from this module's own
            // functions (see compileNamespaceFunctions' `shouldSkipModuleItem`),
            // so the found uvb must belong to this module.  A dependency module
            // (e.g. PgsqlSqlUtilBase) may define a function of the same simple
            // name (get_table) in a different namespace (PgsqlSqlUtilBase::) and
            // get imported into this module's shadow pgm.  Without the filter,
            // the DFS walks into the imported namespace first, finds the shared
            // uvb (already registered by the dep's own slot-reg), sees
            // hasCachedFunction()==true and skips — leaving the LOCAL
            // get_table's uvb unregistered.  The runtime then dispatches to the
            // local uvb with aot_fn=null and statements=null, producing "block
            // missing return statement" errors.
            const char* current_mod = get_module_context_name();
            std::string search_fname = fname_str;
            qore_ns_private* search_ns = root_ns;
            bool qualified_function = false;
            if (sep != std::string::npos) {
                std::string ns_path = fname_str.substr(0, sep);
                search_fname = fname_str.substr(sep + 2);
                search_ns = findNamespaceByPath(root_ns, ns_path);
                qualified_function = true;
            }

            auto findFuncInNamespace = [&](qore_ns_private* ns) -> UserVariantBase* {
                if (!ns) {
                    return nullptr;
                }
                // Search in this namespace's func_list
                FunctionEntry* fe = ns->func_list.findNode(search_fname.c_str());
                if (fe) {
                    QoreFunction* f = fe->getFunction();
                    if (f && current_mod) {
                        const char* fm = f->getModuleName();
                        if (!fm || strcmp(fm, current_mod) != 0) {
                            // imported from another module — skip this match,
                            // keep walking child namespaces
                            f = nullptr;
                        }
                    }
                    if (f) {
                        // Build the target signature suffix for matching
                        std::string target_sig;
                        {
                            size_t p = std::string(func_name).find('(');
                            if (p != std::string::npos) {
                                target_sig = normalizeTypePaths(std::string(func_name).substr(p));
                            } else {
                                target_sig = "()";
                            }
                        }

                        QoreFunctionIterator vi(*f);
                        while (vi.next()) {
                            const AbstractQoreFunctionVariant* v = vi.getVariant();
                            auto* candidate = const_cast<UserVariantBase*>(
                                dynamic_cast<const UserVariantBase*>(v));
                            if (!candidate) {
                                continue;
                            }
                            // Match signature
                            std::string var_sig("(");
                            AbstractFunctionSignature* sig = v->getSignature();
                            if (sig) {
                                const type_vec_t& types = sig->getTypeList();
                                for (size_t ti = 0; ti < types.size(); ++ti) {
                                    if (ti > 0) {
                                        var_sig.append(",");
                                    }
                                    var_sig.append(qore_get_aot_serializable_type_path(types[ti]));
                                }
                            }
                            var_sig.append(")");
                            if (aotVariantSignatureMatches(v, target_sig, shared_type_resolver, fname_str.c_str())) {
                                return candidate;
                            }
                        }
                        // If no signature match but only one user variant, use it
                        QoreFunctionIterator vi2(*f);
                        while (vi2.next()) {
                            auto* candidate = const_cast<UserVariantBase*>(
                                dynamic_cast<const UserVariantBase*>(vi2.getVariant()));
                            if (candidate) {
                                return candidate;
                            }
                        }
                    }
                }
                return nullptr;
            };

            std::function<UserVariantBase*(qore_ns_private*)> findFuncInTree =
                [&](qore_ns_private* ns) -> UserVariantBase* {
                if (UserVariantBase* result = findFuncInNamespace(ns)) {
                    return result;
                }
                // Search child namespaces recursively
                for (auto ni = ns->nsl.nsmap.begin(), ne = ns->nsl.nsmap.end(); ni != ne; ++ni) {
                    if (ni->second) {
                        UserVariantBase* result = findFuncInTree(qore_ns_private::get(*ni->second));
                        if (result) {
                            return result;
                        }
                    }
                }
                return nullptr;
            };

            uvb = qualified_function ? findFuncInNamespace(search_ns) : findFuncInTree(root_ns);
            printd(5, "AOT slot-reg: function '%s' uvb=%p\n", fname_str.c_str(), (void*)uvb);
            if (trace_slot_reg) {
                fprintf(stderr, "[aot-slot-reg] function lookup func='%s' name='%s' uvb=%p qualified=%s\n",
                    func_name, fname_str.c_str(), static_cast<const void*>(uvb),
                    qualified_function ? "true" : "false");
            }
        }

        const AOTClosureRuntimeBinding* closure_binding = nullptr;
        std::vector<LocalVar*> closure_local_slots;
        if (is_native_closure) {
            auto binding_it = closure_bindings.find(func_name);
            if (binding_it != closure_bindings.end()) {
                closure_binding = &binding_it->second;
                uvb = closure_binding->uvb;
                variant_class_ctx = closure_binding->class_ctx;
                // Context reconstruction can discover nested closures and rehash
                // closure_bindings.  Keep a stable local copy while resolving this body.
                closure_local_slots = closure_binding->local_slots;
            }
            if (q_env_is_set("QORE_DISABLE_AOT_NATIVE_CLOSURES")) {
                ++registered;
                func_map.erase(it);
                ptr = entry_end;
                continue;
            }
            if (!closure_binding || !uvb) {
                std::string msg = "native closure body '";
                msg += func_name;
                msg += "' has no reconstructed closure variant";
                if (registration_errors) {
                    registration_errors->push_back(std::move(msg));
                }
                ptr = entry_end;
                continue;
            }
        }

        // the variant was looked for with a type that could not be made: another variant may have been found, or none
        if (refusals != qore_get_type_stack_refusals()) {
            if (registration_errors) {
                registration_errors->push_back(std::string("there is not enough stack left in this thread for the "
                    "types of the signature of '") + func_name + "'");
            }
            return;
        }

        // If the variant already has a cached AOT context (e.g., registered during
        // initial module loading and shared via qore_class_private), skip building a
        // duplicate context — the existing one is already correct and the variant is
        // shared between module and target programs.
        bool is_init_func = isAOTInitFunctionName(func_name);

        // Native-only script objects can contain bodies that are not present in
        // the linked aggregate metadata.  This happens when a standalone compile
        // saw a different preprocessor state than the aggregate link, for
        // example a guard file that defines a replacement function before a
        // later source's %ifndef block.  The linked program is authoritative:
        // if there is no matching linked variant, this native body is dead and
        // must not make startup fail.  Keep normal metadata registration strict.
        if (!uvb && allow_unlinked_native_inputs && !is_init_func && fname_str != "_toplevel") {
            ++registered;
            if (ignored_unlinked_functions) {
                ++*ignored_unlinked_functions;
            }
            func_map.erase(it);
            printd(2, "AOT slot-reg: ignored unlinked native body '%s'\n", func_name);
            ptr = entry_end;
            continue;
        }

        if (uvb && uvb->hasCachedFunction() && !is_init_func) {
            ++registered;
            func_map.erase(it);
            printd(2, "AOT slot-reg: '%s' already registered (shared variant), skipping\n", func_name);
            ptr = entry_end;
            continue;
        }

        // Closure-free ordinary functions can publish their native pointer now
        // and reconstruct the slot context on first execution.  Functions with
        // closure expressions remain eager: context reconstruction marks captured
        // parameters as closure variables, and that must happen before the caller
        // binds arguments.  Top-level, init, and debugger-enabled contexts are
        // handled eagerly too; ProgramControl's file/line index covers every body.
        if (lazy_contexts && uvb && !is_init_func && !is_native_closure
                && !qore_aot_func_has_closure_context(*aot_func)) {
            uint32_t entry_index = static_cast<uint32_t>(lazy_context_table->entries.size());
            QoreAOTLazyFunctionIR::Entry lazy_entry;
            lazy_entry.slot_entry_offset = static_cast<uint32_t>(entry_start - slot_maps_start);
            lazy_entry.class_ctx = variant_class_ctx;
            lazy_entry.aot_func = aot_func;
            lazy_context_table->entries.push_back(std::move(lazy_entry));
            uvb->registerLazyPrecompiledAOTFunction(aot_func->fn_ptr, aot_func->body_loc, lazy_context_table,
                entry_index, qore_aot_func_uses_argv(*aot_func), qore_aot_func_uses_self(*aot_func));
            ++registered;
            func_map.erase(it);
            if (q_env_is_set("QORE_AOT_LAZY_CONTEXT_TRACE")) {
                fprintf(stderr, "[aot-lazy-context] deferred %s\n", func_name);
            }
            ptr = entry_end;
            continue;
        }

        // Build context from slot map — pass the shared type resolver
        // so body-local slot resolutions hit a cache warmed by
        // deserializeFunctionsAndMethods (same session) instead of
        // cold-resolving each type path per slot.
        std::string build_error;
        QoreAOTContext* ctx = buildContextFromSlotMap(reader, ptr, end, uvb, pgm, *aot_func,
            func_name, entry_end, shared_type_resolver, &build_error, debug_metadata,
            slot_maps_start, variant_class_ctx,
            closure_binding ? &closure_local_slots : nullptr,
            &closure_bindings, local_owner_pgm);
        // Trace init-function context construction at high debug levels.
        if (init_func_contexts && isAOTInitFunctionName(func_name)) {
            printd(5, "  buildContextFromSlotMap('%s'): ctx=%p uvb=%p\n",
                func_name, (void*)ctx, (void*)uvb);
        }
        if (ctx && uvb) {
            uvb->registerPrecompiledAOTFunction(aot_func->fn_ptr, ctx, aot_func->body_loc);
            ++registered;
            // Remove from func_map so any registration gap is reported precisely.
            func_map.erase(it);
            printd(2, "AOT slot-reg: registered '%s' from slot map\n", func_name);
            if (is_native_closure && q_env_is_set("QORE_AOT_DEBUG_NATIVE_CLOSURES")) {
                fprintf(stderr, "AOT: registered native closure '%s'\n", func_name);
            }
        } else if (ctx) {
            // Check if this is an init function (for constants/static vars)
            bool is_init_func = isAOTInitFunctionName(func_name);
            if (is_init_func && init_func_contexts) {
                // an initializer has no variant: a thread that it starts holds the context itself
                ctx->setOwner(nullptr);
                AOTInitFuncExecInfo info;
                info.ctx = ctx;
                info.fn_ptr = aot_func->fn_ptr;
                info.name = func_name;
                init_func_contexts->push_back(std::move(info));
                ++registered;
                func_map.erase(it);
                printd(2, "AOT slot-reg: collected init function '%s' for execution\n", func_name);
            } else if (is_init_func) {
                // Init function but no init_func_contexts — deferred to ns_init.
                // Count as registered so the warning doesn't fire for these.
                QoreAOTContext::release(ctx);
                ++registered;
                func_map.erase(it);
                printd(2, "AOT slot-reg: init function '%s' deferred to ns_init\n", func_name);
            } else {
                // Toplevel or unresolved — handled separately
                QoreAOTContext::release(ctx);
                printd(2, "AOT slot-reg: context built for '%s' but no variant (uvb=%p)\n",
                    func_name, (void*)uvb);
                if (trace_slot_reg) {
                    fprintf(stderr, "[aot-slot-reg] context built but no variant func='%s'\n", func_name);
                }
            }
        } else {
            // buildContextFromSlotMap failed or returned null — ensure ptr is at entry boundary
            printd(2, "AOT slot-reg: SKIP '%s' (context build failed) uvb=%p\n",
                func_name, (void*)uvb);
            if (registration_errors) {
                if (build_error.empty()) {
                    build_error = "AOT slot map registration failed for '";
                    build_error += func_name;
                    build_error += "': context build failed";
                }
                registration_errors->push_back(std::move(build_error));
                ptr = entry_end;
                return;
            }
        }

        // Always advance ptr to end of entry (self-healing with entry-size prefix)
        ptr = entry_end;
    }
}

//! Walk a source-parsed namespace tree and register pre-compiled AOT function pointers with context
/** Matches function names from the AOT function table against user function variants
    in the program's namespace tree. For each match, re-lowers to IR to build a
    QoreAOTContext, then registers via registerPrecompiledAOTFunction().

    This is only valid for source-parsed AOT executable/module paths. Source-
    stripped metadata paths must register from SLOT_MAPS only so missing binary
    metadata is a hard error rather than a hidden source fallback.
*/
static void registerAOTFunctionsInNamespace(qore_ns_private* ns, QoreProgram* pgm,
        const std::unordered_map<std::string, const QoreAOTFunc*>& func_map,
        int& registered) {
    // Walk functions in this namespace
    for (auto i = ns->func_list.begin(), e = ns->func_list.end(); i != e; ++i) {
        FunctionEntry* fe = i->second;
        QoreFunction* func = fe->getFunction();
        if (!func) {
            continue;
        }

        // Check all variants
        QoreFunctionIterator vit(*func);
        while (vit.next()) {
            const AbstractQoreFunctionVariant* variant = vit.getVariant();
            UserVariantBase* uvb = const_cast<AbstractQoreFunctionVariant*>(variant)->getUserVariantBase();
            if (!uvb) {
                continue;
            }

            const char* fname = func->getName();
            std::string function_name = getAOTQualifiedFunctionName(ns, fname);
            // Generate unique key including parameter types to match compiled variant
            std::string variant_key = getVariantKey(function_name.c_str(), variant);
            auto it = func_map.find(variant_key);
            if (it != func_map.end()) {
                const QoreAOTFunc* aot_func = it->second;
                QoreAOTContext* ctx = buildContextForVariant(uvb, function_name.c_str(), pgm, *aot_func);
                if (ctx) {
                    uvb->registerPrecompiledAOTFunction(aot_func->fn_ptr, ctx, aot_func->body_loc);
                    ++registered;
                    printd(2, "AOT: registered pre-compiled function '%s' (locals=%d, globals=%d, exprs=%d)\n",
                        variant_key.c_str(), aot_func->num_locals, aot_func->num_globals, aot_func->num_exprs);
                } else {
                    printd(1, "AOT: failed to build context for function '%s'\n", variant_key.c_str());
                }
            }
        }
    }

    // Walk classes in this namespace
    ClassListIterator cli(ns->classList);
    while (cli.next()) {
        QoreClass* qc = cli.get();
        if (!qc) {
            continue;
        }
        qore_class_private* qcp = qore_class_private::get(*qc);

        // Use namespace-qualified class path to match compiler's naming convention
        // (QoreAOT.cpp uses qc->getPath() for variant keys)
        const char* class_path = qc->getPath();
        // Strip leading :: (getPath() returns "::Ns::ClassName")
        if (class_path[0] == ':' && class_path[1] == ':') {
            class_path += 2;
        }

        // Skip system classes - they can't be modified and their methods are already set up
        if (qcp->sys) {
            printd(2, "AOT: skipping system class '%s' in method registration\n", class_path);
            continue;
        }

        // Helper lambda for method registration
        auto processMethod = [&](QoreMethod* meth) {
            if (!meth->isUser()) {
                return;
            }
            qore_method_private* mp = qore_method_private::get(*meth);
            MethodFunctionBase* mfb = mp->getFunction();

            QoreFunctionIterator vit(*mfb);
            while (vit.next()) {
                const AbstractQoreFunctionVariant* variant = vit.getVariant();
                UserVariantBase* uvb = const_cast<AbstractQoreFunctionVariant*>(variant)->getUserVariantBase();
                if (!uvb) {
                    continue;
                }

                // Include static/instance marker so overloaded methods
                // (same name + signature, one static one instance) resolve to
                // their correct compiled variant — matches QoreAOT.cpp method
                // compilation key format.
                std::string method_name = std::string(class_path) + "::"
                    + (meth->isStatic() ? "_static_" : "")
                    + meth->getName();
                // Generate unique key including parameter types to match compiled variant
                std::string variant_key = getVariantKey(method_name.c_str(), variant);
                auto it = func_map.find(variant_key);
                if (it != func_map.end()) {
                    const QoreAOTFunc* aot_func = it->second;
                    QoreAOTContext* ctx = buildContextForVariant(uvb, method_name.c_str(), pgm, *aot_func);
                    if (ctx) {
                        uvb->registerPrecompiledAOTFunction(aot_func->fn_ptr, ctx, aot_func->body_loc);
                        ++registered;
                        printd(2, "AOT: registered pre-compiled method '%s' (locals=%d, globals=%d, exprs=%d)\n",
                            variant_key.c_str(), aot_func->num_locals, aot_func->num_globals, aot_func->num_exprs);
                    } else {
                        printd(1, "AOT: failed to build context for method '%s'\n", variant_key.c_str());
                    }
                }
            }
        };

        // Instance methods
        for (auto mi = qcp->hm.begin(), me = qcp->hm.end(); mi != me; ++mi) {
            processMethod(mi->second);
        }
        // Static methods
        for (auto mi = qcp->shm.begin(), me = qcp->shm.end(); mi != me; ++mi) {
            processMethod(mi->second);
        }
    }

    // Walk child namespaces recursively
    for (auto ni = ns->nsl.nsmap.begin(), ne = ns->nsl.nsmap.end(); ni != ne; ++ni) {
        QoreNamespace* child_ns = ni->second;
        if (child_ns) {
            registerAOTFunctionsInNamespace(qore_ns_private::get(*child_ns), pgm, func_map, registered);
        }
    }
}

//! Checks the AOT runtime identity that a qcc-compiled executable or script object was compiled for
/** The native code of an image calls the runtime with the contract of the libqore that compiled it (its AOT runtime
    identity, see design/aot-object-files-and-module-artifacts.md "AOT Module Runtime Identity"); run with another
    libqore, it can crash, so it is refused before anything of it runs, as an AOT module is
    (QoreModuleManager::loadBinaryModuleFromDesc()).  Called before the runtime is initialized: the error is written
    to stderr.

    @param identity the identity the image was compiled for, or nullptr for an image compiled before its kind recorded
    one
    @param kind the kind of image for the error message
    @param label the source label of the image for the error message

    @return true if the image was compiled for this runtime, false if it was refused
*/
static bool qore_aot_check_image_runtime_identity(const char* identity, const char* kind, const char* label) {
    if (identity && !strcmp(identity, qore_aot_runtime_identity)) {
        return true;
    }
    fprintf(stderr, "AOT-RUNTIME-MISMATCH: the AOT-compiled %s (%s) was compiled for AOT runtime identity '%s', but "
        "this Qore runtime (libqore %s) has AOT runtime identity '%s'; its native code was generated for a different "
        "Qore library and cannot be run with this one; rebuild it with the qcc of this Qore installation\n", kind,
        (label && *label) ? label : "<unknown path>",
        identity ? identity : "<none: compiled by a qcc that predates the runtime identity check of its kind>",
        qore_version_string, qore_aot_runtime_identity);
    return false;
}


extern "C" DLLEXPORT int qore_aot_run(int /* argc */, char** /* argv */, const char* /* source */,
        int /* source_len */, const char* label, int64_t /* parse_options */, const QoreAOTFunc* /* functions */,
        int /* num_functions */) {
    // an executable compiled before the AOT runtime identity check of executables (issue #6898)
    qore_aot_check_image_runtime_identity(nullptr, "program", label);
    return 2;
}

// ---- Source-Stripped AOT Runtime (V2) ----

// Forward declarations for init function execution
static int executeInitFunctions(QoreProgram* pgm,
    const std::vector<AOTInitFuncExecInfo>& exec_infos,
    const std::vector<AOTInitFuncDescriptor>& descriptors,
    const char* mod_name,
    QoreProgram* shadow_pgm,
    const char* mod_path,
    bool write_shadow,
    ExceptionSink* failure_sink,
    bool script_load = false,
    bool* module_init_failed = nullptr);
static void preInitStaticVarsInProgram(QoreProgram* pgm);

static std::string makeAOTRegistrationFailureMessage(const char* label,
        int registered, int num_functions,
        const std::unordered_map<std::string, const QoreAOTFunc*>* remaining = nullptr,
        const std::vector<std::string>* errors = nullptr) {
    int unregistered = num_functions - registered;
    std::string rv = label ? label : "<aot>";
    rv += ": ";
    rv += std::to_string(unregistered);
    rv += "/";
    rv += std::to_string(num_functions);
    rv += " functions could not be registered; source fallback is disabled";
    if (remaining && !remaining->empty()) {
        std::vector<std::string> names;
        names.reserve(remaining->size());
        size_t checked = 0;
        for (const auto& i : *remaining) {
            if (++checked % 100 == 0
                    && qore_check_cancel(nullptr, "AOT registration diagnostic collection")) {
                rv += "; unregistered diagnostic collection cancelled";
                return rv;
            }
            names.push_back(i.first);
        }
        std::sort(names.begin(), names.end());

        rv += "; unregistered:";
        size_t limit = std::min<size_t>(names.size(), 16);
        for (size_t i = 0; i < limit; ++i) {
            rv += i ? ", " : " ";
            rv += names[i];
        }
        if (names.size() > limit) {
            rv += ", ... +";
            rv += std::to_string(names.size() - limit);
        }
    }
    if (errors && !errors->empty()) {
        rv += "; errors:";
        size_t limit = std::min<size_t>(errors->size(), 8);
        for (size_t i = 0; i < limit; ++i) {
            rv += i ? " | " : " ";
            rv += (*errors)[i];
        }
        if (errors->size() > limit) {
            rv += " | ... +";
            rv += std::to_string(errors->size() - limit);
        }
    }
    return rv;
}

//! sets the time zone that the code of an AOT image sets with %set-time-zone on the Program it is loaded into
/** As the parser does for the directive (qore#6270): the Program's time zone is the zone that its code sets, and a
    program whose code sets none keeps its time zone.  The image records the zone only if the parser set it, so the
    code's own %no-locale-control (after the directive) does not apply; the directive is ignored when the restrictions
    of the loading code have PO_NO_LOCALE_CONTROL (see \a ignore; the parser ignores the directive without an error
    then, see QoreProgram::parseSetTimeZone())

    @param ignore true if the restrictions of the loading code disallow the directive: PO_NO_LOCALE_CONTROL inherited
    by a module's Program (the loading Program's options with the module parse option mask, before the module's own
    domains apply), or that of the host of a script fragment; false for the main program of an executable
    @param ignore_after_header the same for a directive that the image records after the header of a module: the
    inherited restrictions without those that the \c domains of the header remove, as for the module's source
*/
static bool applyAOTTimeZoneToProgram(QoreProgram* pgm, const QoreAOTBinaryReader& reader, const char* label,
        std::string& error, bool ignore, bool ignore_after_header) {
    std::string zone;
    bool after_module_header;
    bool trusted_only;
    std::string read_error;
    if (!readTimeZone(reader, zone, after_module_header, trusted_only, read_error)) {
        error = "AOT time zone metadata read error";
        if (label && *label) {
            error += " in ";
            error += label;
        }
        error += ": " + read_error;
        return false;
    }
    if (zone.empty()) {
        return true;
    }
    // a directive after the header of a module is checked against the restrictions that the header's domains leave
    if (after_module_header ? ignore_after_header : ignore) {
        return true;
    }
    // a directive that the module's own restriction disallowed when it was compiled applies only to a load of the
    // module as library code, where the locale control domain that the header declares removes it (qore#6352)
    if (trusted_only && !qore_module_load_is_trusted()) {
        return true;
    }
    qore_program_private* pp = qore_program_private::get(*pgm);
    ExceptionSink xsink;
    if (pp->setTimeZoneDirective(zone.c_str(), &xsink)) {
        error = "AOT time zone '";
        error += zone;
        error += "' cannot be set";
        if (label && *label) {
            error += " in ";
            error += label;
        }
        QoreValue ex_desc = xsink.getExceptionDesc();
        if (ex_desc.getType() == NT_STRING) {
            QoreStringValueHelper desc_str(ex_desc);
            if (desc_str->c_str() && *desc_str->c_str()) {
                error += ": ";
                error += desc_str->c_str();
            }
        }
        xsink.clear();
        return false;
    }
    return true;
}

//! replays the directives of an AOT image on the Program it is loaded into
/** @param ignore_time_zone true if the restrictions of the loading code disallow the time zone that the image sets
    (see applyAOTTimeZoneToProgram())
    @param ignore_time_zone_after_header the same for a directive that follows the header of a module, with the
    restrictions that the header's domains leave; -1 if it is the same as \a ignore_time_zone
*/
static bool applyAOTModuleCommandsToProgram(QoreProgram* pgm,
        QoreAOTBinaryReader& reader,
        const char* label, std::string& error, bool ignore_time_zone = false,
        int ignore_time_zone_after_header = -1) {
    // A literal before the first directive uses the zone inherited by this image, even if its value is read
    // from a lazy function context after the directive has changed the Program.
    reader.ambient_literal_zone = pgm->currentTZ();
    // the directives of the image also set the Program's time zone (qore#6270)
    if (!applyAOTTimeZoneToProgram(pgm, reader, label, error, ignore_time_zone,
            ignore_time_zone_after_header < 0 ? ignore_time_zone : static_cast<bool>(ignore_time_zone_after_header))) {
        return false;
    }
    std::vector<AOTModuleCommand> commands;
    std::string read_error;
    if (!readModuleCommands(reader, commands, read_error)) {
        error = "AOT module-command metadata read error";
        if (label && *label) {
            error += " in ";
            error += label;
        }
        if (!read_error.empty()) {
            error += ": " + read_error;
        }
        return false;
    }
    if (commands.empty()) {
        return true;
    }

    for (const AOTModuleCommand& command : commands) {
        if (command.module.empty() || command.command.empty()) {
            error = "AOT module-command metadata contains an empty module or command";
            if (label && *label) {
                error += " in ";
                error += label;
            }
            return false;
        }

        ExceptionSink xsink;
        QoreString qcmd(command.command.c_str());
        // the command is the Program's own recorded `%module-cmd` directive, not one from the loading code to
        // another Program: a sandboxed loader can load a compiled module as it can its source (issue #5905).
        // A command recorded from the source of the compiled program is replayed with the restrictions of the code
        // that loads the program and the restricting parse options that were in force at the directive: the loader
        // cannot loosen what the source was compiled under (issue #5699); an artifact that does not record them
        // (before v37) is replayed with the parse options that the program is declared with, a superset
        const QoreParseOptions declared_po = command.has_options
            ? QoreParseOptions(command.options_lo, command.options_hi) : pgm->getParseOptions();
        int rc = QMM.issueRuntimeCmd(command.module.c_str(), pgm, qcmd, &xsink, QoreModuleCommandContext::MC_REPLAY,
            &declared_po);
        if (rc < 0 || xsink.isException()) {
            error = "AOT module command failed";
            if (label && *label) {
                error += " in ";
                error += label;
            }
            error += ": %module-cmd(";
            error += command.module;
            error += ") ";
            error += command.command;

            QoreValue ex_desc = xsink.getExceptionDesc();
            if (ex_desc.getType() == NT_STRING) {
                QoreStringValueHelper desc_str(ex_desc);
                if (desc_str->c_str() && *desc_str->c_str()) {
                    error += ": ";
                    error += desc_str->c_str();
                }
            }
            xsink.clear();
            return false;
        }
    }

    printd(2, "AOT: replayed %d module command%s for '%s'\n",
        (int)commands.size(), commands.size() == 1 ? "" : "s",
        label ? label : "<aot>");
    return true;
}

//! Sets the error that applyAOTModuleCommandsToProgram() reports for metadata that cannot be opened
static void setAOTModuleCommandOpenError(const char* label, const std::string& read_error, std::string& error) {
    error = "AOT module-command metadata read error";
    if (label && *label) {
        error += " in ";
        error += label;
    }
    error += ": " + read_error;
}

static bool applyAOTModuleCommandsToProgram(QoreProgram* pgm,
        const uint8_t* metadata, uint32_t metadata_len,
        const char* label, std::string& error, bool ignore_time_zone = false) {
    QoreAOTBinaryReader reader;
    std::string read_error;
    if (!reader.open(metadata, metadata_len, read_error)) {
        setAOTModuleCommandOpenError(label, read_error, error);
        return false;
    }
    return applyAOTModuleCommandsToProgram(pgm, reader, label, error, ignore_time_zone);
}

//! Decide whether a recorded AOT dependency that failed to load is genuinely unavailable.
/** AOT dependency lists are built from the parsed program's feature lists at compile time, so they
    name exactly the modules that were loaded when the artifact was compiled — including optional
    %try-module modules whose %ifndef-guarded code (e.g. json's make_json) was baked in.  Such a
    module is therefore a hard runtime requirement: if it is genuinely unavailable the compiled
    function/type slots that reference it cannot be registered, which otherwise surfaces as a cryptic
    "unsupported AOT slot metadata" error far from the real cause.

    A failed load is only tolerated for a circular/in-progress dependency, which is still registered
    in the module map.  AOT init runs while binary-module initialization is temporarily outside the
    module-manager mutex, so this helper must use the locking lookup. */
static bool aotRequiredDepUnavailable(const char* dep) {
    return !QMM.findModule(dep);
}

// Check after loading providers and before deserializing code. This also covers a provider
// already in the process, without adding any namespace imports or replaying module initialization.
static bool aotCheckModuleVersions(const QoreAOTBinaryReader& reader, ExceptionSink& xsink) {
    std::vector<std::string> specs;
    std::string error;
    if (!readModuleVersions(reader, specs, error)) {
        xsink.raiseException("LOAD-MODULE-ERROR", "%s", error.c_str());
        return false;
    }
    for (const auto& spec : specs) {
        qore_check_aot_module_version(spec.c_str(), xsink);
        if (xsink) {
            return false;
        }
    }
    return true;
}

//! why a required dependency failed to load
enum class AOTDepLoadFailure {
    //! a circular or in-progress dependency, registered in the module map and resolved later, or, with an exception, a
    //! registered module whose error is raised as it is (also one that the load is refused)
    TOLERATED,
    //! not registered: the module could not be loaded
    UNAVAILABLE,
    //! registered, but its initialization failed (its init closure raised an exception): the module stays registered
    //! for the declarations that its failed load created, and cannot be used (qore#6217)
    INIT_FAILED,
};

//! Returns why a required dependency whose load failed is not available, or TOLERATED (see aotRequiredDepUnavailable())
/** \a pgm is the Program that the dependency was loaded into, if any.  A module that the load was refused, as code that
    is not trusted chose it, is not the module that was requested: whether its initialization failed does not count, and
    the refusal is the error
*/
static AOTDepLoadFailure aotRequiredDepFailure(const char* dep, const QoreProgram* pgm) {
    QoreAbstractModule* mi = QMM.findModule(dep);
    if (!mi) {
        return AOTDepLoadFailure::UNAVAILABLE;
    }
    if (QoreModuleManager::isModuleRefused(*mi, pgm)) {
        return AOTDepLoadFailure::TOLERATED;
    }
    return mi->isInitFailed() ? AOTDepLoadFailure::INIT_FAILED : AOTDepLoadFailure::TOLERATED;
}

//! Returns the exception of a dependency load as "ERR: desc" for a message, or an empty string
static std::string aotDepLoadExceptionText(ExceptionSink& xsink) {
    if (!xsink.isException()) {
        return std::string();
    }
    QoreStringValueHelper err(xsink.getExceptionErr());
    QoreStringValueHelper desc(xsink.getExceptionDesc());
    return std::string(err->c_str()) + ": " + desc->c_str();
}

//! An error that depends on the stack of the thread loading a module (see qore_has_thread_stack_error())
/** Kept with its code, as it is not an error of the module, and a module that cannot be loaded for this reason is not
    a module that is not available: %try-module must not replace it with its fallback code (issue #6047)
*/
struct AOTThreadStackError {
    //! the error code: QORE_PARSE_STACK_ERR, QORE_ALLOCATION_FAILURE_ERR or STACK-LIMIT-EXCEEDED; nullptr if there is
    //! none
    const char* err = nullptr;
    //! the description of the error
    std::string desc;

    //! Takes the first such error from the sink, if any; returns true if there was one, and clears the sink then
    bool take(ExceptionSink& xsink) {
        const QoreException* e = qore_find_thread_stack_error(xsink);
        if (!e) {
            return false;
        }
        QoreStringDataHelper code(e->err);
        err = !strcmp(code.c_str(), QORE_PARSE_STACK_ERR) ? QORE_PARSE_STACK_ERR
            : !strcmp(code.c_str(), QORE_ALLOCATION_FAILURE_ERR) ? QORE_ALLOCATION_FAILURE_ERR
            : "STACK-LIMIT-EXCEEDED";
        QoreStringValueHelper d(e->desc);
        desc = d->c_str();
        xsink.clear();
        return true;
    }
};

struct AOTDependencyLoadResult {
    std::string dependency;
    bool cancelled = false;
    //! the exception of the initialization of \a dependency, if it failed (qore#6217)
    std::string init_error;
    //! if so, restrictions can be the reason (see QoreAbstractModule::isInitFailureRestricted())
    bool init_restricted = false;
    //! the real exception code and description when a dependency's initializer failed (qore#9747)
    std::string dep_err_code;
    std::string dep_err_desc;
    //! a dependency could not be loaded within the stack of this thread
    AOTThreadStackError stack_error;

    explicit operator bool() const {
        return dependency.empty() && !cancelled && !stack_error.err && dep_err_code.empty();
    }
};

//! Load AOT providers globally, then import only the source-level dependency surface
/** Metadata without IMPORT_DEPENDENCIES takes the legacy path and imports every provider. */
static AOTDependencyLoadResult aotLoadModuleDependencies(ExceptionSink& xsink,
        const std::vector<std::string>& providers, const std::vector<std::string>& imports,
        bool imports_present, QoreProgram* local_pgm) {
    static constinit QoreEnvFlag force_legacy_imports_env("QORE_AOT_LEGACY_IMPORT_ALL");
    const bool force_legacy_imports = force_legacy_imports_env.get();
    static constinit QoreEnvFlag trace_dependencies_env("QORE_AOT_DEP_TRACE");
    const bool trace_dependencies = trace_dependencies_env.get();
    if (trace_dependencies) {
        fprintf(stderr, "[aot-deps] providers=%zu imports=%zu mode=%s\n", providers.size(), imports.size(),
            (!imports_present || force_legacy_imports) ? "legacy-import-all" : "provider/import-split");
    }
    AOTDependencyLoadResult result;
    size_t count = 0;
    auto load = [&](const std::vector<std::string>& deps, bool import) -> bool {
        for (const std::string& dep : deps) {
            if (count && !(count % 10)
                    && qore_check_cancel(&xsink, "AOT module dependency loading")) {
                result.cancelled = true;
                xsink.clear();
                return false;
            }
            ++count;
            if (trace_dependencies) {
                fprintf(stderr, "[aot-deps] %s=%s\n", import ? "import" : "provider", dep.c_str());
            }
            int rc = import ? MM.runTimeLoadModule(&xsink, dep.c_str(), local_pgm)
                : QMM.loadProviderModule(xsink, dep.c_str(), local_pgm);
            if (rc >= 0 && !xsink) {
                continue;
            }
            // a dependency that cannot be loaded within the stack of this thread fails the load with its error
            // (issue #6047)
            if (result.stack_error.take(xsink)) {
                result.dependency = dep;
                return false;
            }
            AOTDepLoadFailure failure = aotRequiredDepFailure(dep.c_str(), import ? local_pgm : nullptr);
            // A same-thread circular/in-progress dependency returns with no exception in xsink and
            // is already handled by (rc >= 0 && !xsink) above. If xsink has an exception while the
            // dependency is registered and not permanently init_failed (e.g. a constant/var
            // initializer threw, was interrupted/cancelled, hit a limit, or was refused access),
            // propagate the real error and abort loading this dependent module so neither it nor
            // the calling Program is left in a half state (qore#9747).
            if (failure == AOTDepLoadFailure::TOLERATED && xsink.isException()) {
                QoreValue err_val = xsink.getExceptionErr();
                QoreValue desc_val = xsink.getExceptionDesc();
                QoreStringValueHelper err_str(err_val);
                QoreStringValueHelper desc_str(desc_val);
                result.dependency = dep;
                result.dep_err_code = err_val.getType() == NT_STRING ? err_str->c_str() : "MODULE-LOAD-ERROR";
                result.dep_err_desc = desc_val.getType() == NT_STRING ? desc_str->c_str() : "";
                xsink.clear();
                return false;
            }
            // the first dependency that cannot be used fails the module; the other dependencies are loaded, and
            // their initialization runs, before it fails, as in the interpreter, which loads the other modules that
            // a module requires (qore#6217)
            if (failure != AOTDepLoadFailure::TOLERATED && result.dependency.empty()) {
                if (failure == AOTDepLoadFailure::INIT_FAILED) {
                    // a module whose initialization failed cannot be used; it stays registered
                    const QoreAbstractModule* mi = QMM.findModule(dep.c_str());
                    result.init_restricted = !mi || mi->isInitFailureRestricted();
                    result.init_error = aotDepLoadExceptionText(xsink);
                    if (result.init_error.empty()) {
                        result.init_error = "its initialization failed";
                    }
                }
                result.dependency = dep;
            }
            xsink.clear();
        }
        return result.dependency.empty();
    };

    if (!imports_present || force_legacy_imports) {
        load(providers, true);
        return result;
    }
    if (!load(providers, false)) {
        return result;
    }
    load(imports, true);
    return result;
}

extern "C" DLLEXPORT int qore_aot_run_v2(int /* argc */, char** /* argv */, const uint8_t* /* metadata */,
        int /* metadata_len */, const char* label, int64_t /* parse_options */, const QoreAOTFunc* /* functions */,
        int /* num_functions */) {
    // an executable compiled before the AOT runtime identity check of executables (issue #6898)
    qore_aot_check_image_runtime_identity(nullptr, "program", label);
    return 2;
}

// ---- AOT Module Runtime Functions ----

//! Per-module state for AOT-compiled modules
// Forward declaration
static int executeInitFunctions(QoreProgram* pgm,
    const std::vector<AOTInitFuncExecInfo>& exec_infos,
    const std::vector<AOTInitFuncDescriptor>& descriptors,
    const char* mod_name,
    QoreProgram* shadow_pgm,
    const char* mod_path,
    bool write_shadow,
    ExceptionSink* failure_sink,
    bool script_load,
    bool* module_init_failed);

struct AotModuleState {
    //! true if the module's init closure raised an exception: its initialization is not run again (qore#6217)
    bool init_failed = false;
    QoreProgram* pgm = nullptr;
    const QoreAOTFunc* funcs = nullptr;
    int num_funcs = 0;
    //! Serializes init-context construction for this module's shared shadow Program.
    /** Context construction appends LocalVars to the shadow Program's arena.  The lock is per module so a builder
        that resolves an API in another Program cannot block unrelated module builders while it waits for that
        Program's parse lock.
    */
    std::shared_ptr<QoreRecursiveThreadLock> shadow_build_lock =
        std::make_shared<QoreRecursiveThreadLock>();
    //! Modules that should be reexported (from %requires(reexport) directives)
    std::vector<std::string> reexport_deps;
    //! Every module that this module requires; this module is deleted before them at shutdown
    std::vector<std::string> deps;
    //! The modules that the directives of this module's source required directly, in their order
    /** the requirements that succeeded when the module was compiled (IMPORT_DEPENDENCIES); reported by
        get_module_hash() (qore_aot_get_module_requirements(), #7796)
    */
    std::vector<std::string> direct_deps;
    //! Serialized metadata retained only when deferred init cannot reuse an open reader.
    std::shared_ptr<const std::vector<uint8_t>> metadata;
    //! Reader opened during module_init and reused by deferred ns_init work.
    std::shared_ptr<QoreAOTBinaryReader> init_reader;
    //! Debug metadata shared by regular and deferred-init contexts.
    std::shared_ptr<const QoreAOTDebugMetadata> debug_metadata;
    //! Immutable init function descriptors (target type, ns path, item name) read during module_init
    std::shared_ptr<const std::vector<AOTInitFuncDescriptor>> init_descriptors;
    //! Module path/label used for get_module_context_path() during deferred module init
    std::string path;
    //! Progress of the one-time initialization of the shared shadow (module-own) Program's
    //! constant/static-var values.  The shadow Program is shared by ALL imports of this AOT module, so
    //! its ConstantEntries / static vars must be populated exactly once (by the first import that runs
    //! the init functions) AND fully before any concurrent importer reads them.  Guarded by
    //! get_aot_module_state_lock(); waiters block on get_aot_shadow_init_cond().  Makes the previously
    //! idempotent-but-non-atomic "!hasValue()" shadow-write guard explicit and race-free once the
    //! module-load lock no longer serializes init.
    enum ShadowInitState : unsigned char {
        SHADOW_NOT_STARTED = 0,  //!< no import has begun populating the shadow
        SHADOW_IN_PROGRESS,      //!< shadow_init_tid is populating the shadow; other importers wait
        SHADOW_DONE              //!< shadow fully populated; importers read it and write only their target
    };
    ShadowInitState shadow_init_state = SHADOW_NOT_STARTED;
    int shadow_init_tid = 0;     //!< owner thread while SHADOW_IN_PROGRESS
    //! The compiled body of the module's \c del closure (a MODULE_DEL init function), built by the pass that
    //! populates the shadow (the module's own Program, whose locals it owns), run by qore_aot_module_delete() when
    //! the module is unloaded (#6015)
    QoreAOTContextHolder del_ctx;
    AotFunctionPtr del_fn = nullptr;
};

//! Map from module name to per-module state
/** Multiple AOT modules can be loaded simultaneously.  Each module's init creates a
    QoreProgram and stores it here keyed by module name.  The ns_init function uses
    get_module_context()->getName() to find the correct program for the module being
    imported.

    Thread safety: Access is serialized by get_aot_module_state_lock().  The binary module loader releases the
    module-manager mutex while running module init code, so this state cannot rely on QoreModuleManager locking.
*/
static QoreNeverDestroyed<std::unordered_map<std::string, AotModuleState>> aot_module_map_storage;
static std::unordered_map<std::string, AotModuleState>& aot_module_map = aot_module_map_storage.value;

//! Returns the names of the modules that an AOT module requires: its providers and its imports
static std::vector<std::string> aotModuleDependencyNames(const std::vector<std::string>& providers,
        const std::vector<std::string>* imports = nullptr) {
    std::vector<std::string> rv = providers;
    if (imports) {
        for (const std::string& dep : *imports) {
            if (std::find(rv.begin(), rv.end(), dep) == rv.end()) {
                rv.push_back(dep);
            }
        }
    }
    return rv;
}

static bool useAOTSharedInitMetadata() {
    static constinit QoreEnvFlag enabled_env("QORE_DISABLE_AOT_SHARED_INIT_METADATA");
    const bool enabled = !enabled_env.get();
    return enabled;
}

//! Current module being initialized (valid only during qore_aot_module_init / _init_v2)
/** These encode a per-init-context concept: they are written at a module's load start and read only
    as the ns_init fallback during that same module's init, always on the loading thread.  They are
    thread_local so that concurrent cold init of *different* modules (enabled once the process-global
    module-load lock M is retired) cannot clobber each other's "current module" context.  While M
    still serializes init, only one thread is ever in init at a time, so this is behaviorally
    identical to the previous file-global storage; see aot_module_init_context_path below for the
    same pattern. */
static thread_local QoreProgram* aot_module_pgm = nullptr;
namespace {
struct aot_module_name_tag {};
//! not a thread_local object with a destructor, as code run at exit by the static objects can load modules and read AOT
//! code after exit() destroyed the thread-local objects of its thread (qore#8448)
using aot_module_name_tls = QoreTeardownSafeTls<std::string, aot_module_name_tag>;
//! returns the object of the current thread, which is created when the thread first uses it
DLLLOCAL std::string& aot_module_name() {
    return aot_module_name_tls::get();
}
}
namespace {
struct aot_module_path_tag {};
//! not a thread_local object with a destructor, as code run at exit by the static objects can load modules and read AOT
//! code after exit() destroyed the thread-local objects of its thread (qore#8448)
using aot_module_path_tls = QoreTeardownSafeTls<std::string, aot_module_path_tag>;
//! returns the object of the current thread, which is created when the thread first uses it
DLLLOCAL std::string& aot_module_path() {
    return aot_module_path_tls::get();
}
}
static thread_local const QoreAOTFunc* aot_module_funcs = nullptr;
static thread_local int aot_module_num_funcs = 0;

//! Runtime .qmod path passed by the module loader to generated API-2 AOT module init adapters.
namespace {
struct aot_module_init_context_path_tag {};
//! not a thread_local object with a destructor, as code run at exit by the static objects can load modules and read AOT
//! code after exit() destroyed the thread-local objects of its thread (qore#8448)
using aot_module_init_context_path_tls = QoreTeardownSafeTls<std::string, aot_module_init_context_path_tag>;
//! returns the object of the current thread, which is created when the thread first uses it
DLLLOCAL std::string& aot_module_init_context_path() {
    return aot_module_init_context_path_tls::get();
}
}

// the Program loading the AOT module whose initialization runs in this thread, if named (see
// QoreAOTModuleInitLoaderHelper)
static thread_local QoreProgram* aot_module_init_loader_pgm = nullptr;

//! The error code of an AOT module initialization error that is not \c MODULE-LOAD-ERROR, or its argument
/** qore_aot_module_init_v3() returns only the description of an error, which the init adapter that qcc generates in
    every module passes to qore_aot_raise_init_error() in the same thread; an error with another code records its
    description and its code here, and qore_aot_raise_init_error() raises that description with the code.  An error
    for a module that the module requires and that cannot be loaded records the name of that module, which
    qore_aot_raise_init_error() raises as the argument of the exception, so that the module loader can name the
    missing module when it loads the source module instead (qore#7004).  A module whose initialization failed is named,
    too, unless code with restrictions loads the requiring module or loaded the module that failed: the loader looks
    for the variant without it.

    The codes:
    - \c LOAD-MODULE-ERROR: a loaded dependency fails a version requirement (qore#9750)
    - \c AOT-MODULE-RESTRICTED: the module uses functionality that the restrictions inherited from the Program loading
      it do not allow (see design/module-parse-option-masks.md)
    - \c PARSE-EXCEPTION: the module, which is not library code, sets parse options that give capabilities, and code
      with restrictions loads it (qore#8119)
    - \c PROGRAM-ERROR: the restrictions of the code that loads the module could not be resolved (qore#8119)
    - \c PARSE-STACK-LIMIT-EXCEEDED and \c STACK-LIMIT-EXCEEDED: a module that the module loads could not be loaded
      within the stack of this thread (see aotThreadStackInitError())
*/
struct QoreAOTModuleInitError {
    //! the description returned by qore_aot_module_init_v3(), only compared, never dereferenced
    const QoreStringNode* desc = nullptr;
    //! the error code
    const char* err = nullptr;
    //! owned error code string for dynamic exception codes propagated from dependency initializers (qore#9747)
    std::string err_storage;
    //! the module that the module requires and that could not be loaded or initialized, if that is the error
    std::string dep;
};
namespace {
struct aot_module_init_error_tag {};
//! not a thread_local object with a destructor, as code run at exit by the static objects can load modules and read AOT
//! code after exit() destroyed the thread-local objects of its thread (qore#8448)
using aot_module_init_error_tls = QoreTeardownSafeTls<QoreAOTModuleInitError, aot_module_init_error_tag>;
//! returns the object of the current thread, which is created when the thread first uses it
DLLLOCAL QoreAOTModuleInitError& aot_module_init_error() {
    return aot_module_init_error_tls::get();
}
}

//! Returns the description of the error for a module that the module requires and that cannot be used
/** Records the name of the module for qore_aot_raise_init_error(), which raises it as the argument of the
    \c MODULE-LOAD-ERROR exception (see QoreAOTModuleInitError; qore#7004): the module could not be loaded, or its
    initialization failed
*/
static QoreStringNode* aotMissingDependencyInitError(QoreStringNode* err, const std::string& dep) {
    aot_module_init_error().desc = err;
    aot_module_init_error().err = "MODULE-LOAD-ERROR";
    aot_module_init_error().dep = dep;
    return err;
}

//! Preserve the module loader's version error and its argument across the AOT initialization ABI.
static QoreStringNode* aotVersionInitError(ExceptionSink& xsink) {
    QoreStringValueHelper desc(xsink.getExceptionDesc());
    QoreStringNode* err = new QoreStringNode(desc->c_str());
    QoreValue arg = xsink.getExceptionArg();
    auto& recorded = aot_module_init_error();
    recorded.desc = err;
    recorded.err = "LOAD-MODULE-ERROR";
    recorded.dep = arg.getType() == NT_STRING ? QoreStringValueHelper(arg)->c_str() : "";
    xsink.clear();
    return err;
}

//! Returns the description of an initialization error that depends on the stack of this thread, with its code
/** The code is recorded for qore_aot_raise_init_error() (see QoreAOTModuleInitError); the description starts with the
    error's own description.
*/
static QoreStringNode* aotThreadStackInitError(const AOTThreadStackError& e, const char* mod_name) {
    QoreStringNode* err = new QoreStringNodeMaker("%s (while loading AOT module '%s')", e.desc.c_str(),
        mod_name ? mod_name : "<unknown>");
    aot_module_init_error().desc = err;
    aot_module_init_error().err = e.err;
    return err;
}

// the functional domains that the module metadata record of the AOT module whose initialization runs in this thread
// declares, if set (see QoreAOTModuleExpectedDomainsHelper; qore#6351)
namespace {
struct aot_module_init_expected_module_tag {};
//! not a thread_local object with a destructor, as code run at exit by the static objects can load modules and read AOT
//! code after exit() destroyed the thread-local objects of its thread (qore#8448)
using aot_module_init_expected_module_tls = QoreTeardownSafeTls<std::string, aot_module_init_expected_module_tag>;
//! returns the object of the current thread, which is created when the thread first uses it
DLLLOCAL std::string& aot_module_init_expected_module() {
    return aot_module_init_expected_module_tls::get();
}
}
static thread_local int64 aot_module_init_expected_domains = 0;
static thread_local bool aot_module_init_expected_set = false;

QoreAOTModuleExpectedDomainsHelper::QoreAOTModuleExpectedDomainsHelper(const char* module, int64 domains)
        : old_domains(aot_module_init_expected_domains), old_set(aot_module_init_expected_set) {
    // the new name is copied before anything is changed: a failed allocation changes nothing
    std::string new_module(module);
    old_module.swap(aot_module_init_expected_module());
    aot_module_init_expected_module().swap(new_module);
    aot_module_init_expected_domains = domains;
    aot_module_init_expected_set = true;
}

QoreAOTModuleExpectedDomainsHelper::~QoreAOTModuleExpectedDomainsHelper() {
    // the constructor created the object, and the thread's objects are destroyed only by exit(), which does not
    // return here: no object is created (and nothing can throw) in the destructor
    std::string* expected = aot_module_init_expected_module_tls::getIfExists();
    assert(expected);
    if (expected) {
        expected->swap(old_module);
    }
    aot_module_init_expected_domains = old_domains;
    aot_module_init_expected_set = old_set;
}

QoreAOTModuleInitLoaderHelper::QoreAOTModuleInitLoaderHelper(QoreProgram* loader)
        : old_loader(aot_module_init_loader_pgm) {
    aot_module_init_loader_pgm = loader;
}

QoreAOTModuleInitLoaderHelper::~QoreAOTModuleInitLoaderHelper() {
    aot_module_init_loader_pgm = old_loader;
}

extern "C" DLLEXPORT void qore_aot_set_module_init_context_path(QoreModuleInitContext* ctx) {
    if (ctx && !ctx->path.empty()) {
        aot_module_init_context_path() = ctx->path;
    } else {
        qore_aot_clear_module_init_context_path();
    }
}

extern "C" DLLEXPORT void qore_aot_clear_module_init_context_path() {
    if (std::string* path = aot_module_init_context_path_tls::getIfExists()) {
        path->clear();
    }
}

static void append_unique_module_paths(std::vector<std::string>& target, const std::vector<std::string>& source) {
    for (const std::string& path : source) {
        bool seen = false;
        for (const std::string& existing : target) {
            if (existing == path) {
                seen = true;
                break;
            }
        }
        if (!seen) {
            target.push_back(path);
        }
    }
}

static void inheritAOTModulePathLists(QoreProgram* local_pgm, QoreProgram* parent_pgm,
        const std::vector<std::string>& module_prepended = {},
        const std::vector<std::string>& module_appended = {}) {
    if (!local_pgm) {
        return;
    }

    qore_program_private* local_priv = qore_program_private::get(*local_pgm);
    if (!local_priv) {
        return;
    }

    // an AOT module initialized as library code (see QoreModuleInitSandboxBarrierHelper) has a library Program
    if (qore_module_init_library()) {
        local_priv->library_module = true;
        // the closures that its initialization creates can run as deferred module initialization (qore#6337)
        qore_module_init_set_program(local_pgm);
    }

    // the lists are those of the Program loading the module when the module loader names it, as for the inherited
    // parse options: the loader loads the module's descriptor dependencies and finds the modules it checks for an
    // AOT module of a build tree with them (see QoreModuleManager::checkAOTModuleDependencyFiles()), so the modules
    // that the module's initialization loads, those it re-exports among them, must be found in the same way
    if (aot_module_init_loader_pgm) {
        parent_pgm = aot_module_init_loader_pgm;
    }
    // with the directories of the AOT modules whose dependencies this thread is loading for it (this module is
    // loaded as one of them; see QoreModulePathScope)
    std::vector<std::string> parent_prepended, parent_appended;
    // the directories that code that is not trusted added that the module's Program takes
    std::set<std::string> local_tenant;
    if (parent_pgm && parent_pgm != local_pgm) {
        // library code does not resolve its own dependencies and child modules through the module paths of code that
        // is not trusted that loads it, nor through the directories of the modules found with them; a library
        // module's own Program has only library code's own
        const qore_program_private* parent_priv = qore_program_private::get(*parent_pgm);
        qore_program_private::getEffectiveModulePathLists(parent_pgm, parent_prepended, parent_appended);
        // a copy taken after the lists: a parse in the parent can add to them meanwhile, and a directory is marked
        // before it is added
        const std::set<std::string> tenant = qore_program_private::getEffectiveTenantModulePaths(parent_pgm);
        if (!qore_module_init_untrusted_loader() || parent_priv->library_module) {
            // the directories that code that is not trusted added stay its choice in the module's Program
            // (qore#7908); marked before they are added
            local_tenant = tenant;
        } else {
            // library code that code that is not trusted loads takes only the directories that the host added, not
            // those that that code added (qore#7908)
            auto is_tenant = [&tenant] (const std::string& dir) -> bool {
                return tenant.find(dir) != tenant.end();
            };
            parent_prepended.erase(std::remove_if(parent_prepended.begin(), parent_prepended.end(), is_tenant),
                parent_prepended.end());
            parent_appended.erase(std::remove_if(parent_appended.begin(), parent_appended.end(), is_tenant),
                parent_appended.end());
        }
    }
    // the module's own compiled directives, as applyModulePathDirective() records them for a source module: those of
    // a Program whose code is not trusted are that code's choice (qore#7908); marked before they are added
    if (!local_priv->library_module && qore_program_code_is_untrusted(local_pgm)) {
        local_tenant.insert(module_prepended.begin(), module_prepended.end());
        local_tenant.insert(module_appended.begin(), module_appended.end());
    }

    AutoLocker al(local_priv->module_path_lock);
    // fork() waits for the change (see recordLock(); qore#10067)
    std::lock_guard<std::mutex> rl(local_priv->threadContainerLock());
    local_priv->tenant_module_paths.insert(local_tenant.begin(), local_tenant.end());

    // Source modules inherit the importing Program's path lists, then apply
    // their own directives while parsing. Recreate the equivalent qmod search
    // order: module prepends, inherited prepends, global module path,
    // inherited appends, module appends.
    append_unique_module_paths(local_priv->prepended_module_paths, module_prepended);
    append_unique_module_paths(local_priv->prepended_module_paths, parent_prepended);
    append_unique_module_paths(local_priv->appended_module_paths, parent_appended);
    append_unique_module_paths(local_priv->appended_module_paths, module_appended);
}

static bool aotInitTraceEnabled() {
    static constinit QoreEnvFlag enabled_env("QORE_AOT_INIT_TRACE");
    const bool enabled = enabled_env.get();
    return enabled;
}

// Depth of module-load lock acquisitions held by the current thread.  The lock is recursive, so
// this can be > 1 when a module load re-enters module loading (e.g. an AOT module initializer
// loading another module).  Maintained in all builds so that the debug assertion below can tell
// "this thread already holds the module-load lock" (legal) from "this thread is acquiring it for
// the first time while holding an inner lock" (a lock-order inversion).
static thread_local unsigned qore_module_load_lock_depth = 0;

#ifdef DEBUG
// Depth of module-inner locks (locks that must be acquired *after* the module-load lock) held by
// the current thread; see QoreModuleInnerLockHelper.  Only tracked in debug builds; the assertion
// that reads it is the only consumer, so it does not exist at all in non-debug builds.
static thread_local unsigned qore_module_inner_lock_depth = 0;
#endif

QoreModuleLoadLockHelper::QoreModuleLoadLockHelper() {
    // The process-global module-load lock M has been RETIRED: it no longer takes a lock.
    //
    // M conflated two roles and was held across the whole module load, including the cross-thread
    // dependency wait, which reformed a process-wide deadlock (a thread holding M blocked on a
    // cross-thread module load whose counterparty needed M).  Its roles are now covered without a
    // global lock:
    //   - "serialize init" is per-feature single-writer load state (ModuleManager's
    //     ModuleLoadEntry/waiter loop) + the AOT shared shadow-Program init barrier
    //     (AotModuleState::shadow_init_state) + per-Program / per-module state; and
    //   - "lock ordering vs. the target parse lock" is covered by the cross-thread cycle detector
    //     (the wait-for graph of QoreWaitGraph.h) — AOT init takes no cross-Program parse-ownership lock, so no
    //     parse-lock ABBA can form.
    //
    // The depth counter and the assertion below are retained as a debug regression net: they detect
    // a module-inner lock (e.g. module-jni's class-map lock, marked via QoreModuleInnerLockHelper)
    // being held across the start of a module load — the inversion that retiring M would otherwise
    // let deadlock silently.  A held inner lock is legal only when this thread is already inside a
    // module load (load_depth > 0), i.e. the inner lock was taken *during* init, not across it.
    assert(!qore_module_inner_lock_depth || qore_module_load_lock_depth);

    ++qore_module_load_lock_depth;
}

QoreModuleLoadLockHelper::~QoreModuleLoadLockHelper() {
    assert(qore_module_load_lock_depth);
    --qore_module_load_lock_depth;
}

// NOTE: the bodies below are compiled out in non-debug builds, but the symbols are always exported
// so that a module built with a different DEBUG setting than libqore still links; in that case the
// tracking is simply inert
QoreModuleInnerLockHelper::QoreModuleInnerLockHelper() {
#ifdef DEBUG
    ++qore_module_inner_lock_depth;
#endif
}

QoreModuleInnerLockHelper::~QoreModuleInnerLockHelper() {
#ifdef DEBUG
    assert(qore_module_inner_lock_depth);
    --qore_module_inner_lock_depth;
#endif
}

static QoreThreadLock& get_aot_module_state_lock() {
    // never destroyed: code run by static destructors and atexit handlers can still use it (qore#8424)
    static QoreThreadLock& lock = *new QoreThreadLock;
    return lock;
}

// Condition variable used to let a thread that is applying an already-loaded AOT module to a new
// Program wait until another thread has finished populating the module's shared "shadow" Program
// (its own QoreProgram, shared by every importing Program).  Guarded by get_aot_module_state_lock().
// Once the process-global module-load lock no longer serializes AOT init, concurrent imports of the
// same module race the shared shadow; this barrier makes the shadow populated exactly once and fully
// before any concurrent importer reads it.  The populating thread holds no lock across generated init
// code (module init reads already-loaded dependency constants and does not trigger a circular
// cross-module shadow apply; real module-dependency cycles are detected at load time).
//
// The *waiting* thread, however, does hold a lock that matters: a runtime load_module() reaches here
// with the target Program's parse lock held, and lockParsing() blocks every other thread in that
// Program while it is held.  The wait is therefore bounded -- see AOT_SHADOW_INIT_WAIT_TIMEOUT_MS and
// the barrier in runAOTModuleInitForProgram() -- so that a stalled or lost population can never wedge
// an entire Program.
static QoreCondition& get_aot_shadow_init_cond() {
    // never destroyed: code run by static destructors and atexit handlers can still use it (qore#8424)
    static QoreCondition& cond = *new QoreCondition;
    return cond;
}

//! How long a concurrent importer waits for the shared AOT shadow Program to be populated
/** Bounded because the waiter holds the target Program's parse lock; on expiry the import is
    abandoned as retryable rather than held open.  Generous enough that a genuinely slow population
    is waited out rather than repeatedly abandoned.
*/
static constexpr int64 AOT_SHADOW_INIT_WAIT_TIMEOUT_MS = 120000;

#ifdef DEBUG
//! Test-only override for the bounded AOT module/shadow init wait timeout in milliseconds
static int64 aotShadowInitWaitTimeoutMs() {
    static constinit QoreLazyValue<QoreEnvironmentValue> env_setting([]() -> QoreEnvironmentValue {
        return QoreEnvironmentValue("QORE_AOT_TEST_INIT_WAIT_TIMEOUT_MS");
    });
    const char* s = env_setting.get().c_str();
    if (s && *s) {
        char* end = nullptr;
        long long v = strtoll(s, &end, 10);
        if (end != s && *end == '\0' && v > 0 && v <= AOT_SHADOW_INIT_WAIT_TIMEOUT_MS) {
            return static_cast<int64>(v);
        }
    }
    return AOT_SHADOW_INIT_WAIT_TIMEOUT_MS;
}
#else
static constexpr int64 aotShadowInitWaitTimeoutMs() {
    return AOT_SHADOW_INIT_WAIT_TIMEOUT_MS;
}
#endif

//! The thread running each module initialization claimed in a Program (qore_program_private::initializing_aot_modules)
/** Guarded by get_aot_module_state_lock(); an entry exists exactly while the claim does.  A caller that needs the
    initialization to be complete when it returns - the import of the module into the Program, or the load of the
    module itself - waits for another thread's claim to be released; a claim held by the calling thread is its own
    nested re-entry, which must not wait for itself.
*/
static QoreNeverDestroyed<std::map<std::pair<const qore_program_private*, std::string>, int>>
    aot_module_init_owners_storage;
static std::map<std::pair<const qore_program_private*, std::string>, int>& aot_module_init_owners
    = aot_module_init_owners_storage.value;

//! Signaled whenever a module initialization claim is released; used with get_aot_module_state_lock()
static QoreCondition& get_aot_module_init_claim_cond() {
    // never destroyed: code run by static destructors and atexit handlers can still use it (qore#8424)
    static QoreCondition& cond = *new QoreCondition;
    return cond;
}

//! How long a caller that needs a module's initialization in a Program waits for another thread running it
/** Bounded for the same reason as the shadow wait: the caller holds the target Program's parse lock.
*/
static constexpr int64 AOT_MODULE_INIT_OWNER_WAIT_TIMEOUT_MS = AOT_SHADOW_INIT_WAIT_TIMEOUT_MS;

//! Claims a module's initialization in a Program for the calling thread; called with get_aot_module_state_lock() held
static void aotClaimModuleInitIntern(qore_program_private* target_pp, const std::string& mod_name) {
    target_pp->initializing_aot_modules.insert(mod_name);
    aot_module_init_owners[std::make_pair(target_pp, mod_name)] = q_gettid();
}

//! Releases a module initialization claim and wakes its waiters; called with get_aot_module_state_lock() held
static void aotReleaseModuleInitIntern(qore_program_private* target_pp, const std::string& mod_name) {
    target_pp->initializing_aot_modules.erase(mod_name);
    aot_module_init_owners.erase(std::make_pair(target_pp, mod_name));
    get_aot_module_init_claim_cond().broadcast();
}

//! Returns the thread running a claimed module initialization in a Program, or 0; state lock held
static int aotModuleInitOwnerIntern(const qore_program_private* target_pp, const std::string& mod_name) {
    auto i = aot_module_init_owners.find(std::make_pair(target_pp, mod_name));
    return i == aot_module_init_owners.end() ? 0 : i->second;
}

//! Test hook: the module whose initialization, once claimed by an import, waits for another thread's import
/** Set with \c QORE_AOT_TEST_INIT_CLAIM_BARRIER; the regression test of module initialization ownership uses it to
    make an importer of the module whose Program is being loaded into reach the point where it used to run the
    Program's pending module initializations exactly while the loading thread holds a freshly published claim.
*/
static const char* aotTestInitClaimBarrierModule() {
    static constinit QoreLazyValue<QoreEnvironmentValue> mod_setting([]() -> QoreEnvironmentValue {
        return QoreEnvironmentValue("QORE_AOT_TEST_INIT_CLAIM_BARRIER");
    });
    const char* mod = mod_setting.get().c_str();
    return mod && *mod ? mod : nullptr;
}

//! Test hook state: how often imports passed the pending-initialization point of each module Program
/** Guarded by get_aot_module_state_lock(); maintained only while the hook is enabled.
*/
static QoreNeverDestroyed<std::map<const qore_program_private*, uint64_t>> aot_test_foreign_init_passes_storage;
static std::map<const qore_program_private*, uint64_t>& aot_test_foreign_init_passes
    = aot_test_foreign_init_passes_storage.value;

//! Test hook: signaled when an import passes the pending-initialization point of a module Program
static QoreCondition& get_aot_test_foreign_init_pass_cond() {
    // never destroyed: code run by static destructors and atexit handlers can still use it (qore#8424)
    static QoreCondition& cond = *new QoreCondition;
    return cond;
}

namespace {
//! The fork handler of the AOT module state (see QoreForkHandlers.h)
/** The state lock is only held in short critical sections (its waits release it), so it is acquired before fork();
    in the child, the module initializations that other threads of the parent had claimed are released as if they
    had failed, so that they are run again instead of being waited for: a failed initialization pass only leaves
    entries pending, which the next pass fills.
*/
class AotModuleStateForkHandler : public QoreForkThreadLock {
public:
    AotModuleStateForkHandler() : QoreForkThreadLock(get_aot_module_state_lock(), QFLR_AOT_MODULE_STATE,
            "aot_module_state", QFLM_ACQUIRE, false, {&get_aot_shadow_init_cond(), &get_aot_module_init_claim_cond(),
            &get_aot_test_foreign_init_pass_cond()}) {
    }

    void child() noexcept override {
        QoreForkThreadLock::child();
        int tid = qore_fork_get_tid();
        for (auto i = aot_module_init_owners.begin(), e = aot_module_init_owners.end(); i != e;) {
            if (i->second == tid) {
                ++i;
                continue;
            }
            // the claim's Program is not const; the key only identifies it
            const_cast<qore_program_private*>(i->first.first)->initializing_aot_modules.erase(i->first.second);
            i = aot_module_init_owners.erase(i);
        }
        for (auto& i : aot_module_map) {
            AotModuleState& ms = i.second;
            if (ms.shadow_init_state == AotModuleState::SHADOW_IN_PROGRESS && ms.shadow_init_tid != tid) {
                ms.shadow_init_state = AotModuleState::SHADOW_NOT_STARTED;
                ms.shadow_init_tid = 0;
            }
            // held only while a module's initialization contexts are built, which runs no Qore code, so the forking
            // thread cannot hold it; a thread that held it does not exist in the child
            if (ms.shadow_build_lock) {
                ms.shadow_build_lock->reinitAfterFork(&ma_recursive);
            }
        }
    }
};

QoreNeverDestroyed<AotModuleStateForkHandler> aot_module_state_fork_handler;

#ifdef DEBUG
//! a thread that holds a lock until it is released; for the fork unit tests
class AotUtLockHolder {
public:
    AotUtLockHolder(std::function<void()> lock, std::function<void()> unlock) {
        t = std::thread([this, lock, unlock]() {
            lock();
            std::unique_lock<std::mutex> ul(m);
            held = true;
            cv.notify_all();
            cv.wait(ul, [this] { return release; });
            ul.unlock();
            unlock();
        });
        std::unique_lock<std::mutex> ul(m);
        cv.wait(ul, [this] { return held; });
    }

    ~AotUtLockHolder() {
        {
            std::lock_guard<std::mutex> lg(m);
            release = true;
            cv.notify_all();
        }
        t.join();
    }

private:
    std::mutex m;
    std::condition_variable cv;
    bool held = false;
    bool release = false;
    std::thread t;
};
#endif
}

#ifdef DEBUG
int qore_aot_ut_fork_module_state(QoreProgram* pgm) {
    static const char* other_mod = "<fork unit test: other thread>";
    static const char* own_mod = "<fork unit test: forking thread>";
    qore_program_private* pp = qore_program_private::get(*pgm);
    int tid = q_gettid();
    // a thread ID that is not the forking thread's
    int other_tid = tid + 1000000;
    std::shared_ptr<QoreRecursiveThreadLock> build_lock;
    {
        AutoLocker al(get_aot_module_state_lock());
        AotModuleState& other = aot_module_map[other_mod];
        other.shadow_init_state = AotModuleState::SHADOW_IN_PROGRESS;
        other.shadow_init_tid = other_tid;
        build_lock = other.shadow_build_lock;
        pp->initializing_aot_modules.insert(other_mod);
        aot_module_init_owners[std::make_pair(pp, std::string(other_mod))] = other_tid;
        AotModuleState& own = aot_module_map[own_mod];
        own.shadow_init_state = AotModuleState::SHADOW_IN_PROGRESS;
        own.shadow_init_tid = tid;
        pp->initializing_aot_modules.insert(own_mod);
        aot_module_init_owners[std::make_pair(pp, std::string(own_mod))] = tid;
    }
    int rc;
    {
        // another thread builds the initialization contexts of the module whose initialization it claimed
        AotUtLockHolder holder([build_lock]() { build_lock->lock(); }, [build_lock]() { build_lock->unlock(); });
        QoreUtForkPipe fpipe;
        pid_t pid = fork();
        if (!pid) {
            int crc = 0;
            {
                AutoLocker al(get_aot_module_state_lock());
                AotModuleState& other = aot_module_map[other_mod];
                // the claims of the other thread are released
                if (other.shadow_init_state != AotModuleState::SHADOW_NOT_STARTED || other.shadow_init_tid) {
                    crc |= 1;
                }
                if (pp->initializing_aot_modules.count(other_mod)
                        || aot_module_init_owners.count(std::make_pair(pp, std::string(other_mod)))) {
                    crc |= 2;
                }
                // the claims of the forking thread are kept
                AotModuleState& own = aot_module_map[own_mod];
                if (own.shadow_init_state != AotModuleState::SHADOW_IN_PROGRESS || own.shadow_init_tid != tid
                        || !pp->initializing_aot_modules.count(own_mod)
                        || aotModuleInitOwnerIntern(pp, own_mod) != tid) {
                    crc |= 4;
                }
            }
            // the build lock that the other thread held is free
            if (build_lock->trylock()) {
                crc |= 8;
            } else {
                build_lock->unlock();
            }
            fpipe.childExit(crc);
        }
        rc = pid > 0 ? fpipe.waitChild(pid) : -1;
    }
    {
        AutoLocker al(get_aot_module_state_lock());
        for (const char* mod : {other_mod, own_mod}) {
            aot_module_map.erase(mod);
            pp->initializing_aot_modules.erase(mod);
            aot_module_init_owners.erase(std::make_pair(pp, std::string(mod)));
        }
    }
    return rc;
}
#endif

//! Extract dependency module names from source \%requires directives
/** Parses the source to find all \%requires directives and extracts the module names.
    Skips "qore" since it's always available.
    NOTE: Properly skips \%requires inside block comments and line comments.
    \param source the source text
    \param source_len length of source
    \param reexport_deps if non-null, receives names of deps with (reexport) flag
    \return vector of dependency module names
*/
static std::vector<std::string> extractDependencies(const char* source, int source_len,
        std::vector<std::string>* reexport_deps = nullptr) {
    std::vector<std::string> deps;
    const char* p = source;
    const char* end = source + source_len;
    bool in_block_comment = false;

    while (p < end) {
        // Check for block comment start/end
        if (!in_block_comment && p + 1 < end && p[0] == '/' && p[1] == '*') {
            in_block_comment = true;
            p += 2;
            continue;
        }
        if (in_block_comment && p + 1 < end && p[0] == '*' && p[1] == '/') {
            in_block_comment = false;
            p += 2;
            continue;
        }
        if (in_block_comment) {
            ++p;
            continue;
        }

        // Skip leading whitespace
        while (p < end && (*p == ' ' || *p == '\t')) {
            ++p;
        }

        // Skip line comments (# ...)
        if (p < end && *p == '#') {
            while (p < end && *p != '\n') {
                ++p;
            }
            if (p < end) {
                ++p;  // skip newline
            }
            continue;
        }

        // Check for %requires directive
        if (p + 9 <= end && strncmp(p, "%requires", 9) == 0) {
            p += 9;
            // Skip whitespace after %requires
            while (p < end && (*p == ' ' || *p == '\t')) {
                ++p;
            }
            // Check for optional (reexport) flag
            bool is_reexport = false;
            if (p + 10 <= end && strncmp(p, "(reexport)", 10) == 0) {
                is_reexport = true;
                p += 10;
                while (p < end && (*p == ' ' || *p == '\t')) {
                    ++p;
                }
            }
            // Extract module name (until whitespace, newline, or version operator)
            const char* name_start = p;
            while (p < end && *p != '\n' && *p != ' ' && *p != '\t' &&
                   *p != '<' && *p != '>' && *p != '=') {
                ++p;
            }
            if (p > name_start) {
                std::string dep_name(name_start, p - name_start);
                // Skip "qore" as it's always available
                if (dep_name != "qore") {
                    deps.push_back(dep_name);
                    if (is_reexport && reexport_deps) {
                        reexport_deps->push_back(dep_name);
                    }
                }
            }
        }

        // Skip to end of line
        while (p < end && *p != '\n') {
            // Also check for block comment start within the line
            if (p + 1 < end && p[0] == '/' && p[1] == '*') {
                in_block_comment = true;
                p += 2;
                break;
            }
            ++p;
        }
        if (p < end && *p == '\n') {
            ++p;  // skip newline
        }
    }

    return deps;
}

struct AOTModuleInitRunResult {
    bool attempted = false;
    bool success = true;
    bool hard_error = false;
    //! set when the attempt gave up waiting for another thread to populate the module's shared shadow Program
    bool shadow_wait_timeout = false;
    //! set when the attempt gave up waiting for another thread running the module's initialization in the Program
    bool owner_wait_timeout = false;
    //! set when the module's init closure raised an exception on a prior attempt, also in another thread
    bool prior_init_failed = false;
    std::string error;

    //! records that the init closure raised an exception on a prior attempt: it is not run again (qore#6217)
    DLLLOCAL void setPriorInitFailed() {
        attempted = true;
        success = false;
        hard_error = true;
        prior_init_failed = true;
        // used where QoreAbstractModule::reportInitFailure() raises no exception: it does not say that the failure was
        // that of another attempt, which only code that no sandbox governs is told (qore#9004)
        error = "the initialization of the module failed";
    }

    //! true if the attempt gave up a bounded wait while the caller holds the target Program's parse lock
    DLLLOCAL bool waitTimedOut() const {
        return shadow_wait_timeout || owner_wait_timeout;
    }
};

static void retryPendingAOTModuleInitsForProgram(QoreProgram* tpgm,
        ExceptionSink& xsink, bool allow_shadow_wait = true);

static void aotFindInitConstantEntries(const AOTInitFuncDescriptor& desc, QoreProgram* pgm,
        QoreProgram* shadow_pgm, ConstantEntry*& target_ce, ConstantEntry*& shadow_ce);

//! Returns true if an init descriptor still has target or shadow state to populate
static bool aotInitDescriptorNeedsExecution(const AOTInitFuncDescriptor& desc, QoreProgram* pgm,
        QoreProgram* shadow_pgm, bool write_shadow) {
    qore_program_private* pp = qore_program_private::get(*pgm);
    qore_program_private* shadow_pp = shadow_pgm ? qore_program_private::get(*shadow_pgm) : nullptr;

    switch (desc.target_type) {
        case AOTCompiledInitFunc::NS_CONSTANT:
        case AOTCompiledInitFunc::CLASS_CONSTANT: {
            ConstantEntry* target_ce = nullptr;
            ConstantEntry* shadow_ce = nullptr;
            aotFindInitConstantEntries(desc, pgm, shadow_pgm, target_ce, shadow_ce);
            if (!target_ce && !shadow_ce) {
                return true;
            }
            bool target_done = !target_ce || target_ce->hasValue();
            bool shadow_done = !write_shadow || !shadow_ce || shadow_ce == target_ce || shadow_ce->hasValue();
            return !target_done || !shadow_done;
        }

        case AOTCompiledInitFunc::STATIC_VAR: {
            auto find_static_var = [&desc](qore_program_private* p) -> QoreVarInfo* {
                if (!p) {
                    return nullptr;
                }
                const qore_ns_private* found_ns = nullptr;
                const QoreClass* qc = qore_root_ns_private::runtimeFindClassByPath(
                    *p->RootNS, desc.ns_path.c_str(), found_ns);
                return qc ? qore_class_private::get(*const_cast<QoreClass*>(qc))->vars.find(
                    desc.item_name.c_str()) : nullptr;
            };
            auto has_concrete_value = [](QoreVarInfo* vi) -> bool {
                if (!vi || !vi->eval_init) {
                    return false;
                }
                QoreValue value = vi->getRuntimeReferencedValue();
                bool concrete = !value.needsEval();
                value.discard(nullptr);
                return concrete;
            };
            QoreVarInfo* target_vi = find_static_var(pp);
            QoreVarInfo* shadow_vi = find_static_var(shadow_pp);
            if (!target_vi && !shadow_vi) {
                return true;
            }
            bool target_done = !target_vi || has_concrete_value(target_vi);
            bool shadow_done = !write_shadow || !shadow_vi || shadow_vi == target_vi
                || has_concrete_value(shadow_vi);
            return !target_done || !shadow_done;
        }

        case AOTCompiledInitFunc::GLOBAL_VAR:
        case AOTCompiledInitFunc::GLOBAL_VAR_CONSTRUCT: {
            auto find_global_var = [&desc](qore_program_private* p) -> Var* {
                if (!p) {
                    return nullptr;
                }
                qore_ns_private* ns = findNamespaceByPath(qore_ns_private::get(*p->RootNS), desc.ns_path);
                return ns ? ns->var_list.runtimeFindVar(desc.item_name.c_str()) : nullptr;
            };
            Var* target_var = find_global_var(pp);
            Var* shadow_var = find_global_var(shadow_pp);
            if (!target_var && !shadow_var) {
                return true;
            }
            bool same_storage = target_var && shadow_var
                && target_var->parseGetVar() == shadow_var->parseGetVar();
            bool target_done = !target_var || target_var->isAOTInitDone();
            bool shadow_done = !write_shadow || !shadow_var || same_storage || shadow_var->isAOTInitDone();
            return !target_done || !shadow_done;
        }

        case AOTCompiledInitFunc::MODULE_INIT:
            return write_shadow;

        // the context of the del closure is built, but the closure not run, by the pass that populates the shadow
        case AOTCompiledInitFunc::MODULE_DEL:
            return write_shadow;

        case AOTCompiledInitFunc::OUTLINED_HELPER:
            return false;
    }
    return true;
}

//! Runs a module's AOT initializers for one Program
/** @param allow_shadow_wait whether this call may wait for another thread to populate the module's shared shadow
    Program; the wait runs with the target Program's parse lock held, so a caller that has already waited once for
    this module passes false rather than holding that lock for a second timeout
    @param publish_merged true when the caller has just merged the module into the Program and needs its
    initialization to be complete on return: the module is recorded as merged and its initialization claimed in the
    same critical section, so no other thread can see the module merged but unclaimed and run its initialization in
    this caller's place, and an initialization another thread is already running is waited for instead of being
    reported as done; false for the retry fixpoint, which skips a module whose initialization another call runs
*/
static AOTModuleInitRunResult runAOTModuleInitForProgram(const std::string& mod_name,
        QoreProgram* tpgm, ExceptionSink& xsink, bool allow_shadow_wait = true, bool publish_merged = false) {
    AOTModuleInitRunResult result;
    if (mod_name.empty() || !tpgm) {
        return result;
    }
    qore_program_private* target_pp = qore_program_private::get(*tpgm);

    // a module whose init closure raised an exception is not initialized again, which would run the closure again
    // (qore#6217); a load through the module manager reports it before, this covers the other paths
    {
        AutoLocker al(get_aot_module_state_lock());
        auto sit = aot_module_map.find(mod_name);
        if (sit != aot_module_map.end() && sit->second.init_failed) {
            result.setPriorInitFailed();
            return result;
        }
    }

    const QoreAOTFunc* init_funcs = nullptr;
    int init_num_funcs = 0;
    QoreProgram* mod_pgm_ptr = nullptr;
    QoreProgram* init_ctx_pgm = nullptr;
    std::shared_ptr<QoreRecursiveThreadLock> shadow_build_lock;
    std::shared_ptr<const std::vector<uint8_t>> init_metadata;
    std::shared_ptr<QoreAOTBinaryReader> cached_init_reader;
    std::shared_ptr<const QoreAOTDebugMetadata> cached_debug_metadata;
    std::shared_ptr<const std::vector<AOTInitFuncDescriptor>> init_descriptor_snapshot;
    std::string mod_path;
    // whether this run is the one that populates the shared shadow (module-own) Program; set
    // exactly once per module under the state lock (see AotModuleState::shadow_init_state)
    bool write_shadow = false;
    //! true while this thread owns the module's shadow population claim, including on nested re-entry
    bool holds_shadow_claim = false;

    // RAII backstop: if this run claims the one-time shadow population but does not reach finish()
    // below (early return or C++ unwind), release the claim and wake any waiters so a concurrent
    // importer can claim and complete it — waiters must never be stranded.  The normal-path
    // transition (SHADOW_DONE on success, back to SHADOW_NOT_STARTED on a retryable failure)
    // happens in finish(), which disarms this by clearing write_shadow.
    //
    // Declared BEFORE the block that can take the claim, so it is already armed at the instant
    // write_shadow becomes true.  Previously it was constructed after that block, leaving a window
    // in which the claim was held with no guard covering it: anything that left the function in
    // that window stranded SHADOW_IN_PROGRESS forever, with no thread populating and every later
    // importer of that module blocking on the condition below.
    struct ShadowInitFinalizer {
        const std::string& mod_name;
        bool& write_shadow;
        ~ShadowInitFinalizer() {
            if (!write_shadow) {
                return;
            }
            AutoLocker al(get_aot_module_state_lock());
            auto sit = aot_module_map.find(mod_name);
            if (sit != aot_module_map.end()) {
                sit->second.shadow_init_state = AotModuleState::SHADOW_NOT_STARTED;
                sit->second.shadow_init_tid = 0;
            }
            get_aot_shadow_init_cond().broadcast();
        }
    } shadow_finalizer{mod_name, write_shadow};

    // test hook: the number of passes of imports through this Program's pending-initialization point when the
    // claim below was taken; see aotTestInitClaimBarrierModule()
    bool test_claim_barrier = false;
    uint64_t test_passes_at_claim = 0;

    {
        AutoLocker aot_state_al(get_aot_module_state_lock());
        auto it = aot_module_map.find(mod_name);
        if (aotInitTraceEnabled()) {
            fprintf(stderr, "[aot-init] ns_init module=%s map_found=%d descriptors=%zu metadata=%zu funcs=%d\n",
                mod_name.c_str(), it != aot_module_map.end(),
                it != aot_module_map.end() && it->second.init_descriptors
                    ? it->second.init_descriptors->size() : 0,
                it != aot_module_map.end() && it->second.metadata
                    ? it->second.metadata->size() : 0,
                it != aot_module_map.end() ? it->second.num_funcs : 0);
        }
        // Publishing the module as merged and claiming its initialization happen in this one critical section.
        // Published on its own, the module was visible to the retry fixpoint of any other thread (every import of a
        // module runs one on the module's Program) as merged and not yet claimed, so that thread ran the
        // initialization and the caller's own attempt found it claimed and returned at once: load_module() returned
        // while another thread was still initializing the module it loaded.
        if (publish_merged && it != aot_module_map.end()) {
            target_pp->merged_aot_modules.insert(mod_name);
        }
        // the deadline of the wait for another thread's claim below, set when the first wait starts
        std::chrono::steady_clock::time_point owner_wait_deadline;
        bool owner_waited = false;
        while (true) {
            if (it == aot_module_map.end()
                    || !it->second.init_descriptors || it->second.init_descriptors->empty()
                    || (!it->second.init_reader && !it->second.metadata)
                    || target_pp->merged_aot_modules.find(mod_name)
                        == target_pp->merged_aot_modules.end()
                    || target_pp->initialized_aot_modules.find(mod_name)
                        != target_pp->initialized_aot_modules.end()) {
                return result;
            }
            if (target_pp->initializing_aot_modules.find(mod_name) == target_pp->initializing_aot_modules.end()) {
                break;
            }
            // The initialization is claimed.  The retry fixpoint leaves it to the claimant, and so does a nested
            // re-entry of the claimant itself, which must not wait for its own claim.  A caller that needs the
            // initialization complete waits for another thread's claim to be released; the wait is bounded like
            // the shadow wait, because this thread holds the target Program's parse lock.
            int owner = aotModuleInitOwnerIntern(target_pp, mod_name);
            if (!publish_merged || !owner || owner == q_gettid()) {
                return result;
            }
            const int64 wait_timeout_ms = aotShadowInitWaitTimeoutMs();
            int64 remaining_ms = wait_timeout_ms;
            if (!owner_waited) {
                owner_waited = true;
                owner_wait_deadline = std::chrono::steady_clock::now()
                    + std::chrono::milliseconds(wait_timeout_ms);
            } else {
                remaining_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                    owner_wait_deadline - std::chrono::steady_clock::now()).count();
            }
            int wait_rc = remaining_ms > 0
                ? get_aot_module_init_claim_cond().waitWithInterrupt(get_aot_module_state_lock(), remaining_ms,
                    &xsink)
                : QORE_COND_RESULT_TIMEOUT;
            if (wait_rc == QORE_COND_RESULT_INTERRUPTED) {
                result.attempted = true;
                result.success = false;
                return result;
            }
            if (wait_rc == QORE_COND_RESULT_TIMEOUT) {
                result.attempted = true;
                result.success = false;
                result.owner_wait_timeout = true;
                result.error = "timed out waiting for thread " + std::to_string(owner) + " to initialize module '"
                    + mod_name + "' in the target Program; leaving this initialization to that thread";
                return result;
            }
            // the module state may have changed while the lock was released
            it = aot_module_map.find(mod_name);
            if (it != aot_module_map.end() && it->second.init_failed) {
                // the init closure raised an exception in the other thread (qore#10144)
                result.setPriorInitFailed();
                return result;
            }
        }

        aotClaimModuleInitIntern(target_pp, mod_name);
        // not for the initialization in the module's own Program before the merge (qore#9747): no import passes there
        if (publish_merged && it->second.pgm != tpgm && aotTestInitClaimBarrierModule()
                && mod_name == aotTestInitClaimBarrierModule()) {
            test_claim_barrier = true;
            test_passes_at_claim = aot_test_foreign_init_passes[target_pp];
        }
        init_funcs = it->second.funcs;
        init_num_funcs = it->second.num_funcs;
        mod_pgm_ptr = it->second.pgm;
        init_ctx_pgm = mod_pgm_ptr ? mod_pgm_ptr : tpgm;
        shadow_build_lock = it->second.shadow_build_lock;
        init_metadata = it->second.metadata;
        cached_init_reader = it->second.init_reader;
        cached_debug_metadata = it->second.debug_metadata;
        init_descriptor_snapshot = it->second.init_descriptors;
        mod_path = it->second.path;

        // Coordinate the one-time population of the shared shadow Program.  Only the first
        // importer populates it (write_shadow=true); concurrent importers of the same module
        // wait here until it is fully populated, then read it (write_shadow=false).
        //
        // This wait must be bounded.  It runs with the *target Program's parse lock* held by the
        // caller (QoreAbstractModule::addToProgram() -> QoreBuiltinModule::addToProgramImpl()),
        // and qore_program_private::lockParsing() blocks every other thread in that Program while
        // parse_tid is held.  Waiting here without a bound therefore does not stall one import, it
        // deadlocks the whole Program: every thread that has to resolve a name at runtime piles up
        // behind the parse lock.  Seen in the field on a qorus-core instance that stopped serving
        // entirely -- parse_tid held by the waiter, 46 threads blocked in lockParsing(), no thread
        // populating the shadow, the HTTP listener bound but accepting nothing, and startup never
        // completing.  A previous comment here asserted this "cannot deadlock" and was "inert"
        // because no thread ever observes SHADOW_IN_PROGRESS from another thread; both halves of
        // that were wrong.
        //
        // On expiry, give up this attempt as retryable rather than keeping the parse lock: the
        // caller's retry fixpoint (retryPendingAOTModuleInitsForProgram()) comes back for it.
        // Deliberately NOT reclaiming the other thread's claim here: reclaiming is only safe
        // sequentially, after a completed-but-failed pass (see finish() below); stealing it from a
        // populator that is merely slow would run two populating passes concurrently.
        while (true) {
            // 'it' may be invalidated by the wait below; re-find each iteration
            auto sit = aot_module_map.find(mod_name);
            if (sit == aot_module_map.end()) {
                break;  // module state removed (unloaded) concurrently; nothing to populate
            }
            if (sit->second.init_failed) {
                // the init closure raised an exception in the thread that this one waited for; the claim is free again,
                // and taking it would run the closure a second time (qore#10144)
                aotReleaseModuleInitIntern(target_pp, mod_name);
                result.setPriorInitFailed();
                return result;
            }
            if (sit->second.shadow_init_state == AotModuleState::SHADOW_IN_PROGRESS
                    && sit->second.shadow_init_tid != q_gettid()) {
                if (!allow_shadow_wait) {
                    // an earlier attempt in this call already gave up waiting for this population while holding
                    // this Program's parse lock; waiting again would hold it for a second full timeout
                    aotReleaseModuleInitIntern(target_pp, mod_name);
                    result.attempted = true;
                    result.success = false;
                    result.shadow_wait_timeout = true;
                    result.error = "another thread is still populating the shared AOT shadow Program for module '"
                        + mod_name + "'; not waiting for it again with the target Program's parse lock held";
                    return result;
                }
                int wait_rc = get_aot_shadow_init_cond().waitWithInterrupt(
                    get_aot_module_state_lock(), aotShadowInitWaitTimeoutMs(), &xsink);
                if (wait_rc == QORE_COND_RESULT_INTERRUPTED) {
                    aotReleaseModuleInitIntern(target_pp, mod_name);
                    result.attempted = true;
                    result.success = false;
                    return result;
                }
                if (wait_rc == QORE_COND_RESULT_TIMEOUT) {
                    aotReleaseModuleInitIntern(target_pp, mod_name);
                    result.attempted = true;
                    result.success = false;
                    result.shadow_wait_timeout = true;
                    result.error = "timed out waiting for another thread to populate the shared "
                        "AOT shadow Program for module '" + mod_name + "'; releasing the target "
                        "Program's parse lock and leaving this initialization to be retried";
                    return result;
                }
                continue;  // re-find and re-check after wake
            }
            if (sit->second.shadow_init_state == AotModuleState::SHADOW_NOT_STARTED) {
                sit->second.shadow_init_state = AotModuleState::SHADOW_IN_PROGRESS;
                sit->second.shadow_init_tid = q_gettid();
                write_shadow = true;
            }
            // the claim is also held here when this thread is re-entering for the same module (nested recursion),
            // in which case other importers are waiting for this thread without write_shadow being set
            holds_shadow_claim = sit->second.shadow_init_state == AotModuleState::SHADOW_IN_PROGRESS
                && sit->second.shadow_init_tid == q_gettid();
            // else SHADOW_DONE, or SHADOW_IN_PROGRESS by this same thread (nested recursion):
            // read the shadow, do not (re)populate it -> write_shadow stays false
            break;
        }
    }

    assert(init_descriptor_snapshot);
    const std::vector<AOTInitFuncDescriptor>& init_descriptors = *init_descriptor_snapshot;

    bool init_marker_active = true;
    struct InitMarkerFinalizer {
        qore_program_private* target_pp;
        const std::string& mod_name;
        bool& active;
        ~InitMarkerFinalizer() {
            if (!active) {
                return;
            }
            AutoLocker al(get_aot_module_state_lock());
            aotReleaseModuleInitIntern(target_pp, mod_name);
        }
    } init_marker_finalizer{target_pp, mod_name, init_marker_active};

    if (!useAOTSharedInitMetadata() && init_metadata) {
        init_metadata = std::make_shared<const std::vector<uint8_t>>(*init_metadata);
    }

    result.attempted = true;

    auto finish = [&](bool success, bool hard_error = false, const std::string& error = std::string()) {
        AutoLocker aot_state_al(get_aot_module_state_lock());
        aotReleaseModuleInitIntern(target_pp, mod_name);
        if (success) {
            target_pp->initialized_aot_modules.insert(mod_name);
        } else {
            target_pp->initialized_aot_modules.erase(mod_name);
        }
        init_marker_active = false;
        auto it = aot_module_map.find(mod_name);
        if (it != aot_module_map.end()) {
            if (write_shadow) {
                // Complete the one-time shared-shadow population claim: on success the shadow is
                // fully populated (SHADOW_DONE); on failure return it to SHADOW_NOT_STARTED so the
                // cross-module retry fixpoint (or a concurrent importer) can claim it again — the
                // shadow writes are guarded by !hasValue()/aot_shell_pending, so a second
                // populating pass is safe and only fills entries the failed pass left pending.
                it->second.shadow_init_state = success ? AotModuleState::SHADOW_DONE
                    : AotModuleState::SHADOW_NOT_STARTED;
                it->second.shadow_init_tid = 0;
            }
        }
        if (write_shadow) {
            // disarm shadow_finalizer: the state transition above is complete
            write_shadow = false;
            get_aot_shadow_init_cond().broadcast();
        }
        result.success = success;
        result.hard_error = hard_error;
        result.error = error;
        return result;
    };

    if (!init_ctx_pgm) {
        return finish(false, true, "missing module program");
    }
    if (init_ctx_pgm != tpgm) {
        // Complete the module Program's own pending initializations only when this thread owns that Program's
        // parse lock.  Module code runs in the module's Program, so a load_module() call there merges other
        // modules into it while the Program's parse lock is held by the loading thread, which runs and completes
        // their initializations itself.  An import that ran them from here would execute another module's
        // initialization in a Program it does not own, alongside the thread that does, and could take the place
        // of that thread's own attempt.  A constant left pending in the module Program is still recovered on its
        // first read (qore_aot_run_pending_constant_init()).
        if (qore_program_private::get(*init_ctx_pgm)->parsingLocked()) {
            retryPendingAOTModuleInitsForProgram(init_ctx_pgm, xsink);
            if (xsink) {
                return finish(false);
            }
        }
        if (aotTestInitClaimBarrierModule()) {
            // test hook: record that an import passed the point where it used to run the module Program's pending
            // initializations; see aotTestInitClaimBarrierModule()
            AutoLocker aot_state_al(get_aot_module_state_lock());
            ++aot_test_foreign_init_passes[qore_program_private::get(*init_ctx_pgm)];
            get_aot_test_foreign_init_pass_cond().broadcast();
        }
    }

    if (test_claim_barrier) {
        // test hook: hold the claim until an import of a module whose Program this is has passed that point
        AutoLocker aot_state_al(get_aot_module_state_lock());
        const std::chrono::steady_clock::time_point deadline = std::chrono::steady_clock::now()
            + std::chrono::milliseconds(AOT_MODULE_INIT_OWNER_WAIT_TIMEOUT_MS);
        bool passed = true;
        while (aot_test_foreign_init_passes[target_pp] == test_passes_at_claim) {
            int64 remaining_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                deadline - std::chrono::steady_clock::now()).count();
            if (remaining_ms <= 0 || get_aot_test_foreign_init_pass_cond().waitWithInterrupt(
                    get_aot_module_state_lock(), remaining_ms, &xsink) != QORE_COND_RESULT_SUCCESS) {
                passed = false;
                break;
            }
        }
        fprintf(stderr, "[aot-test] init claim barrier module=%s: %s\n", mod_name.c_str(),
            passed ? "passed" : "not passed");
        if (xsink) {
            return finish(false);
        }
    }

    // Keep shadow_pgm pointing at the module's own Program even when tpgm == mod_pgm_ptr (pre-merge shadow
    // initialization), so AOTPendingConstantInit records and MODULE_DEL closures remain module-owned (qore#9747).
    QoreProgram* shadow_pgm = mod_pgm_ptr;
    std::vector<AOTInitFuncDescriptor> pending_descriptors;
    std::unordered_set<std::string> pending_func_names;
    for (size_t i = 0; i < init_descriptors.size(); ++i) {
        if (i && !(i % 100) && qore_check_cancel(&xsink, "AOT pending initializer filtering")) {
            return finish(false);
        }
        const AOTInitFuncDescriptor& desc = init_descriptors[i];
        if (aotInitDescriptorNeedsExecution(desc, tpgm, shadow_pgm, write_shadow)) {
            pending_func_names.insert(desc.name);
            pending_descriptors.push_back(desc);
        }
    }
    if (aotInitTraceEnabled()) {
        fprintf(stderr, "[aot-init] ns_init module=%s pending descriptors=%zu/%zu\n",
            mod_name.c_str(), pending_descriptors.size(), init_descriptors.size());
    }
    if (pending_descriptors.empty()) {
        return finish(true);
    }

    // before the contexts of the initialization code are built, which its execution releases, so that the module can be
    // loaded again (qore#10144)
    if (!QMM.isTenantChosenModule(mod_name.c_str()) && QoreModuleInitCallerLimitsHelper::prepare(xsink)) {
        return finish(false);
    }

    std::unordered_map<std::string, const QoreAOTFunc*> func_map;
    for (int i = 0; init_funcs && i < init_num_funcs; ++i) {
        if (i && !(i % 100) && qore_check_cancel(&xsink, "AOT pending initializer function lookup")) {
            return finish(false);
        }
        const char* fname = init_funcs[i].name;
        if (init_funcs[i].fn_ptr && isAOTInitFunctionName(fname)
                && pending_func_names.find(fname) != pending_func_names.end()) {
            func_map[fname] = &init_funcs[i];
        }
    }
    if (aotInitTraceEnabled()) {
        fprintf(stderr, "[aot-init] ns_init module=%s init func_map=%zu\n",
            mod_name.c_str(), func_map.size());
    }

    QoreAOTBinaryReader fallback_init_reader;
    const QoreAOTBinaryReader* init_reader = cached_init_reader.get();
    if (!init_reader) {
        std::string reader_error;
        if (!init_metadata || !fallback_init_reader.open(init_metadata->data(),
                static_cast<uint32_t>(init_metadata->size()), reader_error)) {
            return finish(false, true, std::string("metadata open failed: ") + reader_error);
        }
        init_reader = &fallback_init_reader;
    }

    RootQoreNamespace* mod_root = init_ctx_pgm->getRootNS();
    if (!mod_root) {
        return finish(false, true, "missing module root namespace");
    }
    qore_ns_private* init_root_priv = qore_ns_private::get(*mod_root);
    std::vector<AOTInitFuncExecInfo> init_func_contexts;
    int registered = 0;
    std::vector<std::string> registration_errors;
    auto debug_metadata = cached_debug_metadata;
    if (!debug_metadata && init_metadata) {
        debug_metadata = makeAOTDebugMetadata(*init_reader,
            init_metadata->data(), static_cast<int>(init_metadata->size()));
    }
    {
        // Lock a Program's parse context before the per-module shadow builder.  Static method references decoded
        // below acquire this parse context.  Taking the shadow lock first can deadlock with the first importer,
        // which already owns the shadow Program's parse context and is waiting to build the same module's contexts.
        //
        // While this thread holds the shadow claim, every other importer of this module waits for it (see
        // shadow_init_state above), each holding the parse lock of the Program it is importing into.  Locking the
        // Program this thread happens to be executing in would therefore deadlock whenever that Program is one of
        // theirs: this thread's current Program is incidental to the population and is not always the import
        // target -- Program::loadModule() imports into another Program without changing it.  Lock the Program that
        // owns the shadow instead, which no waiting importer holds.  Retiring the process-global module-load lock
        // (see QoreModuleLoadLockHelper) left this as the only serialization, on the invariant that AOT
        // initialization takes no cross-Program parse-ownership lock.
        // without the claim no importer can be waiting for this thread, so the thread-current Program is kept
        QoreProgram* parse_ctx_pgm = holds_shadow_claim ? init_ctx_pgm : getProgram();
        ProgramRuntimeParseContextHelper current_pch(&xsink, parse_ctx_pgm);
        if (xsink) {
            return finish(false);
        }
        // building the contexts of the module's initialization code resolves its variants, which are checked against
        // the module's own parse options, as the parser checks them for the same source, not against those of the
        // importing code (#5556)
        LoadTimeParseOptionsHelper init_poh(init_ctx_pgm->getParseOptions());
        // Serialize only builders for this module's shared shadow Program.  Context
        // deserialization can resolve APIs in another Program and wait for its parse
        // lock; taking that context above gives every same-module importer one lock order
        // (Program parse context, then shadow builder), while the per-module scope avoids
        // coupling unrelated module loads.
        assert(shadow_build_lock);
        AutoLocker shadow_build_al(*shadow_build_lock);
        // The module's own Program owns the local variables of the initializers in every pass, as their code can
        // outlive the Program that imports the module: a closure in a constant of the module, which every later
        // importer shares, and a thread that an initializer starts, which runs in the module's Program.  The storage
        // of local variables is freed with the Program that owns it.
        //
        // This does not grow with each import (#5381): the module's Program is initialized before the module is merged
        // into another one (qore#9747), so an import copies the values and no initializer is left here.  Only an
        // import made by an initializer of the module itself finds entries without a value.
        registerAOTFunctionsFromSlotMaps(*init_reader, init_root_priv,
            init_ctx_pgm, func_map, registered, &init_func_contexts, nullptr,
            &registration_errors, debug_metadata, false);
    }

    if (aotInitTraceEnabled()) {
        fprintf(stderr, "[aot-init] ns_init module=%s registered=%d contexts=%zu remaining=%zu\n",
            mod_name.c_str(), registered, init_func_contexts.size(), func_map.size());
    }
    if (!registration_errors.empty()) {
        std::string msg = makeAOTRegistrationFailureMessage(mod_name.c_str(), registered,
            static_cast<int>(func_map.size() + registered), &func_map, &registration_errors);
        return finish(false, true, msg);
    }

    printd(2, "AOT ns_init '%s': got %d init func contexts\n",
        mod_name.c_str(), (int)init_func_contexts.size());
    if (!init_func_contexts.empty()) {
        printd(2, "AOT ns_init '%s': executing %d init functions\n",
            mod_name.c_str(), (int)init_func_contexts.size());
        // the initializers are the module's own code: they run with the module's parse options, as its contexts are
        // built with them above, not with those of the code that imports it or that is being parsed when it is
        // loaded (qore#6189)
        LoadTimeParseOptionsHelper exec_poh(init_ctx_pgm->getParseOptions());
        bool module_init_failed = false;
        int failed = executeInitFunctions(tpgm, init_func_contexts,
            pending_descriptors, mod_name.c_str(), shadow_pgm,
            mod_path.empty() ? nullptr : mod_path.c_str(),
            write_shadow, &xsink, false, &module_init_failed);
        if (module_init_failed) {
            // the module's init closure raised an exception: the module stays registered but cannot be used, as a
            // source module whose initialization failed (qore#6217); it is a hard error, so its initialization is not
            // retried, which would run the closure again
            QMM.setModuleInitFailed(mod_name.c_str(), xsink);
            {
                AutoLocker aot_state_al(get_aot_module_state_lock());
                auto it = aot_module_map.find(mod_name);
                if (it != aot_module_map.end()) {
                    it->second.init_failed = true;
                }
            }
            return finish(false, true);
        }
        return finish(failed == 0);
    }

    return finish(true);
}

static void retryPendingAOTModuleInitsForProgram(QoreProgram* tpgm,
        ExceptionSink& xsink, bool allow_shadow_wait) {
    if (!tpgm) {
        return;
    }
    qore_program_private* target_pp = qore_program_private::get(*tpgm);

    for (int round = 0; round < 16; ++round) {
        std::vector<std::string> pending;
        {
            AutoLocker aot_state_al(get_aot_module_state_lock());
            for (const auto& entry : aot_module_map) {
                const AotModuleState& state = entry.second;
                // a module whose init closure raised an exception is not initialized again (qore#6217)
                if (!state.init_failed && state.init_descriptors && !state.init_descriptors->empty()
                        && (state.init_reader || state.metadata)
                        && target_pp->merged_aot_modules.find(entry.first)
                            != target_pp->merged_aot_modules.end()
                        && target_pp->initialized_aot_modules.find(entry.first)
                            == target_pp->initialized_aot_modules.end()
                        && target_pp->initializing_aot_modules.find(entry.first)
                            == target_pp->initializing_aot_modules.end()) {
                    pending.push_back(entry.first);
                }
            }
        }
        if (pending.empty()) {
            return;
        }

        bool completed_any = false;
        bool attempted_any = false;
        for (const std::string& name : pending) {
            AOTModuleInitRunResult r =
                runAOTModuleInitForProgram(name, tpgm, xsink, allow_shadow_wait);
            if (xsink) {
                return;
            }
            attempted_any = attempted_any || r.attempted;
            completed_any = completed_any || (r.attempted && r.success);
            if (r.hard_error) {
                printd(0, "AOT ns_init '%s': %s\n", name.c_str(), r.error.c_str());
            }
        }
        if (!attempted_any || !completed_any) {
            return;
        }
    }
}

//! Strip %requires directives from source code
/** AOT modules have already resolved their dependencies at compile time, so we must
    not process %requires directives when parsing the embedded source at runtime.
    Dependencies are loaded explicitly before the embedded source is parsed; replaying
    %requires here would re-enter module loading while the current module is still
    registered as in-progress.

    For %try-module blocks, we need special handling:
    - Strip the %try-module and %endtry directives themselves
    - Try to load the module at runtime
    - If the module loads successfully, strip the fallback code inside the block
    - If the module fails to load, KEEP the fallback code (typically %define directives)
      so that conditional compilation works correctly
*/
//! Strips the module directives from the embedded source of an AOT module, loading the modules of %try-module
/** @param stack_error set to the error of a module of a %try-module that could not be loaded within the stack of this
    thread, which is not a module that is not available: the source returned is then incomplete and must not be parsed
*/
static std::string stripRequiresDirectives(const char* source, int source_len, QoreProgram* target_pgm,
        AOTThreadStackError& stack_error) {
    std::string result;
    result.reserve(source_len);

    const char* p = source;
    const char* end = source + source_len;

    // Track try-module state: depth and whether current block's module loaded
    struct TryModuleState {
        bool module_loaded;
    };
    std::vector<TryModuleState> try_module_stack;

    while (p < end) {
        // Skip leading whitespace
        while (p < end && (*p == ' ' || *p == '\t')) {
            ++p;
        }

        // Check for %requires directive
        if (p + 9 <= end && strncmp(p, "%requires", 9) == 0) {
            // Skip the entire line (including the newline)
            while (p < end && *p != '\n') {
                ++p;
            }
            if (p < end) {
                ++p;  // skip the newline
            }
            // Replace with a comment to preserve line numbers
            result += "# [AOT: %requires stripped]\n";
        } else if (p + 17 <= end && strncmp(p, "%try-child-module", 17) == 0) {
            // Child module declarations are delivered by the module description function
            // (qore_aot_fill_module_children()), so the directive must not be processed again when the
            // embedded source is parsed; see design/qore-module-structure.md "Child Modules"
            p += 17;
            const char* child_start = p;
            while (p < end && *p != '\n') {
                ++p;
            }
            std::string child(child_start, p - child_start);
            if (p < end) {
                ++p;  // skip the newline
            }
            result += "# [AOT: %try-child-module";
            result += child;
            result += " stripped]\n";
        } else if (p + 11 <= end && strncmp(p, "%try-module", 11) == 0) {
            // Start of %try-module block - extract module name and try to load it
            p += 11;
            while (p < end && (*p == ' ' || *p == '\t')) {
                ++p;
            }
            const char* mod_start = p;
            while (p < end && *p != '\n' && *p != ' ' && *p != '\t') {
                ++p;
            }
            std::string mod_name(mod_start, p - mod_start);

            // Try to load the module (it may already be loaded)
            bool loaded = false;
            if (!mod_name.empty()) {
                ExceptionSink xsink;
                QoreProgram* load_target = target_pgm;
                if (!load_target) {
                    AutoLocker aot_state_al(get_aot_module_state_lock());
                    load_target = aot_module_pgm;
                }
                int rc = MM.runTimeLoadModule(&xsink, mod_name.c_str(), load_target);
                loaded = (rc >= 0 && !xsink);
                if (stack_error.take(xsink)) {
                    return result;
                }
                xsink.clear();
            }

            try_module_stack.push_back({loaded});

            // Skip to end of line
            while (p < end && *p != '\n') {
                ++p;
            }
            if (p < end) {
                ++p;
            }
            result += "# [AOT: %try-module ";
            result += mod_name;
            result += loaded ? " loaded]\n" : " not loaded - keeping fallback]\n";
        } else if (p + 7 <= end && strncmp(p, "%endtry", 7) == 0) {
            // End of %try-module block
            if (!try_module_stack.empty()) {
                try_module_stack.pop_back();
            }
            while (p < end && *p != '\n') {
                ++p;
            }
            if (p < end) {
                ++p;
            }
            result += "# [AOT: %endtry]\n";
        } else if (!try_module_stack.empty() && try_module_stack.back().module_loaded) {
            // Inside a %try-module block where the module loaded - strip this line
            // (the fallback code is not needed)
            while (p < end && *p != '\n') {
                ++p;
            }
            if (p < end) {
                ++p;
            }
            result += "# [AOT: try-module fallback stripped]\n";
        } else {
            // Either outside try-module, or inside a block where module didn't load
            // Copy the line as-is (keeping %define and other fallback directives)
            while (p < end && *p != '\n') {
                result += *p++;
            }
            if (p < end) {
                result += *p++;  // copy the newline
            }
        }
    }

    return result;
}

//! Reads the options of a qcc-compiled executable, which precede the arguments of the program
/** @param argc the number of command-line arguments
    @param argv the command-line arguments
    @param parse_options the parse options of the program, to which the options can add
    @param init_signals set to false if signal handling is disabled

    @return the index of the first argument of the program
*/
static int qore_aot_read_executable_options(int argc, char** argv, QoreParseOptions& parse_options,
        bool& init_signals) {
    int first_arg = 1;
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "-b") == 0) {
            // Disable signal handling (useful for valgrind)
            init_signals = false;
            first_arg = i + 1;
        } else if (strcmp(argv[i], "-d") == 0) {
            // Enable debug output (each -d increases debug level)
            ++debug;
            first_arg = i + 1;
        } else if (strcmp(argv[i], "--enable-debug") == 0 || strcmp(argv[i], "-G") == 0) {
            // Enable @debug and @assert statements (PO_ENABLE_DEBUG parse option)
            parse_options |= PO_ENABLE_DEBUG;
            first_arg = i + 1;
        } else {
            // First non-flag argument — rest goes to ARGV
            break;
        }
    }
    return first_arg;
}

//! Cleans the library up after a qcc-compiled executable and returns the exit status of the process
/** @param rc the exit status of the program
    @param teardown_exception_count the number of unhandled exceptions reported in this thread before the teardown
*/
static int qore_aot_end_executable(int rc, uint64_t teardown_exception_count) {
    qore_cleanup();
    // an unhandled exception in the teardown makes the exit status non-zero, as one in the program does
    rc = qore_teardown_exit_status(rc, teardown_exception_count);
    // a child process created with fork() ends without running exit-time handlers, as when the main program of qore
    // and qr ends (see qore_fork_child_exits_quickly())
    qore_fork_child_quick_exit(rc);
    return rc;
}

//! Runs the program of a qcc-compiled executable whose AOT runtime identity qore_aot_run_v4() checked
//! (full 128-bit parse options as two int64_t values)
static int qore_aot_run_program(
    int argc, char** argv,
    const uint8_t* metadata, int metadata_len,
    const char* label,
    int64_t parse_options_lo, int64_t parse_options_hi,
    const QoreAOTFunc* functions, int num_functions
) {
    // Construct full 128-bit parse options from lo+hi components
    QoreParseOptions parse_options(parse_options_lo, parse_options_hi);

    printd(2, "AOT v3: entry argc=%d metadata_len=%d num_functions=%d debug=%d\n",
        argc, metadata_len, num_functions, debug);

    // Parse AOT runtime flags before passing remaining args to the program
    bool init_signals = true;
    int first_arg = qore_aot_read_executable_options(argc, argv, parse_options, init_signals);

    printd(2, "AOT v3: after flag parsing debug=%d first_arg=%d\n", debug, first_arg);

    // Set up ARGV from command-line arguments
    qore_setup_argv(first_arg, argc, argv);

    // Initialize the Qore runtime
    qore_init(QL_MIT, nullptr, false, init_signals ? QLO_NONE : QLO_DISABLE_SIGNAL_HANDLING);

    int rc = 0;
    // the number of unhandled exceptions reported in this thread before the teardown
    uint64_t teardown_exception_count = qore_get_thread_unhandled_exception_count();
    // Use do-while(false) to ensure ~QoreProgramHelper() runs before qore_cleanup().
    // ~QoreProgramHelper creates a QoreForeignThreadHelper which accesses Qore TLS;
    // if qore_cleanup() is called first, TLS is gone and the destructor crashes.
    do {
        ExceptionSink xsink;

        // an executable compiled before issue #5682 can store %modern with a compatibility option that it does not
        // allow
        {
            std::string po_error;
            if (!qore_check_modern_parse_options(QoreParseOptions(parse_options), po_error)) {
                fprintf(stderr, "%s; rebuild the program with this version of Qore\n", po_error.c_str());
                rc = 2;
                break;
            }
        }
        QoreProgramHelper qpgm(parse_options, xsink);
        if (xsink.isException()) {
            xsink.handleExceptions();
            rc = 2;
            break;
        }

        // Set JIT execution mode
        qpgm->setExecMode(QEM_JIT);

        // Set script path so get_script_path() / get_script_dir() work correctly
        if (label) {
            qpgm->setScriptPath(label);
        }

        // the metadata is opened, checked against its checksum and decompressed once, and every section reader
        // below reads it from this reader, which the deserializer takes over (qore#6702)
        QoreAOTBinaryReader metadata_reader;

        // Read and apply program-level metadata (exec-class name)
        {
            std::string exec_class_name;
            std::string meta_error;
            if (metadata_reader.open(metadata, static_cast<uint32_t>(metadata_len), meta_error)
                    && readProgramMetadata(metadata_reader, exec_class_name, meta_error)) {
                printd(2, "AOT v3: readProgramMetadata OK, exec_class_name='%s'\n",
                    exec_class_name.c_str());
                const std::vector<std::string>& contained = metadata_reader.getContainedModules();
                qore_program_private::get(**qpgm)->contained_aot_modules.insert(contained.begin(), contained.end());
                qore_aot_set_contained_modules(contained);
                if (!exec_class_name.empty()) {
                    qpgm->setExecClass(exec_class_name.c_str());
                    printd(2, "AOT v3: exec-class set to '%s'\n", exec_class_name.c_str());
                }
            } else {
                // reported in every build, as the program cannot be loaded (qore#6127)
                fprintf(stderr, "AOT-ERROR: the AOT-compiled program (%s) cannot be loaded: failed to read its "
                    "program metadata: %s\n", (label && *label) ? label : "<unknown path>", meta_error.c_str());
                rc = 2;
                break;
            }
        }

        // Re-apply %prepend-module-path / %append-module-path lists to the
        // freshly-created Program BEFORE loading dependency modules, so that
        // the blob's declared search paths take effect during runTimeLoadModule
        // below.  See design/qore-module-structure.md "Module Search Path".
        {
            std::vector<std::string> prepended, appended;
            std::string mp_error;
            if (readModulePathLists(metadata_reader, prepended, appended, mp_error)) {
                applyModulePathListsToProgram(*qpgm, prepended, appended);
                if (!prepended.empty() || !appended.empty()) {
                    printd(2, "AOT v3: applied %d prepended + %d appended module paths\n",
                        (int)prepended.size(), (int)appended.size());
                }
            } else {
                printd(0, "AOT v3: failed to read module-path lists: %s\n", mp_error.c_str());
            }
        }

        printd(2, "AOT v3: parse_options=0x%llx|0x%llx, PO_MODERN=0x%llx, has_modern=%d\n",
            (long long)parse_options_lo, (long long)parse_options_hi, (long long)PO_MODERN,
            (int)((parse_options & PO_MODERN) == PO_MODERN));

        {
            std::string cmd_error;
            if (!applyAOTModuleCommandsToProgram(*qpgm, metadata_reader, label, cmd_error)) {
                fprintf(stderr, "AOT-ERROR: the AOT-compiled program (%s) cannot be loaded: %s\n",
                    (label && *label) ? label : "<unknown path>", cmd_error.c_str());
                rc = 2;
                break;
            }
        }

        // Load module dependencies before deserialization so that module classes,
        // functions, etc. are available when resolving base classes and types.
        // Scoped ProgramThreadCountContextHelper ensures thread-local program data
        // (tlpd) is initialized so module constant initializers can call constructors
        // that need thread-local variable stacks. Non-AOT scripts get this via
        // QoreProgram::parse(); AOT binaries skip parse() so we set it up explicitly.
        // NOTE: runtime=false to avoid premature doTopLevelInstantiation() before
        // setLVarsFromAOTContext() has populated the top-level LVList.
        bool dep_unavailable_v3 = false;
        {
            ProgramThreadCountContextHelper tch(&xsink, *qpgm, false);
            if (xsink.isException()) {
                xsink.handleExceptions();
                rc = 2;
                break;
            }

            std::vector<std::string> deps;
            std::string dep_error;
            if (readDependencies(metadata_reader, deps, dep_error)) {
                printd(2, "AOT v3: loading %d dependencies\n", (int)deps.size());
                for (const std::string& dep : deps) {
                    printd(2, "AOT v3: loading dependency '%s'\n", dep.c_str());
                    int dep_rc = MM.runTimeLoadModule(&xsink, dep.c_str(), *qpgm);
                    if (dep_rc < 0 || xsink.isException()) {
                        printd(2, "AOT v3: dependency '%s' load error (rc=%d)\n",
                            dep.c_str(), dep_rc);
                        if (aotRequiredDepFailure(dep.c_str(), *qpgm) == AOTDepLoadFailure::INIT_FAILED) {
                            // the initialization of the module failed: its exception is reported and the
                            // program fails, as in the interpreter (qore#6217)
                            if (!xsink.isException()) {
                                xsink.raiseException("AOT-ERROR", "the initialization of module '%s', which "
                                    "the AOT-compiled program (%s) requires, failed", dep.c_str(),
                                    label && *label ? qore_caller_msg_path(label).c_str() : "<unknown path>");
                            }
                            xsink.handleExceptions();
                            // the other dependencies are loaded, and their initialization runs, before the program
                            // fails, as in the interpreter, which loads the other modules of the program
                            dep_unavailable_v3 = true;
                            continue;
                        }
                        if (aotRequiredDepUnavailable(dep.c_str())) {
                            // the dependency's own load exception is reported with the error (qore#6217)
                            xsink.raiseException("AOT-ERROR",
                                "the AOT-compiled program (%s) requires module '%s', which could not "
                                "be loaded; the program was AOT-compiled against '%s' (its compiled "
                                "code references that module's symbols) and cannot be loaded without it",
                                label && *label ? qore_caller_msg_path(label).c_str() : "<unknown path>",
                                dep.c_str(), dep.c_str());
                            xsink.handleExceptions();
                            // the other dependencies are loaded, and their initialization runs, before the program
                            // fails, as in the interpreter, which loads the other modules of the program
                            dep_unavailable_v3 = true;
                            continue;
                        }
                        if (xsink.isException()) {
                            // A dependency initializer failed (not a circular/in-progress load, which returns
                            // without an exception): report the real error and fail the program (qore#9747).
                            xsink.handleExceptions();
                            dep_unavailable_v3 = true;
                            continue;
                        }
                        xsink.clear();
                    }
                }
            }
        }
        if (!dep_unavailable_v3 && !aotCheckModuleVersions(metadata_reader, xsink)) {
            xsink.handleExceptions();
            dep_unavailable_v3 = true;
        }
        if (dep_unavailable_v3) {
            rc = 2;
            break;
        }

        // Deserialize namespace tree from metadata (replaces source parsing)
        // Must set the parse context so UserVariantBase constructor can
        // call parse_get_parse_options() which reads thread-local current_pgm
        QoreAOTBinaryDeserializer deserializer;
        std::string deser_error;
        bool deser_ok = false;
        {
            ProgramRuntimeParseContextHelper pch(&xsink, *qpgm);
            // the variants resolved while loading are checked against the loaded code's own parse options, as the
            // parser checks them for the same source, not against those of the code that triggered the load (#5556)
            LoadTimeParseOptionsHelper load_poh((*qpgm)->getParseOptions());
            if (xsink.isException()) {
                xsink.handleExceptions();
                rc = 2;
                break;
            }
            if (!deserializer.deserializeIntoProgram(*qpgm, std::move(metadata_reader), deser_error)) {
                fprintf(stderr, "AOT-ERROR: the AOT-compiled program (%s) cannot be loaded: metadata "
                    "deserialization failed: %s\n", (label && *label) ? label : "<unknown path>",
                    deser_error.c_str());
                rc = 2;
                break;
            }
            deser_ok = true;
        }
        if (!deser_ok) {
            break;
        }

        // Register pre-compiled function pointers
        if (num_functions > 0 && functions) {
            std::unordered_map<std::string, const QoreAOTFunc*> func_map;
            const QoreAOTFunc* toplevel_func = nullptr;
            for (int i = 0; i < num_functions; ++i) {
                if (functions[i].name && functions[i].fn_ptr) {
                    if (strcmp(functions[i].name, "_toplevel") == 0) {
                        toplevel_func = &functions[i];
                    } else {
                        func_map[functions[i].name] = &functions[i];
                    }
                }
            }

            // Register non-toplevel functions using slot maps (no IR re-lowering)
            qore_program_private* pp = qore_program_private::get(**qpgm);
            int registered = 0;
            qore_ns_private* root_ns = qore_ns_private::get(*pp->RootNS);
            bool toplevel_registered = false;
            std::vector<std::string> registration_errors;
            AOTClosureRuntimeBindingMap native_closure_bindings;
            // the code of the program runs once it is loaded: the parts of its decompressed metadata that its
            // lazily built function contexts read are kept for them, not decompressed again (qore#6702)
            auto debug_metadata = makeAOTDebugMetadata(deserializer.getReader(),
                metadata, metadata_len, getAOTMetadataStorage(metadata, metadata_len, functions), true);
            qore_aot_note_registered_code(*qpgm, deserializer.getReader());

            // Register _toplevel before other functions so setLVarsFromAOTContext()
            // populates the program LVList for closure deserialization in methods
            // that capture top-level locals.
            if (toplevel_func) {
                const QoreAOTSectionHeader* sm_sec = deserializer.getReader().findSection(
                    QoreAOTSectionType::SLOT_MAPS);
                if (sm_sec) {
                    const uint8_t* sm_base = deserializer.getReader().getSectionData(*sm_sec);
                    if (sm_base) {
                        const uint8_t* sm_ptr = sm_base;
                        const uint8_t* sm_end = sm_ptr + sm_sec->size;
                        // every read of the scan is checked against the end of the section (qore#6265)
                        uint32_t sm_count = sm_sec->size >= 4 ? QoreAOTBinaryReader::readU32(sm_ptr) : 0;
                        for (uint32_t fi = 0; fi < sm_count && static_cast<size_t>(sm_end - sm_ptr) >= 8; ++fi) {
                            const uint8_t* entry_start = sm_ptr;
                            uint32_t entry_size = QoreAOTBinaryReader::readU32(sm_ptr);
                            // an entry starts with the reference of its name and ends in the section
                            if (entry_size < 4 || entry_size > static_cast<size_t>(sm_end - sm_ptr)) {
                                break;
                            }
                            const char* entry_name = deserializer.getReader().readStringRef(sm_ptr);
                            const uint8_t* entry_end = entry_start + 4 + entry_size;
                            sm_ptr = entry_start + 4;

                            if (entry_name && strcmp(entry_name, "_toplevel") == 0) {
                                std::string build_error;
                                QoreAOTContext* ctx = buildContextFromSlotMap(
                                    deserializer.getReader(), sm_ptr, sm_end,
                                    nullptr, *qpgm, *toplevel_func, "_toplevel", entry_end,
                                    nullptr, &build_error, debug_metadata, sm_base,
                                    nullptr, nullptr, &native_closure_bindings);
                                if (ctx) {
                                    pp->sb.registerPrecompiledAOTTopLevel(
                                        toplevel_func->fn_ptr, ctx);
                                    pp->sb.setLVarsFromAOTContext(ctx);
                                    {
                                        // the default arguments that read a top-level local (qore#5868)
                                        std::string top_default_error;
                                        if (!deserializer.resolveTopLevelNativeExprDefaults(top_default_error)) {
                                            registration_errors.push_back(std::move(top_default_error));
                                        }
                                    }
                                    ++registered;
                                    toplevel_registered = true;
                                    printd(2, "AOT v3: registered _toplevel from slot map\n");
                                } else {
                                    registration_errors.push_back(build_error.empty()
                                        ? std::string("the context of the top-level code could not be built")
                                        : std::move(build_error));
                                }
                                break;
                            }
                            sm_ptr = entry_start;
                            skipSlotMapEntry(deserializer.getReader(), sm_ptr, sm_end);
                        }
                    }
                }
            }

            // the closures of a top-level context that was not built are gone, and native_closure_bindings still names
            // them
            if (!registration_errors.empty()) {
                std::string msg = makeAOTRegistrationFailureMessage(label, registered, num_functions,
                    &func_map, &registration_errors);
                xsink.raiseException("AOT-ERROR", "%s", msg.c_str());
                xsink.handleExceptions();
                rc = 2;
                break;
            }

            // Use slot maps from the binary metadata to build contexts
            // Collect init functions for execution after slot map registration
            std::vector<AOTInitFuncExecInfo> init_func_contexts;
            printd(2, "AOT v3: calling registerAOTFunctionsFromSlotMaps with %d func_map entries, "
                "toplevel=%p, debug=%d\n", (int)func_map.size(), (void*)toplevel_func, debug);
            registerAOTFunctionsFromSlotMaps(
                deserializer.getReader(), root_ns, *qpgm, func_map, registered,
                &init_func_contexts, deserializer.getTypeResolver(), &registration_errors,
                debug_metadata, false, nullptr, &native_closure_bindings, &deserializer);
            printd(2, "AOT v3: after slot map registration: %d registered, %d remaining, "
                "%d init functions\n",
                registered, (int)func_map.size(), (int)init_func_contexts.size());

            if (!registration_errors.empty()) {
                std::string msg = makeAOTRegistrationFailureMessage(label, registered, num_functions,
                    &func_map, &registration_errors);
                xsink.raiseException("AOT-ERROR", "%s", msg.c_str());
                xsink.handleExceptions();
                rc = 2;
                break;
            }

            // Execute init functions (constant and static var initialization)
            // Requires program context for closure creation (thread_get_all_closure_vars)
            if (!init_func_contexts.empty()) {
                std::vector<AOTInitFuncDescriptor> init_descriptors;
                std::string init_error;
                readInitFuncs(deserializer.getReader(), init_descriptors, init_error);
                if (!init_descriptors.empty()) {
                    ProgramThreadCountContextHelper tch(&xsink, *qpgm, false);
                    if (!xsink.isException()) {
                        // the initializers are the program's own code: they run with its parse options, as when
                        // the program is parsed, not with those in effect when it is loaded (qore#6189)
                        LoadTimeParseOptionsHelper init_poh((*qpgm)->getParseOptions());
                        // the init closure of a module of the executable that raises an exception fails the
                        // executable, as the interpreter fails the program (qore#6217)
                        executeInitFunctions(*qpgm, init_func_contexts,
                            init_descriptors, label, nullptr, nullptr,
                            /*write_shadow=*/true, /*failure_sink=*/&xsink, /*script_load=*/true);
                    }
                    if (xsink.isException()) {
                        xsink.handleExceptions();
                        rc = 2;
                        break;
                    }
                }
            }
            preInitStaticVarsInProgram(*qpgm);

            // Source fallback is intentionally not available in v3 objects. Legacy
            // FUNC_SOURCES records with fallback function names are rejected during
            // metadata deserialization; any registration gap below is a hard error.
            assert(!deserializer.hasLegacyFallbackFunctions());

            // Register the _toplevel function from slot maps
            if (toplevel_func) {
                // Find _toplevel in SLOT_MAPS section
                const QoreAOTSectionHeader* sm_sec = deserializer.getReader().findSection(
                    QoreAOTSectionType::SLOT_MAPS);

                if (!toplevel_registered && sm_sec) {
                    const uint8_t* sm_base = deserializer.getReader().getSectionData(*sm_sec);
                    if (sm_base) {
                        const uint8_t* sm_ptr = sm_base;
                        const uint8_t* sm_end = sm_ptr + sm_sec->size;
                        // every read of the scan is checked against the end of the section (qore#6265)
                        uint32_t sm_count = sm_sec->size >= 4 ? QoreAOTBinaryReader::readU32(sm_ptr) : 0;
                        for (uint32_t fi = 0; fi < sm_count && static_cast<size_t>(sm_end - sm_ptr) >= 8; ++fi) {
                            const uint8_t* entry_start = sm_ptr;
                            uint32_t entry_size = QoreAOTBinaryReader::readU32(sm_ptr);  // consume size prefix
                            // an entry starts with the reference of its name and ends in the section
                            if (entry_size < 4 || entry_size > static_cast<size_t>(sm_end - sm_ptr)) {
                                break;
                            }
                            const char* entry_name = deserializer.getReader().readStringRef(sm_ptr);  // peek at name
                            const uint8_t* entry_end = entry_start + 4 + entry_size;
                            sm_ptr = entry_start + 4;  // reset: after size prefix, before name

                            if (entry_name && strcmp(entry_name, "_toplevel") == 0) {
                                std::string build_error;
                                QoreAOTContext* ctx = buildContextFromSlotMap(
                                    deserializer.getReader(), sm_ptr, sm_end,
                                    nullptr, *qpgm, *toplevel_func, "_toplevel", entry_end,
                                    nullptr, &build_error, debug_metadata, sm_base,
                                    nullptr, nullptr, &native_closure_bindings);
                                if (ctx) {
                                    pp->sb.registerPrecompiledAOTTopLevel(
                                        toplevel_func->fn_ptr, ctx);
                                    // Set LVList so doTopLevelInstantiation() can instantiate the locals
                                    pp->sb.setLVarsFromAOTContext(ctx);
                                    {
                                        // the default arguments that read a top-level local (qore#5868)
                                        std::string top_default_error;
                                        if (!deserializer.resolveTopLevelNativeExprDefaults(top_default_error)) {
                                            registration_errors.push_back(std::move(top_default_error));
                                        }
                                    }
                                    ++registered;
                                    toplevel_registered = true;
                                    printd(2, "AOT v3: registered _toplevel from slot map\n");
                                } else {
                                    registration_errors.push_back(build_error.empty()
                                        ? std::string("the context of the top-level code could not be built")
                                        : std::move(build_error));
                                }
                                break;
                            } else {
                                // Skip this entry
                                sm_ptr = entry_start;  // reset: before size prefix for skipSlotMapEntry
                                skipSlotMapEntry(deserializer.getReader(), sm_ptr, sm_end);
                            }
                        }
                    }
                }

                if (!toplevel_registered) {
                    printd(0, "AOT v3: _toplevel not registered from serialized slot maps\n");
                }

            }

            printd(2, "AOT v3: registered %d/%d pre-compiled functions\n", registered, num_functions);

            if (registered < num_functions || !registration_errors.empty()) {
                std::string msg = makeAOTRegistrationFailureMessage(label, registered, num_functions,
                    &func_map, &registration_errors);
                xsink.raiseException("AOT-ERROR", "%s", msg.c_str());
                xsink.handleExceptions();
                rc = 2;
                break;
            }
        }

        // Deserialization and function registration are complete, so the inflated
        // AOT metadata pool is dead: string refs that outlive it are interned into
        // the program's string pool as they are read, and the debug metadata keeps
        // only the parts that its lazily built function contexts read (qore#6702).
        // For a large program the pool dominates the startup heap, so return the
        // rest to the allocator now instead of pinning it for the whole run.
        deserializer.releaseReaderBody();

        // Run the v3 program
        printd(2, "AOT v3: about to call qpgm->run()\n");
        QoreValue rv = qpgm->run(&xsink);
        printd(2, "AOT v3: run() returned rc=%lld exception=%d\n",
            (long long)rv.getAsBigInt(), (int)xsink.isException());
        rc = rv.getAsBigInt();
        rv.discard(&xsink);

        if (xsink.isException()) {
            rc = 3;
        }

        xsink.handleExceptions();
        // an unhandled exception reported in this thread from here on is raised by the teardown: by the destructors
        // run when the Program or the modules are deleted
        teardown_exception_count = qore_get_thread_unhandled_exception_count();

    } while (false);

    return qore_aot_end_executable(rc, teardown_exception_count);
}

extern "C" DLLEXPORT int qore_aot_run_script_objects(int argc, char** argv, int64_t parse_options_lo,
        int64_t parse_options_hi, const qore_aot_script_register_t* register_fns, int num_register_fns,
        const char* label, const char* exec_class, const char* entry) {
    assert(register_fns);
    assert((exec_class && *exec_class) || (entry && *entry));

    QoreParseOptions parse_options(parse_options_lo, parse_options_hi);
    bool init_signals = true;
    const int first_arg = qore_aot_read_executable_options(argc, argv, parse_options, init_signals);
    qore_setup_argv(first_arg, argc, argv);

    // the library has the license of the qore command, so that the program can load the same modules
    qore_init(QL_GPL, nullptr, false, init_signals ? QLO_NONE : QLO_DISABLE_SIGNAL_HANDLING);

    int rc = 0;
    // the number of unhandled exceptions reported in this thread before the teardown
    uint64_t teardown_exception_count = qore_get_thread_unhandled_exception_count();
    // the Program is destroyed at the end of this scope, before the library is cleaned up
    do {
        ExceptionSink xsink;

        std::string po_error;
        if (!qore_check_modern_parse_options(parse_options, po_error)) {
            fprintf(stderr, "%s; rebuild the program with this version of Qore\n", po_error.c_str());
            rc = 2;
            break;
        }
        QoreProgramHelper qpgm(parse_options, xsink);
        if (xsink.isException()) {
            xsink.handleExceptions();
            rc = 2;
            break;
        }
        qpgm->setExecMode(QEM_JIT);
        if (label && *label) {
            qpgm->setScriptPath(label);
        }
        const bool run_class = exec_class && *exec_class;
        if (run_class) {
            qpgm->setExecClass(exec_class);
        }

        qore_aot_script_begin_batch(*qpgm);
        for (int i = 0; i < num_register_fns; ++i) {
            register_fns[i](*qpgm);
        }
        // the errors of a batch that fails are printed there (qore#7700)
        if (qore_aot_script_end_batch(*qpgm)) {
            rc = 2;
            break;
        }

        if (run_class) {
            ValueHolder rv(qpgm->run(&xsink), &xsink);
            rc = static_cast<int>(rv->getAsBigInt());
        } else {
            // the value that the entry function returns is not the exit status, as in a script that calls it
            ValueHolder rv(qpgm->callFunction(entry, nullptr, &xsink), &xsink);
        }
        if (xsink.isException()) {
            rc = 3;
        }
        xsink.handleExceptions();
        // an unhandled exception reported in this thread from here on is raised by the teardown: by the destructors
        // run when the Program or the modules are deleted
        teardown_exception_count = qore_get_thread_unhandled_exception_count();
    } while (false);

    return qore_aot_end_executable(rc, teardown_exception_count);
}

//! The entry point of the main() of a qcc-compiled executable before the executable check of the AOT runtime identity
/** An executable that calls it was compiled by a qcc that predates the check (issue #6898); its image therefore
    records a different AOT runtime identity than this runtime, whose sources include this entry point, so it is
    refused before anything of it runs
*/
extern "C" DLLEXPORT int qore_aot_run_v3(int /* argc */, char** /* argv */, const uint8_t* /* metadata */,
        int /* metadata_len */, const char* label, int64_t /* parse_options_lo */, int64_t /* parse_options_hi */,
        const QoreAOTFunc* /* functions */, int /* num_functions */) {
    qore_aot_check_image_runtime_identity(nullptr, "program", label);
    return 2;
}

extern "C" DLLEXPORT int qore_aot_run_v4(int argc, char** argv, const char* identity, const uint8_t* metadata,
        int metadata_len, const char* label, int64_t parse_options_lo, int64_t parse_options_hi,
        const QoreAOTFunc* functions, int num_functions) {
    // the generated code of the executable can only run with the runtime it was compiled for: checked before the
    // runtime is initialized and before anything of the image is read (issue #6898)
    if (!qore_aot_check_image_runtime_identity(identity, "program", label)) {
        return 2;
    }
    return qore_aot_run_program(argc, argv, metadata, metadata_len, label, parse_options_lo, parse_options_hi,
        functions, num_functions);
}

//! Sets the execution mode of an AOT module's Program (qore#9231)
/** The module's Program runs in the mode that the loading Program requested explicitly when it is AST or IR (its own
    --exec-mode or Program::setExecMode(), or the one it inherited; without a loading Program, the mode requested for
    the process), as the Program of a source module does (see ModuleManager.cpp): code of the module without an
    AOT-compiled body then runs on the AST or IR interpreter and is never compiled to native code, as the loading
    Program asked.  The AOT-compiled bodies run natively in every mode (UserVariantBase::evalIntern()).  Otherwise
    (JIT, tiered or no requested mode), the module's Program runs in JIT mode, so that code without an AOT-compiled
    body is compiled to native code on demand.
*/
static void qore_aot_module_set_exec_mode(QoreProgram& module_pgm, QoreProgram* loader_pgm) {
    qore_exec_mode_t mode = QEM_AST;
    const qore_program_private* loader = loader_pgm ? qore_program_private::get(*loader_pgm) : nullptr;
    const bool requested = loader ? loader->getInheritableExecMode(mode) : qore_get_default_exec_mode(mode);
    if (requested && (mode == QEM_AST || mode == QEM_IR)) {
        qore_program_private::get(module_pgm)->inheritExecMode(loader);
        return;
    }
    module_pgm.setExecMode(QEM_JIT);
}

extern "C" DLLEXPORT QoreStringNode* qore_aot_module_init(
    const char* source, int source_len,
    const char* label,
    int64_t parse_options,
    const char* mod_name,
    const QoreAOTFunc* functions, int num_functions
) {
    ExceptionSink xsink;
    ExceptionSink wsink;

    QoreProgram* parent_pgm = getProgram();

    // Use a local variable for the program being created.  Loading dependencies
    // via runTimeLoadModule() can trigger nested calls to qore_aot_module_init()
    // for other AOT modules, which would overwrite the global aot_module_pgm.
    // a module compiled before issue #5682 can have %modern and a compatibility option that it does not allow
    {
        std::string po_error;
        if (!qore_check_modern_parse_options(QoreParseOptions(parse_options), po_error)) {
            return new QoreStringNodeMaker("AOT module init error: module '%s': %s; rebuild the module with this "
                "version of Qore", mod_name ? mod_name : "<unknown>", po_error.c_str());
        }
    }
    QoreProgram* local_pgm = new QoreProgram(parse_options);
    // the module's Program from now on, also while it is initialized (qore#7077)
    qore_program_private::get(*local_pgm)->module_program.store(true, std::memory_order_release);
    if (mod_name && *mod_name && qore_program_private::get(*local_pgm)->addUserFeature(mod_name)) {
        QoreStringNode* err = new QoreStringNodeMaker(
            "AOT module init error: feature '%s' is already loaded in this Program container", mod_name);
        local_pgm->waitForTerminationAndDeref(nullptr);
        return err;
    }
    // before the module's requirements are loaded, as for a source module
    QMM.setModuleOwnerProgram(*local_pgm, mod_name);
    // the module's Program is governed by the sandbox that its source module's Program would get, before its
    // source is parsed in it and before any of its code runs (issue #5913)
    QMM.inheritAOTModuleSandbox(*local_pgm, aot_module_init_loader_pgm ? aot_module_init_loader_pgm : parent_pgm,
        mod_name, label);

    // the loader's AST or IR mode, else JIT mode, so that functions without pre-compiled code are JIT-compiled on
    // demand (qore#9231)
    qore_aot_module_set_exec_mode(*local_pgm, aot_module_init_loader_pgm ? aot_module_init_loader_pgm : parent_pgm);

    // Set script path from the label so get_script_dir() returns the module's source
    // directory during parsing.  This is needed for modules that read files at parse time
    // (e.g., DataProvider loads qore-q-logo.svg via get_script_dir() + filename).
    if (label) {
        local_pgm->setScriptPath(label);
    }

    inheritAOTModulePathLists(local_pgm, parent_pgm);

    // Extract dependencies from source and load/import their namespaces
    // Note: The init function is now called with the module manager lock unlocked
    // (via ModuleLoadMapHelper), so we can safely load dependencies here.
    std::vector<std::string> reexport_deps;
    std::vector<std::string> deps = extractDependencies(source, source_len, &reexport_deps);
    // the error of the first dependency that cannot be used, which fails the module after the other dependencies are
    // loaded and their initialization runs, as in the interpreter, which loads the other modules that a module
    // requires (qore#6217)
    SimpleRefHolder<QoreStringNode> dep_err;
    // the module of dep_err if it could not be loaded (qore#7004)
    std::string missing_dep;
    for (const std::string& dep : deps) {
        // Try to load the module (it may already be loaded, which is fine)
        int rc = MM.runTimeLoadModule(&xsink, dep.c_str(), local_pgm);
        if (rc < 0 || xsink) {
            // a dependency that cannot be loaded within the stack of this thread fails the load with its error
            // (issue #6047)
            AOTThreadStackError stack_error;
            if (stack_error.take(xsink)) {
                QoreStringNode* err = aotThreadStackInitError(stack_error, mod_name);
                local_pgm->waitForTerminationAndDeref(nullptr);
                return err;
            }
            AOTDepLoadFailure failure = aotRequiredDepFailure(dep.c_str(), local_pgm);
            if (failure == AOTDepLoadFailure::INIT_FAILED) {
                // a module whose initialization failed cannot be used (qore#6217)
                std::string init_error = aotDepLoadExceptionText(xsink);
                xsink.clear();
                if (!dep_err) {
                    dep_err = new QoreStringNodeMaker("AOT module '%s' (%s) requires module '%s', "
                        "whose initialization failed (%s)", mod_name ? mod_name : "<unknown>",
                        label && *label ? qore_msg_path(label).c_str() : "<unknown path>", dep.c_str(),
                        init_error.empty() ? "its initialization failed" : init_error.c_str());
                }
                continue;
            }
            if (failure == AOTDepLoadFailure::TOLERATED && xsink.isException()) {
                QoreValue err_val = xsink.getExceptionErr();
                QoreValue desc_val = xsink.getExceptionDesc();
                QoreStringValueHelper err_str(err_val);
                QoreStringValueHelper desc_str(desc_val);
                std::string dep_code = err_val.getType() == NT_STRING ? err_str->c_str() : "MODULE-LOAD-ERROR";
                QoreStringNode* err = new QoreStringNodeMaker("%s (while loading required module '%s')",
                    desc_val.getType() == NT_STRING ? desc_str->c_str() : "initialization failed", dep.c_str());
                xsink.clear();
                aot_module_init_error().err_storage = std::move(dep_code);
                aot_module_init_error().err = aot_module_init_error().err_storage.c_str();
                aot_module_init_error().desc = err;
                local_pgm->waitForTerminationAndDeref(nullptr);
                return err;
            }
            xsink.clear();
            // A genuinely-missing dependency is a hard error (this init path runs with the
            // module-loading mutex unlocked, so use the locking lookup); only a circular/in-progress
            // dependency, still registered in the module map, is tolerated.
            if (failure == AOTDepLoadFailure::UNAVAILABLE) {
                if (!dep_err) {
                    dep_err = new QoreStringNodeMaker(
                        "AOT module '%s' (%s) requires module '%s', which could not be loaded; the module "
                        "was AOT-compiled against '%s' (its compiled code references that module's symbols) "
                        "and cannot be loaded without it",
                        mod_name ? mod_name : "<unknown>",
                        label && *label ? qore_msg_path(label).c_str() : "<unknown path>", dep.c_str(), dep.c_str());
                    missing_dep = dep;
                }
                continue;
            }
            // Circular dependency or other in-progress load - tolerate and continue.
            // The types might be resolved later when the requiring script is parsed.
        }
    }
    if (dep_err) {
        local_pgm->waitForTerminationAndDeref(nullptr);
        return missing_dep.empty() ? dep_err.release() : aotMissingDependencyInitError(dep_err.release(),
            missing_dep);
    }

    // Set up module context for the parser (must be QoreUserModuleDefContextHelper
    // because the parser static_casts to it)
    // Note: Do NOT call setNameInit() here - the scanner calls it when it parses
    // the "module Name" declaration, and a second call is a duplicate module declaration (qore#7794).
    // the module is a binary module: the user modules that its code loads are not recorded as its dependencies, only
    // the binary modules, which are released if the initialization fails (#5953)
    QoreUserModuleDefContextHelper mod_ctx(mod_name, label, local_pgm, xsink, QMRL_BINARY);
    {
        // Strip %requires directives from the embedded source: the dependencies were loaded and their namespaces
        // imported above.  This init function runs without the module manager's mutex (loadBinaryModuleFromDesc()
        // releases it for the module's initialization), but the module's load is still in progress, so a %requires
        // of a module that requires this one would wait for it.
        AOTThreadStackError stack_error;
        std::string stripped_src = stripRequiresDirectives(source, source_len, local_pgm, stack_error);
        if (stack_error.err) {
            mod_ctx.close();
            QoreStringNode* err = aotThreadStackInitError(stack_error, mod_name);
            local_pgm->waitForTerminationAndDeref(nullptr);
            return err;
        }

        printd(2, "AOT module '%s': source_len=%d stripped_len=%d deps=%d\n",
            mod_name, source_len, (int)stripped_src.size(), (int)deps.size());

        // Split combined source at file boundary markers and parse each segment
        // separately with parsePending().  Split modules (directory-based) embed
        // "# __AOT_FILE_BREAK__\n" between the main .qm source and each .qc file.
        // Each parsePending() call creates a fresh scanner with line numbers starting
        // from 1, which is critical for correct BCANode location tracking.
        const char* marker = "# __AOT_FILE_BREAK__\n";
        const size_t marker_len = strlen(marker);
        std::vector<std::string> segments;
        {
            size_t pos = 0;
            size_t found;
            while ((found = stripped_src.find(marker, pos)) != std::string::npos) {
                segments.push_back(stripped_src.substr(pos, found - pos));
                pos = found + marker_len;
            }
            // Last segment (or entire source if no markers found)
            segments.push_back(stripped_src.substr(pos));
        }

        if (segments.size() > 1) {
            // Split module: parse each segment separately
            printd(2, "AOT module '%s': %d source segments\n", mod_name, (int)segments.size());
            for (size_t i = 0; i < segments.size(); ++i) {
                if (segments[i].empty()) {
                    continue;
                }
                qore_program_private::get(*local_pgm)->parsePending(segments[i], label, &xsink, &wsink, QP_WARN_DEFAULT);
                if (xsink.isException()) {
                    break;
                }
            }
            if (!xsink.isException()) {
                local_pgm->parseCommit(&xsink, &wsink, QP_WARN_DEFAULT);
            }
        } else {
            // Single-file module: parse as one blob
            qore_program_private::get(*local_pgm)->parse(stripped_src, label, &xsink, &wsink, QP_WARN_DEFAULT);
        }

        mod_ctx.close();
    }

    if (wsink.isException()) {
        wsink.handleWarnings();
    }

    if (xsink.isException()) {
        // the parse of the module ran short of the stack of this thread: the error keeps its code
        AOTThreadStackError stack_error;
        if (stack_error.take(xsink)) {
            QoreStringNode* err = aotThreadStackInitError(stack_error, mod_name);
            local_pgm->waitForTerminationAndDeref(nullptr);
            return err;
        }
        QoreStringNode* err = new QoreStringNode("AOT module parse error: ");
        // Get error description
        QoreValue ex_err = xsink.getExceptionErr();
        QoreValue ex_desc = xsink.getExceptionDesc();
        QoreValue ex_arg = xsink.getExceptionArg();
        if (ex_err.getType() == NT_STRING) {
            QoreStringValueHelper ex_err_str(ex_err);
            err->concat(ex_err_str->c_str());
        } else {
            err->concat("unknown parse error");
        }
        if (ex_desc.getType() == NT_STRING) {
            err->concat(", desc: ");
            QoreStringValueHelper ex_desc_str(ex_desc);
            err->concat(ex_desc_str->c_str());
        }
        if (ex_arg.getType() == NT_STRING) {
            err->concat(", arg: ");
            QoreStringValueHelper ex_arg_str(ex_arg);
            err->concat(ex_arg_str->c_str());
        }
        xsink.clear();
        local_pgm->waitForTerminationAndDeref(nullptr);
        return err;
    }

    // Run module init closure if present (registers factories, etc.)
    if (mod_ctx.hasInit()) {
        if (mod_ctx.init(*local_pgm, xsink)) {
            QoreStringNode* err = new QoreStringNode("AOT module init closure error");
            if (xsink.isException()) {
                QoreValue ex_desc = xsink.getExceptionDesc();
                if (ex_desc.getType() == NT_STRING) {
                    err->concat(": ");
                    QoreStringValueHelper ex_desc_str(ex_desc);
                    err->concat(ex_desc_str->c_str());
                }
                xsink.clear();
            }
            local_pgm->waitForTerminationAndDeref(nullptr);
            return err;
        }
    }

    // Register pre-compiled AOT functions on the module's namespace tree
    if (num_functions > 0 && functions) {
        std::unordered_map<std::string, const QoreAOTFunc*> func_map;
        for (int i = 0; i < num_functions; ++i) {
            if (functions[i].name && functions[i].fn_ptr) {
                func_map[functions[i].name] = &functions[i];
            }
        }

        qore_program_private* pp = qore_program_private::get(*local_pgm);
        int registered = 0;
        qore_ns_private* root_ns = qore_ns_private::get(*pp->RootNS);
        try {
            registerAOTFunctionsInNamespace(root_ns, local_pgm, func_map, registered);
        } catch (const std::bad_alloc&) {
            local_pgm->waitForTerminationAndDeref(nullptr);
            return new QoreStringNode("out of memory registering AOT functions");
        }

        printd(1, "AOT module '%s': registered %d/%d pre-compiled functions\n",
            mod_name, registered, num_functions);
    }

    // Store per-module state so ns_init can find the correct program.
    // Also update globals for modules that call ns_init during their own init
    // before being stored in the map.
    {
        AutoLocker aot_state_al(get_aot_module_state_lock());
        aot_module_pgm = local_pgm;
        aot_module_name() = mod_name;
        aot_module_path() = label ? label : "";
        aot_module_funcs = functions;
        aot_module_num_funcs = num_functions;

        AotModuleState state;
        state.pgm = local_pgm;
        state.funcs = functions;
        state.num_funcs = num_functions;
        state.reexport_deps = std::move(reexport_deps);
        state.direct_deps = deps;
        state.deps = aotModuleDependencyNames(deps);
        state.path = label ? label : "";
        aot_module_map[mod_name] = std::move(state);
    }

    // the module keeps the records of the binary modules that it requires
    mod_ctx.setRegistered();
    return nullptr;  // success
}

static void qore_aot_module_ns_init_impl(QoreNamespace* root_ns, QoreNamespace* qore_ns,
        ExceptionSink* external_xsink) {
    printd(5, "AOT ns_init called: root_ns=%p qore_ns=%p\n", (void*)root_ns, (void*)qore_ns);

    // Applying an AOT module to a Program walks shared module namespace trees,
    // loads reexported modules, updates per-module init state, and executes
    // generated init functions, concurrently with the same work for other
    // Programs: the process-wide module-load lock this helper used to take is
    // retired, and it now only tracks the lock-order depth.  The shared module
    // namespace is fenced for the merge by RuntimeNamespaceMergeLocker below, and
    // the per-module init state by the AOT module state lock and the shadow
    // population claim.
    QoreModuleLoadLockHelper aot_module_al;

    ExceptionSink local_xsink;
    ExceptionSink& xsink = external_xsink ? *external_xsink : local_xsink;
    auto raise_ns_init_error = [&](const std::string& msg) {
        if (external_xsink) {
            xsink.raiseException("MODULE-LOAD-ERROR", "%s", msg.c_str());
        } else {
            printd(0, "%s\n", msg.c_str());
        }
    };

    // Look up the correct module program from the per-module map.
    // When QoreBuiltinModule::addToProgramImpl calls module_ns_init, it has set up
    // QoreModuleContextHelper with the module's name. We use get_module_context() to
    // find which module's namespace to merge.
    const char* mod_name = nullptr;
    auto raise_prior_init_failed = [&](const AOTModuleInitRunResult& result) {
        if (!external_xsink || !QMM.reportModuleInitFailed(mod_name, xsink)) {
            raise_ns_init_error(std::string("AOT ns_init '") + mod_name + "': " + result.error);
        }
    };
    const char* mod_path = nullptr;
    QoreProgram* mod_pgm = nullptr;
    const std::vector<std::string>* reexport_deps = nullptr;
    std::string mod_name_storage;
    std::string mod_path_storage;
    std::vector<std::string> reexport_deps_storage;

    {
        AutoLocker aot_state_al(get_aot_module_state_lock());
        QoreModuleContext* ctx = get_module_context();
        if (ctx) {
            mod_name = ctx->getName();
            auto it = aot_module_map.find(mod_name);
            if (it != aot_module_map.end()) {
                mod_pgm = it->second.pgm;
                reexport_deps_storage = it->second.reexport_deps;
                reexport_deps = &reexport_deps_storage;
                if (!it->second.path.empty()) {
                    mod_path_storage = it->second.path;
                    mod_path = mod_path_storage.c_str();
                }
            }
        }

        if (aotInitTraceEnabled()) {
            fprintf(stderr, "[aot-init] ns_init entry ctx_mod=%s fallback_mod=%s map_size=%zu mod_pgm=%p path=%s\n",
                mod_name ? mod_name : "<none>", aot_module_name().c_str(),
                aot_module_map.size(), (void*)mod_pgm, mod_path ? mod_path : "<none>");
        }

        // Fall back to the current module being initialized (for the module's own registration)
        if (!mod_pgm) {
            mod_pgm = aot_module_pgm;
            if (!mod_name) {
                mod_name_storage = aot_module_name();
                mod_name = mod_name_storage.c_str();
            }
            if (!aot_module_path().empty()) {
                mod_path_storage = aot_module_path();
                mod_path = mod_path_storage.c_str();
            }
        }
    }

    if (!mod_pgm) {
        printd(5, "AOT module ns_init: no program for '%s'!\n", mod_name ? mod_name : "(unknown)");
        return;
    }

    struct ModuleContextSuspendHelper {
        QoreModuleContext* old;

        ModuleContextSuspendHelper() : old(get_module_context()) {
            set_module_context(nullptr);
        }

        ~ModuleContextSuspendHelper() {
            set_module_context(old);
        }
    } module_context_suspender;

    // Get the module program's root namespace
    RootQoreNamespace* mod_root = mod_pgm->getRootNS();
    if (!mod_root) {
        raise_ns_init_error(std::string("AOT module ns_init '")
            + (mod_name ? mod_name : "(unknown)") + "': no root namespace");
        return;
    }

    // Use the same namespace merge mechanism as user modules to properly handle
    // class hierarchy references. Simple copy() doesn't work because base class
    // pointers would still reference classes from the AOT module's program.
    RootQoreNamespace* target_root = static_cast<RootQoreNamespace*>(root_ns);

    // Set up the target program as the current program context.
    // scanMergeCommittedNamespace() calls parse_check_parse_option() which requires
    // current_pgm to be set. QoreBuiltinModule::addToProgramImpl() only sets
    // call_program_context (via ProgramCallContextHelper), not current_pgm.
    // Use the same approach as QoreUserModule::addToProgramImpl().
    QoreProgram* tpgm = getProgram();
    ProgramThreadCountContextHelper ptcch(&xsink, tpgm, false);
    if (xsink) {
        if (!external_xsink) {
            xsink.handleExceptions();
        }
        return;
    }

    // Before loading reexports or merging mod_root into target_root, ensure the module's own shared shadow
    // Program has completed its one-time initialization. If any constant, static var, global var, or module
    // init closure fails (exception, limit, interrupt, cancellation, or refused access), target_root has not
    // been merged yet: tpgm's namespace tree, feature list, and merged_aot_modules remain clean, and the next
    // load tries again (qore#9747).
    if (mod_name && mod_pgm && mod_pgm != tpgm) {
        bool need_shadow_init = false;
        {
            AutoLocker aot_state_al(get_aot_module_state_lock());
            auto it = aot_module_map.find(mod_name);
            if (it != aot_module_map.end() && !it->second.init_failed
                    && it->second.init_descriptors && !it->second.init_descriptors->empty()
                    && (it->second.init_reader || it->second.metadata)
                    && it->second.shadow_init_state != AotModuleState::SHADOW_DONE) {
                need_shadow_init = true;
            }
        }
        if (need_shadow_init) {
            AOTModuleInitRunResult shadow_result =
                runAOTModuleInitForProgram(mod_name, mod_pgm, xsink, true, true);
            if (xsink) {
                if (!external_xsink) {
                    xsink.handleExceptions();
                }
                return;
            }
            if (shadow_result.prior_init_failed) {
                // as for a load that starts after the failure, and as with a source module (qore#10144)
                raise_prior_init_failed(shadow_result);
                return;
            }
            if (shadow_result.hard_error || shadow_result.waitTimedOut()) {
                if (shadow_result.waitTimedOut()) {
                    // user code is running in the other thread; mark the load so a requiring compiled module does
                    // not fall back to source (waiting a second time) or record this retryable timeout in the
                    // negative cache (qore#9747)
                    qore_module_load_mark_user_code_ran();
                }
                raise_ns_init_error(std::string("AOT ns_init '")
                    + mod_name + "': " + shadow_result.error);
                return;
            }
        }
    }

    // Load reexported dependencies into the target program BEFORE namespace merge.
    // When a source module has %requires(reexport) logger_bin, the reexport() mechanism
    // loads logger_bin directly into importing programs. For AOT binary modules, we must
    // replicate this behavior because scanMergeCommittedNamespace only copies user-public
    // items — system classes from binary modules (e.g., LoggerLevel from logger_bin)
    // are NOT user-public and would be skipped by the namespace merge.
    if (reexport_deps && !reexport_deps->empty()) {
        size_t reexport_count = 0;
        for (const std::string& dep : *reexport_deps) {
            if (!(reexport_count++ % 10) && qore_check_cancel(&xsink, "AOT module reexport loading")) {
                if (!external_xsink) {
                    xsink.handleExceptions();
                }
                return;
            }
            if (!qore_program_private::get(*tpgm)->hasFeature(dep.c_str())) {
                printd(5, "AOT module ns_init '%s': loading reexported dep '%s' into target program\n",
                    mod_name, dep.c_str());
                // QMM.loadModuleForReexport() loads the dependency as QoreAbstractModule::reexport()
                // does, with QMM.loadModuleIntern(); it takes the module manager mutex itself, which
                // this thread does not hold here: qore_check_load_module_intern() releases it before
                // it adds the module to the Program, as namespace initialization runs code (the mutex
                // is not recursive; a debug build asserts that it is not taken twice)
                QMM.loadModuleForReexport(xsink, dep.c_str(), tpgm);
                if (xsink) {
                    // A failed reexport makes the public module surface incomplete.
                    // Preserve the failure instead of publishing a partial import.
                    if (!external_xsink) {
                        xsink.handleExceptions();
                    }
                    return;
                }
            }
        }
    }

    printd(5, "AOT module ns_init '%s': starting merge\n", mod_name);

    QoreModuleContext qmc(mod_name, qore_root_ns_private::get(*target_root), xsink);
    {
        // Fence runtime readers of the target namespace for the merge transaction only: until the
        // indexes are rebuilt below, another thread resolving a name here can see merged items that
        // are not yet indexed.  The deferred initialization further down must run outside this
        // scope, because it waits for the per-module shadow builder whose owner needs to read this
        // same namespace.
        //
        // The module's own namespace is fenced against writers for the same span: module code runs
        // in the module's Program, so a load_module() call in it merges into mod_root while this
        // thread copies from it.
        RuntimeNamespaceMergeLocker rnml(*target_root, *mod_root);

        printd(5, "AOT module ns_init '%s': calling scanMergeCommittedNamespace\n", mod_name);
        qore_root_ns_private::scanMergeCommittedNamespace(*target_root, *mod_root, qmc);
        printd(5, "AOT module ns_init '%s': scanMergeCommittedNamespace done\n", mod_name);

        if (qmc.hasError()) {
            printd(5, "AOT module ns_init '%s': error during namespace scan/merge\n", mod_name);
            qmc.rollback();
            return;
        }

        printd(5, "AOT module ns_init '%s': calling copyMergeCommittedNamespace\n", mod_name);
        qore_root_ns_private::copyMergeCommittedNamespace(*target_root, *mod_root);
        // from here on the Program has the module's declarations, also if the initialization below fails
        if (module_context_suspender.old) {
            module_context_suspender.old->setNamespaceMerged();
        }
        printd(5, "AOT module ns_init '%s': copyMergeCommittedNamespace done\n", mod_name);
    }

    // Check for exceptions during merge operations
    if (xsink) {
        if (!external_xsink) {
            const QoreValue err = xsink.getExceptionErr();
            QoreStringValueHelper err_str(err);
            printd(0, "AOT module ns_init '%s': exception during namespace merge: %s\n",
                mod_name, err.getType() == NT_STRING ? err_str->c_str() : "(unknown)");
            xsink.clear();
        }
        return;
    }

    printd(5, "AOT module ns_init '%s': merge complete\n", mod_name);

    // Execute deferred init functions for constants/static vars.
    // This must happen AFTER namespace merge so target entries and class
    // hierarchies are committed. Contexts resolve module symbols against the
    // shared shadow Program, while generated locals and deferred-init state
    // belong to the importing Program. Every merge then runs a short
    // cross-module fixpoint for constants that were waiting on another module.
    if (mod_name) {
        // records the module as merged into tpgm and claims its initialization there in one step
        AOTModuleInitRunResult init_result =
            runAOTModuleInitForProgram(mod_name, tpgm, xsink, true, true);
        if (xsink) {
            if (!external_xsink) {
                xsink.handleExceptions();
            }
            return;
        }
        if (init_result.prior_init_failed) {
            raise_prior_init_failed(init_result);
            return;
        }
        if (init_result.hard_error) {
            raise_ns_init_error(std::string("AOT ns_init '")
                + (mod_name ? mod_name : "(unknown)") + "': " + init_result.error);
            return;
        }
        // a retry that follows an attempt that gave up waiting for another thread must not wait again: this call
        // still holds the target Program's parse lock
        retryPendingAOTModuleInitsForProgram(tpgm, xsink, !init_result.waitTimedOut());
        if (xsink) {
            if (!external_xsink) {
                xsink.handleExceptions();
            }
            return;
        }
    }
    preInitStaticVarsInProgram(tpgm);
}

extern "C" DLLEXPORT void qore_aot_module_ns_init(QoreNamespace* root_ns, QoreNamespace* qore_ns) {
    qore_aot_module_ns_init_impl(root_ns, qore_ns, nullptr);
}

extern "C" DLLEXPORT void qore_aot_module_ns_init_v2(QoreNamespace* root_ns, QoreNamespace* qore_ns,
        ExceptionSink* xsink) {
    qore_aot_module_ns_init_impl(root_ns, qore_ns, xsink);
}

//! Runs the compiled \c del closure of an AOT module in the module's own Program, as QoreUserModule::runDelCallback()
//! runs the del closure of a source module
static void runAOTModuleDelClosure(const std::string& mod_name, const std::string& mod_path, QoreProgram* pgm,
        QoreAOTContext* ctx, AotFunctionPtr fn_ptr, bool count_thread = true) {
    assert(ctx && fn_ptr);
    ExceptionSink xsink;
    if (pgm) {
        // a script's Program that is being cleared has no thread to count: the thread that clears it runs the closure
        std::unique_ptr<ProgramThreadCountContextHelper> tch;
        if (count_thread) {
            tch.reset(new ProgramThreadCountContextHelper(&xsink, pgm, true));
        }
        if (!xsink) {
            // the module's code runs in its own Program, as the init closure does
            ProgramCallContextHelper call_ctx(pgm);
            // the compiled body leaves the thread's runtime location at its last statement (see executeInitFunctions())
            QoreRuntimeLocationRestoreHelper loc_restore;
            // the unloading Program does not run the del closure on its own behalf: it runs with the module's
            // options, with the module's name and path as its context, as the init closure does
            QoreModuleLifecycleBarrierHelper lifecycle_barrier;
            LoadTimeParseOptionsHelper lifecycle_po(pgm->getParseOptions());
            struct ModuleNamePathContextHelper {
                const char* old_name;
                const char* old_path;

                ModuleNamePathContextHelper(const char* name, const char* path)
                        : old_name(set_module_context_name(name)), old_path(set_module_context_path(path)) {
                }

                ~ModuleNamePathContextHelper() {
                    set_module_context_path(old_path);
                    set_module_context_name(old_name);
                }
            };
            ModuleNamePathContextHelper module_ctx(mod_name.c_str(), mod_path.empty() ? nullptr : mod_path.c_str());
            qore_ns_private* mod_ns = findNamespaceByPath(
                qore_ns_private::get(*qore_program_private::get(*pgm)->RootNS), mod_name);
            std::unique_ptr<QoreParseClassHelper> parse_ctx_helper;
            if (mod_ns) {
                parse_ctx_helper = std::make_unique<QoreParseClassHelper>(nullptr, mod_ns);
            }
            // the compiled body expects its body locals to be instantiated, as a function called by evalTiered
            // expects them, except the closure-bound ones, which it instantiates and releases itself
            // (qore_rt_pop_closure_var_aot()); instantiate them around the call as for the init closure, all or none:
            // if one cannot be instantiated, MEMORY-ALLOCATION-ERROR is raised and the closure does not run
            // (qore#8470)
            const auto& body_locals = ctx->runtime_body_locals;
            if (qore_instantiate_local_list<QoreLocalListSkip::NullOrClosureUse>(body_locals, &xsink)) {
                try {
                    qore_aot_call_body(fn_ptr, ctx, &xsink);
                } catch (const QoreJITException&) {
                    // xsink is already populated at the raise site
                } catch (const std::bad_alloc&) {
                    // native frames were left without their cleanup: the process ends (qore#7466)
                    qore_native_allocation_failure();
                }
                for (size_t k = body_locals.size(); k; --k) {
                    LocalVar* lv = body_locals[k - 1];
                    if (lv && !lv->closureUse()) {
                        lv->uninstantiate(&xsink);
                    }
                }
            }
        }
    }
    QoreAOTContext::release(ctx);
    xsink.handleExceptions();
}

extern "C" DLLEXPORT void qore_aot_module_delete() {
    // Use the module context name to clean up only the module being unloaded
    // (set by QoreBuiltinModule::~QoreBuiltinModule via QoreModuleNameContextHelper)
    const char* mod_name = get_module_context_name();
    QoreProgram* pgm = nullptr;
    if (mod_name) {
        QoreAOTContextHolder del_ctx;
        AotFunctionPtr del_fn = nullptr;
        std::string del_path;
        {
            AutoLocker aot_state_al(get_aot_module_state_lock());
            auto it = aot_module_map.find(mod_name);
            if (it != aot_module_map.end()) {
                pgm = it->second.pgm;
                del_ctx = std::move(it->second.del_ctx);
                del_fn = it->second.del_fn;
                del_path = it->second.path;
                aot_module_map.erase(it);
            }
            // Clear per-module state if it matches the module being deleted
            std::string* cur_module_name = aot_module_name_tls::getIfExists();
            if (cur_module_name && *cur_module_name == mod_name) {
                aot_module_pgm = nullptr;
                cur_module_name->clear();
                if (std::string* cur_module_path = aot_module_path_tls::getIfExists()) {
                    cur_module_path->clear();
                }
                aot_module_funcs = nullptr;
                aot_module_num_funcs = 0;
            }
        }
        // the module's del closure runs before its Program is torn down
        if (del_ctx) {
            runAOTModuleDelClosure(mod_name, del_path, pgm, del_ctx.release(), del_fn);
        }
        if (pgm) {
            // Clear namespace data before deref to release cross-program
            // closure references. Without this, the module's ClosureVarValues
            // may reference objects from the main program that have already
            // been freed during global cleanup, causing dangling pointer access.
            ExceptionSink xsink;
            qore_program_private::get(*pgm)->waitForTerminationAndClear(&xsink);
            pgm->waitForTerminationAndDeref(&xsink);
        }
    } else {
        // Fallback: no module context — clean up all (shutdown path)
        std::vector<QoreProgram*> programs;
        struct DelInfo {
            std::string name;
            std::string path;
            QoreProgram* pgm;
            QoreAOTContextHolder ctx;
            AotFunctionPtr fn;
        };
        std::vector<DelInfo> dels;
        {
            AutoLocker aot_state_al(get_aot_module_state_lock());
            for (auto& entry : aot_module_map) {
                if (entry.second.pgm) {
                    programs.push_back(entry.second.pgm);
                }
                if (entry.second.del_ctx) {
                    dels.push_back({entry.first, entry.second.path, entry.second.pgm,
                        std::move(entry.second.del_ctx), entry.second.del_fn});
                }
            }
            aot_module_map.clear();
            aot_module_pgm = nullptr;
            if (std::string* cur_module_name = aot_module_name_tls::getIfExists()) {
                cur_module_name->clear();
            }
            if (std::string* cur_module_path = aot_module_path_tls::getIfExists()) {
                cur_module_path->clear();
            }
            aot_module_funcs = nullptr;
            aot_module_num_funcs = 0;
        }
        // the del closures run before the Programs of the modules are torn down
        for (auto& d : dels) {
            runAOTModuleDelClosure(d.name, d.path, d.pgm, d.ctx.release(), d.fn);
        }
        for (QoreProgram* p : programs) {
            p->waitForTerminationAndDeref(nullptr);
        }
    }
}

//! Returns true if \a name is registered as an AOT user module in aot_module_map.
/** AOT user modules are source Qore modules compiled to .qmod binary form. They
    export user-public symbols (functions, classes, hashdecls) that must be re-merged
    into each program that %requires them, just like source (.qm) user modules. They
    are therefore tracked in userFeatureList, not the builtin featureList. This helper
    lets the binary-module load path distinguish AOT user modules from true builtin
    C++ modules (e.g. yaml, json, reflection) so that featureList propagation to
    child programs (via qore_program_private::runtimeImportSystemApi and setParent)
    does not hide them from the child's %requires.
*/
DLLLOCAL bool qore_is_aot_user_module(const char* name) {
    if (!name) {
        return false;
    }
    AutoLocker aot_state_al(get_aot_module_state_lock());
    return aot_module_map.find(name) != aot_module_map.end();
}

DLLLOCAL QoreProgram* qore_aot_get_module_pgm(const char* name) {
    if (!name) {
        return nullptr;
    }
    AutoLocker aot_state_al(get_aot_module_state_lock());
    auto it = aot_module_map.find(name);
    if (it == aot_module_map.end()) {
        return nullptr;
    }
    return it->second.pgm;
}

DLLLOCAL int qore_aot_initialize_module(const char* name, ExceptionSink& xsink) {
    if (!name) {
        return 0;
    }

    QoreProgram* pgm = nullptr;
    {
        AutoLocker aot_state_al(get_aot_module_state_lock());
        auto it = aot_module_map.find(name);
        if (it == aot_module_map.end() || !it->second.pgm) {
            return 0;
        }
        pgm = it->second.pgm;
    }

    // records the module as merged into its own Program and claims its initialization there in one step
    AOTModuleInitRunResult result = runAOTModuleInitForProgram(name, pgm, xsink, true, true);
    if (xsink) {
        return -1;
    }
    if (result.prior_init_failed && QMM.reportModuleInitFailed(name, xsink)) {
        return -1;
    }
    if (result.hard_error) {
        xsink.raiseException("MODULE-LOAD-ERROR", "AOT module '%s' initialization failed: %s", name,
            result.error.c_str());
        return -1;
    }
    // see the same call in qore_aot_module_ns_init_impl()
    retryPendingAOTModuleInitsForProgram(pgm, xsink, !result.waitTimedOut());
    return xsink ? -1 : 0;
}

//! Test hook: the del closures start in the reverse of the order in which the modules are kept, so that a test sees
//! the order that the dependencies give rather than the order of the unordered map (see
//! qore_aot_run_all_module_del_closures())
static bool aotReverseDelOrderTestHook() {
    static constinit QoreEnvFlag enabled_env("QORE_AOT_TEST_REVERSE_DEL_ORDER");
    const bool enabled = enabled_env.get();
    return enabled;
}

DLLLOCAL void qore_aot_run_all_module_del_closures() {
    struct DelInfo {
        std::string name;
        std::string path;
        QoreProgram* pgm;
        QoreAOTContextHolder ctx;
        AotFunctionPtr fn;
    };
    std::vector<DelInfo> dels;
    {
        AutoLocker aot_state_al(get_aot_module_state_lock());
        for (auto& entry : aot_module_map) {
            if (entry.second.del_ctx) {
                dels.push_back({entry.first, entry.second.path, entry.second.pgm, std::move(entry.second.del_ctx),
                    entry.second.del_fn});
            }
        }
    }
    if (aotReverseDelOrderTestHook()) {
        std::reverse(dels.begin(), dels.end());
    }
    // the closure of a module that requires another module, directly or through other modules, runs before that of
    // the module it requires, which it can use: in the order of the teardown of the data of the module Programs
    // (QoreModuleManager::orderModulesDependentsFirst(), qore#7432), with the requirements recorded at run time (an
    // AOT module that loaded another one from its code requires it), and with a cycle (which run-time loads can make)
    // broken at one of its own modules, never at a module that it requires (qore#7445).  The order is computed before
    // any closure runs, as a closure can load modules
    std::vector<std::string> order;
    order.reserve(dels.size());
    for (const DelInfo& d : dels) {
        order.push_back(d.name);
    }
    QMM.orderModulesDependentsFirst(order);
    std::unordered_map<std::string, size_t> index;
    for (size_t i = 0, e = dels.size(); i < e; ++i) {
        index.emplace(dels[i].name, i);
    }
    for (const std::string& name : order) {
        auto ii = index.find(name);
        // the names ordered are those of the closures
        assert(ii != index.end());
        if (ii == index.end()) {
            continue;
        }
        DelInfo& d = dels[ii->second];
        runAOTModuleDelClosure(d.name, d.path, d.pgm, d.ctx.release(), d.fn);
    }
}

DLLLOCAL void qore_aot_clear_all_module_opaque_targets(ExceptionSink& xsink) {
    std::vector<QoreProgram*> programs;
    {
        AutoLocker aot_state_al(get_aot_module_state_lock());
        for (auto& entry : aot_module_map) {
            if (entry.second.pgm) {
                programs.push_back(entry.second.pgm);
            }
        }
    }
    for (QoreProgram* pgm : programs) {
        // the targets of a Program that a foreign thread runs in are not destroyed under it
        if (!qore_program_private::get(*pgm)->leaveForeignThreads()) {
            qore_program_private::get(*pgm)->clearOpaqueTargets(&xsink);
        }
    }
}

DLLLOCAL bool qore_aot_get_module_dependencies(const char* name, std::vector<std::string>& deps) {
    AutoLocker aot_state_al(get_aot_module_state_lock());
    auto it = aot_module_map.find(name);
    if (it == aot_module_map.end()) {
        return false;
    }
    deps = it->second.deps;
    return true;
}

DLLLOCAL bool qore_aot_get_module_requirements(const char* name, std::vector<std::string>& required,
        std::vector<std::string>& reexported) {
    AutoLocker aot_state_al(get_aot_module_state_lock());
    auto it = aot_module_map.find(name);
    if (it == aot_module_map.end()) {
        return false;
    }
    required = it->second.direct_deps;
    reexported = it->second.reexport_deps;
    return true;
}

DLLLOCAL bool qore_aot_module_has_dependent(const char* name) {
    AutoLocker aot_state_al(get_aot_module_state_lock());
    for (auto& entry : aot_module_map) {
        if (entry.first != name
                && std::find(entry.second.deps.begin(), entry.second.deps.end(), name) != entry.second.deps.end()) {
            return true;
        }
    }
    return false;
}

DLLLOCAL void qore_aot_clear_all_module_namespace_data(ExceptionSink& xsink) {
    std::vector<QoreProgram*> programs;
    {
        AutoLocker aot_state_al(get_aot_module_state_lock());
        for (auto& entry : aot_module_map) {
            if (entry.second.pgm) {
                programs.push_back(entry.second.pgm);
            }
        }
    }
    for (QoreProgram* pgm : programs) {
        pgm->waitForTermination();
        // the data of a Program that a foreign thread runs in is not destroyed under it
        if (!qore_program_private::get(*pgm)->leaveForeignThreads()) {
            qore_program_private::get(*pgm)->clearNamespaceData(&xsink);
        }
    }
}

extern "C" DLLEXPORT QoreStringNode* qore_aot_module_init_v2(
    const uint8_t* metadata, int metadata_len,
    const char* label,
    int64_t parse_options,
    const char* mod_name,
    const QoreAOTFunc* functions, int num_functions
) {
    ExceptionSink xsink;

    QoreProgram* parent_pgm = getProgram();

    // Use a local variable for the program being created (see qore_aot_module_init
    // for explanation of nested init overwrite issue)
    // a module compiled before issue #5682 can have %modern and a compatibility option that it does not allow
    {
        std::string po_error;
        if (!qore_check_modern_parse_options(QoreParseOptions(parse_options), po_error)) {
            return new QoreStringNodeMaker("AOT module init error: module '%s': %s; rebuild the module with this "
                "version of Qore", mod_name ? mod_name : "<unknown>", po_error.c_str());
        }
    }
    QoreProgram* local_pgm = new QoreProgram(parse_options);
    // the module's Program from now on, also while it is initialized (qore#7077)
    qore_program_private::get(*local_pgm)->module_program.store(true, std::memory_order_release);
    if (mod_name && *mod_name && qore_program_private::get(*local_pgm)->addUserFeature(mod_name)) {
        QoreStringNode* err = new QoreStringNodeMaker(
            "AOT module init error: feature '%s' is already loaded in this Program container", mod_name);
        local_pgm->waitForTerminationAndDeref(nullptr);
        return err;
    }
    // before the module's requirements are loaded, as for a source module
    QMM.setModuleOwnerProgram(*local_pgm, mod_name);
    // the module's Program is governed by the sandbox that its source module's Program would get, before its
    // recorded module commands are replayed in it and before any of its code runs (issue #5913)
    QMM.inheritAOTModuleSandbox(*local_pgm, aot_module_init_loader_pgm ? aot_module_init_loader_pgm : parent_pgm,
        mod_name, label);

    // the loader's AST or IR mode, else JIT mode (qore#9231)
    qore_aot_module_set_exec_mode(*local_pgm, aot_module_init_loader_pgm ? aot_module_init_loader_pgm : parent_pgm);

    // Set script path from the label so `get_script_dir()` returns the
    // module's .qmod directory when init functions execute.  Mirrors v1's
    // setScriptPath(label) at the equivalent construction site; without
    // this, resource-file constants like
    //     const FooLogo = File::readTextFile(get_script_dir() + "/foo.svg");
    // fail to evaluate and cascade into AOT-PENDING-CONSTANT errors
    // whenever any downstream code references the pending constant.
    if (label) {
        local_pgm->setScriptPath(label);
    }

    // Apply inherited plus compiled-in module path lists BEFORE loading
    // dependencies; source modules inherit the requiring Program's search
    // surface before their own directives are applied.
    {
        std::vector<std::string> prepended, appended;
        std::string mp_error;
        if (readModulePathLists(metadata, static_cast<uint32_t>(metadata_len),
                prepended, appended, mp_error)) {
            inheritAOTModulePathLists(local_pgm, parent_pgm, prepended, appended);
        } else {
            inheritAOTModulePathLists(local_pgm, parent_pgm);
        }
    }

    {
        std::string cmd_error;
        QoreProgram* loader_pgm = aot_module_init_loader_pgm ? aot_module_init_loader_pgm : parent_pgm;
        if (!applyAOTModuleCommandsToProgram(local_pgm, metadata,
                static_cast<uint32_t>(metadata_len), label, cmd_error,
                loader_pgm && (qore_program_private::get(*loader_pgm)->pwo.parse_options & PO_NO_LOCALE_CONTROL))) {
            QoreStringNode* err = new QoreStringNodeMaker(
                "AOT module-command replay error for module '%s' (%s): %s",
                mod_name ? mod_name : "<unknown>",
                label && *label ? qore_msg_path(label).c_str() : "<unknown path>",
                qore_msg_detail(cmd_error.c_str()));
            local_pgm->waitForTerminationAndDeref(nullptr);
            return err;
        }
    }

    // Load dependencies from serialized metadata BEFORE deserializing namespace tree.
    // Dependencies must be loaded first because deserialization may need to resolve
    // base classes, types, and other references from dependency modules.
    std::vector<std::string> deps;
    std::string dep_error;
    QoreAOTBinaryReader version_reader;
    if (!version_reader.open(metadata, static_cast<uint32_t>(metadata_len), dep_error)
            || !readDependencies(version_reader, deps, dep_error)) {
        QoreStringNode* err = new QoreStringNodeMaker(
            "AOT module dependency read error for module '%s' (%s): %s",
            mod_name ? mod_name : "<unknown>",
            label && *label ? qore_msg_path(label).c_str() : "<unknown path>",
            qore_msg_detail(dep_error.c_str()));
        local_pgm->waitForTerminationAndDeref(nullptr);
        return err;
    }
    std::vector<std::string> import_deps;
    bool import_deps_present = false;
    if (!readImportDependencies(version_reader, import_deps,
            import_deps_present, dep_error)) {
        QoreStringNode* err = new QoreStringNodeMaker(
            "AOT module import dependency read error for module '%s' (%s): %s",
            mod_name ? mod_name : "<unknown>",
            label && *label ? qore_msg_path(label).c_str() : "<unknown path>",
            qore_msg_detail(dep_error.c_str()));
        local_pgm->waitForTerminationAndDeref(nullptr);
        return err;
    }

    // Read reexported module names from metadata
    std::vector<std::string> reexport_deps;
    std::string reexport_error;
    if (!readReexportModules(metadata, static_cast<uint32_t>(metadata_len), reexport_deps, reexport_error)) {
        printd(0, "AOT module v2 '%s': WARNING - failed to read reexport modules: %s\n",
            mod_name, reexport_error.c_str());
        // Non-fatal — continue without reexport info
    }

    AOTDependencyLoadResult load_result = aotLoadModuleDependencies(xsink, deps, import_deps,
        import_deps_present, local_pgm);
    if (!load_result) {
        QoreStringNode* err;
        if (load_result.stack_error.err) {
            err = aotThreadStackInitError(load_result.stack_error, mod_name);
        } else if (load_result.cancelled) {
            err = new QoreStringNodeMaker("AOT module '%s' (%s) dependency loading was cancelled",
                mod_name ? mod_name : "<unknown>", label && *label ? qore_msg_path(label).c_str() : "<unknown path>");
        } else if (!load_result.init_error.empty()) {
            err = new QoreStringNodeMaker("AOT module '%s' (%s) requires module '%s', whose initialization "
                "failed (%s)", mod_name ? mod_name : "<unknown>",
                label && *label ? qore_msg_path(label).c_str() : "<unknown path>", load_result.dependency.c_str(),
                load_result.init_error.c_str());
        } else {
            err = aotMissingDependencyInitError(new QoreStringNodeMaker(
                "AOT module '%s' (%s) requires module '%s', which could not be loaded; the module "
                "was AOT-compiled against '%s' (its compiled code references that module's symbols) "
                "and cannot be loaded without it",
                mod_name ? mod_name : "<unknown>", label && *label ? qore_msg_path(label).c_str() : "<unknown path>",
                load_result.dependency.c_str(), load_result.dependency.c_str()), load_result.dependency);
        }
        local_pgm->waitForTerminationAndDeref(nullptr);
        return err;
    }

    if (!aotCheckModuleVersions(version_reader, xsink)) {
        QoreStringNode* err = aotVersionInitError(xsink);
        local_pgm->waitForTerminationAndDeref(nullptr);
        return err;
    }
    printd(5, "AOT module v2 '%s': loaded %d providers and imported %d dependencies%s\n", mod_name,
        (int)deps.size(), (int)(import_deps_present ? import_deps.size() : deps.size()),
        import_deps_present ? "" : " (legacy metadata)");

    // Deserialize namespace tree from metadata (replaces source parsing).
    // The metadata contains complete class/namespace structure.  Functions that were
    // successfully compiled to native code will be registered below.  Functions that
    // couldn't be compiled are present as stubs in the metadata.
    // Note: Modules should be compiled with source-first QORE_MODULE_DIR so that all
    // dependency classes/methods are complete during metadata serialization.
    printd(5, "AOT module v2 '%s': starting namespace deserialization\n", mod_name);
    QoreAOTBinaryDeserializer deserializer;
    std::string deser_error;
    {
        // parse_ctx_failed: set parse context threw; deser_failed: metadata read rejected.
        // Both must emit the error OUTSIDE the ProgramRuntimeParseContextHelper scope —
        // waitForTerminationAndDeref blocks until parse_count==0, and pch owns parse_count
        // until it goes out of scope. Calling wait* while pch is live deadlocks.
        bool parse_ctx_failed = false;
        bool deser_failed = false;
        {
            // Set parse context so UserVariantBase constructor can call
            // parse_get_parse_options() which reads thread-local current_pgm
            ProgramRuntimeParseContextHelper pch(&xsink, local_pgm);
            // the variants resolved while loading are checked against the loaded code's own parse options, as the
            // parser checks them for the same source, not against those of the code that triggered the load (#5556)
            LoadTimeParseOptionsHelper load_poh(local_pgm->getParseOptions());
            if (xsink.isException()) {
                xsink.clear();
                parse_ctx_failed = true;
            } else if (!deserializer.deserializeIntoProgram(local_pgm,
                    metadata, static_cast<uint32_t>(metadata_len), deser_error)) {
                deser_failed = true;
            }
        }
        if (parse_ctx_failed) {
            local_pgm->waitForTerminationAndDeref(nullptr);
            return new QoreStringNode("AOT module v2: failed to set parse context");
        }
        if (deser_failed) {
            QoreStringNode* err;
            if (deserializer.threadStackExceeded()) {
                // the load ran short of the stack of this thread: the error keeps its code
                AOTThreadStackError e;
                e.err = QORE_PARSE_STACK_ERR;
                e.desc = deser_error;
                err = aotThreadStackInitError(e, mod_name);
            } else {
                err = new QoreStringNode("AOT module metadata deserialization error: ");
                err->concat(deser_error.c_str());
            }
            local_pgm->waitForTerminationAndDeref(nullptr);
            return err;
        }
    }

    // Register pre-compiled AOT functions using slot maps (v2 uses metadata
    // deserialization — no AST available, must use slot map path)
    if (num_functions > 0 && functions) {
        std::unordered_map<std::string, const QoreAOTFunc*> func_map;
        for (int i = 0; i < num_functions; ++i) {
            if (functions[i].name && functions[i].fn_ptr) {
                func_map[functions[i].name] = &functions[i];
            }
        }

        qore_program_private* pp = qore_program_private::get(*local_pgm);
        int registered = 0;
        qore_ns_private* root_ns = qore_ns_private::get(*pp->RootNS);
        std::vector<std::string> registration_errors;
        auto debug_metadata = makeAOTDebugMetadata(deserializer.getReader(),
            metadata, metadata_len, getAOTMetadataStorage(metadata, metadata_len, functions));
        qore_aot_note_registered_code(local_pgm, deserializer.getReader());
        registerAOTFunctionsFromSlotMaps(deserializer.getReader(), root_ns,
            local_pgm, func_map, registered, nullptr, deserializer.getTypeResolver(),
            &registration_errors, debug_metadata, false, nullptr, nullptr, &deserializer);

        if (!registration_errors.empty()) {
            std::string msg = makeAOTRegistrationFailureMessage(mod_name, registered, num_functions,
                &func_map, &registration_errors);
            local_pgm->waitForTerminationAndDeref(nullptr);
            return new QoreStringNode(msg.c_str());
        }

        printd(1, "AOT module v2 '%s': registered %d/%d pre-compiled functions\n",
            mod_name, registered, num_functions);
        if (registered < num_functions) {
            std::string msg = makeAOTRegistrationFailureMessage(mod_name, registered, num_functions,
                &func_map, &registration_errors);
            local_pgm->waitForTerminationAndDeref(nullptr);
            return new QoreStringNode(msg.c_str());
        }
    }

    // Store per-module state so ns_init can find the correct program.
    // Also update globals for early ns_init entry.
    {
        AutoLocker aot_state_al(get_aot_module_state_lock());
        aot_module_pgm = local_pgm;
        aot_module_name() = mod_name;
        aot_module_path() = label ? label : "";
        aot_module_funcs = functions;
        aot_module_num_funcs = num_functions;

        AotModuleState state;
        state.pgm = local_pgm;
        state.funcs = functions;
        state.num_funcs = num_functions;
        state.reexport_deps = std::move(reexport_deps);
        // metadata without the import list (written before it existed) has only the list of providers
        state.direct_deps = import_deps_present ? import_deps : deps;
        state.deps = aotModuleDependencyNames(deps, &import_deps);
        state.path = label ? label : "";
        aot_module_map[mod_name] = std::move(state);
    }

    return nullptr;  // success
}

//! Navigate a namespace path like "Ns1::Ns2" from root to find the target namespace
static qore_ns_private* findNamespaceByPath(qore_ns_private* root, const std::string& path) {
    if (path.empty()) {
        return root;
    }

    qore_ns_private* current = root;
    size_t start = 0;
    while (start < path.size()) {
        size_t sep = path.find("::", start);
        std::string component;
        if (sep == std::string::npos) {
            component = path.substr(start);
            start = path.size();
        } else {
            component = path.substr(start, sep - start);
            start = sep + 2;
        }

        // Search child namespaces
        bool found = false;
        for (auto ni = current->nsl.nsmap.begin(); ni != current->nsl.nsmap.end(); ++ni) {
            if (ni->first == component && ni->second) {
                current = qore_ns_private::get(*ni->second);
                found = true;
                break;
            }
        }
        if (!found) {
            return nullptr;
        }
    }
    return current;
}

//! Walk every class in the namespace tree and force evalInit() on eligible AOT static vars.
/** Mirrors what source-mode parseCommitRuntimeInit does. AOT-deserialized
    QoreVarInfo entries carry an `exp` only for a constant list or hash whose
    conversion to the declared type evaluates an initializer (any other init
    expression is compiled separately as a STATIC_VAR init function). For vars that have a STATIC_VAR
    init function, the init function already ran (pass 0) and set eval_init=true.
    For vars with no init expression at all, eval_init is still false here.

    Source entries can coexist in the target Program while an AOT dependency is
    loaded. They are ignored until their normal parse initialization completes.

    If we leave eval_init=false, the FIRST user-script read of the static var
    triggers `getReferencedValue` → `evalInit` → `init()` → `val.set(typeInfo)`
    which silently RESETS any value previously written into the slot (e.g.
    by a MODULE_INIT closure assigning `Storage::obj = new Thing(...)`).

    Calling evalInit here when eval_init=false runs the empty-exp branch
    (`init()`), which sets up container types (empty list/hash for non-nullable
    list/hash) and marks eval_init=true. Subsequent reads return the stored
    value untouched.
*/
static void preInitStaticVarsInNamespace(qore_ns_private* ns, ExceptionSink* xsink) {
    if (!ns) {
        return;
    }
    ClassListIterator cli(ns->classList);
    while (cli.next()) {
        QoreClass* qc = cli.get();
        if (!qc) {
            continue;
        }
        qore_class_private* qcp = qore_class_private::get(*qc);
        if (qcp->sys) {
            continue;
        }
        for (auto& vi : qcp->vars.member_list) {
            if (!vi.second || !vi.second->isParseInitDone() || vi.second->eval_init) {
                continue;
            }
            if (vi.second->hasAotInitError()) {
                // its initializer failed: it is not a variable without an initializer, and a later load runs the
                // initializer again
                continue;
            }
            if (vi.second->exp) {
                // Source-program static var initializers may still be parse-time
                // ASTs while an AOT dependency is being loaded.  They must be
                // evaluated by the normal parse/runtime path, not as a side
                // effect of AOT module namespace init.
                continue;
            }
            // Empty-exp path inside evalInit just calls init() (sets the value
            // holder's type; the variable stays NOTHING) and marks
            // eval_init=true. AOT-deserialized vars without init functions do
            // not carry exp; those are the only vars this pass should touch.
            vi.second->evalInit(vi.first, xsink);
            if (xsink && xsink->isException()) {
                xsink->clear();
            }
        }
    }
    for (auto ni = ns->nsl.nsmap.begin(); ni != ns->nsl.nsmap.end(); ++ni) {
        QoreNamespace* child = ni->second;
        if (child) {
            preInitStaticVarsInNamespace(qore_ns_private::get(*child), xsink);
        }
    }
}

static void preInitStaticVarsInProgram(QoreProgram* pgm) {
    if (!pgm) {
        return;
    }
    ExceptionSink local_xs;
    qore_program_private* pp = qore_program_private::get(*pgm);
    preInitStaticVarsInNamespace(qore_ns_private::get(*pp->RootNS), &local_xs);
    local_xs.clear();
}

//! Looks up the target and shadow ConstantEntry for one constant init descriptor
static void aotFindInitConstantEntries(const AOTInitFuncDescriptor& desc, QoreProgram* pgm,
        QoreProgram* shadow_pgm, ConstantEntry*& target_ce, ConstantEntry*& shadow_ce) {
    target_ce = nullptr;
    shadow_ce = nullptr;
    qore_program_private* pp = pgm ? qore_program_private::get(*pgm) : nullptr;
    qore_program_private* shadow_pp = shadow_pgm ? qore_program_private::get(*shadow_pgm) : nullptr;
    auto find_class_constant = [&desc](qore_program_private* p) -> ConstantEntry* {
        if (!p) {
            return nullptr;
        }
        const qore_ns_private* found_ns = nullptr;
        const QoreClass* qc = qore_root_ns_private::runtimeFindClassByPath(*p->RootNS, desc.ns_path.c_str(), found_ns);
        if (!qc) {
            return nullptr;
        }
        return qore_class_private::get(*const_cast<QoreClass*>(qc))->constlist.findEntry(desc.item_name.c_str());
    };
    auto find_ns_constant = [&desc](qore_program_private* p) -> ConstantEntry* {
        if (!p) {
            return nullptr;
        }
        qore_ns_private* ns = findNamespaceByPath(qore_ns_private::get(*p->RootNS), desc.ns_path);
        return ns ? ns->constant.findEntry(desc.item_name.c_str()) : nullptr;
    };

    if (desc.target_type == AOTCompiledInitFunc::CLASS_CONSTANT) {
        target_ce = find_class_constant(pp);
        shadow_ce = find_class_constant(shadow_pp);
        return;
    }
    target_ce = find_ns_constant(pp);
    shadow_ce = find_ns_constant(shadow_pp);
}

//! Converts the result of a constant init function to the declared type of the constant
/** Called in the context that the init function runs in, as the conversion is a part of the initialization: an error in
    it is handled as one of the init function.

    @param raw_result the bits of the value; those of NOTHING if an exception was raised
*/
static void aotConvertConstantInitResult(const AOTInitFuncDescriptor& desc, uint64_t& raw_result, QoreProgram* pgm,
        QoreProgram* shadow_pgm, ExceptionSink* xsink) {
    ConstantEntry* target_ce = nullptr;
    ConstantEntry* shadow_ce = nullptr;
    aotFindInitConstantEntries(desc, pgm, shadow_pgm, target_ce, shadow_ce);
    if (const ConstantEntry* ce = shadow_ce ? shadow_ce : target_ce) {
        QoreValue value;
        memcpy(&value, &raw_result, sizeof(uint64_t));
        ce->convertRuntimeValue(value, xsink);
        memcpy(&raw_result, &value, sizeof(uint64_t));
    }
}

//! Stores the result of a constant init function in the target and shadow ConstantEntry
/** Shared by the module-load init loop and by lazy initialization from the first read of a
    still-pending constant, so both paths apply identical store, shadow, and ownership rules.

    @return 0 if the value was stored, -1 if neither the target nor the shadow constant was found
*/
static int aotStoreConstantInitResult(const AOTInitFuncDescriptor& desc, QoreValue result, QoreProgram* pgm,
        QoreProgram* shadow_pgm, bool write_shadow, const char* mod_name,
        const std::function<void(ConstantEntry*)>& remember, ExceptionSink& xsink) {
    ConstantEntry* target_ce = nullptr;
    ConstantEntry* shadow_ce = nullptr;
    aotFindInitConstantEntries(desc, pgm, shadow_pgm, target_ce, shadow_ce);
    if (!target_ce && !shadow_ce) {
        printd(0, "AOT init: constant '%s::%s' not found in target or shadow\n",
            desc.ns_path.c_str(), desc.item_name.c_str());
        return -1;
    }
    if (aotInitTraceEnabled()) {
        fprintf(stderr, "[aot-init] store constant module=%s ns=%s item=%s result=%s "
            "target_ce=%p shadow_ce=%p\n",
            mod_name ? mod_name : "<none>", desc.ns_path.c_str(), desc.item_name.c_str(),
            result.getTypeName(), (void*)target_ce, (void*)shadow_ce);
    }
    // Populate saved_val; pending AOT constant shells keep val as a RuntimeConstantRefNode to preserve
    // source-mode parse semantics.  The shadow module program is shared by all target Programs, so keep its
    // first initialized value canonical: re-importing the same AOT user module into another Program must not
    // rewrite the shared ConstantEntry that compiled module code resolves against.
    // refSelf() each time because setRuntimeValue takes ownership.
    if (target_ce && (!target_ce->hasValue() || target_ce->aot_shell_pending)) {
        target_ce->setRuntimeValue(result.refSelf(), &xsink);
        if (remember && target_ce->hasValue()) {
            remember(target_ce);
        }
    }
    if (write_shadow && shadow_ce && shadow_ce != target_ce
            && (!shadow_ce->hasValue() || shadow_ce->aot_shell_pending)) {
        shadow_ce->setRuntimeValue(result.refSelf(), &xsink);
        if (remember && shadow_ce->hasValue()) {
            remember(shadow_ce);
        }
    }
    if (aotInitTraceEnabled() && xsink.isException()) {
        QoreValue err_val = xsink.getExceptionErr();
        QoreValue desc_val = xsink.getExceptionDesc();
        QoreStringValueHelper err_str(err_val);
        QoreStringValueHelper desc_str(desc_val);
        fprintf(stderr, "[aot-init] store constant exception module=%s ns=%s item=%s err=%s desc=%s\n",
            mod_name ? mod_name : "<none>", desc.ns_path.c_str(), desc.item_name.c_str(),
            err_val.getType() == NT_STRING ? err_str->c_str() : "?",
            desc_val.getType() == NT_STRING ? desc_str->c_str() : "?");
    }
    return 0;
}

//! What one AOT constant needs to recover when module load left it an unpopulated shell
/** AOT constant initializers run in serialization order with a fix-point retry, which resolves ordinary
    declaration-order dependencies.  Two things still leave a shell behind: an initializer no round could run, and
    a Program entry created from the module's entry before that entry held a value.  Before this record existed,
    both were permanent — every read of the constant raised @c AOT-PENDING-CONSTANT for the life of the process,
    and the exception that had actually stopped the initializer was gone.

    The record makes the first read able to recover: adopt the module's value, or run the initializer, whose own
    dependency reads recover the same way one level deeper.  @ref load_err keeps the load-time failure for the
    error message when neither is possible.
*/
struct AOTPendingConstantInit {
    AOTInitFuncDescriptor desc;
    QoreAOTContext* ctx = nullptr;      //!< owned by this record, unless a script load handed it to the Program
    AotFunctionPtr fn_ptr = nullptr;
    bool owns_ctx = true;               //!< false while eager module init borrows the execution context
    //! true once an earlier attempt left load_err or a retained context to clean up after a later success (qore#9747)
    std::atomic<bool> needs_recovery_cleanup{false};
    //! the module Program the record names, or nullptr for a script load
    /** A module Program lives for the process, so a record can name it and adopt its value.  A script Program
        cannot be named: `qore_aot_script_register()` is a host API that may be given a Program the host later
        destroys, and the record outlives this call.  A script record therefore keeps no Program pointer at all —
        the constant has the ID of the Program that owns it, which is the only Program its initializer may touch
        (ConstantInitProgramHelper) — and its retained context is owned by that Program (see
        AotScriptPendingConstantState).
    */
    QoreProgram* pgm = nullptr;
    //! the module's own Program, or nullptr for a script load; see @ref pgm
    QoreProgram* shadow_pgm = nullptr;
    bool write_shadow = false;
    std::string mod_name;
    std::string mod_path;
    //! the exception the last module-load attempt raised, kept for the error message if the lazy run also fails
    std::string load_err;
    std::string load_desc;
    //! set while this initializer is running so a self-referential read reports a cycle instead of recursing
    bool running = false;

    DLLLOCAL ~AOTPendingConstantInit() {
        if (owns_ctx) {
            QoreAOTContext::release(ctx);
        }
    }
};

static QoreThreadLock& aotPendingConstantInitLock() {
    // never destroyed: code run by static destructors and atexit handlers can still use it (qore#8424)
    static QoreThreadLock& lck = *new QoreThreadLock;
    return lck;
}

//! the recovery records can be used in a child process created with fork() (see QoreForkHandlers.h); the lock is a
//! leaf lock
static QoreNeverDestroyed<QoreForkThreadLock> aot_pending_constant_init_fork_handler(aotPendingConstantInitLock(),
    QFLR_LEAF, "aot_pending_constants");

//! Owns every constant recovery record for the life of the process
/** A record is reachable from any number of ConstantEntry objects — a module imported into several Programs gets a
    copy of each entry, and the copy carries the pointer — so records are never freed individually.  One record
    per initialized constant of a loaded AOT module is kept; only a record whose initializer never ran also holds
    a compiled execution context.
*/
static std::vector<std::unique_ptr<AOTPendingConstantInit>>& aotPendingConstantInitRecords() {
    // never destroyed: code run by static destructors and atexit handlers can still use it (qore#8424)
    static std::vector<std::unique_ptr<AOTPendingConstantInit>>& records
        = *new std::vector<std::unique_ptr<AOTPendingConstantInit>>;
    return records;
}

//! Attaches a recovery record to the constant entries one init descriptor targets
/** The record lets a constant that is still an unpopulated shell recover on its first read, either by adopting
    the value the module's own program already holds or by running the initializer that has not run yet.

    @param rec the record to attach; a record already attached to the module's own entry is reused instead
    @param lookup_pgm the Program whose entries the record is attached to.  It is passed separately from
        @ref AOTPendingConstantInit::pgm because a script record deliberately stores no Program pointer, yet its
        entries still have to be found here, while the load that creates it is running.

    @return the record now attached to the entries, or nullptr if the constant was not found
*/
static AOTPendingConstantInit* aotRegisterPendingConstantInit(std::unique_ptr<AOTPendingConstantInit> rec,
        QoreProgram* lookup_pgm) {
    ConstantEntry* target_ce = nullptr;
    ConstantEntry* shadow_ce = nullptr;
    aotFindInitConstantEntries(rec->desc, lookup_pgm, rec->shadow_pgm, target_ce, shadow_ce);
    if (!target_ce && !shadow_ce) {
        return nullptr;
    }
    if (aotInitTraceEnabled()) {
        fprintf(stderr, "[aot-init] recoverable constant module=%s ns=%s item=%s target_ce=%p shadow_ce=%p "
            "initializer=%d err=%s\n", rec->mod_name.c_str(), rec->desc.ns_path.c_str(),
            rec->desc.item_name.c_str(), (void*)target_ce, (void*)shadow_ce, rec->fn_ptr ? 1 : 0,
            rec->load_err.empty() ? "<none>" : rec->load_err.c_str());
    }
    AutoLocker al(aotPendingConstantInitLock());
    // Every Program importing the module registers the same constants; keep one record per constant, held by the
    // module's own entry, and point each Program's entry at it.
    AOTPendingConstantInit* existing = shadow_ce ? shadow_ce->aot_pending_init : nullptr;
    if (existing && !existing->fn_ptr && rec->fn_ptr) {
        // an earlier registration had nothing to run; keep the initializer this one carries
        existing->ctx = rec->ctx;
        existing->fn_ptr = rec->fn_ptr;
        existing->owns_ctx = rec->owns_ctx;
        rec->ctx = nullptr;
    }
    AOTPendingConstantInit* raw = existing;
    if (!raw) {
        raw = rec.get();
        aotPendingConstantInitRecords().push_back(std::move(rec));
    }
    if (target_ce) {
        target_ce->aot_pending_init = raw;
        if (!raw->pgm) {
            // the Program that a script is loaded into declares its constants
            target_ce->declaring_pgm_id = lookup_pgm->getProgramId();
        }
    }
    if (shadow_ce && shadow_ce != target_ce) {
        shadow_ce->aot_pending_init = raw;
    }
    return raw;
}

//! Test hook: leave every AOT constant uninitialized at module load so the first-read path is always taken
static bool aotDeferConstantInitTestHook() {
    static constinit QoreEnvFlag enabled_env("QORE_AOT_TEST_DEFER_CONSTANT_INIT");
    const bool enabled = enabled_env.get();
    return enabled;
}

//! Serializes lazy constant initialization; recursive so an initializer can initialize its own dependencies
/** Only take it with AotLazyConstantInitLockHelper
*/
static QoreRecursiveThreadLock& aotLazyConstantInitLock() {
    // never destroyed: code run by static destructors and atexit handlers can still use it (qore#8424)
    static QoreRecursiveThreadLock& lck = *new QoreRecursiveThreadLock;
    return lck;
}

//! how many times the current thread holds aotLazyConstantInitLock()
static thread_local unsigned aot_lazy_constant_init_depth = 0;

namespace {
//! Holds aotLazyConstantInitLock() and counts the hold, so that a child process created with fork() can restore it
class AotLazyConstantInitLockHelper {
public:
    AotLazyConstantInitLockHelper() {
        aotLazyConstantInitLock().lock();
        ++aot_lazy_constant_init_depth;
    }

    ~AotLazyConstantInitLockHelper() {
        assert(aot_lazy_constant_init_depth);
        --aot_lazy_constant_init_depth;
        aotLazyConstantInitLock().unlock();
    }

    AotLazyConstantInitLockHelper(const AotLazyConstantInitLockHelper&) = delete;
    AotLazyConstantInitLockHelper& operator=(const AotLazyConstantInitLockHelper&) = delete;
};

//! The fork handler of the lazy constant initialization lock (see QoreForkHandlers.h)
/** The lock is held while compiled initializers run, which can do anything, so fork() does not wait for it
    (QFLM_RESET).  In the child it is initialized again and held again as often as the forking thread held it (an
    initializer can call fork()).  An initializer that another thread was running stays marked as running in the
    child, so a read of its constant there reports the constant as not initialized (\c AOT-PENDING-CONSTANT)
    instead of running it a second time or waiting for it.
*/
class AotLazyConstantInitForkHandler : public QoreForkHandler {
public:
    AotLazyConstantInitForkHandler() : QoreForkHandler(QFLR_AOT_LAZY_CONSTANT, "aot_lazy_constants") {
    }

    void prepare() noexcept override {
    }

    void parent() noexcept override {
    }

    void child() noexcept override {
        QoreRecursiveThreadLock& l = aotLazyConstantInitLock();
        l.reinitAfterFork(&ma_recursive);
        for (unsigned i = 0; i < aot_lazy_constant_init_depth; ++i) {
            l.lock();
        }
    }
};

QoreNeverDestroyed<AotLazyConstantInitForkHandler> aot_lazy_constant_init_fork_handler;
}

void qore_aot_runtime_init_once() {
    // the lock is created when the library is initialized, so that a child process created with fork() does not
    // inherit its creation in progress (see QoreForkHandlers.h)
    (void)aotLazyConstantInitLock();
}

#ifdef DEBUG
int qore_aot_ut_fork_lazy_constant_lock() {
    int rc = 0;
    {
        // another thread runs an initializer
        AotUtLockHolder holder([]() { aotLazyConstantInitLock().lock(); },
            []() { aotLazyConstantInitLock().unlock(); });
        QoreUtForkPipe fpipe;
        pid_t pid = fork();
        if (!pid) {
            // the lock is free: the thread that held it does not exist
            {
                AotLazyConstantInitLockHelper lazy_al;
            }
            fpipe.childExit(0);
        }
        if (pid < 0 || fpipe.waitChild(pid)) {
            rc |= 1;
        }
    }
    {
        // the forking thread runs an initializer that runs a nested one
        std::unique_ptr<AotLazyConstantInitLockHelper> outer(new AotLazyConstantInitLockHelper);
        std::unique_ptr<AotLazyConstantInitLockHelper> inner(new AotLazyConstantInitLockHelper);
        QoreUtForkPipe fpipe;
        pid_t pid = fork();
        if (!pid) {
            int crc = 0;
            auto other_thread_gets_lock = []() -> bool {
                bool got = false;
                std::thread t([&got]() {
                    if (!aotLazyConstantInitLock().trylock()) {
                        got = true;
                        aotLazyConstantInitLock().unlock();
                    }
                });
                t.join();
                return got;
            };
            // the forking thread still holds the lock in the child
            if (other_thread_gets_lock()) {
                crc |= 1;
            }
            inner.reset();
            if (other_thread_gets_lock()) {
                crc |= 2;
            }
            // released as often as it was held, the lock is free
            outer.reset();
            if (!other_thread_gets_lock()) {
                crc |= 4;
            }
            fpipe.childExit(crc);
        }
        int crc = pid > 0 ? fpipe.waitChild(pid) : -1;
        if (crc) {
            rc |= crc < 0 ? 0x80 : (crc << 1);
        }
    }
    return rc;
}
#endif

//! Target Programs visible only while this thread is eagerly initializing their constants
/** Recovery records cannot retain an importing Program because the Program can be destroyed before the
    process-lifetime record. This thread-local overlay lets recursive eager initialization populate both the
    importing Program and the module shadow without adding a dangling Program pointer to the record.
*/
namespace {
struct aotEagerConstantInitPrograms_tag {};
//! not a thread_local object with a destructor, as code run at exit by the static objects can load modules and read AOT
//! code after exit() destroyed the thread-local objects of its thread (qore#8448)
using aotEagerConstantInitPrograms_tls =
    QoreTeardownSafeTls<std::unordered_map<AOTPendingConstantInit*, std::vector<QoreProgram*>>,
        aotEagerConstantInitPrograms_tag>;
//! returns the object of the current thread, which is created when the thread first uses it
DLLLOCAL std::unordered_map<AOTPendingConstantInit*, std::vector<QoreProgram*>>& aotEagerConstantInitPrograms() {
    return aotEagerConstantInitPrograms_tls::get();
}
}

namespace {
//! Owns the execution contexts a script Program's unrun constant initializers retain
/** Recovery records live for the process, because a record is reachable from every copy of the entry it is
    attached to and nothing can say when the last copy is gone.  A module's retained context may live that long
    too: its Program does.  A script Program does not — `qore_aot_script_register()` is a host API that may be
    given a Program the host destroys — and a context is bound to the Program whose objects its slots name, so
    running one after that Program is gone would execute against freed state.

    Binding the context to the Program removes the question: when the Program goes, every record it created is
    neutralized, and a copy of a still-pending entry that outlived it reports the constant as unpopulated
    instead of running dead code.  The record itself stays valid and keeps reporting the load-time failure.
*/
class AotScriptPendingConstantState : public AbstractQoreProgramExternalData {
public:
    void add(AOTPendingConstantInit* rec) {
        records.push_back(rec);
    }

    //! a child Program runs its own AOT load; there is nothing to inherit
    AbstractQoreProgramExternalData* copy(QoreProgram*) const override {
        return nullptr;
    }

    void doDeref() override {
        delete this;
    }

    ~AotScriptPendingConstantState() {
        // taken in the same order as qore_aot_run_pending_constant_init, so a concurrent first-read either
        // finishes before the contexts go or never sees them
        AotLazyConstantInitLockHelper lazy_al;
        {
            AutoLocker al(aotPendingConstantInitLock());
            for (AOTPendingConstantInit* rec : records) {
                rec->fn_ptr = nullptr;
            }
        }
        // the contexts are deleted outside the leaf lock: their destructors release values; a script record's
        // context is only used with the lazy initialization lock held, which this thread holds
        for (AOTPendingConstantInit* rec : records) {
            QoreAOTContext::release(rec->ctx);
            rec->ctx = nullptr;
        }
    }

private:
    std::vector<AOTPendingConstantInit*> records;
};

constexpr const char* kAotScriptPendingConstantKey = "qore_aot_script_pending_constants";
}  // anonymous namespace

//! Hands a script load's retained execution context to the Program that owns the state it runs against
static void aotAdoptScriptPendingConstantContext(QoreProgram* pgm, AOTPendingConstantInit* rec) {
    assert(pgm);
    AbstractQoreProgramExternalData* ext = pgm->getExternalData(kAotScriptPendingConstantKey);
    if (!ext) {
        ext = new AotScriptPendingConstantState;
        pgm->setExternalData(kAotScriptPendingConstantKey, ext);
    }
    static_cast<AotScriptPendingConstantState*>(ext)->add(rec);
}

int qore_aot_run_pending_constant_init(ConstantEntry* ce, ExceptionSink* xsink) {
    // Serialize lazy initialization process-wide: initializers run compiled code that mutates module state, and
    // two threads reading the same pending constant must not run it twice.  The lock is recursive, so an
    // initializer that reads another pending constant initializes it one level deeper on this thread.
    AotLazyConstantInitLockHelper lazy_al;

    // another thread may have populated the constant while this thread waited for the lock
    if (ce->hasValue()) {
        return 1;
    }

    AOTPendingConstantInit* rec = ce->aot_pending_init;
    if (!rec) {
        return 0;
    }

    // The commonest recovery needs no code at all: this Program's entry was created from the module's entry
    // before that entry had a value.  The module's entry is the canonical one, so adopt its value.
    {
        ConstantEntry* target_ce = nullptr;
        ConstantEntry* shadow_ce = nullptr;
        aotFindInitConstantEntries(rec->desc, rec->pgm, rec->shadow_pgm, target_ce, shadow_ce);
        ConstantEntry* source_ce = (shadow_ce && shadow_ce != ce && shadow_ce->hasValue()) ? shadow_ce
            : ((target_ce && target_ce != ce && target_ce->hasValue()) ? target_ce : nullptr);
        if (source_ce) {
            ExceptionSink adopt_xsink;
            ce->setRuntimeValue(source_ce->getReferencedValue(), &adopt_xsink);
            ce->materializeRuntimeRefs(&adopt_xsink);
            if (adopt_xsink.isException()) {
                xsink->assimilate(adopt_xsink);
                return -1;
            }
            {
                AutoLocker al(aotPendingConstantInitLock());
                ce->aot_pending_init = nullptr;
            }
            if (aotInitTraceEnabled()) {
                fprintf(stderr, "[aot-init] adopted constant value module=%s ns=%s item=%s\n",
                    rec->mod_name.c_str(), rec->desc.ns_path.c_str(), rec->desc.item_name.c_str());
            }
            return 1;
        }
    }

    if (!rec->fn_ptr || !rec->ctx) {
        return 0;
    }
    if (rec->running) {
        // a genuine cycle: the initializer being run reads the constant it initializes
        return 0;
    }
    rec->running = true;
    struct RunningGuard {
        AOTPendingConstantInit* rec;
        ~RunningGuard() {
            rec->running = false;
        }
    } running_guard{rec};

    if (aotInitTraceEnabled()) {
        fprintf(stderr, "[aot-init] lazy constant init module=%s ns=%s item=%s\n",
            rec->mod_name.c_str(), rec->desc.ns_path.c_str(), rec->desc.item_name.c_str());
    }

    // A script record names no Program (see AOTPendingConstantInit::pgm): the initializer runs in the Program that the
    // script was loaded into, also if a child Program that inherited the constant reads it first
    auto* eager_programs = aotEagerConstantInitPrograms_tls::getIfExists();
    QoreProgram* eager_init_pgm = nullptr;
    if (eager_programs) {
        auto eager_pgm = eager_programs->find(rec);
        if (eager_pgm != eager_programs->end() && !eager_pgm->second.empty()) {
            eager_init_pgm = eager_pgm->second.back();
        }
    }
    bool eager_init = eager_init_pgm != nullptr;
    ConstantInitProgramHelper declaring_pgm(xsink);
    if (!eager_init && !rec->pgm && declaring_pgm.enter(*ce, true)) {
        return -1;
    }
    QoreProgram* init_pgm = eager_init ? eager_init_pgm : (rec->pgm ? rec->pgm : ::getProgram());
    if (!init_pgm) {
        return 0;
    }

    ExceptionSink init_xsink;
    QoreValue result;
    {
        std::unique_ptr<ProgramThreadCountContextHelper> program_ctx;
        if (!eager_init && rec->pgm) {
            program_ctx.reset(new ProgramThreadCountContextHelper(&init_xsink, rec->pgm, false));
        }
        if (init_xsink) {
            xsink->assimilate(init_xsink);
            return -1;
        }
        // Initializers can load further modules; mark this thread as being inside a module load so the
        // module-lock-ordering debug net sees the same state it sees during module-load initialization.
        QoreModuleLoadLockHelper aot_init_al;
        // the constant of a module is the module's state, also when the code that reads it first runs its
        // initializer: what the initializer creates is not lent (qore#7870); a script's constant is its own Program's
        std::optional<QoreModuleStateInitMarker> module_state;
        if (rec->pgm) {
            module_state.emplace();
        }

        std::unique_ptr<ProgramThreadCountContextHelper> shadow_ctx;
        std::unique_ptr<ProgramCallContextHelper> shadow_call_ctx;
        if (rec->shadow_pgm && rec->shadow_pgm != init_pgm) {
            shadow_ctx.reset(new ProgramThreadCountContextHelper(&init_xsink, rec->shadow_pgm, true));
            if (init_xsink.isException()) {
                init_xsink.clear();
                shadow_ctx.reset();
            } else {
                shadow_call_ctx.reset(new ProgramCallContextHelper(rec->shadow_pgm));
            }
        }
        std::unique_ptr<QoreParseClassHelper> parse_ctx;
        if (rec->desc.target_type == AOTCompiledInitFunc::CLASS_CONSTANT) {
            QoreProgram* class_pgm = shadow_ctx && rec->shadow_pgm ? rec->shadow_pgm : init_pgm;
            const qore_ns_private* found_ns = nullptr;
            const QoreClass* qc = qore_root_ns_private::runtimeFindClassByPath(
                *qore_program_private::get(*class_pgm)->RootNS, rec->desc.ns_path.c_str(), found_ns);
            if (!qc && class_pgm != init_pgm) {
                qc = qore_root_ns_private::runtimeFindClassByPath(
                    *qore_program_private::get(*init_pgm)->RootNS, rec->desc.ns_path.c_str(), found_ns);
            }
            if (qc) {
                parse_ctx.reset(new QoreParseClassHelper(const_cast<QoreClass*>(qc)));
            }
        } else {
            QoreProgram* ns_pgm = shadow_ctx && rec->shadow_pgm ? rec->shadow_pgm : init_pgm;
            qore_ns_private* ns = findNamespaceByPath(
                qore_ns_private::get(*qore_program_private::get(*ns_pgm)->RootNS), rec->desc.ns_path);
            if (!ns && ns_pgm != init_pgm) {
                ns = findNamespaceByPath(
                    qore_ns_private::get(*qore_program_private::get(*init_pgm)->RootNS), rec->desc.ns_path);
            }
            if (ns) {
                parse_ctx.reset(new QoreParseClassHelper(nullptr, ns));
            }
        }
        // the private access of the class that declares the constant, and none outside a class, also for the reads that
        // take the class from the RuntimeConfig, as in ConstantEntry::parseCommitRuntimeInit()
        ClassOnlySubstitutionHelper class_helper(parse_ctx ? runtime_get_class() : nullptr);

        const char* old_name = set_module_context_name(rec->mod_name.empty() ? nullptr : rec->mod_name.c_str());
        const char* old_path = set_module_context_path(rec->mod_path.empty() ? nullptr : rec->mod_path.c_str());
        uint64_t raw_result = 0;
        // a constant initialized when it is first read runs with the parse options of the code that it belongs to
        // (the module's own Program, or the script's), not with those of the code that reads it (qore#6189)
        LoadTimeParseOptionsHelper lazy_poh((rec->shadow_pgm ? rec->shadow_pgm : init_pgm)->getParseOptions());
        try {
            raw_result = rec->fn_ptr(rec->ctx, &init_xsink);
        } catch (const QoreJITException&) {
            raw_result = 0;
        } catch (const std::bad_alloc&) {
            // native frames were left without their cleanup: the process ends (qore#7466)
            qore_native_allocation_failure();
        }
        if (!init_xsink) {
            aotConvertConstantInitResult(rec->desc, raw_result, init_pgm, rec->shadow_pgm, &init_xsink);
        }
        set_module_context_path(old_path);
        set_module_context_name(old_name);
        memcpy(&result, &raw_result, sizeof(uint64_t));
    }

    if (init_xsink.isException()) {
        result.discard(nullptr);
        // report the original module-load failure as well when this run failed the same way, so the cause is not
        // replaced by a downstream symptom
        xsink->assimilate(init_xsink);
        return -1;
    }

    std::vector<ConstantEntry*> initialized;
    ExceptionSink store_xsink;
    // Store into the entry being read first: the reader can hold a constant of a Program the record does not
    // name (the same AOT module imported into several Programs each get their own entry).
    if (!ce->hasValue() || ce->aot_shell_pending) {
        ce->setRuntimeValue(result.refSelf(), &store_xsink);
        if (ce->hasValue()) {
            initialized.push_back(ce);
        }
    }
    // then the module's own entry, so compiled module code resolving against the shadow Program sees it too; a
    // script record names no Program, and the entry read above is the only one there is
    if (init_pgm || rec->shadow_pgm) {
        aotStoreConstantInitResult(rec->desc, result, init_pgm, rec->shadow_pgm, rec->write_shadow,
            rec->mod_name.c_str(), [&initialized](ConstantEntry* entry) { initialized.push_back(entry); },
            store_xsink);
    }
    result.discard(&store_xsink);
    for (ConstantEntry* entry : initialized) {
        entry->materializeRuntimeRefs(&store_xsink);
    }
    if (store_xsink.isException()) {
        xsink->assimilate(store_xsink);
        return -1;
    }
    if (initialized.empty()) {
        return 0;
    }
    AutoLocker al(aotPendingConstantInitLock());
    rec->load_err.clear();
    rec->load_desc.clear();
    for (ConstantEntry* entry : initialized) {
        entry->aot_pending_init = nullptr;
    }
    return 1;
}

std::string qore_aot_get_pending_constant_error(ConstantEntry* ce) {
    AutoLocker al(aotPendingConstantInitLock());
    AOTPendingConstantInit* rec = ce->aot_pending_init;
    if (!rec || rec->load_err.empty()) {
        return std::string();
    }
    return rec->load_err + ": " + rec->load_desc;
}

//! Execute collected init functions and store results in target constants/static vars
/** Called after AOT function registration to initialize constants and static vars
    whose values come from lowered init expressions (delayed_eval constants, object
    constructors, runtime-dependent expressions like now()).

    Init functions are executed in serialization order, which matches the order
    the parser originally processed them — this ensures dependencies between
    constants are satisfied.
*/
static int executeInitFunctions(
        QoreProgram* pgm,
        const std::vector<AOTInitFuncExecInfo>& exec_infos,
        const std::vector<AOTInitFuncDescriptor>& descriptors,
        const char* mod_name,
        QoreProgram* shadow_pgm,
        const char* mod_path,
        bool write_shadow,
        ExceptionSink* failure_sink,
        bool script_load,
        bool* module_init_failed) {
    if (exec_infos.empty() || descriptors.empty()) {
        return 0;
    }
    assert(pgm);
    if (!pgm) {
        return -1;
    }

    ExceptionSink context_xsink;
    // ends the call before any initializer ran: reports the exception and frees the contexts, which this function owns
    auto not_started = [&]() -> int {
        std::unordered_set<QoreAOTContext*> deleted;
        for (auto& info : exec_infos) {
            if (deleted.insert(info.ctx).second) {
                QoreAOTContext::release(info.ctx);
            }
        }
        if (failure_sink) {
            failure_sink->assimilate(context_xsink);
        } else {
            context_xsink.handleExceptions();
        }
        return -1;
    };
    ProgramThreadCountContextHelper program_ctx(&context_xsink, pgm, false);
    if (context_xsink) {
        return not_started();
    }

    // the init closures of the modules of an executable or a script run as those of a loaded module do: a load that has
    // to fail does so before any of them starts (a module's own load has called prepare() before)
    if (script_load && QoreModuleInitCallerLimitsHelper::prepare(context_xsink)) {
        return not_started();
    }

    // AOT init functions can load further modules and can run generated code
    // that mutates module/static state. Keep this phase reentrant but serialized
    // across threads, matching the effective source-module initialization model.
    QoreModuleLoadLockHelper aot_init_al;

    if (aotInitTraceEnabled()) {
        fprintf(stderr, "[aot-init] execute module=%s pgm=%p shadow=%p exec_infos=%zu descriptors=%zu path=%s\n",
            mod_name ? mod_name : "<none>", (void*)pgm, (void*)shadow_pgm,
            exec_infos.size(), descriptors.size(), mod_path ? mod_path : "<none>");
    }

    // Build name → exec info map
    std::unordered_map<std::string, const AOTInitFuncExecInfo*> exec_map;
    for (auto& info : exec_infos) {
        exec_map[info.name] = &info;
    }

    struct ModuleInitNamePathContextHelper {
        const char* old_name;
        const char* old_path;

        ModuleInitNamePathContextHelper(const char* name, const char* path)
                : old_name(set_module_context_name(name)),
                  old_path(set_module_context_path(path)) {
        }

        ~ModuleInitNamePathContextHelper() {
            set_module_context_path(old_path);
            set_module_context_name(old_name);
        }
    };

    qore_program_private* pp = qore_program_private::get(*pgm);
    qore_ns_private* root_ns = qore_ns_private::get(*pp->RootNS);
    // Shadow program (usually the module's own program): when init functions
    // are built against the module's namespace tree, subsequent init functions
    // read cross-constant references through the MODULE program's
    // ConstantEntry. We mirror each init result into the shadow program as
    // well as the target program so later init functions see populated values.
    qore_program_private* shadow_pp = shadow_pgm ? qore_program_private::get(*shadow_pgm) : nullptr;
    qore_ns_private* shadow_root_ns = shadow_pp ? qore_ns_private::get(*shadow_pp->RootNS) : nullptr;
    auto find_class = [](qore_program_private* class_pp, const std::string& class_path) -> QoreClass* {
        if (!class_pp) {
            return nullptr;
        }
        const qore_ns_private* found_ns = nullptr;
        const QoreClass* qc = qore_root_ns_private::runtimeFindClassByPath(
            *class_pp->RootNS, class_path.c_str(), found_ns);
        return const_cast<QoreClass*>(qc);
    };
    auto make_parse_context = [&](const AOTInitFuncDescriptor& desc,
            bool prefer_shadow) -> std::unique_ptr<QoreParseClassHelper> {
        switch (desc.target_type) {
            case AOTCompiledInitFunc::CLASS_CONSTANT:
            case AOTCompiledInitFunc::STATIC_VAR: {
                QoreClass* qc = prefer_shadow ? find_class(shadow_pp, desc.ns_path) : nullptr;
                if (!qc) {
                    qc = find_class(pp, desc.ns_path);
                }
                if (!qc && !prefer_shadow) {
                    qc = find_class(shadow_pp, desc.ns_path);
                }
                return qc ? std::make_unique<QoreParseClassHelper>(qc) : nullptr;
            }

            case AOTCompiledInitFunc::NS_CONSTANT:
            case AOTCompiledInitFunc::GLOBAL_VAR:
            case AOTCompiledInitFunc::GLOBAL_VAR_CONSTRUCT:
            case AOTCompiledInitFunc::MODULE_INIT: {
                qore_ns_private* ns = (prefer_shadow && shadow_root_ns)
                    ? findNamespaceByPath(shadow_root_ns, desc.ns_path) : nullptr;
                if (!ns) {
                    ns = findNamespaceByPath(root_ns, desc.ns_path);
                }
                if (!ns && !prefer_shadow && shadow_root_ns) {
                    ns = findNamespaceByPath(shadow_root_ns, desc.ns_path);
                }
                return ns ? std::make_unique<QoreParseClassHelper>(nullptr, ns) : nullptr;
            }

            case AOTCompiledInitFunc::OUTLINED_HELPER:
            case AOTCompiledInitFunc::MODULE_DEL:
                return nullptr;
        }
        return nullptr;
    };

    //! finds the variable of a STATIC_VAR initializer in the target and in the shadow Program: a non-public class only
    //! lives in the module's Program
    auto find_static_vars = [&](const AOTInitFuncDescriptor& desc) -> std::pair<QoreVarInfo*, QoreVarInfo*> {
        auto find = [&](qore_program_private* class_pp) -> QoreVarInfo* {
            QoreClass* qc = find_class(class_pp, desc.ns_path);
            return qc ? qore_class_private::get(*qc)->vars.find(desc.item_name.c_str()) : nullptr;
        };
        return {find(pp), find(shadow_pp)};
    };
    // a static variable whose initialization failed has no value: a read raises the error (see
    // QoreVarInfo::setAotInitError()).  The module's own variable is only changed by the pass that initializes it
    auto set_static_var_error = [&](const AOTInitFuncDescriptor& desc, const std::string& err,
            const std::string& text) {
        auto [target_vi, shadow_vi] = find_static_vars(desc);
        if (target_vi && !target_vi->eval_init) {
            target_vi->setAotInitError(err, text);
        }
        if (write_shadow && shadow_vi && shadow_vi != target_vi && !shadow_vi->eval_init) {
            shadow_vi->setAotInitError(err, text);
        }
    };

    // A thread can have td->current_pgm without td->tlpd (a binary module's initialization, before any entry; a
    // switch of the current Program to one where the thread has no data yet, which does not create it: qore#6537).
    // Init functions that construct objects need td->tlpd for
    // thread_try_instantiate_lvar() (for example SelfInstantiatorHelper in initMembers), so keep the bridge.
    thread_ensure_local_program_data();

    // only the debug log reads it
    [[maybe_unused]] int executed = 0;
    int failed = 0;

    // Execute in two passes so the module init closure (MODULE_INIT) runs
    // AFTER all constant/static-var inits complete. The closure body may
    // reference constants whose values come from regular init funcs (e.g.
    // DataProvider.qm's init closure references AutoType from Qore::Reflection
    // and assigns to AbstractDataProviderType::anyDataType).
    // Fix-point retry: AOT constant init order is compile-time declaration order,
    // which does not always match dependency order.  A later-declared constant
    // can be referenced by an earlier-declared one (e.g. DataProvider's
    // AbstractDataProviderTypeMap references QoreUnsignedByteDataType which
    // itself depends on QoreIntDataTypeBase::SupportedOptions declared later).
    // Inits that throw AOT-PENDING-CONSTANT are retried in subsequent rounds;
    // we stop when a round executes zero descriptors (no forward progress), or
    // after a small cap to avoid pathological loops.
    std::vector<bool> desc_done(descriptors.size(), false);
    std::vector<std::string> last_error(descriptors.size());
    std::vector<std::string> last_desc(descriptors.size());
    std::vector<bool> last_error_pending(descriptors.size(), false);
    // Attach constant recovery records before executing any initializer. Generated init code reads constants
    // through RuntimeConstantRefNode, so a forward dependency can now run recursively on first read instead of
    // raising AOT-PENDING-CONSTANT and forcing another complete fixpoint round. The contexts stay owned by
    // exec_infos during eager execution; only an initializer left pending at the end transfers ownership.
    std::vector<AOTPendingConstantInit*> active_constant_inits(descriptors.size(), nullptr);
    struct EagerConstantInitProgramGuard {
        std::vector<AOTPendingConstantInit*>& records;
        QoreProgram* pgm;
        //! removes the records of the eager init; makes no map of the thread (it must not throw)
        ~EagerConstantInitProgramGuard() {
            auto* eager_programs = aotEagerConstantInitPrograms_tls::getIfExists();
            if (!eager_programs) {
                return;
            }
            for (AOTPendingConstantInit* rec : records) {
                if (!rec) {
                    continue;
                }
                auto i = eager_programs->find(rec);
                if (i != eager_programs->end() && !i->second.empty() && i->second.back() == pgm) {
                    i->second.pop_back();
                    if (i->second.empty()) {
                        eager_programs->erase(i);
                    }
                }
            }
        }
    } eager_pgm_guard{active_constant_inits, pgm};
    for (size_t di = 0; di < descriptors.size(); ++di) {
        if (di && !(di % 100) && qore_check_cancel(failure_sink,
                "AOT initializer dependency registration")) {
            std::unordered_set<QoreAOTContext*> deleted;
            for (size_t ci = 0; ci < active_constant_inits.size(); ++ci) {
                AOTPendingConstantInit* rec = active_constant_inits[ci];
                auto ei = exec_map.find(descriptors[ci].name);
                if (rec && ei != exec_map.end() && rec->ctx == ei->second->ctx && !rec->owns_ctx) {
                    rec->ctx = nullptr;
                    rec->fn_ptr = nullptr;
                    rec->owns_ctx = true;
                }
            }
            for (auto& info : exec_infos) {
                if (deleted.insert(info.ctx).second) {
                    QoreAOTContext::release(info.ctx);
                }
            }
            return -1;
        }
        const AOTInitFuncDescriptor& desc = descriptors[di];
        if (desc.target_type != AOTCompiledInitFunc::NS_CONSTANT
                && desc.target_type != AOTCompiledInitFunc::CLASS_CONSTANT) {
            continue;
        }
        auto rec = std::make_unique<AOTPendingConstantInit>();
        rec->desc = desc;
        rec->pgm = shadow_pgm;
        rec->shadow_pgm = shadow_pgm;
        rec->write_shadow = write_shadow;
        rec->mod_name = mod_name ? mod_name : "";
        rec->mod_path = mod_path ? mod_path : "";
        auto ei = exec_map.find(desc.name);
        if (ei != exec_map.end() && ei->second->fn_ptr && ei->second->ctx) {
            rec->ctx = ei->second->ctx;
            rec->fn_ptr = ei->second->fn_ptr;
            rec->owns_ctx = false;
        }
        active_constant_inits[di] = aotRegisterPendingConstantInit(std::move(rec), pgm);
        if (active_constant_inits[di]) {
            aotEagerConstantInitPrograms()[active_constant_inits[di]].push_back(pgm);
        }
    }
    std::vector<ConstantEntry*> initialized_constants;
    auto remember_initialized_constant = [&initialized_constants](ConstantEntry* ce) {
        if (ce) {
            initialized_constants.push_back(ce);
        }
    };
    // returns false if memory was missing for a value, which is an error of the load (a safeguard: no known module
    // reaches it, as the compiler converts the values before it writes them)
    auto materialize_initialized_constants = [&initialized_constants, failure_sink]() -> bool {
        ExceptionSink mxs;
        for (ConstantEntry* ce : initialized_constants) {
            if (!ce) {
                continue;
            }
            ce->materializeRuntimeRefs(&mxs);
            if (mxs) {
                if (qore_list_private::isAllocationError(&mxs)) {
                    if (failure_sink && !*failure_sink) {
                        failure_sink->assimilate(mxs);
                    } else {
                        mxs.clear();
                    }
                    return false;
                }
                mxs.clear();
            }
        }
        return true;
    };
    bool pass0_aborted = false;
    //! the initializer whose error ended pass 0, so that those after it have not run
    size_t aborted_di = descriptors.size();
    for (int pass = 0; pass < 2; ++pass) {
    const bool run_module_init = (pass == 1);
    // Do not run MODULE_INIT closures if pass 0 left any non-deferred constant/var initializer unresolved
    // or was aborted by cancellation, interrupt, or stack limit: running MODULE_INIT against unpopulated
    // constants would fail with AOT-PENDING-CONSTANT and permanently mark the module as init_failed (qore#9747).
    if (run_module_init) {
        if (pass0_aborted) {
            break;
        }
        bool pass0_unresolved = false;
        for (size_t di = 0; di < descriptors.size(); ++di) {
            if (!desc_done[di] && descriptors[di].target_type != AOTCompiledInitFunc::MODULE_INIT) {
                const bool test_deferred = aotDeferConstantInitTestHook()
                    && (descriptors[di].target_type == AOTCompiledInitFunc::NS_CONSTANT
                        || descriptors[di].target_type == AOTCompiledInitFunc::CLASS_CONSTANT);
                if (!test_deferred) {
                    pass0_unresolved = true;
                    break;
                }
            }
        }
        if (pass0_unresolved) {
            break;
        }
    }
    // Between pass 0 (STATIC_VAR / NS_CONSTANT / CLASS_CONSTANT) and pass 1
    // (MODULE_INIT closures), force evalInit() on every static var that the
    // STATIC_VAR pass didn't touch. AOT deserialization leaves vars without
    // an init expression at eval_init=false; the first user-script read would
    // otherwise call init() and silently wipe whatever the MODULE_INIT closure
    // wrote into the slot (object writes to *Thing static vars vanish, but
    // simple types initialised in pass 0 work fine because eval_init=true).
    if (run_module_init) {
        ExceptionSink local_xs;
        preInitStaticVarsInNamespace(root_ns, &local_xs);
        local_xs.clear();
    }
    const int max_rounds = run_module_init ? 1 : 32;
    for (int round = 0; round < max_rounds; ++round) {
    int this_round_executed = 0;
    // Execute in descriptor order (matches compilation/parser order)
    for (size_t di = 0; di < descriptors.size(); ++di) {
        if (desc_done[di]) {
            continue;
        }
        const AOTInitFuncDescriptor& desc = descriptors[di];
        // the module's del closure runs when the module is unloaded (see qore_aot_module_delete())
        if (desc.target_type == AOTCompiledInitFunc::MODULE_DEL) {
            desc_done[di] = true;
            continue;
        }
        bool is_module_init = (desc.target_type == AOTCompiledInitFunc::MODULE_INIT);
        if (is_module_init != run_module_init) {
            continue;
        }
        // A source module's init closure runs once when the module is registered globally, not once for every
        // Program that imports it.  The first AOT initialization pass owns the shared shadow population and is
        // therefore the equivalent global execution.  Later imports still initialize program-local constants and
        // variables in pass 0, but must not repeat module-registration or other external side effects in pass 1.
        if (is_module_init && !write_shadow) {
            desc_done[di] = true;
            continue;
        }
        if ((desc.target_type == AOTCompiledInitFunc::NS_CONSTANT
                || desc.target_type == AOTCompiledInitFunc::CLASS_CONSTANT)
                && !aotInitDescriptorNeedsExecution(desc, pgm, shadow_pgm, write_shadow)) {
            desc_done[di] = true;
            ++executed;
            ++this_round_executed;
            continue;
        }
        // another initializer can have read the variable already, which ran its initializer (see
        // QoreVarInfo::evalInit()): it runs once, as from source
        if (desc.target_type == AOTCompiledInitFunc::STATIC_VAR
                && !aotInitDescriptorNeedsExecution(desc, pgm, shadow_pgm, write_shadow)) {
            desc_done[di] = true;
            last_error[di].clear();
            last_desc[di].clear();
            last_error_pending[di] = false;
            ++executed;
            ++this_round_executed;
            continue;
        }
        if (aotInitTraceEnabled()) {
            fprintf(stderr, "[aot-init] descriptor module=%s pass=%d round=%d name=%s target=%d ns=%s item=%s\n",
                mod_name ? mod_name : "<none>", pass, round, desc.name.c_str(),
                (int)desc.target_type, desc.ns_path.c_str(), desc.item_name.c_str());
        }
        // Test hook: module load almost always satisfies constant initialization order, which leaves the
        // first-read path unreachable from a test.  With this set, no constant is initialized at load, so every
        // read must go through the deferred initializer and produce exactly the same values.
        if (aotDeferConstantInitTestHook() && !run_module_init
                && (desc.target_type == AOTCompiledInitFunc::NS_CONSTANT
                    || desc.target_type == AOTCompiledInitFunc::CLASS_CONSTANT)) {
            continue;
        }
        auto it = exec_map.find(desc.name);
        if (it == exec_map.end()) {
            if (aotInitTraceEnabled()) {
                fprintf(stderr, "[aot-init] missing exec info module=%s name=%s\n",
                    mod_name ? mod_name : "<none>", desc.name.c_str());
            }
            desc_done[di] = true;
            continue;
        }

        const AOTInitFuncExecInfo* info = it->second;

        if (desc.target_type == AOTCompiledInitFunc::GLOBAL_VAR
                || desc.target_type == AOTCompiledInitFunc::GLOBAL_VAR_CONSTRUCT) {
            qore_ns_private* target_ns = findNamespaceByPath(root_ns, desc.ns_path);
            Var* target_var = target_ns
                ? target_ns->var_list.runtimeFindVar(desc.item_name.c_str()) : nullptr;
            Var* shadow_var = nullptr;
            if (shadow_root_ns) {
                qore_ns_private* shadow_ns = findNamespaceByPath(shadow_root_ns, desc.ns_path);
                shadow_var = shadow_ns
                    ? shadow_ns->var_list.runtimeFindVar(desc.item_name.c_str()) : nullptr;
            }
            bool same_storage = target_var && shadow_var
                && target_var->parseGetVar() == shadow_var->parseGetVar();
            bool target_done = !target_var || target_var->isAOTInitDone();
            bool shadow_done = !write_shadow || !shadow_var || same_storage
                || shadow_var->isAOTInitDone();
            if ((target_var || shadow_var) && target_done && shadow_done) {
                desc_done[di] = true;
                ++executed;
                ++this_round_executed;
                continue;
            }
        }

        // Call the init function
        if (!run_module_init && qore_check_cancel(failure_sink, "AOT module initialization")) {
            pass0_aborted = true;
            break;
        }
        qore_module_load_mark_user_code_ran();
        printd(5, "AOT init: calling '%s' fn_ptr=%p ctx=%p\n",
            desc.name.c_str(), (void*)info->fn_ptr, (void*)info->ctx);
        ExceptionSink xsink;
        uint64_t raw_result = 0;
        {
            // the compiled body sets the thread's runtime location as it runs and leaves it there (the caller of
            // AOT code restores it, see QoreNativeCallStackLocation): restore the loader's location, or native code
            // that runs Qore code next (QoreProgram::runClass(), for one) reports it as the caller's location
            QoreRuntimeLocationRestoreHelper loc_restore;
            // Switch current_pgm to the shadow program (the module's own program)
            // during the init call so that reflection APIs (e.g. TypedHash::forName)
            // resolve types in the module's pgm — whose parse is complete — rather
            // than in tpgm, which may still be parsing_in_progress when the module
            // was loaded via %requires inside a user-program parse. Without the
            // switch, a TypedHash constructed inside the init would be bound to
            // tpgm; a subsequent getMembers() call would then attach to tpgm via
            // QoreExternalProgramContextHelper and trip the parse-in-progress
            // rejection in incThreadCount().
            // Source mode avoids the issue because parseCommit clears
            // parsing_in_progress BEFORE ConstantEntry::parseCommitRuntimeInit
            // evaluates the init expression; AOT evaluates later (during module
            // ns_init) with tpgm's parse still in progress.
            std::unique_ptr<ProgramThreadCountContextHelper> init_ctx_helper;
            std::unique_ptr<ProgramCallContextHelper> init_call_ctx_helper;
            if (shadow_pgm && shadow_pgm != pgm) {
                init_ctx_helper.reset(new ProgramThreadCountContextHelper(&xsink, shadow_pgm, true));
                if (xsink.isException()) {
                    xsink.clear();
                    init_ctx_helper.reset();
                } else {
                    // Keep caller-visible lookups consistent with the
                    // shadow execution program for generated init code.
                    init_call_ctx_helper.reset(new ProgramCallContextHelper(shadow_pgm));
                }
            }
            std::unique_ptr<QoreParseClassHelper> parse_ctx_helper = make_parse_context(desc, init_ctx_helper != nullptr);
            // the initializer of a constant has the private access of the class that declares it, and none outside a
            // class, also for the reads that take the class from the RuntimeConfig, as in
            // ConstantEntry::parseCommitRuntimeInit(); not that of the code that loads the module
            std::optional<ClassOnlySubstitutionHelper> class_helper;
            if (desc.target_type == AOTCompiledInitFunc::NS_CONSTANT
                    || desc.target_type == AOTCompiledInitFunc::CLASS_CONSTANT) {
                class_helper.emplace(parse_ctx_helper ? runtime_get_class() : nullptr);
            }
            const char* init_mod_name = is_module_init && !desc.ns_path.empty()
                ? desc.ns_path.c_str() : mod_name;
            const char* init_mod_path = is_module_init && !desc.item_name.empty()
                ? desc.item_name.c_str() : mod_path;
            ModuleInitNamePathContextHelper module_ctx(init_mod_name, init_mod_path);
            if (is_module_init) {
                // The compiled closure body expects its body locals to be
                // pre-instantiated on the thread's lvstack (mimicking evalTiered's
                // contract with regular functions). Manually instantiate each
                // body local before the call and uninstantiate after.
                // The closure-bound ones are not instantiated: the compiled body instantiates and releases them
                // itself (qore_rt_pop_closure_var_aot()), as for a function that evalTiered calls.  All or none: if
                // one cannot be instantiated, MEMORY-ALLOCATION-ERROR is raised and the closure does not run
                // (qore#8470).
                const auto& body_locals = info->ctx->runtime_body_locals;
                // C++ EH prototype: AOT init functions go through the same EH path
                // as regular AOT functions when QORE_AOT_EH=1, so they may throw
                // QoreJITException out of the function body. Catch here at the
                // C++<->AOT boundary; xsink is already populated at the raise site.
                // raw_result stays 0 (NOTHING bits) which is what the check-based
                // path would have written too.
                if (qore_instantiate_local_list<QoreLocalListSkip::NullOrClosureUse>(body_locals, &xsink)) {
                    {
                        // the loading Program does not run the init closure on its own behalf: it runs with the
                        // module's options, not with the restrictions of the code that loads the module
                        QoreModuleLifecycleBarrierHelper lifecycle_barrier;
                        // nor do its cancellation, interrupts and limits reach the closure (qore#10144)
                        QoreModuleInitCallerLimitsHelper caller_limits(!QMM.isTenantChosenModule(mod_name));
                        QoreProgram* init_pgm = getProgram();
                        LoadTimeParseOptionsHelper lifecycle_po(init_pgm ? init_pgm->getParseOptions()
                            : runtime_get_parse_options());
                        try {
                            raw_result = qore_aot_call_body(info->fn_ptr, info->ctx, &xsink);
                        } catch (const QoreJITException&) {
                            raw_result = 0;
                        } catch (const std::bad_alloc&) {
                            // native frames were left without their cleanup: the process ends (qore#7466)
                            qore_native_allocation_failure();
                        }
                        // the destructors of the closure's variables are a part of the initialization as well
                        for (size_t k = body_locals.size(); k; --k) {
                            LocalVar* lv = body_locals[k - 1];
                            if (lv && !lv->closureUse()) {
                                lv->uninstantiate(&xsink);
                            }
                        }
                    }
                }
            } else {
                // an initializer that reads or assigns its own variable uses its current value, as from source: the
                // access does not run the initializer again
                std::optional<StaticVarInitScope> target_scope;
                std::optional<StaticVarInitScope> shadow_scope;
                if (desc.target_type == AOTCompiledInitFunc::STATIC_VAR) {
                    auto [target_vi, shadow_vi] = find_static_vars(desc);
                    if (target_vi) {
                        target_scope.emplace(target_vi);
                    }
                    if (shadow_vi && shadow_vi != target_vi) {
                        shadow_scope.emplace(shadow_vi);
                    }
                }
                try {
                    raw_result = qore_aot_call_body(info->fn_ptr, info->ctx, &xsink);
                } catch (const QoreJITException&) {
                    raw_result = 0;
                } catch (const std::bad_alloc&) {
                    // native frames were left without their cleanup: the process ends (qore#7466)
                    qore_native_allocation_failure();
                }
                if (!xsink && (desc.target_type == AOTCompiledInitFunc::NS_CONSTANT
                        || desc.target_type == AOTCompiledInitFunc::CLASS_CONSTANT)) {
                    aotConvertConstantInitResult(desc, raw_result, pgm, shadow_pgm, &xsink);
                }
            }
        }  // end shadow-context scope (init_ctx_helper destroyed here)
        printd(5, "AOT init: '%s' returned raw=%llu\n", desc.name.c_str(), (unsigned long long)raw_result);

        if (xsink.isException()) {
            QoreValue err_val = xsink.getExceptionErr();
            QoreValue desc_val = xsink.getExceptionDesc();
            QoreStringValueHelper err_str(err_val);
            QoreStringValueHelper desc_str(desc_val);
            const bool is_pending = qore_is_deferred_runtime_init_exception(&xsink);
            const char* err_cstr = err_val.getType() == NT_STRING ? err_str->c_str() : "?";
            const char* desc_cstr = desc_val.getType() == NT_STRING ? desc_str->c_str() : "?";
            last_error[di] = err_cstr;
            last_desc[di] = desc_cstr;
            last_error_pending[di] = is_pending;
            if (aotInitTraceEnabled()) {
                fprintf(stderr, "[aot-init] call exception module=%s name=%s err=%s desc=%s pending=%d\n",
                    mod_name ? mod_name : "<none>", desc.name.c_str(),
                    err_cstr, desc_cstr, static_cast<int>(is_pending));
            }
            printd(5, "AOT init: '%s' raised exception: %s: %s%s\n",
                desc.name.c_str(), err_cstr, desc_cstr,
                is_pending ? " (will retry)" : "");
            if (run_module_init && desc.target_type == AOTCompiledInitFunc::MODULE_INIT && !is_pending
                && module_init_failed) {
                // the module's init closure raised an exception: the module's initialization failed and is not run
                // again (qore#6217)
                *module_init_failed = true;
            }
            if (failure_sink && !*failure_sink && run_module_init) {
                // the whole exception, with its location and call stack (qore#6217)
                failure_sink->assimilate(xsink);
            }
            xsink.clear();
            if (!run_module_init) {
                // Stop immediately on cancellation, interrupt, or stack-limit exhaustion rather than retrying
                // or running subsequent initializers (qore#9747). Compare owned last_error[di] (err_cstr was
                // freed by xsink.clear() above).
                if (last_error[di] == "THREAD-CANCELLED" || last_error[di] == "PROGRAM-INTERRUPTED"
                        || last_error[di] == "STACK-LIMIT-EXCEEDED"
                        || last_error[di] == QORE_PARSE_STACK_ERR) {
                    pass0_aborted = true;
                    aborted_di = di;
                    break;
                }
                if (desc.target_type == AOTCompiledInitFunc::STATIC_VAR) {
                    set_static_var_error(desc, last_error[di], last_desc[di]);
                }
                // Leave pass-0 init descriptors retryable until the fixpoint
                // settles.  A lazy static-var read can turn a not-yet-ready
                // dependency into a normal type/overload error by yielding
                // NOTHING, so retry all pass-0 exceptions and report the last
                // one if the descriptor never succeeds.
                continue;
            }
            desc_done[di] = true;
            ++failed;
            continue;
        }

        // Mark completed before store so failed stores still advance.
        desc_done[di] = true;
        last_error[di].clear();
        last_desc[di].clear();
        last_error_pending[di] = false;
        ++this_round_executed;

        // Convert raw result to QoreValue
        QoreValue result;
        memcpy(&result, &raw_result, sizeof(uint64_t));

        auto record_store_error = [&]() {
            QoreValue err_val = xsink.getExceptionErr();
            QoreValue desc_val = xsink.getExceptionDesc();
            QoreStringValueHelper err_str(err_val);
            QoreStringValueHelper desc_str(desc_val);
            last_error[di] = err_val.getType() == NT_STRING ? err_str->c_str() : "?";
            last_desc[di] = desc_val.getType() == NT_STRING ? desc_str->c_str() : "?";
            last_error_pending[di] = qore_is_deferred_runtime_init_exception(&xsink);
        };

        // Store the result in the target constant or static var
        switch (desc.target_type) {
            case AOTCompiledInitFunc::NS_CONSTANT:
            case AOTCompiledInitFunc::CLASS_CONSTANT: {
                // Store into the target and the shadow (module) ConstantEntry.  Either or both may be non-null:
                // a constant declared with an init expression that was merged into the target program is
                // findable there, while a constant only the module program holds (a non-public class constant,
                // for example) must still be populated in the shadow so compiled module code reading it through
                // a runtime constant reference sees the value.
                if (aotStoreConstantInitResult(desc, result, pgm, shadow_pgm, write_shadow, mod_name,
                        remember_initialized_constant, xsink)) {
                    result.discard(&xsink);
                    ++failed;
                    break;
                }
                if (xsink) {
                    // not stored: it stays pending, and its first read tries again and raises the error
                    record_store_error();
                    xsink.clear();
                    result.discard(&xsink);
                    desc_done[di] = false;
                    --this_round_executed;
                    break;
                }
                result.discard(&xsink);
                ++executed;
                printd(2, "AOT init: initialized constant '%s::%s' type=%s\n",
                    desc.ns_path.c_str(), desc.item_name.c_str(), result.getTypeName());
                break;
            }

            case AOTCompiledInitFunc::STATIC_VAR: {
                // plain variables: a lambda below captures them
                std::pair<QoreVarInfo*, QoreVarInfo*> static_vars = find_static_vars(desc);
                QoreVarInfo* target_vi = static_vars.first;
                QoreVarInfo* shadow_vi = static_vars.second;
                if (!target_vi && !shadow_vi) {
                    printd(0, "AOT init: static var '%s::%s' not found in target or shadow\n",
                        desc.ns_path.c_str(), desc.item_name.c_str());
                    result.discard(&xsink);
                    ++failed;
                    break;
                }
                auto has_concrete_static_value = [&xsink](QoreVarInfo* vi) -> bool {
                    if (!vi || !vi->eval_init) {
                        return false;
                    }
                    QoreValue current = vi->getRuntimeReferencedValue();
                    bool concrete = !current.needsEval();
                    current.discard(&xsink);
                    return concrete;
                };
                bool target_has_concrete_value = has_concrete_static_value(target_vi);
                bool shadow_has_concrete_value = has_concrete_static_value(shadow_vi);
                // The target program may have copied the static var from the
                // module program with an already-initialized value.  Clean up
                // the old value before re-assigning so assignInit finds a
                // clean QoreLValue (avoids assert in debug builds / leak in
                // release builds). refSelf() on result each time because
                // assignInit takes ownership.
                // assignInitFiltered() applies the declared type's input conversion like
                // QoreVarInfo::evalInit() does for interpreted initializers
                auto store_static_value = [&desc, &result, &xsink](QoreVarInfo* vi) -> int {
                    vi->val.removeValue(true).discard(&xsink);
                    int rc = vi->assignInitFiltered(desc.item_name.c_str(), result.refSelf(), &xsink);
                    // a variable whose initialization failed has no value; marking it initialized would make a
                    // later lazy read return NOTHING as if it had been evaluated
                    if (!rc) {
                        vi->eval_init = true;
                    }
                    return rc;
                };
                printd(2, "AOT init: initializing static var '%s::%s' type=%s\n",
                    desc.ns_path.c_str(), desc.item_name.c_str(), result.getTypeName());
                int store_rc = 0;
                if (target_vi && !target_has_concrete_value) {
                    store_rc = store_static_value(target_vi);
                }
                // The shadow module program is shared by all imports of this
                // AOT module.  Initialize it once, but do not reset live
                // module static state when the same module is imported into a
                // transient dependency program.
                if (!store_rc && write_shadow && shadow_vi && shadow_vi != target_vi && !shadow_has_concrete_value) {
                    store_rc = store_static_value(shadow_vi);
                }
                result.discard(&xsink);
                if (store_rc) {
                    // not stored: it stays pending like a constant whose value is refused, as an initializer that
                    // is not ready yet can have given NOTHING; if no round stores it, the load fails with the error
                    assert(xsink);
                    record_store_error();
                    xsink.clear();
                    set_static_var_error(desc, last_error[di], last_desc[di]);
                    desc_done[di] = false;
                    --this_round_executed;
                    break;
                }
                ++executed;
                break;
            }

            case AOTCompiledInitFunc::GLOBAL_VAR: {
                qore_ns_private* target_ns = findNamespaceByPath(root_ns, desc.ns_path);
                Var* target_var = target_ns
                    ? target_ns->var_list.runtimeFindVar(desc.item_name.c_str()) : nullptr;
                Var* shadow_var = nullptr;
                if (shadow_root_ns) {
                    qore_ns_private* shadow_ns = findNamespaceByPath(shadow_root_ns, desc.ns_path);
                    shadow_var = shadow_ns
                        ? shadow_ns->var_list.runtimeFindVar(desc.item_name.c_str()) : nullptr;
                }
                if (!target_var && !shadow_var) {
                    printd(0, "AOT init: global variable '%s::%s' not found in target or shadow\n",
                        desc.ns_path.c_str(), desc.item_name.c_str());
                    result.discard(&xsink);
                    ++failed;
                    break;
                }

                auto assign_global = [&xsink, &result](Var* var) {
                    if (!var || var->isAOTInitDone()) {
                        return;
                    }
                    // a store whose check records reference elements is made again after they have been bound with
                    // no lvalue lock held (qore#7391)
                    qore_store_with_bind_retry_lazy(&xsink, false, [&]() -> QoreValue { return result.refSelf(); },
                        [var](LValueHelper& lvh) -> int {
                            return var->getLValue(lvh, false);
                        },
                        [var, &xsink](LValueHelper& lvh, QoreValue v) -> int {
                            if (lvh.assign(v, "<AOT global variable initializer>")) {
                                return -1;
                            }
                            if (!xsink) {
                                var->setAOTInitDone();
                            }
                            return 0;
                        });
                };

                assign_global(target_var);
                if (!xsink && write_shadow && shadow_var
                        && (!target_var
                            || target_var->parseGetVar() != shadow_var->parseGetVar())) {
                    assign_global(shadow_var);
                }
                if (xsink) {
                    // not stored: it stays pending like a constant or static variable whose value is refused, as an
                    // initializer that is not ready yet can have given NOTHING; if no round stores it, the load fails
                    // with the error
                    record_store_error();
                    xsink.clear();
                    result.discard(&xsink);
                    desc_done[di] = false;
                    --this_round_executed;
                    break;
                }
                result.discard(&xsink);
                if (xsink) {
                    ++failed;
                } else {
                    ++executed;
                    printd(2, "AOT init: initialized global variable '%s::%s'\n",
                        desc.ns_path.c_str(), desc.item_name.c_str());
                }
                break;
            }

            case AOTCompiledInitFunc::GLOBAL_VAR_CONSTRUCT: {
                qore_ns_private* target_ns = findNamespaceByPath(root_ns, desc.ns_path);
                Var* target_var = target_ns
                    ? target_ns->var_list.runtimeFindVar(desc.item_name.c_str()) : nullptr;
                Var* shadow_var = nullptr;
                if (shadow_root_ns) {
                    qore_ns_private* shadow_ns = findNamespaceByPath(shadow_root_ns, desc.ns_path);
                    shadow_var = shadow_ns
                        ? shadow_ns->var_list.runtimeFindVar(desc.item_name.c_str()) : nullptr;
                }
                if (!target_var && !shadow_var) {
                    printd(0, "AOT init: constructed global variable '%s::%s' not found\n",
                        desc.ns_path.c_str(), desc.item_name.c_str());
                    result.discard(&xsink);
                    ++failed;
                    break;
                }

                if (target_var) {
                    target_var->setAOTInitDone();
                }
                if (write_shadow && shadow_var && (!target_var
                        || target_var->parseGetVar() != shadow_var->parseGetVar())) {
                    // a store whose check records reference elements is made again after they have been bound with
                    // no lvalue lock held (qore#7391)
                    qore_store_with_bind_retry_lazy(&xsink, false, [&]() -> QoreValue { return result.refSelf(); },
                        [shadow_var](LValueHelper& lvh) -> int {
                            return shadow_var->getLValue(lvh, false);
                        },
                        [shadow_var, &xsink](LValueHelper& lvh, QoreValue v) -> int {
                            if (lvh.assign(v, "<AOT global variable constructor initializer>")) {
                                return -1;
                            }
                            if (!xsink) {
                                shadow_var->setAOTInitDone();
                            }
                            return 0;
                        });
                }
                result.discard(&xsink);
                if (xsink) {
                    ++failed;
                } else {
                    ++executed;
                    printd(2, "AOT init: constructed global variable '%s::%s'\n",
                        desc.ns_path.c_str(), desc.item_name.c_str());
                }
                break;
            }

            case AOTCompiledInitFunc::MODULE_INIT: {
                // Module init closures run for side effects only — discard the
                // return value. The compiled body already mutated program state
                // (e.g. assigned static members, called registerFactory, etc.).
                result.discard(&xsink);
                ++executed;
                printd(2, "AOT init: executed module init closure for '%s'\n",
                    desc.ns_path.c_str());
                break;
            }

            case AOTCompiledInitFunc::MODULE_DEL: {
                // never reached: a del closure is skipped above and run when the module is unloaded
                result.discard(&xsink);
                break;
            }

            case AOTCompiledInitFunc::OUTLINED_HELPER: {
                // Outlined helpers are LLVM-lowered and linked into the module
                // but called BY their outer init function — not run at module
                // load.  Reaching this arm means we mis-dispatched (the helper
                // somehow landed in exec_infos).  Skip silently; the outer will
                // drive it.
                result.discard(&xsink);
                printd(5, "AOT init: skipped outlined helper '%s' (called by outer)\n",
                    desc.name.c_str());
                break;
            }
        }
    }
    if (!run_module_init) {
        if (!materialize_initialized_constants()) {
            // all initializers have run, so that no other place counts this failure; the module is initialized again,
            // with its init closure, at the next load
            ++failed;
            pass0_aborted = true;
        }
    }
    // If no descriptor advanced this round, a real dep cycle or unresolvable
    // pending constant exists; stop retrying — the next round would do the
    // same work.  Deferred pending-constant descriptors left as !desc_done
    // surface as the user-visible failure.
    if (pass0_aborted || this_round_executed == 0) {
        break;
    }
    }  // end round loop
    }  // end two-pass loop

    // Any pass-0 descriptors still !desc_done after all rounds remained
    // stuck on pending-constant deps.  Count them as failures so the
    // caller's tally reflects real problems rather than silently passing.
    // Prefer reporting the first non-pending root-cause exception over a downstream AOT-PENDING-CONSTANT
    // (qore#9747).
    std::unordered_set<const QoreAOTContext*> deferred_contexts;
    size_t first_non_pending_di = descriptors.size();
    size_t first_any_err_di = descriptors.size();
    size_t first_no_err_di = descriptors.size();
    for (size_t di = 0; di < descriptors.size(); ++di) {
        if (!desc_done[di] && descriptors[di].target_type != AOTCompiledInitFunc::MODULE_INIT) {
            const bool test_deferred = aotDeferConstantInitTestHook()
                && (descriptors[di].target_type == AOTCompiledInitFunc::NS_CONSTANT
                    || descriptors[di].target_type == AOTCompiledInitFunc::CLASS_CONSTANT);
            if (test_deferred) {
                // deferred on purpose by the test hook, not a failure
                continue;
            }
            if (descriptors[di].target_type == AOTCompiledInitFunc::STATIC_VAR) {
                // also when a cancellation ended the initializer, or the pass before it was run
                if (last_error[di].empty()) {
                    set_static_var_error(descriptors[di], "AOT-INIT-ERROR", "the initializer of static variable '"
                        + descriptors[di].ns_path + "::" + descriptors[di].item_name + "' has not been run");
                } else {
                    set_static_var_error(descriptors[di], last_error[di], last_desc[di]);
                }
            }
            if (!last_error[di].empty()) {
                printd(0, "AOT init: '%s' remained unresolved after %d rounds; last exception: %s: %s%s\n",
                    descriptors[di].name.c_str(), 32, last_error[di].c_str(), last_desc[di].c_str(),
                    last_error_pending[di] ? " (pending)" : "");
                // An unfinished dependency can yield NOTHING during a retry. Once retries are exhausted,
                // fail the script at startup even if it never reads the constant (qore#10189).  The interpreter fails
                // a script whose static or global variable cannot be initialized, and so does this load.  A global
                // variable has no second chance, as a read of it does not run its initializer: any error counts.
                // A static variable keeps its initializer, so one that waits for a symbol runs at its first read
                const bool global_var = descriptors[di].target_type == AOTCompiledInitFunc::GLOBAL_VAR
                    || descriptors[di].target_type == AOTCompiledInitFunc::GLOBAL_VAR_CONSTRUCT;
                if (script_load && failure_sink && !*failure_sink && (global_var || (!last_error_pending[di]
                        && (last_error[di] == "CONSTANT-INITIALIZER-ERROR"
                            || descriptors[di].target_type == AOTCompiledInitFunc::STATIC_VAR)))) {
                    failure_sink->raiseException(last_error[di].c_str(), "%s", last_desc[di].c_str());
                }
                if (first_any_err_di == descriptors.size()) {
                    first_any_err_di = di;
                }
                if (!last_error_pending[di] && first_non_pending_di == descriptors.size()) {
                    first_non_pending_di = di;
                }
            } else {
                printd(0, "AOT init: '%s' remained pending after %d rounds\n",
                    descriptors[di].name.c_str(), 32);
                // the initializer of a static or global variable has not been run: the program does not start without
                // its value, as from source.  The error is that of the initializer that ended the pass, if one did
                if (script_load && failure_sink && !*failure_sink
                        && (descriptors[di].target_type == AOTCompiledInitFunc::GLOBAL_VAR
                            || descriptors[di].target_type == AOTCompiledInitFunc::GLOBAL_VAR_CONSTRUCT
                            || descriptors[di].target_type == AOTCompiledInitFunc::STATIC_VAR)) {
                    if (aborted_di < descriptors.size()) {
                        failure_sink->raiseException(last_error[aborted_di].c_str(), "%s",
                            last_desc[aborted_di].c_str());
                    } else {
                        failure_sink->raiseException("AOT-INIT-ERROR", "the initializer of variable '%s::%s' has not "
                            "been run", descriptors[di].ns_path.c_str(), descriptors[di].item_name.c_str());
                    }
                }
                if (first_no_err_di == descriptors.size()) {
                    first_no_err_di = di;
                }
            }
            ++failed;
        }
    }
    if (failure_sink && !*failure_sink && !script_load) {
        size_t report_di = first_non_pending_di < descriptors.size() ? first_non_pending_di : first_any_err_di;
        if (report_di < descriptors.size()) {
            failure_sink->raiseException(last_error[report_di].c_str(), "%s", last_desc[report_di].c_str());
        } else if (first_no_err_di < descriptors.size()) {
            failure_sink->raiseException("AOT-INIT-ERROR",
                "AOT initializer '%s' remained pending after %d rounds",
                descriptors[first_no_err_di].name.c_str(), 32);
        }
    }

    // Finalize the recovery records attached before eager execution. Two things can leave a constant an
    // unpopulated shell that no later load repairs: an initializer this pass could not run at all, and an entry
    // this Program created from the module's entry before that entry held a value.  Both used to be permanent —
    // every read of the constant raised AOT-PENDING-CONSTANT for the life of the process.  With the record, the
    // first read adopts the module's value or runs the initializer.
    //
    // A script load gets a record too.  It used to get none, on the grounds that the record outlives this call
    // while a script Program need not: but that argument only rules out naming the Program in the record, and a
    // script record does not name one (see AOTPendingConstantInit::pgm) — the first read already runs in the
    // Program that owns the entry.  Skipping registration instead made every ordering the load-time fix-point
    // could not satisfy permanent in a compiled executable, where the whole program is one script batch: the
    // constant raised AOT-PENDING-CONSTANT on every read for the life of the process, and only a rebuild that
    // happened to order the initializers differently cured it.
    //
    // This is finalization and is deliberately not cancellable: it hands ownership of retained execution
    // contexts to their records, and the loop below frees exactly the contexts no record took.
    for (size_t di = 0; di < descriptors.size(); ++di) {
        const AOTInitFuncDescriptor& desc = descriptors[di];
        if (desc.target_type != AOTCompiledInitFunc::NS_CONSTANT
                && desc.target_type != AOTCompiledInitFunc::CLASS_CONSTANT) {
            continue;
        }
        auto it = exec_map.find(desc.name);
        AOTPendingConstantInit* rec = active_constant_inits[di];
        if (!rec) {
            continue;
        }
        if (desc_done[di]) {
            if (rec->needs_recovery_cleanup.load(std::memory_order_acquire)) {
                ConstantEntry* target_ce = nullptr;
                ConstantEntry* shadow_ce = nullptr;
                aotFindInitConstantEntries(desc, pgm, shadow_pgm, target_ce, shadow_ce);
                QoreAOTContext* stale_ctx = nullptr;
                {
                    // Release any execution context retained from an earlier failed attempt now that the constant
                    // has a value, taking the same lock order as ~AotScriptPendingConstantState (qore#9747).
                    AotLazyConstantInitLockHelper lazy_al;
                    AutoLocker al(aotPendingConstantInitLock());
                    rec->load_err.clear();
                    rec->load_desc.clear();
                    if (target_ce && target_ce->hasValue() && !target_ce->aot_shell_pending) {
                        target_ce->aot_pending_init = nullptr;
                    }
                    if (shadow_ce && shadow_ce->hasValue() && !shadow_ce->aot_shell_pending) {
                        shadow_ce->aot_pending_init = nullptr;
                        if (rec->owns_ctx && rec->ctx && !rec->running
                                && (it == exec_map.end() || rec->ctx != it->second->ctx)) {
                            stale_ctx = rec->ctx;
                            rec->ctx = nullptr;
                            rec->fn_ptr = nullptr;
                        }
                    }
                    rec->needs_recovery_cleanup.store(false, std::memory_order_release);
                }
                QoreAOTContext::release(stale_ctx);
            }
        } else {
            AutoLocker al(aotPendingConstantInitLock());
            rec->load_err = last_error[di];
            rec->load_desc = last_desc[di];
            rec->needs_recovery_cleanup.store(true, std::memory_order_release);
        }
        // Only an initializer that did not run is kept executable; keeping every context alive would retain
        // the compiled context of every constant of every loaded module for nothing.
        bool retained_ctx = false;
        if (!desc_done[di] && it != exec_map.end() && rec->ctx == it->second->ctx
                && rec->fn_ptr && deferred_contexts.find(rec->ctx) == deferred_contexts.end()) {
            rec->owns_ctx = true;
            deferred_contexts.insert(it->second->ctx);
            retained_ctx = true;
        } else if (it != exec_map.end() && rec->ctx == it->second->ctx && !rec->owns_ctx) {
            rec->ctx = nullptr;
            rec->fn_ptr = nullptr;
            rec->owns_ctx = true;
        }
        // A retained context of a script load is bound to this Program, which owns the locals that its slots name, so
        // its teardown must neutralize the record rather than leave it able to run against freed state.  The record
        // of a module pass that does not populate the shared shadow is given up with the importing Program too: its
        // locals belong to the module's Program, but only this import needs it.
        if (retained_ctx && (!shadow_pgm || !write_shadow)) {
            aotAdoptScriptPendingConstantContext(pgm, rec);
        }
    }

    // The context of the module's del closure is built in the module's own Program by the pass that populates the
    // shadow (see AotModuleState::del_ctx), so only that pass keeps it; the context of any other import is freed
    // with the others, as the closure runs only once, when the module is unloaded (#6015).  A compiled script holds
    // the closures of the local modules that it embeds in its Program, which runs them when it is cleared.
    if (write_shadow && (shadow_pgm || script_load)) {
        for (size_t di = 0; di < descriptors.size(); ++di) {
            if (descriptors[di].target_type != AOTCompiledInitFunc::MODULE_DEL) {
                continue;
            }
            auto it = exec_map.find(descriptors[di].name);
            if (it == exec_map.end() || !it->second->ctx || !it->second->fn_ptr) {
                continue;
            }
            if (script_load) {
                // a script: the Program that the closure was built for owns it and runs it when it is cleared
                struct ScriptDel : public AOTScriptDelClosure {
                    QoreProgram* pgm;
                    std::string name;
                    std::string path;
                    QoreAOTContextHolder ctx;
                    AotFunctionPtr fn;

                    ScriptDel(QoreProgram* pgm, const std::string& name, const std::string& path,
                            QoreAOTContext* ctx, AotFunctionPtr fn) : pgm(pgm), name(name), path(path), ctx(ctx),
                            fn(fn) {
                    }

                    void run() override {
                        runAOTModuleDelClosure(name, path, pgm, ctx.release(), fn, true);
                    }
                };
                qore_program_private::get(*pgm)->aot_script_dels.push_back(std::make_unique<ScriptDel>(pgm,
                    descriptors[di].ns_path, descriptors[di].item_name, it->second->ctx, it->second->fn_ptr));
                deferred_contexts.insert(it->second->ctx);
            } else if (shadow_pgm && mod_name) {
                AutoLocker aot_state_al(get_aot_module_state_lock());
                auto sit = aot_module_map.find(mod_name);
                if (sit != aot_module_map.end() && !sit->second.del_ctx) {
                    sit->second.del_ctx.reset(it->second->ctx);
                    sit->second.del_fn = it->second->fn_ptr;
                    deferred_contexts.insert(it->second->ctx);
                }
            }
        }
    }

    for (auto& info : exec_infos) {
        // contexts retained for lazy initialization are owned by their AOTPendingConstantInit record
        if (deferred_contexts.find(info.ctx) == deferred_contexts.end()) {
            QoreAOTContext::release(info.ctx);
        }
    }

    printd(5, "AOT module '%s': executed %d/%d init functions (%d failed)\n",
        mod_name, executed, (int)exec_infos.size(), failed);
    return failed;
}

namespace {
//! The metadata of an AOT module that registered its fast entries
struct QoreAOTModuleMetadataRef {
    const uint8_t* metadata = nullptr;
    int32_t metadata_len = 0;
};

//! The registry of the native fast entries of the loaded AOT modules (qore#6035)
/** A function-local static, so that a module loaded while the library initializes finds it constructed; its lock is a
    leaf lock (no other lock is taken while it is held) with a fork handler.
*/
struct QoreAOTFastEntryRegistry {
    QoreRWLock lock;
    QoreForkRWLock fork_handler{lock, QFLR_LEAF, "aot_fast_entry_registry"};
    std::unordered_map<std::string, QoreAOTModuleMetadataRef> modules;
    std::unordered_map<AotFunctionPtr, const QoreAOTFastEntry*> entries;

    static QoreAOTFastEntryRegistry& get() {
        // never destroyed: code run by static destructors and atexit handlers can still use it (qore#8424)
        static QoreAOTFastEntryRegistry& registry = *new QoreAOTFastEntryRegistry;
        return registry;
    }
};

//! A registration made by the init of a module whose load has not completed
struct QoreAOTPendingFastEntries {
    std::string mod_name;
    const uint8_t* metadata;
    int32_t metadata_len;
    const QoreAOTFastEntry* entries;
    int32_t num_entries;
};

//! The registrations of the modules whose loads this thread is making, innermost last
/** A module is initialized in the thread that loads it, and a module that it requires is loaded and committed
    while it is initialized, so the registrations of the loads in progress form a stack; see
    QoreAOTPendingFastEntriesHelper.
*/
struct aot_pending_fast_entries_tag {};
//! not a thread_local object with a destructor, as code run at exit by the static objects can load modules and read AOT
//! code after exit() destroyed the thread-local objects of its thread (qore#8448)
using aot_pending_fast_entries_tls = QoreTeardownSafeTls<std::vector<QoreAOTPendingFastEntries>,
    aot_pending_fast_entries_tag>;
//! returns the object of the current thread, which is created when the thread first uses it
DLLLOCAL std::vector<QoreAOTPendingFastEntries>& aot_pending_fast_entries() {
    return aot_pending_fast_entries_tls::get();
}
}

extern "C" DLLEXPORT void qore_aot_register_module_fast_entries_v1(const char* mod_name, const uint8_t* metadata,
        int32_t metadata_len, const QoreAOTFastEntry* entries, int32_t num_entries) {
    // published when the module's load completes: an image whose load fails is unloaded without its delete function
    aot_pending_fast_entries().push_back(QoreAOTPendingFastEntries{mod_name ? mod_name : "", metadata, metadata_len,
        entries, num_entries});
}

extern "C" DLLEXPORT void qore_aot_unregister_module_fast_entries_v1(const char* mod_name,
        const QoreAOTFastEntry* entries, int32_t num_entries) {
    QoreAOTFastEntryRegistry& reg = QoreAOTFastEntryRegistry::get();
    QoreAutoRWWriteLocker al(reg.lock);
    if (mod_name) {
        // a loaded module's name is unique; without its metadata, a module compiled later calls its functions
        // through the runtime path
        reg.modules.erase(mod_name);
    }
    for (int32_t i = 0; i < num_entries; ++i) {
        auto it = reg.entries.find(entries[i].fn);
        // only this module's own entry is removed: the native code of another image cannot have the same address
        if (it != reg.entries.end() && it->second == &entries[i]) {
            reg.entries.erase(it);
        }
    }
}

size_t qore_aot_pending_fast_entries_mark() {
    std::vector<QoreAOTPendingFastEntries>* pending = aot_pending_fast_entries_tls::getIfExists();
    return pending ? pending->size() : 0;
}

void qore_aot_commit_pending_fast_entries(size_t mark) {
    std::vector<QoreAOTPendingFastEntries>* pending_entries = aot_pending_fast_entries_tls::getIfExists();
    assert(mark <= (pending_entries ? pending_entries->size() : 0));
    if (!pending_entries || mark == pending_entries->size()) {
        return;
    }
    {
        QoreAOTFastEntryRegistry& reg = QoreAOTFastEntryRegistry::get();
        QoreAutoRWWriteLocker al(reg.lock);
        for (size_t p = mark; p < pending_entries->size(); ++p) {
            const QoreAOTPendingFastEntries& pending = (*pending_entries)[p];
            if (!pending.mod_name.empty() && pending.metadata && pending.metadata_len > 0) {
                reg.modules[pending.mod_name] = QoreAOTModuleMetadataRef{pending.metadata, pending.metadata_len};
            }
            for (int32_t i = 0; i < pending.num_entries; ++i) {
                const QoreAOTFastEntry& e = pending.entries[i];
                if (e.fn && e.fast_fn && e.fast_symbol && *e.fast_symbol) {
                    reg.entries[e.fn] = &e;
                }
            }
        }
    }
    pending_entries->resize(mark);
}

void qore_aot_discard_pending_fast_entries(size_t mark) {
    std::vector<QoreAOTPendingFastEntries>* pending_entries = aot_pending_fast_entries_tls::getIfExists();
    assert(mark <= (pending_entries ? pending_entries->size() : 0));
    if (pending_entries) {
        pending_entries->resize(mark);
    }
}

namespace {
//! The registry of the call-reference entries of the loaded AOT images (qore#5578)
/** Created by the first use, so that an image loaded before the library's other static objects are constructed (an
    executable linked statically with it, whose constructor functions can run first) finds it constructed; its lock is
    a leaf lock (no other lock is taken while it is held) with a fork handler.  Entries are keyed by the standard
    native entry of their function, whose address is unique while its image is loaded; an image unregisters its
    entries before it is unloaded, so a later image at the same addresses does not find them.
*/
struct QoreAOTCallRefRegistry {
    QoreRWLock lock;
    QoreForkRWLock fork_handler{lock, QFLR_LEAF, "aot_callref_entry_registry"};
    std::unordered_map<AotFunctionPtr, const QoreAOTCallRefEntry*> entries;
    //! incremented by every registration; starts at 1, so that 0 means "never looked up" for a variant
    std::atomic<uint32_t> generation{1};

    //! never destroyed: the destructor functions of the images, which unregister their entries, can run after the
    //! static objects of the library are destroyed at exit
    static QoreAOTCallRefRegistry& get() {
        static QoreAOTCallRefRegistry* registry = new QoreAOTCallRefRegistry;
        return *registry;
    }
};

//! starts the next generation of the registrations: a variant whose lookup found nothing looks again; 0 means "never
//! looked up" and is skipped when the count wraps
void qore_aot_callref_next_generation(QoreAOTCallRefRegistry& reg) noexcept {
    if (reg.generation.fetch_add(1, std::memory_order_acq_rel) + 1 == 0) {
        reg.generation.fetch_add(1, std::memory_order_acq_rel);
    }
}

//! returns true if the entry is well formed: a function, an entry and parameter and return kinds that exist, and
//! captured values (of a closure) of native kinds only
bool qore_aot_callref_entry_valid(const QoreAOTCallRefEntry& e) {
    const unsigned nslots = static_cast<unsigned>(e.nparams) + e.ncaptures;
    if (!e.fn || !e.cref_fn || nslots > QORE_AOT_CALLREF_MAX_PARAMS || e.ncaptures > QORE_AOT_CALLREF_MAX_CAPTURES
            || (e.ncaptures && !e.capture_names)) {
        return false;
    }
    for (unsigned i = 0; i < e.ncaptures; ++i) {
        if (!e.capture_names[i]) {
            return false;
        }
    }
    for (unsigned i = 0; i < nslots; ++i) {
        if (e.kinds[i] > static_cast<uint8_t>(BatchCalleeParamKind::NativeBool)
                || (i >= e.nparams && e.kinds[i] == static_cast<uint8_t>(BatchCalleeParamKind::Boxed))) {
            return false;
        }
    }
    // the kinds are given twice: in the signature code too
    return e.sig_code == qore_aot_callref_sig_code(e.retKind(), e.kinds, nslots)
        && (nslots == QORE_AOT_CALLREF_MAX_PARAMS || !(e.sig_code >> (2 + 2 * nslots)));
}
}

// the layout of the records that qcc generates (emitAOTCallRefEntries(): {ptr, ptr, i32, i8, [15 x i8], i8, ptr}) and
// that qore_aot_register_callref_entries_v2() reads; a change needs registration functions of a new version
static_assert(sizeof(QoreAOTCallRefEntry) == 48 && offsetof(QoreAOTCallRefEntry, sig_code) == 16
    && offsetof(QoreAOTCallRefEntry, nparams) == 20 && offsetof(QoreAOTCallRefEntry, kinds) == 21
    && offsetof(QoreAOTCallRefEntry, ncaptures) == 36 && offsetof(QoreAOTCallRefEntry, capture_names) == 40
    && QORE_AOT_CALLREF_MAX_PARAMS == 15, "the layout of the call-reference entries of registration version 2");

extern "C" DLLEXPORT void qore_aot_register_callref_entries_v1(const void*, int32_t) {
    // the 40-byte records of an image of qcc of qore#5578 A1b, which Qore refuses once the image's constructor
    // functions have run: never read with the layout of QoreAOTCallRefEntry, and nothing is registered
}

extern "C" DLLEXPORT void qore_aot_unregister_callref_entries_v1(const void*, int32_t) {
    // qore_aot_register_callref_entries_v1() registered nothing
}

extern "C" DLLEXPORT void qore_aot_register_callref_entries_v2(const QoreAOTCallRefEntry* entries,
        int32_t num_entries) {
    if (!entries || num_entries <= 0) {
        return;
    }
    // called by a constructor function of the image: nothing may escape (an entry that cannot be registered is not
    // used, and its calls take the generic call path)
    QoreAOTCallRefRegistry* registry = nullptr;
    try {
        registry = &QoreAOTCallRefRegistry::get();
        QoreAOTCallRefRegistry& reg = *registry;
        QoreAutoRWWriteLocker al(reg.lock);
        for (int32_t i = 0; i < num_entries; ++i) {
            const QoreAOTCallRefEntry& e = entries[i];
            if (qore_aot_callref_entry_valid(e)) {
                reg.entries[e.fn] = &e;
            }
        }
        qore_aot_callref_next_generation(reg);
    } catch (...) {
        // the entries registered before the failure are found by the next lookups
        if (registry) {
            qore_aot_callref_next_generation(*registry);
        }
    }
}

extern "C" DLLEXPORT void qore_aot_unregister_callref_entries_v2(const QoreAOTCallRefEntry* entries,
        int32_t num_entries) {
    if (!entries || num_entries <= 0) {
        return;
    }
    // called by a destructor function of the image: nothing may escape
    //
    // Only the rows of the registry are removed: a variant that has published one of these entries
    // (UserVariantBase::aot_callref_entry, which is never cleared) keeps pointing into the image's table, and the
    // call-reference helpers read it (QoreAOTCallRefEntry::fn and cref_fn) as they read the variant's native entry
    // (cached_aot_fn) of the same image.  This relies on the invariant that an AOT image is never unmapped while
    // code can run: Qore's binary module loader never dlcloses a loaded module, even on reinjection or shutdown
    // (see getAOTMetadataStorage() and ~QoreBuiltinModule()), and an executable's own image lives as long as the
    // process, so the destructor functions run only at process exit.  A loader that unmaps images must clear the
    // published entries of the variants of the image first.
    try {
        QoreAOTCallRefRegistry& reg = QoreAOTCallRefRegistry::get();
        QoreAutoRWWriteLocker al(reg.lock);
        for (int32_t i = 0; i < num_entries; ++i) {
            auto it = reg.entries.find(entries[i].fn);
            // only this image's own entry is removed
            if (it != reg.entries.end() && it->second == &entries[i]) {
                reg.entries.erase(it);
            }
        }
    } catch (...) {
    }
}

const QoreAOTCallRefEntry* qore_aot_find_callref_entry(AotFunctionPtr fn, uint32_t& generation) {
    QoreAOTCallRefRegistry& reg = QoreAOTCallRefRegistry::get();
    QoreAutoRWReadLocker al(reg.lock);
    // read under the lock, so that a registration made after it increments it again
    generation = reg.generation.load(std::memory_order_acquire);
    auto it = reg.entries.find(fn);
    return it == reg.entries.end() ? nullptr : it->second;
}

uint32_t qore_aot_callref_registration_generation() {
    return QoreAOTCallRefRegistry::get().generation.load(std::memory_order_acquire);
}

const void* qore_aot_find_cross_module_fast_entry(AotFunctionPtr fn, const char* fast_symbol) {
    if (!fn || !fast_symbol) {
        return nullptr;
    }
    QoreAOTFastEntryRegistry& reg = QoreAOTFastEntryRegistry::get();
    QoreAutoRWReadLocker al(reg.lock);
    auto it = reg.entries.find(fn);
    if (it == reg.entries.end() || strcmp(it->second->fast_symbol, fast_symbol)) {
        return nullptr;
    }
    return it->second->fast_fn;
}

bool qore_aot_get_module_metadata(const char* mod_name, const uint8_t*& metadata, int32_t& metadata_len) {
    if (!mod_name) {
        return false;
    }
    QoreAOTFastEntryRegistry& reg = QoreAOTFastEntryRegistry::get();
    QoreAutoRWReadLocker al(reg.lock);
    auto it = reg.modules.find(mod_name);
    if (it == reg.modules.end()) {
        return false;
    }
    metadata = it->second.metadata;
    metadata_len = it->second.metadata_len;
    return true;
}

//! C ABI entry point for AOT modules (v3 - full 128-bit parse options)
extern "C" DLLEXPORT QoreStringNode* qore_aot_module_init_v3(
    const uint8_t* metadata, int metadata_len,
    const char* label,
    int64_t parse_options_lo, int64_t parse_options_hi,
    const char* mod_name,
    const QoreAOTFunc* functions, int num_functions
) {
    std::string runtime_module_path = std::move(aot_module_init_context_path());
    aot_module_init_context_path().clear();
    const char* module_context_path = runtime_module_path.empty() ? label : runtime_module_path.c_str();
    // the messages of the initialization are built for the code that loads the module: they name files without their
    // directories for code restricted from external information (qore#7507)
    QoreRestrictedMessageScopeHelper msg_scope(qore_caller_no_external_info(aot_module_init_loader_pgm));
    std::string module_context_desc = (module_context_path && *module_context_path)
        ? qore_msg_path(module_context_path) : std::string("<unknown module path>");
    if (label && *label && (!module_context_path || strcmp(label, module_context_path))) {
        module_context_desc += "; source label: ";
        module_context_desc += qore_msg_path(label);
    }

    // Phase 1.5 load-time profiling (temporary): QORE_AOT_LOAD_TRACE=1
    // emits per-phase wall-clock timing so we can see where module
    // load spends its budget — expectation is near-instant
    // deserialize + register, with any 5-second blocks indicating
    // AST fallback re-parse of the embedded source.
    static constinit QoreEnvFlag _aot_trace_env("QORE_AOT_LOAD_TRACE");
    const bool _aot_trace = _aot_trace_env.get();
    struct timespec _aot_t_start;
    struct timespec _aot_t_prev;
    if (_aot_trace) {
        clock_gettime(CLOCK_MONOTONIC, &_aot_t_start);
        _aot_t_prev = _aot_t_start;
    }
#define AOT_TRACE(LABEL) do { \
    if (_aot_trace) { \
        struct timespec _n; clock_gettime(CLOCK_MONOTONIC, &_n); \
        double _d = (_n.tv_sec - _aot_t_prev.tv_sec)*1e3 \
                  + (_n.tv_nsec - _aot_t_prev.tv_nsec)/1e6; \
        double _t = (_n.tv_sec - _aot_t_start.tv_sec)*1e3 \
                  + (_n.tv_nsec - _aot_t_start.tv_nsec)/1e6; \
        fprintf(stderr, "[aot-load] %-40s +%7.1f ms  (total %7.1f ms)\n", \
            LABEL, _d, _t); \
        _aot_t_prev = _n; \
    } \
} while (0)
    AOT_TRACE("entry");
    printd(5, "AOT v3 ENTRY '%s': num_functions=%d functions=%p\n",
        mod_name, num_functions, (const void*)functions);
    // Construct full 128-bit parse options from lo+hi components
    QoreParseOptions parse_options(parse_options_lo, parse_options_hi);

    // an error of a previous initialization in this thread that was not raised is forgotten
    aot_module_init_error() = QoreAOTModuleInitError();

    // the module is loaded in the stack of the code that loads it, as a source module is parsed in it, and loads its
    // dependencies in turn: the load stops while the parse stack reserve remains (issue #6047; see
    // QoreModuleManager::parseLoadModule())
    if (q_thread_parse_stack_reserve_exceeded()) {
        AOTThreadStackError e;
        e.err = QORE_PARSE_STACK_ERR;
        e.desc = QORE_PARSE_STACK_DESC;
        return aotThreadStackInitError(e, mod_name);
    }

    ExceptionSink xsink;

    QoreProgram* parent_pgm = getProgram();

    // A source module is parsed with the restrictions and permissions of the Program loading it, unless it is library
    // code, which has its own options (qore#6874; QoreModuleManager::loadSeparatedModule()); the AOT module's Program
    // inherits the same ones, and its code is checked against them below and runs with them (see
    // attachAOTEntryStatementBlock()) (#5556)
    // The module parse option mask applies as for a source module (see QoreModuleParseOptionMask); PO_ENABLE_DEBUG
    // is not inherited, as AOT code has no debugger hooks
    QoreParseOptions inherited_po;
    // whether the module is library code: only in its own load (qore#6874), for every decision below that depends on it
    const bool library_load = qore_module_load_is_own_library_load(mod_name);
    {
        QoreProgram* loader_pgm = aot_module_init_loader_pgm ? aot_module_init_loader_pgm : parent_pgm;
        inherited_po = qore_get_masked_module_parse_options(loader_pgm, PO_REQUIRE_TYPES | PO_NO_GLOBAL_VARS,
            QMM.getLoadParseOptionMask(), mod_name) & ~QoreParseOptions(PO_ENABLE_DEBUG);
    }
    // a module that is not library code that code with restrictions loads has the restrictions of that code, which
    // its code is checked against and runs with, as its source module does (qore#8122), and gets none of the
    // capabilities of the Program that loads it that that code lacks, and its own options give it none, as for its
    // source module, whose capability directives are refused (qore#8119, qore#7860; see
    // q_module_caller_restrictions() and q_module_strip_caller_capabilities() in ModuleManager.cpp); fails closed if
    // the restrictions of the calling code cannot be resolved
    // (nor a dependency of a library AOT module loaded before that module's initialization, which the module's
    // compiled code requires: qore#6874; see qore_module_load_is_own_library_aot_dependency())
    QoreParseOptions caller_restrictions;
    if (!library_load && !qore_module_load_is_own_library_aot_dependency(mod_name)) {
        QoreParseOptions caller_positive;
        bool caller_lock;
        if (qore_caller_program_creation_restrictions(caller_restrictions, caller_lock, caller_positive)) {
            QoreStringNode* err = new QoreStringNodeMaker("AOT module init error: module '%s' (%s): the "
                "restrictions of the code that loads the module could not be resolved, so the module cannot be loaded",
                mod_name ? mod_name : "<unknown>", module_context_desc.c_str());
            aot_module_init_error().desc = err;
            aot_module_init_error().err = "PROGRAM-ERROR";
            return err;
        }
        if (caller_restrictions) {
            const QoreParseOptions capabilities = QoreParseOptions::POSITIVE_OPTIONS
                & ~qore_program_private::moduleLockMaySet();
            QoreParseOptions own = parse_options & capabilities;
            if (own) {
                QoreStringNode* err = new QoreStringNodeMaker("AOT module '%s' (%s) sets parse options that give "
                    "capabilities that the code that loads it may not have (options: 0x%llx:0x%llx)",
                    mod_name ? mod_name : "<unknown>", module_context_desc.c_str(),
                    static_cast<unsigned long long>(own.getHi()), static_cast<unsigned long long>(own.getLo()));
                // the refusal has the error code of the refused directive of its source module
                aot_module_init_error().desc = err;
                aot_module_init_error().err = "PARSE-EXCEPTION";
                return err;
            }
            inherited_po &= ~(capabilities & ~caller_positive);
            inherited_po |= caller_restrictions;
        }
    }
    parse_options |= inherited_po;
    // the time zone that the module sets is ignored if its Program inherits PO_NO_LOCALE_CONTROL, as the parser ignores
    // the directive in a source module (qore#6270)
    const bool inherited_no_locale_control = static_cast<bool>(inherited_po & PO_NO_LOCALE_CONTROL);

    // Use a local variable for the program being created (see qore_aot_module_init
    // for explanation of nested init overwrite issue)
    // a module compiled before issue #5682 can have %modern and a compatibility option that it does not allow
    {
        std::string po_error;
        if (!qore_check_modern_parse_options(QoreParseOptions(parse_options), po_error)) {
            return new QoreStringNodeMaker("AOT module init error: module '%s': %s; rebuild the module with this "
                "version of Qore", mod_name ? mod_name : "<unknown>", po_error.c_str());
        }
    }
    QoreProgram* local_pgm = new QoreProgram(parse_options);
    // the restrictions of the code that loads a module that is not library code are locked as in the Program of its
    // source module: the module's own code keeps the positive options that change only its syntax (qore#8122)
    qore_program_private::lockModuleCallerRestrictions(*local_pgm, caller_restrictions, false);
    // the module's Program from now on, also while it is initialized (qore#7077)
    qore_program_private::get(*local_pgm)->module_program.store(true, std::memory_order_release);
    qore_program_private::setAOTInheritedParseOptions(*local_pgm, inherited_po);
    if (mod_name && *mod_name && qore_program_private::get(*local_pgm)->addUserFeature(mod_name)) {
        QoreStringNode* err = new QoreStringNodeMaker(
            "AOT module init error: feature '%s' is already loaded in this Program container", mod_name);
        local_pgm->waitForTerminationAndDeref(nullptr);
        return err;
    }
    // before the module's requirements are loaded, as for a source module
    QMM.setModuleOwnerProgram(*local_pgm, mod_name);
    // the module's Program is governed by the sandbox that its source module's Program would get, before its
    // recorded module commands are replayed in it and before any of its code runs (issue #5913)
    QMM.inheritAOTModuleSandbox(*local_pgm, aot_module_init_loader_pgm ? aot_module_init_loader_pgm : parent_pgm,
        mod_name, module_context_path);

    // the loader's AST or IR mode, else JIT mode (qore#9231)
    qore_aot_module_set_exec_mode(*local_pgm, aot_module_init_loader_pgm ? aot_module_init_loader_pgm : parent_pgm);

    // Set script path from the runtime module path when available, so
    // `get_script_dir()` returns the module's .qmod directory when init
    // functions execute under a
    // ProgramThreadCountContextHelper(shadow=local_pgm) in ns_init.
    // Constants like
    //     const FooLogo = File::readTextFile(get_script_dir() + "/foo-logo.svg");
    // fire during init and need the path populated; without this, script_dir
    // is empty, concat emits "/foo-logo.svg" (leading slash), and every
    // downstream registerApp(...) call raises AOT-PENDING-CONSTANT when the
    // constant never populates.  Mirrors v1's setScriptPath(label) at the
    // equivalent construction site.  The compile-time label is still used
    // below for diagnostics and source-hash checks.
    if (module_context_path) {
        local_pgm->setScriptPath(module_context_path);
    }

    QoreAOTBinaryReader metadata_reader;
    {
        std::string reader_error;
        if (!metadata_reader.open(metadata, static_cast<uint32_t>(metadata_len), reader_error)) {
            QoreStringNode* err = new QoreStringNodeMaker(
                "AOT module metadata read error for module '%s' (%s): %s",
                mod_name ? mod_name : "<unknown>",
                module_context_path && *module_context_path ? qore_msg_path(module_context_path).c_str()
                : "<unknown path>",
                qore_msg_detail(reader_error.c_str()));
            local_pgm->waitForTerminationAndDeref(nullptr);
            return err;
        }
    }

    // The functional domains that the module declares in its header (domains): library code does not inherit their
    // restrictions from the loading Program, as when its source is parsed (see QoreModuleDefContext::setDomains())
    {
        int64 own_dom;
        std::string dom_error;
        if (!readModuleDomains(metadata_reader, own_dom, dom_error)) {
            QoreStringNode* err = new QoreStringNodeMaker("AOT module metadata read error for module '%s' (%s): %s",
                mod_name ? mod_name : "<unknown>", module_context_desc.c_str(),
                qore_msg_detail(dom_error.c_str()));
            local_pgm->waitForTerminationAndDeref(nullptr);
            return err;
        }
        // the module loader relieved the module's dependencies with the domains that its metadata record declares
        // (qore#6351): they must be those of its header; checked once, by the module's own initialization
        if (aot_module_init_expected_set && mod_name && aot_module_init_expected_module() == mod_name) {
            aot_module_init_expected_set = false;
            if (own_dom != aot_module_init_expected_domains) {
                QoreStringNode* err = new QoreStringNodeMaker("AOT module metadata read error for module '%s' (%s): "
                    "the module metadata record declares the functional domains 0x%llx, but the module declares "
                    "0x%llx in its header; the module is damaged: rebuild it", mod_name,
                    module_context_desc.c_str(), static_cast<unsigned long long>(aot_module_init_expected_domains),
                    static_cast<unsigned long long>(own_dom));
                local_pgm->waitForTerminationAndDeref(nullptr);
                return err;
            }
        }
        if (own_dom) {
            int64 removed = qore_program_private::setModuleOwnDomains(*local_pgm, own_dom, library_load);
            if (removed) {
                inherited_po &= ~QoreParseOptions(removed);
                qore_program_private::setAOTInheritedParseOptions(*local_pgm, inherited_po);
            }
        }
    }

    // Parsing the module's source refuses code that uses functionality the restrictions inherited from the loading
    // Program do not allow; the image records the functional domains its code uses, so the same code is refused
    // here (#5556)
    {
        QoreParseOptions used_dom;
        std::string dom_error;
        if (!readFunctionalDomain(metadata_reader, used_dom, dom_error)) {
            QoreStringNode* err = new QoreStringNodeMaker("AOT module metadata read error for module '%s' (%s): %s",
                mod_name ? mod_name : "<unknown>", module_context_desc.c_str(),
                qore_msg_detail(dom_error.c_str()));
            local_pgm->waitForTerminationAndDeref(nullptr);
            return err;
        }
        QoreParseOptions refused = used_dom & ~QoreParseOptions::POSITIVE_OPTIONS & inherited_po;
        // code that uses uncontrolled APIs is refused them for the restriction classes that their runtimes do not
        // enforce, as its source is (qore#7832); the image records the uncontrolled-API domain, not whose builtins
        // the code uses, so every class refuses (fail closed), unless the module is library code that its header
        // trusts with uncontrolled APIs, which is trusted with what they reach
        if ((used_dom.getLo() & QDOM_UNCONTROLLED_API) && !qore_program_trusts_uncontrolled_apis(local_pgm)) {
            refused |= inherited_po & QoreParseOptions(QORE_UNCONTROLLED_API_RESTRICTION_DOMAINS);
        }
        if (refused) {
            // the error names the refused domains and the options that refuse them, as the errors of the source
            // module's parse do (qore#152); every functional domain is in the low word of the options
            // (qore_describe_source_domains()), so bits that name no domain can only come from a damaged image, and
            // are given as a mask; the Program is released first, so that it is released also if building the
            // message fails
            local_pgm->waitForTerminationAndDeref(nullptr);
            std::string desc = qore_describe_source_domains(refused.getLo());
            QoreParseOptions unnamed = refused & ~QoreParseOptions(QDOM_ALL);
            if (unnamed || desc.empty()) {
                QoreStringMaker mask("%sother restricted options: 0x%llx:0x%llx", desc.empty() ? "" : "; ",
                    static_cast<unsigned long long>(unnamed.getHi()),
                    static_cast<unsigned long long>(unnamed.getLo()));
                desc += mask.c_str();
            }
            QoreStringNode* err = new QoreStringNodeMaker("AOT module '%s' (%s) uses functionality that the parse "
                "options of the Program loading it do not allow; functional domain: %s",
                mod_name ? mod_name : "<unknown>", module_context_desc.c_str(), desc.c_str());
            // the refusal has its own error code (see qore_aot_raise_init_error())
            aot_module_init_error().desc = err;
            aot_module_init_error().err = "AOT-MODULE-RESTRICTED";
            return err;
        }
    }

    // Apply inherited plus compiled-in module path lists BEFORE loading
    // dependencies; source modules inherit the requiring Program's search
    // surface before their own directives are applied.
    {
        std::vector<std::string> prepended, appended;
        std::string mp_error;
        if (readModulePathLists(metadata_reader, prepended, appended, mp_error)) {
            inheritAOTModulePathLists(local_pgm, parent_pgm, prepended, appended);
        } else {
            inheritAOTModulePathLists(local_pgm, parent_pgm);
        }
    }

    {
        std::string cmd_error;
        // a directive after the module header has the restrictions that the header's domains leave, as in its source
        if (!applyAOTModuleCommandsToProgram(local_pgm, metadata_reader, module_context_path, cmd_error,
                inherited_no_locale_control, static_cast<bool>(inherited_po & PO_NO_LOCALE_CONTROL))) {
            QoreStringNode* err = new QoreStringNodeMaker(
                "AOT module-command replay error for module '%s' (%s): %s",
                mod_name ? mod_name : "<unknown>",
                module_context_path && *module_context_path ? qore_msg_path(module_context_path).c_str()
                : "<unknown path>",
                qore_msg_detail(cmd_error.c_str()));
            local_pgm->waitForTerminationAndDeref(nullptr);
            return err;
        }
    }

    // Load dependencies from serialized metadata BEFORE deserializing namespace tree.
    // Dependencies must be loaded first because deserialization may need to resolve
    // base classes, types, and other references from dependency modules.
    std::vector<std::string> deps;
    std::string dep_error;
    if (!readDependencies(metadata_reader, deps, dep_error)) {
        QoreStringNode* err = new QoreStringNodeMaker(
            "AOT module dependency read error for module '%s' (%s): %s",
            mod_name ? mod_name : "<unknown>",
            module_context_path && *module_context_path ? qore_msg_path(module_context_path).c_str()
                : "<unknown path>",
            qore_msg_detail(dep_error.c_str()));
        local_pgm->waitForTerminationAndDeref(nullptr);
        return err;
    }
    std::vector<std::string> import_deps;
    bool import_deps_present = false;
    if (!readImportDependencies(metadata_reader, import_deps, import_deps_present, dep_error)) {
        QoreStringNode* err = new QoreStringNodeMaker(
            "AOT module import dependency read error for module '%s' (%s): %s",
            mod_name ? mod_name : "<unknown>",
            module_context_path && *module_context_path ? qore_msg_path(module_context_path).c_str()
                : "<unknown path>",
            qore_msg_detail(dep_error.c_str()));
        local_pgm->waitForTerminationAndDeref(nullptr);
        return err;
    }

    // Read reexported module names from metadata
    std::vector<std::string> reexport_deps;
    std::string reexport_error;
    if (!readReexportModules(metadata_reader, reexport_deps, reexport_error)) {
        printd(0, "AOT module v3 '%s': WARNING - failed to read reexport modules: %s\n",
            mod_name, reexport_error.c_str());
        // Non-fatal — continue without reexport info
    }

    AOTDependencyLoadResult load_result = aotLoadModuleDependencies(xsink, deps, import_deps,
        import_deps_present, local_pgm);
    if (!load_result) {
        QoreStringNode* err;
        if (load_result.stack_error.err) {
            err = aotThreadStackInitError(load_result.stack_error, mod_name);
        } else if (load_result.cancelled) {
            err = new QoreStringNodeMaker("AOT module '%s' (%s) dependency loading was cancelled",
                mod_name ? mod_name : "<unknown>", module_context_desc.c_str());
        } else if (!load_result.dep_err_code.empty()) {
            // Propagate the real exception code and description from the failed dependency initializer (qore#9747)
            err = new QoreStringNodeMaker("%s (while loading required module '%s')",
                load_result.dep_err_desc.empty() ? "initialization failed" : load_result.dep_err_desc.c_str(),
                load_result.dependency.c_str());
            aot_module_init_error().err_storage = load_result.dep_err_code;
            aot_module_init_error().err = aot_module_init_error().err_storage.c_str();
            aot_module_init_error().desc = err;
        } else if (!load_result.init_error.empty()) {
            err = new QoreStringNodeMaker("AOT module '%s' (%s) requires module '%s', whose initialization "
                "failed (%s)", mod_name ? mod_name : "<unknown>", module_context_desc.c_str(),
                load_result.dependency.c_str(), load_result.init_error.c_str());
            // the module is loaded from its variant without the dependency, if it has one, as from its source; not when
            // code with restrictions loads it, nor when the dependency was initialized with restrictions, also in an
            // earlier load: the initialization can have failed because of them, and the module must not be another
            // one for this reason
            if (!load_result.init_restricted && !qore_load_has_restrictions(inherited_po)) {
                aotMissingDependencyInitError(err, load_result.dependency);
            }
        } else {
            err = aotMissingDependencyInitError(new QoreStringNodeMaker(
                "AOT module '%s' (%s) requires module '%s', which could not be loaded; the module "
                "was AOT-compiled against '%s' (its compiled code references that module's symbols) "
                "and cannot be loaded without it",
                mod_name ? mod_name : "<unknown>", module_context_desc.c_str(),
                load_result.dependency.c_str(), load_result.dependency.c_str()), load_result.dependency);
        }
        local_pgm->waitForTerminationAndDeref(nullptr);
        return err;
    }

    AOT_TRACE("deps loaded");
    if (!aotCheckModuleVersions(metadata_reader, xsink)) {
        QoreStringNode* err = aotVersionInitError(xsink);
        local_pgm->waitForTerminationAndDeref(nullptr);
        return err;
    }
    printd(5, "AOT module v3 '%s': loaded %d providers and imported %d dependencies%s\n", mod_name,
        (int)deps.size(), (int)(import_deps_present ? import_deps.size() : deps.size()),
        import_deps_present ? "" : " (legacy metadata)");

    // Deserialize namespace tree from metadata (replaces source parsing).
    // The metadata contains complete class/namespace structure.  Functions that were
    // successfully compiled to native code will be registered below.  Functions that
    // couldn't be compiled are present as stubs in the metadata.
    // Note: Modules should be compiled with source-first QORE_MODULE_DIR so that all
    // dependency classes/methods are complete during metadata serialization.
    printd(5, "AOT module v3 '%s': starting namespace deserialization\n", mod_name);
    QoreAOTBinaryDeserializer deserializer;
    std::string deser_error;
    {
        // parse_ctx_failed: set parse context threw; deser_failed: metadata read rejected.
        // Both must emit the error OUTSIDE the ProgramRuntimeParseContextHelper scope —
        // waitForTerminationAndDeref blocks until parse_count==0, and pch owns parse_count
        // until it goes out of scope. Calling wait* while pch is live deadlocks.
        bool parse_ctx_failed = false;
        bool deser_failed = false;
        {
            // Set parse context so UserVariantBase constructor can call
            // parse_get_parse_options() which reads thread-local current_pgm
            ProgramRuntimeParseContextHelper pch(&xsink, local_pgm);
            // the variants resolved while loading are checked against the loaded code's own parse options, as the
            // parser checks them for the same source, not against those of the code that triggered the load (#5556)
            LoadTimeParseOptionsHelper load_poh(local_pgm->getParseOptions());
            if (xsink.isException()) {
                xsink.clear();
                parse_ctx_failed = true;
            } else if (!deserializer.deserializeIntoProgram(local_pgm,
                    std::move(metadata_reader), deser_error)) {
                deser_failed = true;
            }
        }
        if (parse_ctx_failed) {
            local_pgm->waitForTerminationAndDeref(nullptr);
            return new QoreStringNode("AOT module v3: failed to set parse context");
        }
        if (deser_failed) {
            QoreStringNode* err;
            if (deserializer.threadStackExceeded()) {
                // the load ran short of the stack of this thread: the error keeps its code
                AOTThreadStackError e;
                e.err = QORE_PARSE_STACK_ERR;
                e.desc = deser_error;
                err = aotThreadStackInitError(e, mod_name);
            } else {
                err = new QoreStringNode("AOT module metadata deserialization error: ");
                err->concat(deser_error.c_str());
            }
            local_pgm->waitForTerminationAndDeref(nullptr);
            return err;
        }
    }
    AOT_TRACE("deserializeIntoProgram done");

    std::shared_ptr<const QoreAOTDebugMetadata> debug_metadata;

    // Register pre-compiled AOT functions using slot maps (v3 uses metadata
    // deserialization — no AST available, must use slot map path)
    if (num_functions > 0 && functions) {
        debug_metadata = makeAOTDebugMetadata(deserializer.getReader(),
            metadata, metadata_len, getAOTMetadataStorage(metadata, metadata_len, functions));
        qore_aot_note_registered_code(local_pgm, deserializer.getReader());
        std::unordered_map<std::string, const QoreAOTFunc*> func_map;
        func_map.reserve(static_cast<size_t>(num_functions));
        for (int i = 0; i < num_functions; ++i) {
            if (functions[i].name && functions[i].fn_ptr) {
                func_map[functions[i].name] = &functions[i];
            }
        }

        qore_program_private* pp = qore_program_private::get(*local_pgm);
        int registered = 0;
        qore_ns_private* root_ns = qore_ns_private::get(*pp->RootNS);
        std::vector<std::string> registration_errors;
        bool registration_parse_ctx_failed = false;
        {
            // Slot-map registration resolves call/constructor variants while
            // rebuilding runtime contexts.  Those lookups consult both the
            // current Program and the runtime parse-options TLS slot, so the
            // module program's context and parse options must be current here;
            // otherwise a requiring program without options such as
            // %allow-debugger can reject valid module-local code.
            ProgramRuntimeParseContextHelper pch(&xsink, local_pgm);
            // this also suspends the restrictions that the code triggering the load may run under, so that the
            // module's variants are checked against its own parse options only, as the parser checks them for the
            // same source (#5556)
            LoadTimeParseOptionsHelper load_poh(local_pgm->getParseOptions());
            if (xsink.isException()) {
                xsink.clear();
                registration_parse_ctx_failed = true;
            } else {
                const AbstractStatement* old_stmt = nullptr;
                const QoreProgramLocation* old_loc = nullptr;
                QoreParseOptions old_po;
                if (swap_runtime_statement_location(&xsink, nullptr, nullptr,
                        local_pgm->getParseOptions(), old_stmt, old_loc, old_po)) {
                    xsink.clear();
                    registration_parse_ctx_failed = true;
                } else {
                    registerAOTFunctionsFromSlotMaps(deserializer.getReader(), root_ns,
                        local_pgm, func_map, registered, nullptr, deserializer.getTypeResolver(),
                        &registration_errors, debug_metadata, false, nullptr, nullptr, &deserializer);

                    const AbstractStatement* dummy_stmt = nullptr;
                    const QoreProgramLocation* dummy_loc = nullptr;
                    QoreParseOptions dummy_po;
                    swap_runtime_statement_location(nullptr, old_stmt, old_loc, old_po,
                        dummy_stmt, dummy_loc, dummy_po);
                }
            }
        }

        if (registration_parse_ctx_failed) {
            local_pgm->waitForTerminationAndDeref(nullptr);
            return new QoreStringNode("AOT module v3: failed to set registration parse context");
        }

        if (!registration_errors.empty()) {
            std::string msg = makeAOTRegistrationFailureMessage(mod_name, registered, num_functions,
                &func_map, &registration_errors);
            local_pgm->waitForTerminationAndDeref(nullptr);
            return new QoreStringNode(msg.c_str());
        }

        AOT_TRACE("registerAOTFunctionsFromSlotMaps done");
        printd(1, "AOT module v3 '%s': registered %d/%d pre-compiled functions\n",
            mod_name, registered, num_functions);

        // Source fallback is intentionally not available in v3 objects. Legacy
        // FUNC_SOURCES records with fallback function names are rejected during
        // metadata deserialization; any registration gap below is a hard error.
        assert(!deserializer.hasLegacyFallbackFunctions());
        if (registered < num_functions) {
            std::string msg = makeAOTRegistrationFailureMessage(mod_name, registered, num_functions,
                &func_map, &registration_errors);
            local_pgm->waitForTerminationAndDeref(nullptr);
            return new QoreStringNode(msg.c_str());
        }
    }

    // Read init function descriptors for deferred execution in ns_init.
    // Init functions can't run here because module classes haven't been committed
    // to the target program's namespace tree yet (ns_init does the namespace merge).
    // Object constructors called by init functions need fully resolved class hierarchies.
    // The metadata and function table are stored so ns_init can build contexts using
    // the TARGET program's namespace tree (which has properly committed classes).
    std::vector<AOTInitFuncDescriptor> init_descriptors;
    {
        std::string init_error;
        if (readInitFuncs(deserializer.getReader(), init_descriptors, init_error)) {
            printd(2, "AOT v3 '%s': read %d init descriptors, deferring for ns_init\n",
                mod_name, (int)init_descriptors.size());
            if (aotInitTraceEnabled()) {
                fprintf(stderr, "[aot-init] module_init module=%s descriptors=%zu metadata=%d\n",
                    mod_name, init_descriptors.size(), metadata_len);
            }
        } else {
            // No INIT_FUNCS section or read error — not an error, just no init functions
            printd(5, "AOT v3 '%s': no INIT_FUNCS section: %s\n",
                mod_name, init_error.c_str());
        }
    }

    // Embedded source may be present in explicit --include-source objects for
    // diagnostics, but v3 runtime must not parse it as a recovery path.
    AOT_TRACE("embedded-source check");
    if (_aot_trace && deserializer.hasEmbeddedSource()) {
        fprintf(stderr, "[aot-load] embedded source ignored = %zu bytes\n",
            deserializer.getEmbeddedSourceLen());
    }

    // Store per-module state so ns_init can find the correct program.
    // Also update globals for early ns_init entry.
    {
        AutoLocker aot_state_al(get_aot_module_state_lock());
        aot_module_pgm = local_pgm;
        aot_module_name() = mod_name;
        aot_module_path() = module_context_path ? module_context_path : "";
        aot_module_funcs = functions;
        aot_module_num_funcs = num_functions;

        AotModuleState state;
        state.pgm = local_pgm;
        state.funcs = functions;
        state.num_funcs = num_functions;
        state.reexport_deps = std::move(reexport_deps);
        // metadata without the import list (written before it existed) has only the list of providers
        state.direct_deps = import_deps_present ? import_deps : deps;
        state.deps = aotModuleDependencyNames(deps, &import_deps);
        if (!init_descriptors.empty()) {
            state.init_descriptors = std::make_shared<const std::vector<AOTInitFuncDescriptor>>(
                std::move(init_descriptors));
        }
        state.path = module_context_path ? module_context_path : "";
        // Keep the open reader and debug payload alive for deferred init instead
        // of copying the complete module metadata again.
        if (state.init_descriptors) {
            static constinit QoreEnvFlag cache_init_reader_env("QORE_DISABLE_AOT_INIT_READER_CACHE");
            const bool cache_init_reader = !cache_init_reader_env.get();
            if (cache_init_reader) {
                state.init_reader = std::make_shared<QoreAOTBinaryReader>(deserializer.takeReader());
                state.init_reader->wrap_const_ref_in_rcr = false;
                state.init_reader->defer_unresolved_const_refs = false;
            }
            if (useAOTSharedInitMetadata()) {
                state.debug_metadata = debug_metadata;
            }
            if (!cache_init_reader || !useAOTSharedInitMetadata()) {
                state.metadata = std::make_shared<const std::vector<uint8_t>>(
                    metadata, metadata + metadata_len);
            }
        }
        aot_module_map[mod_name] = std::move(state);
    }

    return nullptr;  // success
}

extern "C" DLLEXPORT void qore_aot_fill_module_desc(QoreModuleInfo* mod_info,
        const char* name, const char* version, const char* desc,
        const char* author, const char* url, const char* license_str,
        int api_major, int api_minor, int license,
        void* init_fn, void* ns_init_fn, void* del_fn,
        const char** deps, int num_deps) {
    mod_info->name = name;
    mod_info->version = version;
    mod_info->desc = desc;
    mod_info->author = author;
    if (url) {
        mod_info->url = url;
    }
    mod_info->api_major = api_major;
    unsigned encoded_api_minor = static_cast<unsigned>(api_minor);
    if ((encoded_api_minor & QORE_AOT_MODULE_ABI_API_MINOR_MARKER_MASK)
            == QORE_AOT_MODULE_ABI_API_MINOR_MARKER) {
        mod_info->aot_abi_version =
            (encoded_api_minor & QORE_AOT_MODULE_ABI_VERSION_MASK) >> 8;
        mod_info->api_minor = encoded_api_minor & QORE_AOT_MODULE_API_MINOR_MASK;
    } else {
        mod_info->api_minor = api_minor;
    }
    mod_info->license = static_cast<qore_license_t>(license);
    if (license_str) {
        mod_info->license_str = license_str;
    }
    mod_info->init = reinterpret_cast<qore_module_init_t>(init_fn);
    mod_info->ns_init = reinterpret_cast<qore_module_ns_init_t>(ns_init_fn);
    mod_info->del = reinterpret_cast<qore_module_delete_t>(del_fn);
    mod_info->is_aot = true;
    for (int i = 0; i < num_deps; ++i) {
        if (deps[i]) {
            mod_info->dependencies.push_back(deps[i]);
        }
    }
}

//! Records the AOT runtime identity that an AOT-compiled module was compiled for
/** Called by the description function of every AOT module with descriptor revision 2 or later; the loader compares
    the identity with qore_aot_runtime_identity before running any generated code.

    @see design/aot-object-files-and-module-artifacts.md "AOT Module Runtime Identity"
*/
extern "C" DLLEXPORT void qore_aot_fill_module_runtime_identity(QoreModuleInfo* mod_info, const char* identity) {
    mod_info->aot_runtime_identity = identity ? identity : "";
}

//! Delivers %try-child-module declarations from an AOT-compiled module's description function
/** Called after qore_aot_fill_module_desc() and only when the module declares child modules; artifacts
    compiled before child modules were supported never call this function.

    @see design/qore-module-structure.md "Child Modules"
*/
extern "C" DLLEXPORT void qore_aot_fill_module_children(QoreModuleInfo* mod_info, const char** children,
        int num_children) {
    for (int i = 0; i < num_children; ++i) {
        if (children[i]) {
            mod_info->child_modules.push_back(children[i]);
        }
    }
}

//! Raises the error returned by qore_aot_module_init_v3(); called by the init adapter of every AOT module
/** The error is a \c MODULE-LOAD-ERROR unless qore_aot_module_init_v3() recorded another code for it in this thread
    (see QoreAOTModuleInitError).
*/
extern "C" DLLEXPORT void qore_aot_raise_init_error(ExceptionSink* xsink, QoreStringNode* err) {
    // no object is made when the thread recorded no error
    QoreAOTModuleInitError* init_error = aot_module_init_error_tls::getIfExists();
    bool recorded = err && init_error && err == init_error->desc;
    // Copy the error code before resetting *init_error, because init_error->err may point into err_storage (qore#9747)
    std::string code = (recorded && init_error->err && *init_error->err) ? init_error->err : "MODULE-LOAD-ERROR";
    // the module that could not be loaded is the argument of the exception (qore#7004)
    std::string dep = recorded ? std::move(init_error->dep) : std::string();
    if (init_error) {
        *init_error = QoreAOTModuleInitError();
    }
    if (err) {
        if (dep.empty()) {
            xsink->raiseException(code.c_str(), err);
        } else {
            xsink->raiseExceptionArg(code.c_str(), new QoreStringNode(dep), err);
        }
    }
}

extern "C" DLLEXPORT void qore_aot_register_into_program_v2(QoreProgram* tpgm,
        void (*desc_fn)(QoreModuleInfo&), const char* path, const uint8_t* record, uint64_t record_len) {
    ExceptionSink xsink;
    if (!path) {
        path = "<aot-static>";
    }
    QoreAOTModuleFileInfo info;
    std::string error;
    if (!record || qoreAOTDecodeModuleInfo(record, static_cast<size_t>(record_len), info, error)
            != QoreAOTModuleInfoStatus::FOUND) {
        xsink.raiseExceptionArg("LOAD-MODULE-ERROR", new QoreStringNode(qore_caller_msg_path(path, tpgm)),
            "the AOT module metadata linked with a statically registered module is invalid: %s",
            record ? qore_msg_detail(error.c_str()) : "it is missing");
    } else {
        QMM.registerAOTStaticModuleIntern(xsink, tpgm, reinterpret_cast<qore_binary_module_desc_t>(desc_fn), path,
            info);
    }
    if (xsink) {
        xsink.handleExceptions();
    }
}

// Phase 4 slice 10d: script-context register path.  Called by the
// glue object that qcc emits for `qcc -o binary *.qo` (slice 10d).
// Differs from qore_aot_register_into_program_v2() / qore_aot_module_init_v3:
//
//   * NO shadow module program created.  Metadata is deserialized
//     straight into the caller's @p tpgm via
//     QoreAOTBinaryDeserializer::deserializeIntoProgram.
//   * NO entry is added to aot_module_map — this is not a module.
//   * NO %requires / user-feature registration — cross-file
//     dependencies within the script are resolved via the metadata
//     blob alone.
//   * Non-public classes stay visible to tpgm (the module-merge
//     public-filter path is bypassed entirely).
//
// Runs the standard sequence exactly once:
//   1. deserializeIntoProgram — rebuilds namespace tree + classes +
//      functions + methods in tpgm.
//   2. registerAOTFunctionsFromSlotMaps — wires pre-compiled function
//      pointers to their variants; missing slot maps are hard errors.
//   3. (no init-funcs handling yet — slice 10d MVP; NS/CLASS_CONSTANT /
//      STATIC_VAR init expressions are deferred to a follow-up).
//
// @param tpgm the target QoreProgram (caller-owned)
// @param metadata serialized binary metadata blob (uncompressed)
// @param metadata_len length of @p metadata in bytes
// Phase 4 slice 10g: per-program batch state for out-of-order
// registration.  Between qore_aot_script_begin_batch and
// qore_aot_script_end_batch, qore_aot_script_register calls only
// stash blobs. end_batch first replays all serialized module commands,
// then runs phase-1 shell creation via QoreAOTBinaryMultiDeserializer,
// phase-2 resolution + function registration + init execution
// atomically for all accumulated blobs, so cross-file inheritance /
// type refs resolve regardless of register call order.
//
// Stored on the target QoreProgram via setExternalData — no global
// mutex needed, lifecycle bound to the program.
namespace {
struct AotScriptDeferredBlob {
    const uint8_t* metadata;
    int metadata_len;
    std::string label;
    const QoreAOTFunc* functions;
    int num_functions;
    bool native_only = false;
};

class AotScriptBatchState : public AbstractQoreProgramExternalData {
public:
    QoreAOTBinaryMultiDeserializer mdes;
    std::vector<AotScriptDeferredBlob> deferred;
    //! true if a script object of the batch was refused for its AOT runtime identity: the batch fails
    bool refused = false;

    explicit AotScriptBatchState(QoreProgram* pgm) : mdes(pgm) {
    }

    // Child programs start empty — a batch is transient.
    AbstractQoreProgramExternalData* copy(QoreProgram*) const override {
        return nullptr;
    }
    void doDeref() override { delete this; }
};

constexpr const char* kAotScriptBatchKey = "qore_aot_script_batch";
}  // anonymous namespace

static int qore_aot_script_register_native_impl(QoreProgram* tpgm,
        const uint8_t* metadata, int metadata_len,
        const char* label,
        const QoreAOTFunc* functions, int num_functions,
        std::vector<AOTInitFuncExecInfo>* batch_init_contexts = nullptr,
        std::vector<AOTInitFuncDescriptor>* batch_init_descriptors = nullptr,
        bool allow_unlinked_native_inputs = false) {
    if (!tpgm || !metadata || metadata_len <= 0) {
        return 1;
    }
    if (!functions || num_functions <= 0) {
        return 0;
    }

    ExceptionSink xsink;
    ProgramRuntimeParseContextHelper pch(&xsink, tpgm);
    // the variants resolved while loading are checked against the loaded code's own parse options, as the parser
    // checks them for the same source, not against those of the code that triggered the load (#5556); this ends
    // before the script's initialization code runs
    std::optional<LoadTimeParseOptionsHelper> load_poh(std::in_place, tpgm->getParseOptions());
    if (xsink.isException()) {
        xsink.handleExceptions();
        return 2;
    }

    QoreAOTBinaryReader reader;
    std::string read_error;
    if (!reader.open(metadata, static_cast<uint32_t>(metadata_len), read_error)) {
        fprintf(stderr, "qore_aot_script_register_native(%s): metadata open failed: %s\n",
            label ? label : "<script>", read_error.c_str());
        return 3;
    }
    std::string feature_error;
    if (!qore_aot_check_features(reader.getHeader(), label ? label : "<script>", feature_error)) {
        fprintf(stderr, "qore_aot_script_register_native(%s): %s\n", label ? label : "<script>",
            feature_error.c_str());
        return 3;
    }

    std::unordered_map<std::string, const QoreAOTFunc*> func_map;
    for (int i = 0; i < num_functions; ++i) {
        if (i && !(i % 100)
                && qore_check_cancel(&xsink, "AOT script native function map build")) {
            xsink.handleExceptions();
            return 2;
        }
        if (functions[i].name && functions[i].fn_ptr) {
            func_map[functions[i].name] = &functions[i];
        }
    }
    if (func_map.empty()) {
        return 0;
    }

    qore_program_private* pp = qore_program_private::get(*tpgm);
    qore_ns_private* root_ns = qore_ns_private::get(*pp->RootNS);
    int registered = 0;
    int ignored_unlinked = 0;
    std::vector<AOTInitFuncExecInfo> init_func_contexts;
    std::vector<std::string> registration_errors;
    // the code of the program runs once it is loaded: the parts of its decompressed metadata that its
    // lazily built function contexts read are kept for them, not decompressed again (qore#6702)
    auto debug_metadata = makeAOTDebugMetadata(reader, metadata, metadata_len,
        getAOTMetadataStorage(metadata, metadata_len, functions), true);
    qore_aot_note_registered_code(tpgm, reader);
    registerAOTFunctionsFromSlotMaps(reader, root_ns, tpgm, func_map, registered,
        &init_func_contexts, nullptr, &registration_errors, debug_metadata,
        allow_unlinked_native_inputs, &ignored_unlinked);
    printd(1, "qore_aot_script_register_native(%s): registered %d/%d "
        "pre-compiled functions (%d init funcs, %d unlinked native bodies ignored)\n",
        label ? label : "<script>", registered, num_functions,
        (int)init_func_contexts.size(), ignored_unlinked);
    if (!registration_errors.empty() || registered < num_functions) {
        std::string msg = makeAOTRegistrationFailureMessage(label, registered, num_functions,
            &func_map, &registration_errors);
        fprintf(stderr, "qore_aot_script_register_native: %s\n", msg.c_str());
        return 4;
    }
    load_poh.reset();

    if (!init_func_contexts.empty()) {
        std::vector<AOTInitFuncDescriptor> init_descriptors;
        std::string init_err;
        if (!readInitFuncs(reader, init_descriptors, init_err)) {
            fprintf(stderr, "qore_aot_script_register_native(%s): init-func "
                "descriptor read failed: %s\n",
                label ? label : "<script>", init_err.c_str());
            return 5;
        }
        if (!init_descriptors.empty()) {
            if (batch_init_contexts && batch_init_descriptors) {
                batch_init_contexts->insert(batch_init_contexts->end(),
                    init_func_contexts.begin(), init_func_contexts.end());
                batch_init_descriptors->insert(batch_init_descriptors->end(),
                    init_descriptors.begin(), init_descriptors.end());
            } else {
                ExceptionSink tch_xsink;
                ProgramThreadCountContextHelper tch(&tch_xsink, tpgm, false);
                if (tch_xsink.isException()) {
                    tch_xsink.handleExceptions();
                    return 6;
                }
                // the initializers are the script's own code: they run with its parse options, not with those of
                // the host code that registers it (qore#6189)
                LoadTimeParseOptionsHelper init_poh(tpgm->getParseOptions());
                // the init closure of a module of the script that raises an exception fails the registration, as
                // the interpreter fails the program (qore#6217)
                ExceptionSink init_xsink;
                executeInitFunctions(tpgm, init_func_contexts,
                    init_descriptors, label ? label : "<script>",
                    /*shadow_pgm=*/nullptr, /*mod_path=*/nullptr,
                    /*write_shadow=*/true, /*failure_sink=*/&init_xsink,
                    /*script_load=*/true);
                if (init_xsink.isException()) {
                    init_xsink.handleExceptions();
                    return 7;
                }
            }
        }
    }

    if (!batch_init_contexts) {
        preInitStaticVarsInProgram(tpgm);
    }
    return 0;
}

// @param label label for diagnostics (source path)
// @param functions array of pre-compiled function descriptors
// @param num_functions entries in @p functions
// @return 0 on success; non-zero on deserialization or registration
//         failure.  Errors are printed to stderr via ExceptionSink.
static int qore_aot_script_register_intern(QoreProgram* tpgm,
        const uint8_t* metadata, int metadata_len,
        const char* label,
        const QoreAOTFunc* functions, int num_functions) {
    if (!tpgm || !metadata || metadata_len <= 0) {
        return 1;
    }

    // Phase 4 slice 10g: if a batch is active on tpgm, defer to
    // end_batch: only load shells now (phase 1), stash
    // (funcs, metadata, label) for later.  Cross-file base-class
    // and type lookups will resolve in end_batch's resolveAll
    // regardless of the order in which register was called.
    {
        AbstractQoreProgramExternalData* ext =
            tpgm->getExternalData(kAotScriptBatchKey);
        if (ext) {
            auto* batch = static_cast<AotScriptBatchState*>(ext);
            AotScriptDeferredBlob d;
            d.metadata = metadata;
            d.metadata_len = metadata_len;
            d.label = label ? label : "<script>";
            d.functions = functions;
            d.num_functions = num_functions;
            d.native_only = false;
            batch->deferred.push_back(std::move(d));
            return 0;
        }
    }

    ExceptionSink xsink;

    // the metadata is opened, checked against its checksum and decompressed once, and every section reader below
    // reads it from this reader, which the deserializer takes over (qore#6702); metadata that cannot be opened is
    // reported by the module-command replay, the first reader that fails on it
    QoreAOTBinaryReader metadata_reader;
    std::string open_error;
    const bool metadata_open = metadata_reader.open(metadata, static_cast<uint32_t>(metadata_len), open_error);

    if (metadata_open) {
        std::vector<std::string> prepended, appended;
        std::string mp_error;
        if (readModulePathLists(metadata_reader, prepended, appended, mp_error)) {
            applyModulePathListsToProgram(tpgm, prepended, appended);
        }
    }

    {
        std::string cmd_error;
        if (!metadata_open) {
            setAOTModuleCommandOpenError(label, open_error, cmd_error);
        }
        if (!metadata_open || !applyAOTModuleCommandsToProgram(tpgm, metadata_reader, label, cmd_error,
                static_cast<bool>(qore_program_private::get(*tpgm)->pwo.parse_options & PO_NO_LOCALE_CONTROL))) {
            fprintf(stderr, "qore_aot_script_register(%s): "
                "module-command replay failed: %s\n",
                label ? label : "<script>", cmd_error.c_str());
            return 5;
        }
    }

    // Load module dependencies before deserialization so that:
    //   1. Module-contributed namespaces, classes, functions, etc. are properly registered
    //      via the standard QoreBuiltinModule::addToProgramImpl path, which calls
    //      addFeature()/commitFeature().  Without this, the AOT metadata-deserialization
    //      path skips feature tracking, leaving runTimeLoadModule()'s lock-free fast path
    //      blind to modules that were %requires'd at AOT compile time - any subsequent
    //      load_module(name) call goes through the slow path, tries to re-load the module,
    //      and fails with "Namespace 'X' already exists" if the AOT metadata had also
    //      deserialized any items into that namespace.
    //   2. Base-class and type references inside the deserialized metadata resolve.
    // Mirrors the AOT v2 / module-init dependency-load step.
    {
        std::vector<std::string> deps;
        std::string dep_error;
        if (readDependencies(metadata_reader, deps, dep_error)) {
            printd(2, "qore_aot_script_register(%s): loading %d dependencies\n",
                label ? label : "<script>", (int)deps.size());
            size_t dep_cancel_i = 0;
            // true if a dependency could not be loaded or its initialization failed: the other dependencies are
            // loaded, and their initialization runs, before the script fails, as in the interpreter
            bool dep_failed = false;
            for (const std::string& dep : deps) {
                if (dep_cancel_i && !(dep_cancel_i % 100)
                        && qore_check_cancel(&xsink, "AOT script dependency load")) {
                    xsink.handleExceptions();
                    return 6;
                }
                int dep_rc = MM.runTimeLoadModule(&xsink, dep.c_str(), tpgm);
                if (dep_rc < 0 || xsink.isException()) {
                    printd(2, "qore_aot_script_register(%s): dependency '%s' load error "
                        "(rc=%d)\n", label ? label : "<script>", dep.c_str(), dep_rc);
                    if (aotRequiredDepFailure(dep.c_str(), tpgm) == AOTDepLoadFailure::INIT_FAILED) {
                        // the initialization of the module failed: its exception is reported and the script
                        // fails, as in the interpreter (qore#6217)
                        if (!xsink.isException()) {
                            xsink.raiseException("AOT-ERROR", "the initialization of module '%s', which the "
                                "AOT-compiled script (%s) requires, failed", dep.c_str(),
                                label ? qore_caller_msg_path(label).c_str() : "<script>");
                        }
                        xsink.handleExceptions();
                        dep_failed = true;
                        ++dep_cancel_i;
                        continue;
                    }
                    if (aotRequiredDepUnavailable(dep.c_str())) {
                        // the dependency's own load exception is reported with the error (qore#6217)
                        xsink.raiseException("AOT-ERROR",
                            "the AOT-compiled script (%s) requires module '%s', which could not be "
                            "loaded; the script was AOT-compiled against '%s' (its compiled code "
                            "references that module's symbols) and cannot be loaded without it",
                            label ? qore_caller_msg_path(label).c_str() : "<script>", dep.c_str(),
                            dep.c_str());
                        xsink.handleExceptions();
                        dep_failed = true;
                        ++dep_cancel_i;
                        continue;
                    }
                    if (xsink.isException()) {
                        // A dependency initializer failed (not a circular/in-progress load): report the real error
                        // and fail the script (qore#9747).
                        xsink.handleExceptions();
                        dep_failed = true;
                        ++dep_cancel_i;
                        continue;
                    }
                    xsink.clear();
                    // else: circular/in-progress dependency (still registered) - tolerate.
                }
                ++dep_cancel_i;
            }
            if (!dep_failed && !aotCheckModuleVersions(metadata_reader, xsink)) {
                xsink.handleExceptions();
                return 7;
            }
            if (dep_failed) {
                return 7;
            }
        }
    }

    {
        // ProgramRuntimeParseContextHelper is required so
        // UserVariantBase::UserVariantBase (called during method
        // deserialization) can read parse_get_parse_options().
        // Same invariant qore_aot_module_init_v3 observes.
        ProgramRuntimeParseContextHelper pch(&xsink, tpgm);
        // the variants resolved while loading are checked against the loaded code's own parse options, as the
        // parser checks them for the same source, not against those of the code that triggered the load (#5556);
        // this ends before the script's initialization code runs
        std::optional<LoadTimeParseOptionsHelper> load_poh(std::in_place, tpgm->getParseOptions());
        if (xsink.isException()) {
            xsink.handleExceptions();
            return 2;
        }

        QoreAOTBinaryDeserializer deserializer;
        std::string deser_error;
        if (!deserializer.deserializeIntoProgram(tpgm, std::move(metadata_reader),
                deser_error)) {
            fprintf(stderr, "qore_aot_script_register(%s): metadata "
                "deserialization failed: %s\n",
                label ? label : "<script>", deser_error.c_str());
            return 3;
        }

        // Register pre-compiled function pointers from slot maps only.
        // Missing slot maps are hard errors; source fallback must not hide
        // incomplete metadata.
        //
        // Registration also collects init-function execution
        // contexts (for NS_CONSTANT / CLASS_CONSTANT / STATIC_VAR /
        // MODULE_INIT entries) into `init_func_contexts`, to be
        // consumed below by executeInitFunctions — same pattern as
        // qore_aot_module_init_v3.
        std::vector<AOTInitFuncExecInfo> init_func_contexts;
        if (num_functions > 0 && functions) {
            std::unordered_map<std::string, const QoreAOTFunc*> func_map;
            for (int i = 0; i < num_functions; ++i) {
                if (functions[i].name && functions[i].fn_ptr) {
                    func_map[functions[i].name] = &functions[i];
                }
            }

            qore_program_private* pp = qore_program_private::get(*tpgm);
            qore_ns_private* root_ns = qore_ns_private::get(*pp->RootNS);
            int registered = 0;
            std::vector<std::string> registration_errors;
            // the code of the program runs once it is loaded: the parts of its decompressed metadata that its
            // lazily built function contexts read are kept for them, not decompressed again (qore#6702)
            auto debug_metadata = makeAOTDebugMetadata(deserializer.getReader(),
                metadata, metadata_len, getAOTMetadataStorage(metadata, metadata_len, functions), true);
            qore_aot_note_registered_code(tpgm, deserializer.getReader());
            registerAOTFunctionsFromSlotMaps(deserializer.getReader(), root_ns,
                tpgm, func_map, registered, &init_func_contexts, nullptr,
                &registration_errors, debug_metadata, false, nullptr, nullptr, &deserializer);
            printd(1, "qore_aot_script_register(%s): registered %d/%d "
                "pre-compiled functions (%d init funcs)\n",
                label ? label : "<script>", registered, num_functions,
                (int)init_func_contexts.size());
            if (!registration_errors.empty() || registered < num_functions) {
                std::string msg = makeAOTRegistrationFailureMessage(label, registered, num_functions,
                    &func_map, &registration_errors);
                fprintf(stderr, "qore_aot_script_register: %s\n", msg.c_str());
                return 4;
            }
        }
        load_poh.reset();

        // Phase 4 slice 10f: execute init functions (NS_CONSTANT /
        // CLASS_CONSTANT / STATIC_VAR / MODULE_INIT) against tpgm.
        // Mirrors what qore_aot_module_init_v3 does at ~line 5497 for
        // module loads — but with shadow_pgm=nullptr since script mode
        // has no shadow program.  Init functions populate constant
        // values + static var values that the user's runtime code
        // depends on (e.g., `const MyConst = compute_value();`).
        //
        // Note (slice 10g): this path runs only when no batch is
        // active — i.e. immediate register.  Batched register calls
        // stash the init descriptors in AotScriptBatchState::deferred
        // and are executed in bulk by qore_aot_script_end_batch after
        // all blobs' shells are in.
        if (!init_func_contexts.empty()) {
            std::vector<AOTInitFuncDescriptor> init_descriptors;
            std::string init_err;
            if (readInitFuncs(deserializer.getReader(),
                    init_descriptors, init_err)) {
                if (!init_descriptors.empty()) {
                    ExceptionSink tch_xsink;
                    ProgramThreadCountContextHelper tch(&tch_xsink,
                        tpgm, false);
                    if (tch_xsink.isException()) {
                        tch_xsink.handleExceptions();
                    } else {
                        // the initializers are the script's own code: they run with its parse options, not with
                        // those of the host code that registers it (qore#6189)
                        LoadTimeParseOptionsHelper init_poh(tpgm->getParseOptions());
                        // the init closure of a module of the script that raises an exception fails the
                        // registration, as the interpreter fails the program (qore#6217)
                        ExceptionSink init_xsink;
                        executeInitFunctions(tpgm, init_func_contexts,
                            init_descriptors,
                            label ? label : "<script>",
                            /*shadow_pgm=*/nullptr,
                            /*mod_path=*/nullptr,
                            /*write_shadow=*/true,
                            /*failure_sink=*/&init_xsink,
                            /*script_load=*/true);
                        if (init_xsink.isException()) {
                            init_xsink.handleExceptions();
                            return 7;
                        }
                    }
                }
            } else {
                fprintf(stderr, "qore_aot_script_register(%s): init-func "
                    "descriptor read failed: %s\n",
                    label ? label : "<script>", init_err.c_str());
            }
        }
        preInitStaticVarsInProgram(tpgm);
    }

    return 0;
}

static int qore_aot_script_register_native_intern(QoreProgram* tpgm,
        const uint8_t* metadata, int metadata_len,
        const char* label,
        const QoreAOTFunc* functions, int num_functions) {
    if (!tpgm || !metadata || metadata_len <= 0) {
        return 1;
    }

    {
        AbstractQoreProgramExternalData* ext =
            tpgm->getExternalData(kAotScriptBatchKey);
        if (ext) {
            auto* batch = static_cast<AotScriptBatchState*>(ext);
            AotScriptDeferredBlob d;
            d.metadata = metadata;
            d.metadata_len = metadata_len;
            d.label = label ? label : "<script>";
            d.functions = functions;
            d.num_functions = num_functions;
            d.native_only = true;
            batch->deferred.push_back(std::move(d));
            return 0;
        }
    }

    return qore_aot_script_register_native_impl(tpgm, metadata, metadata_len,
        label, functions, num_functions);
}

//! Refuses a script object whose AOT runtime identity is not the one of this runtime
/** Nothing of the object is registered; an active batch of the Program fails in qore_aot_script_end_batch() before
    anything of it runs (issue #6898).

    @return the error code of the registration functions for a refused object (14)
*/
static int qore_aot_script_refuse(QoreProgram* tpgm, const char* identity, const char* label) {
    qore_aot_check_image_runtime_identity(identity, "script object", label);
    if (tpgm) {
        AbstractQoreProgramExternalData* ext = tpgm->getExternalData(kAotScriptBatchKey);
        if (ext) {
            static_cast<AotScriptBatchState*>(ext)->refused = true;
        }
    }
    return 14;
}

extern "C" DLLEXPORT int qore_aot_script_register_v2(const char* identity, QoreProgram* tpgm,
        const uint8_t* metadata, int metadata_len, const char* label, const QoreAOTFunc* functions,
        int num_functions) {
    if (!identity || strcmp(identity, qore_aot_runtime_identity)) {
        return qore_aot_script_refuse(tpgm, identity, label);
    }
    return qore_aot_script_register_intern(tpgm, metadata, metadata_len, label, functions, num_functions);
}

extern "C" DLLEXPORT int qore_aot_script_register_native_v2(const char* identity, QoreProgram* tpgm,
        const uint8_t* metadata, int metadata_len, const char* label, const QoreAOTFunc* functions,
        int num_functions) {
    if (!identity || strcmp(identity, qore_aot_runtime_identity)) {
        return qore_aot_script_refuse(tpgm, identity, label);
    }
    return qore_aot_script_register_native_intern(tpgm, metadata, metadata_len, label, functions, num_functions);
}

//! Returns the AOT runtime identity that the build information of a script object's image records
/** @return the identity, an empty string if the image records none, or a description in angle brackets of why it
    cannot be read
*/
static std::string qore_aot_script_image_identity(const uint8_t* metadata, int metadata_len) {
    std::vector<std::pair<std::string, std::string>> info;
    std::string error;
    if (!metadata || metadata_len <= 0) {
        return "<unknown: no image>";
    }
    if (!readBuildInfo(metadata, static_cast<uint32_t>(metadata_len), info, error)) {
        return "<unknown: the image cannot be read: " + error + ">";
    }
    for (const auto& [key, value] : info) {
        if (key == "aot-runtime-identity") {
            return value;
        }
    }
    return std::string();
}

//! The host API registering a script object, and the registration of script objects compiled before the AOT runtime
//! identity check of script objects
/** The identity is the one that the build information of the image records (the native code of a script object
    calls qore_aot_script_register_v2() with its identity instead); an object compiled before the check records
    another identity than this runtime, whose sources include this function, so it is refused (issue #6898)
*/
extern "C" DLLEXPORT int qore_aot_script_register(QoreProgram* tpgm, const uint8_t* metadata, int metadata_len,
        const char* label, const QoreAOTFunc* functions, int num_functions) {
    std::string identity;
    try {
        identity = qore_aot_script_image_identity(metadata, metadata_len);
    } catch (const std::bad_alloc&) {
        // no exception leaves the C function: the object is refused
        return qore_aot_script_refuse(tpgm, "<unknown: out of memory reading the image>", label);
    }
    return qore_aot_script_register_v2(identity.empty() ? nullptr : identity.c_str(), tpgm, metadata, metadata_len,
        label, functions, num_functions);
}

//! The native registration of a script object compiled before the AOT runtime identity check of script objects
/** see qore_aot_script_register() */
extern "C" DLLEXPORT int qore_aot_script_register_native(QoreProgram* tpgm, const uint8_t* metadata,
        int metadata_len, const char* label, const QoreAOTFunc* functions, int num_functions) {
    std::string identity;
    try {
        identity = qore_aot_script_image_identity(metadata, metadata_len);
    } catch (const std::bad_alloc&) {
        // no exception leaves the C function: the object is refused
        return qore_aot_script_refuse(tpgm, "<unknown: out of memory reading the image>", label);
    }
    return qore_aot_script_register_native_v2(identity.empty() ? nullptr : identity.c_str(), tpgm, metadata,
        metadata_len, label, functions, num_functions);
}

// Phase 4 slice 10g: begin a batch of deferred script registrations.
// Between begin and end, each qore_aot_script_register call only
// stashes (funcs, metadata, label) for the end-batch flush.  Multiple
// begin calls replace any prior
// unflushed state (with a warning) — a host error but non-fatal.
extern "C" DLLEXPORT void qore_aot_script_begin_batch(QoreProgram* tpgm) {
    if (!tpgm) {
        return;
    }
    AbstractQoreProgramExternalData* existing =
        tpgm->getExternalData(kAotScriptBatchKey);
    if (existing) {
        fprintf(stderr, "qore_aot_script_begin_batch: batch already "
            "active on %p, replacing (host error; forgotten end_batch?)\n",
            (void*)tpgm);
        AbstractQoreProgramExternalData* removed =
            tpgm->removeExternalData(kAotScriptBatchKey);
        if (removed) {
            // the C function has no sink: an exception is reported as unhandled (issue #6786)
            ExceptionSink xsink;
            qore_ext_data_deref(removed, &xsink);
            xsink.handleExceptions();
        }
    }
    tpgm->setExternalData(kAotScriptBatchKey, new AotScriptBatchState(tpgm));
}

// Phase 4 slice 10g: flush a batch.  Runs phase-2 cross-blob
// resolution (QoreAOTBinaryMultiDeserializer::resolveAll), then
// registers every blob's functions, then executes all init funcs as a
// single cross-blob fixpoint.  If no batch is active, returns 0 (no-op).
//
// Init-func ordering: descriptors keep compile-time declaration order
// within each blob and batch insertion order across blobs.  The combined
// execution lets executeInitFunctions() retry earlier descriptors after
// later fragments have populated their dependencies, matching source parse
// behavior for split scripts where constants can depend on declarations in
// later files.
extern "C" DLLEXPORT int qore_aot_script_end_batch(QoreProgram* tpgm) {
    if (!tpgm) {
        return -1;
    }
    AbstractQoreProgramExternalData* ext =
        tpgm->removeExternalData(kAotScriptBatchKey);
    if (!ext) {
        return 0;  // no batch; no-op
    }
    std::unique_ptr<AotScriptBatchState> batch(
        static_cast<AotScriptBatchState*>(ext));
    // a script object of the batch was compiled for another runtime: nothing of the batch runs (issue #6898)
    if (batch->refused) {
        return 14;
    }

    ExceptionSink xsink;
    int rc = 0;

    // Phase-timing instrumentation (post-resolveAll register +
    // init-func execution passes).  MultiDeserializer reports its
    // own resolveAll phase breakdown via QORE_AOT_PHASE_TIMING in
    // its destructor; these counters cover the work that happens
    // AFTER resolveAll but inside end_batch.
    const bool time_on = q_env_is_set("QORE_AOT_PHASE_TIMING");
    auto now_us = [] () -> uint64_t {
        struct timespec ts;
        clock_gettime(CLOCK_MONOTONIC, &ts);
        return (uint64_t)ts.tv_sec * 1000000ULL + ts.tv_nsec / 1000ULL;
    };
    uint64_t us_register = 0;
    uint64_t us_init = 0;

    // the metadata of each blob is opened, checked against its checksum and decompressed once, and every section
    // reader below reads it from the blob's reader, which its deserializer session takes over (qore#6702); the
    // readers are indexed like batch->deferred, and native-only blobs have none here
    std::vector<std::unique_ptr<QoreAOTBinaryReader>> blob_readers(batch->deferred.size());

    {
        size_t setup_cancel_i = 0;
        for (size_t i = 0; i < batch->deferred.size(); ++i) {
            auto& d = batch->deferred[i];
            if (d.native_only) {
                continue;
            }
            if (setup_cancel_i && !(setup_cancel_i % 100)
                    && qore_check_cancel(&xsink, "AOT script batch module setup")) {
                xsink.handleExceptions();
                return 8;
            }

            // metadata that cannot be opened is reported by the module-command replay, the first reader that fails
            // on it
            auto reader = std::make_unique<QoreAOTBinaryReader>();
            std::string open_error;
            const bool metadata_open = reader->open(d.metadata, static_cast<uint32_t>(d.metadata_len), open_error);

            if (metadata_open) {
                std::vector<std::string> prepended, appended;
                std::string mp_error;
                if (readModulePathLists(*reader, prepended, appended, mp_error)) {
                    applyModulePathListsToProgram(tpgm, prepended, appended);
                }
            }

            std::string cmd_error;
            if (!metadata_open) {
                setAOTModuleCommandOpenError(d.label.c_str(), open_error, cmd_error);
            }
            if (!metadata_open || !applyAOTModuleCommandsToProgram(tpgm, *reader,
                    d.label.c_str(), cmd_error,
                    static_cast<bool>(qore_program_private::get(*tpgm)->pwo.parse_options & PO_NO_LOCALE_CONTROL))) {
                fprintf(stderr, "qore_aot_script_end_batch(%s): "
                    "module-command replay failed: %s\n",
                    d.label.c_str(), cmd_error.c_str());
                return 6;
            }
            blob_readers[i] = std::move(reader);
            ++setup_cancel_i;
        }
    }

    // Load module dependencies for every deferred blob BEFORE entering the
    // parse-context helper.  Each blob's dependency list comes from the AOT
    // compile-time featureList capture; running them through MM.runTimeLoadModule
    // funnels module-contributed namespaces through QoreBuiltinModule::addToProgramImpl,
    // which is what populates featureList/committedFeatureList.  Without this step,
    // a subsequent runtime load_module(name) call (e.g. defensive load_module("json")
    // in a binary that also has %requires json) cannot hit the lock-free fast path,
    // goes through the slow path, and tries to re-register namespaces that the AOT
    // metadata-deserialization step below would otherwise leave invisible to the
    // feature tracker - raising "Namespace 'X' already exists in '::Qore'".
    // Mirrors qore_aot_run_v2 / qore_aot_module_init_v3.
    {
        size_t dep_cancel_i = 0;
        // true if a dependency could not be loaded or its initialization failed: the other dependencies are loaded, and
        // their initialization runs, before the scripts fail, as in the interpreter
        bool dep_failed = false;
        for (size_t i = 0; i < batch->deferred.size(); ++i) {
            auto& d = batch->deferred[i];
            if (d.native_only) {
                continue;
            }
            if (dep_cancel_i && !(dep_cancel_i % 100)
                    && qore_check_cancel(&xsink, "AOT script batch dependency load")) {
                xsink.handleExceptions();
                return 11;
            }
            std::vector<std::string> deps;
            std::string dep_error;
            // the setup opened every blob of the batch, which this function removed from the Program before its
            // loops, so that no blob can be added to it
            assert(i < blob_readers.size() && blob_readers[i]);
            if (i >= blob_readers.size() || !blob_readers[i]) {
                fprintf(stderr, "qore_aot_script_end_batch(%s): internal error: the metadata of the script was not "
                    "opened\n", d.label.c_str());
                return 14;
            }
            if (readDependencies(*blob_readers[i], deps, dep_error)) {
                size_t dep_load_i = 0;
                for (const std::string& dep : deps) {
                    if (dep_load_i && !(dep_load_i % 100)
                            && qore_check_cancel(&xsink, "AOT script batch dependency module load")) {
                        xsink.handleExceptions();
                        return 12;
                    }
                    int dep_rc = MM.runTimeLoadModule(&xsink, dep.c_str(), tpgm);
                    if (dep_rc < 0 || xsink.isException()) {
                        printd(2, "qore_aot_script_end_batch(%s): dependency '%s' load "
                            "error (rc=%d)\n", d.label.c_str(), dep.c_str(), dep_rc);
                        if (aotRequiredDepFailure(dep.c_str(), tpgm) == AOTDepLoadFailure::INIT_FAILED) {
                            // the initialization of the module failed: its exception is reported and the
                            // script fails, as in the interpreter (qore#6217)
                            if (!xsink.isException()) {
                                xsink.raiseException("AOT-ERROR", "the initialization of module '%s', which "
                                    "the AOT-compiled script (%s) requires, failed", dep.c_str(),
                                    qore_caller_msg_path(d.label.c_str()).c_str());
                            }
                            xsink.handleExceptions();
                            dep_failed = true;
                            ++dep_load_i;
                            continue;
                        }
                        if (aotRequiredDepUnavailable(dep.c_str())) {
                            // the dependency's own load exception is reported with the error (qore#6217)
                            xsink.raiseException("AOT-ERROR",
                                "the AOT-compiled script (%s) requires module '%s', which could not be "
                                "loaded; the script was AOT-compiled against '%s' (its compiled code "
                                "references that module's symbols) and cannot be loaded without it",
                                qore_caller_msg_path(d.label.c_str()).c_str(), dep.c_str(), dep.c_str());
                            xsink.handleExceptions();
                            dep_failed = true;
                            ++dep_load_i;
                            continue;
                        }
                        if (xsink.isException()) {
                            // A dependency initializer failed (not a circular/in-progress load): report the real error
                            // and fail the script batch (qore#9747).
                            xsink.handleExceptions();
                            dep_failed = true;
                            ++dep_load_i;
                            continue;
                        }
                        xsink.clear();
                        // else: circular/in-progress dependency (still registered) - tolerate.
                    }
                    ++dep_load_i;
                }
            }
            if (!dep_failed && !aotCheckModuleVersions(*blob_readers[i], xsink)) {
                xsink.handleExceptions();
                return 13;
            }
            ++dep_cancel_i;
        }
        if (dep_failed) {
            return 13;
        }
    }

    {
        ProgramRuntimeParseContextHelper pch(&xsink, tpgm);
        // the variants resolved while loading are checked against the loaded code's own parse options, as the
        // parser checks them for the same source, not against those of the code that triggered the load (#5556);
        // this ends before the scripts' initialization code runs
        std::optional<LoadTimeParseOptionsHelper> load_poh(std::in_place, tpgm->getParseOptions());
        if (xsink.isException()) {
            xsink.handleExceptions();
            return 2;
        }

        size_t cancel_i = 0;
        for (size_t i = 0; i < batch->deferred.size(); ++i) {
            auto& d = batch->deferred[i];
            if (d.native_only) {
                continue;
            }
            if (cancel_i && !(cancel_i % 100)
                    && qore_check_cancel(&xsink, "AOT script batch metadata deserialization")) {
                xsink.handleExceptions();
                return 9;
            }
            std::string err;
            // the session takes over the reader that the setup opened
            std::unique_ptr<QoreAOTBinaryReader> reader;
            if (i < blob_readers.size()) {
                reader = std::move(blob_readers[i]);
            }
            // the setup opened every blob of the batch (see above)
            assert(reader);
            if (!reader) {
                fprintf(stderr, "qore_aot_script_end_batch(%s): internal error: the metadata of the script was not "
                    "opened\n", d.label.c_str());
                return 14;
            }
            if (!batch->mdes.addBlob(std::move(*reader), err)) {
                fprintf(stderr, "qore_aot_script_end_batch(%s): "
                    "addBlob failed: %s\n", d.label.c_str(), err.c_str());
                return 7;
            }
            ++cancel_i;
        }

        // Phase 2: cross-blob resolution.
        std::string resolve_err;
        // the loader resolves the signatures of the binaries' functions and methods
        [[maybe_unused]] QoreAOTLoadSignatureResolveHelper resolve_helper;
        if (!batch->mdes.resolveAll(resolve_err)) {
            fprintf(stderr, "qore_aot_script_end_batch: resolveAll "
                "failed: %s\n", resolve_err.c_str());
            return 3;
        }

        // Per-blob registration.  Each session owns
        // a reader; registerAOTFunctionsFromSlotMaps needs that
        // reader to enumerate slot-map functions.  Init-function
        // contexts/descriptors are collected and executed only after every
        // fragment has registered its callable bodies so cross-fragment
        // constant/static dependencies can be retried in one fixpoint.
        qore_program_private* pp = qore_program_private::get(*tpgm);
        qore_ns_private* root_ns = qore_ns_private::get(*pp->RootNS);

        const size_t n = batch->deferred.size();
        size_t metadata_blobs = 0;
        size_t count_cancel_i = 0;
        for (const auto& d : batch->deferred) {
            if (count_cancel_i && !(count_cancel_i % 100)
                    && qore_check_cancel(&xsink, "AOT script batch metadata count")) {
                xsink.handleExceptions();
                return 2;
            }
            ++count_cancel_i;
            if (!d.native_only) {
                ++metadata_blobs;
            }
        }
        if (metadata_blobs != batch->mdes.sessionCount()) {
            fprintf(stderr, "qore_aot_script_end_batch: internal: "
                "metadata=%zu vs sessions=%zu mismatch\n",
                metadata_blobs, batch->mdes.sessionCount());
            return 4;
        }

        std::vector<AOTInitFuncExecInfo> batch_init_contexts;
        std::vector<AOTInitFuncDescriptor> batch_init_descriptors;

        size_t session_idx = 0;
        for (size_t i = 0; i < n; ++i) {
            auto& d = batch->deferred[i];
            if (d.native_only) {
                uint64_t t0 = time_on ? now_us() : 0;
                int native_rc = qore_aot_script_register_native_impl(tpgm,
                    d.metadata, d.metadata_len, d.label.c_str(),
                    d.functions, d.num_functions,
                    &batch_init_contexts, &batch_init_descriptors,
                    true);
                if (time_on) {
                    us_register += now_us() - t0;
                }
                if (native_rc != 0) {
                    fprintf(stderr, "qore_aot_script_end_batch(%s): "
                        "native register failed rc=%d\n",
                        d.label.c_str(), native_rc);
                    return native_rc;
                }
                continue;
            }
            std::unordered_map<std::string, const QoreAOTFunc*> func_map;
            if (d.functions) {
                for (int j = 0; j < d.num_functions; ++j) {
                    if (d.functions[j].name && d.functions[j].fn_ptr) {
                        func_map[d.functions[j].name] = &d.functions[j];
                    }
                }
            }
            std::vector<AOTInitFuncExecInfo> init_func_contexts;
            int registered = 0;
            auto& session = batch->mdes.session(session_idx++);
            std::vector<std::string> registration_errors;
            uint64_t t0 = time_on ? now_us() : 0;
            if (!func_map.empty()) {
                // the code of the program runs once it is loaded: the parts of its decompressed metadata that its
                // lazily built function contexts read are kept for them, not decompressed again (qore#6702)
                auto debug_metadata = makeAOTDebugMetadata(session.getReader(),
                    d.metadata, d.metadata_len, getAOTMetadataStorage(d.metadata, d.metadata_len, d.functions), true);
                qore_aot_note_registered_code(tpgm, session.getReader());
                registerAOTFunctionsFromSlotMaps(session.getReader(), root_ns,
                    tpgm, func_map, registered, &init_func_contexts,
                    session.getTypeResolver(), &registration_errors, debug_metadata,
                    false, nullptr, nullptr, &session);
            }
            if (time_on) {
                us_register += now_us() - t0;
            }
            printd(1, "qore_aot_script_end_batch(%s): registered %d/%d "
                "pre-compiled functions (%d init funcs)\n",
                d.label.c_str(), registered, d.num_functions,
                (int)init_func_contexts.size());
            if (!registration_errors.empty() || registered < d.num_functions) {
                std::string msg = makeAOTRegistrationFailureMessage(
                    d.label.c_str(), registered, d.num_functions, &func_map,
                    &registration_errors);
                fprintf(stderr, "qore_aot_script_end_batch: %s\n", msg.c_str());
                return 5;
            }

            if (!init_func_contexts.empty()) {
                std::vector<AOTInitFuncDescriptor> init_descriptors;
                std::string init_err;
                if (readInitFuncs(session.getReader(), init_descriptors, init_err)) {
                    if (!init_descriptors.empty()) {
                        batch_init_contexts.insert(batch_init_contexts.end(),
                            init_func_contexts.begin(), init_func_contexts.end());
                        batch_init_descriptors.insert(batch_init_descriptors.end(),
                            init_descriptors.begin(), init_descriptors.end());
                    }
                } else {
                    fprintf(stderr, "qore_aot_script_end_batch(%s): "
                        "init-func descriptor read failed: %s\n",
                        d.label.c_str(), init_err.c_str());
                    // no initializer of the file can run, so the program does not start
                    return 5;
                }
            }
        }
        load_poh.reset();
        if (!batch_init_contexts.empty() && !batch_init_descriptors.empty()) {
            ExceptionSink tch_xsink;
            ProgramThreadCountContextHelper tch(&tch_xsink, tpgm, false);
            if (tch_xsink.isException()) {
                tch_xsink.handleExceptions();
                // no initializer can run, so the program does not start
                return 6;
            } else {
                uint64_t t1 = time_on ? now_us() : 0;
                // the initializers are the script's own code: they run with its parse options, not with those of
                // the host code that registers it (qore#6189)
                LoadTimeParseOptionsHelper init_poh(tpgm->getParseOptions());
                // the init closure of a module of the script that raises an exception fails the batch, as the
                // interpreter fails the program (qore#6217)
                ExceptionSink init_xsink;
                executeInitFunctions(tpgm, batch_init_contexts,
                    batch_init_descriptors, "<script-batch>",
                    /*shadow_pgm=*/nullptr,
                    /*mod_path=*/nullptr,
                    /*write_shadow=*/true,
                    /*failure_sink=*/&init_xsink,
                    /*script_load=*/true);
                if (time_on) {
                    us_init += now_us() - t1;
                }
                if (init_xsink.isException()) {
                    init_xsink.handleExceptions();
                    return 7;
                }
            }
        }
        preInitStaticVarsInProgram(tpgm);
    }

    if (time_on) {
        fprintf(stderr, "[aot-timing] post-resolveAll: "
            "registerAOTFunctions=%lu us  executeInitFunctions=%lu us\n",
            (unsigned long)us_register, (unsigned long)us_init);
        fflush(stderr);
    }

    return rc;
}
