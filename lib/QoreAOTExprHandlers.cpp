/* -*- mode: c++ -*- */
/*
  QoreAOTExprHandlers.cpp

  Expression kind handlers for AOT binary serialization registry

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

  Note that the Qore library is dual-licensed under a choice of two
  licenses.
*/

#include <cstdint>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <qore/QoreRegexInterface.h>
#include "qore/intern/QoreAOT.h"
#include "qore/intern/QoreAOTBinary.h"
#include "qore/intern/QoreAOTExprRegistry.h"
#include "qore/intern/QoreIR.h"
#include "qore/intern/ConstantList.h"
#include "qore/intern/QoreParseListNode.h"
#include "qore/intern/Function.h"
#include "qore/intern/QoreClosureParseNode.h"
#include "qore/intern/qore_thread_intern.h"
#include "qore/intern/qore_program_private.h"
#include "qore/intern/QoreNamespaceIntern.h"
#include "qore/intern/QoreClassIntern.h"
#include "qore/intern/BackquoteNode.h"
#include "qore/intern/QoreDotEvalOperatorNode.h"
#include "qore/intern/QorePlusOperatorNode.h"
#include "qore/intern/QoreSquareBracketsOperatorNode.h"
#include "qore/intern/QoreSquareBracketsRangeOperatorNode.h"
#include "qore/intern/QoreExistsOperatorNode.h"
#include "qore/intern/QoreImplicitArgumentNode.h"
#include "qore/intern/QoreMinusOperatorNode.h"
#include "qore/intern/QoreKeysOperatorNode.h"
#include "qore/intern/QoreMultiplicationOperatorNode.h"
#include "qore/intern/QoreDivisionOperatorNode.h"
#include "qore/intern/QoreModuloOperatorNode.h"
#include "qore/intern/QorePlusEqualsOperatorNode.h"
#include "qore/intern/QoreMinusEqualsOperatorNode.h"
#include "qore/intern/QoreMultiplyEqualsOperatorNode.h"
#include "qore/intern/QoreDivideEqualsOperatorNode.h"
#include "qore/intern/QoreModuloEqualsOperatorNode.h"
#include "qore/intern/QoreAndEqualsOperatorNode.h"
#include "qore/intern/QoreOrEqualsOperatorNode.h"
#include "qore/intern/QoreXorEqualsOperatorNode.h"
#include "qore/intern/QoreShiftLeftEqualsOperatorNode.h"
#include "qore/intern/QoreShiftRightEqualsOperatorNode.h"
#include "qore/intern/QoreBinaryAndOperatorNode.h"
#include "qore/intern/QoreBinaryOrOperatorNode.h"
#include "qore/intern/QoreBinaryXorOperatorNode.h"
#include "qore/intern/QoreShiftLeftOperatorNode.h"
#include "qore/intern/QoreShiftRightOperatorNode.h"
#include "qore/intern/QoreImplicitElementNode.h"
#include "qore/intern/QoreInstanceOfOperatorNode.h"
#include "qore/intern/QoreRegexMatchOperatorNode.h"
#include "qore/intern/QoreRegexNMatchOperatorNode.h"
#include "qore/intern/QoreRegexExtractOperatorNode.h"
#include "qore/intern/QoreRegex.h"
#include "qore/intern/QorePreIncrementOperatorNode.h"
#include "qore/intern/QorePreDecrementOperatorNode.h"
#include "qore/intern/QorePostIncrementOperatorNode.h"
#include "qore/intern/QorePostDecrementOperatorNode.h"
#include "qore/intern/QoreIntPostIncrementOperatorNode.h"
#include "qore/intern/QoreIntPostDecrementOperatorNode.h"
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
#include "qore/intern/QoreLogicalNotOperatorNode.h"
#include "qore/intern/QoreNullCoalescingOperatorNode.h"
#include "qore/intern/QoreValueCoalescingOperatorNode.h"
#include "qore/intern/QoreQuestionMarkOperatorNode.h"
#include "qore/intern/QoreFoldlOperatorNode.h"
#include "qore/intern/QoreIterateOperatorNode.h"
#include "qore/intern/QoreMapOperatorNode.h"
#include "qore/intern/QoreMapSelectOperatorNode.h"
#include "qore/intern/QoreHashMapOperatorNode.h"
#include "qore/intern/QoreHashMapSelectOperatorNode.h"
#include "qore/intern/QoreSelectOperatorNode.h"
#include "qore/intern/QoreStreamingOperatorNode.h"
#include "qore/intern/FindNode.h"
#include "qore/intern/QoreElementsOperatorNode.h"
#include "qore/intern/QoreDeleteOperatorNode.h"
#include "qore/intern/QoreRemoveOperatorNode.h"
#include "qore/intern/QoreBackgroundOperatorNode.h"
#include "qore/intern/QoreTrimOperatorNode.h"
#include "qore/intern/QoreChompOperatorNode.h"
#include "qore/intern/QorePopOperatorNode.h"
#include "qore/intern/QoreShiftOperatorNode.h"
#include "qore/intern/QorePushOperatorNode.h"
#include "qore/intern/QoreUnshiftOperatorNode.h"
#include "qore/intern/QoreUnaryMinusOperatorNode.h"
#include "qore/intern/QoreUnaryPlusOperatorNode.h"
#include "qore/intern/QoreReadReferenceOperatorNode.h"
#include "qore/intern/QoreBinaryNotOperatorNode.h"
#include "qore/intern/QoreLogicalComparisonOperatorNode.h"
#include "qore/intern/QoreListAssignmentOperatorNode.h"
#include "qore/intern/QoreRangeOperatorNode.h"
#include "qore/intern/QoreAssignmentOperatorNode.h"
#include "qore/intern/ContextrefNode.h"
#include "qore/intern/ContextRowNode.h"
#include "qore/intern/ComplexContextrefNode.h"
#include "qore/intern/CallReferenceCallNode.h"
#include "qore/intern/qore_list_private.h"
#include <qore/QoreBigFloatNode.h>
#include <qore/QoreBigIntNode.h>
#include <qore/QoreNothingNode.h>
#include <qore/qore_thread.h>
#include "qore/intern/QoreHashKeyHelper.h"

static void makeExprDeserializedClosureIRNameUnique(QoreIRFunction& ir, const UserClosureVariant* variant) {
    static std::atomic<uint64_t> closure_ir_counter{0};
    ir.name += "@" + std::to_string(reinterpret_cast<uintptr_t>(variant))
        + "_" + std::to_string(closure_ir_counter.fetch_add(1));
}

// the delimiter of the serialized binding of the arguments of a named call, which comes first in the reference: the
// text of the reference after it (a signature, whose default values are any text) is never searched for a binding
static constexpr char QORE_AOT_NAMED_CALL_DELIM = '\x01';

std::string qore_aot_named_call_arg_prefix(const FunctionCallBase* call, bool with_map) {
    std::string rv;
    if (const name_vec_t* arg_names = call->getRuntimeArgNames()) {
        rv = QORE_AOT_NAMED_CALL_DELIM;
        rv += "argnames:";
        rv += std::to_string(arg_names->size());
        for (const std::string& name : *arg_names) {
            assert(name.find('\n') == std::string::npos && name.find(QORE_AOT_NAMED_CALL_DELIM) == std::string::npos);
            rv += "\n";
            rv += name;
        }
        rv += QORE_AOT_NAMED_CALL_DELIM;
        return rv;
    }
    const QoreListNode* args = call->getArgs();
    const qore_list_private* args_priv = args ? qore_list_private::get(args) : nullptr;
    if (with_map && args_priv && args_priv->hasCallArgEvalMap()) {
        rv = QORE_AOT_NAMED_CALL_DELIM;
        rv += "argmap:";
        rv += std::to_string(args_priv->getCallArgEvalResultSize());
        rv += ":";
        const std::vector<size_t>& pos_map = *args_priv->getCallArgEvalMap();
        for (size_t i = 0, e = pos_map.size(); i < e; ++i) {
            if (i) {
                rv += ",";
            }
            rv += std::to_string(pos_map[i]);
        }
        rv += QORE_AOT_NAMED_CALL_DELIM;
    }
    return rv;
}

std::string qore_aot_list_call_arg_eval_map_prefix(const QoreValue& val) {
    if (val.getType() != NT_LIST) {
        return std::string();
    }
    const QoreListNode* list = val.get<const QoreListNode>();
    const qore_list_private* lp = list ? qore_list_private::get(list) : nullptr;
    if (!lp || !lp->hasCallArgEvalMap()) {
        return std::string();
    }
    std::string rv;
    rv = QORE_AOT_NAMED_CALL_DELIM;
    rv += "argmap:";
    rv += std::to_string(lp->getCallArgEvalResultSize());
    rv += ":";
    const std::vector<size_t>& pos_map = *lp->getCallArgEvalMap();
    for (size_t i = 0, e = pos_map.size(); i < e; ++i) {
        if (i) {
            rv += ",";
        }
        rv += std::to_string(pos_map[i]);
    }
    rv += QORE_AOT_NAMED_CALL_DELIM;
    return rv;
}

int qore_aot_apply_list_call_arg_eval_map(QoreValue& arg_val, QoreAOTNamedCallArgs& named, std::string& error) {
    if (!named.has_map && !named.has_names) {
        return 0;
    }
    if (!named.has_map) {
        error = "unexpected runtime argnames on serialized list argument";
        return -1;
    }
    for (size_t pos : named.source_to_param) {
        if (pos >= named.result_size) {
            error = "invalid CallArgEvalMap parameter index on serialized list argument";
            return -1;
        }
    }
    if (arg_val.getType() == NT_PARSE_LIST) {
        QoreParseListNode* pln = arg_val.get<QoreParseListNode>();
        if (pln->size() != named.source_to_param.size()) {
            error = "CallArgEvalMap size mismatch on serialized QoreParseListNode";
            return -1;
        }
        QoreListNode* list = qore_list_private::newList(true);
        qore_list_private* lp = qore_list_private::get(*list);
        lp->reserve(pln->size());
        for (size_t i = 0, e = pln->size(); i < e; ++i) {
            lp->pushIntern(pln->swap(i, QoreValue()));
        }
        lp->setCallArgEvalMap(std::move(named.source_to_param), named.result_size);
        pln->deref();
        arg_val = list;
        return 0;
    }
    if (arg_val.getType() == NT_LIST) {
        QoreListNode* list = arg_val.get<QoreListNode>();
        if (list->size() != named.source_to_param.size()) {
            error = "CallArgEvalMap size mismatch on serialized QoreListNode";
            return -1;
        }
        qore_list_private::setNeedsEval(*list);
        qore_list_private::get(*list)->setCallArgEvalMap(std::move(named.source_to_param), named.result_size);
        return 0;
    }
    error = "expected a list argument for serialized CallArgEvalMap";
    return -1;
}

// parses a decimal number in [start, end); returns -1 if invalid
static int qore_aot_parse_size(const std::string& s, size_t start, size_t end, size_t& rv) {
    if (start >= end || end > s.size()) {
        return -1;
    }
    rv = 0;
    for (size_t i = start; i < end; ++i) {
        if (s[i] < '0' || s[i] > '9' || rv > (SIZE_MAX - 9) / 10) {
            return -1;
        }
        rv = rv * 10 + (s[i] - '0');
    }
    return 0;
}

int qore_aot_parse_named_call_arg_prefix(std::string& ref, QoreAOTNamedCallArgs& named) {
    // a reference without a binding never starts with the delimiter: it starts with a name
    if (ref.empty() || ref[0] != QORE_AOT_NAMED_CALL_DELIM) {
        return 0;
    }
    size_t end = ref.find(QORE_AOT_NAMED_CALL_DELIM, 1);
    if (end == std::string::npos) {
        return -1;
    }
    static constexpr const char* map_marker = "argmap:";
    static constexpr const char* names_marker = "argnames:";
    if (!ref.compare(1, strlen(map_marker), map_marker)) {
        size_t start = 1 + strlen(map_marker);
        size_t colon = ref.find(':', start);
        // a call has at most 65535 arguments (see the readers)
        if (colon == std::string::npos || colon > end || qore_aot_parse_size(ref, start, colon, named.result_size)
                || !named.result_size || named.result_size > 65535) {
            return -1;
        }
        // each parameter position is given at most once
        std::vector<bool> seen(named.result_size, false);
        size_t pos = colon + 1;
        while (pos < end) {
            size_t comma = ref.find(',', pos);
            size_t pend = (comma == std::string::npos || comma > end) ? end : comma;
            size_t p;
            if (qore_aot_parse_size(ref, pos, pend, p) || p >= named.result_size || seen[p]) {
                return -1;
            }
            seen[p] = true;
            named.source_to_param.push_back(p);
            pos = pend == end ? end : pend + 1;
        }
        if (named.source_to_param.empty()) {
            return -1;
        }
        named.has_map = true;
    } else if (!ref.compare(1, strlen(names_marker), names_marker)) {
        size_t start = 1 + strlen(names_marker);
        size_t pos = ref.find('\n', start);
        if (pos == std::string::npos || pos > end) {
            pos = end;
        }
        size_t count;
        // each name takes at least its line's newline
        if (qore_aot_parse_size(ref, start, pos, count) || !count || count > end - start) {
            return -1;
        }
        named.names.reserve(count);
        for (size_t i = 0; i < count; ++i) {
            if (pos >= end) {
                return -1;
            }
            size_t name_start = pos + 1;
            pos = ref.find('\n', name_start);
            if (pos == std::string::npos || pos > end) {
                pos = end;
            }
            named.names.push_back(ref.substr(name_start, pos - name_start));
        }
        if (pos != end) {
            return -1;
        }
        named.has_names = true;
    } else {
        return -1;
    }
    ref.erase(0, end + 1);
    return 0;
}

int qore_aot_apply_named_call_args(QoreValue& call, QoreAOTNamedCallArgs& named, std::string& error) {
    if (!named.has_names && !named.has_map) {
        return 0;
    }
    AbstractQoreNode* node = call.getInternalNode();
    // the call of a method of an object is the method call of the dot operator
    QoreDotEvalOperatorNode* dot = node ? dynamic_cast<QoreDotEvalOperatorNode*>(node) : nullptr;
    FunctionCallBase* fcb = dot ? static_cast<FunctionCallBase*>(dot->getMethodCall())
        : (node ? dynamic_cast<FunctionCallBase*>(node) : nullptr);
    if (!fcb) {
        error = "the named call is not a call that can bind its arguments";
        return -1;
    }
    // the binding has one entry for each argument
    size_t nargs = fcb->getArgs() ? fcb->getArgs()->size() : 0;
    if ((named.has_names && named.names.size() != nargs)
            || (named.has_map && named.source_to_param.size() != nargs)) {
        error = "the binding of the named call does not match the number of its arguments";
        return -1;
    }
    if (named.has_map) {
        fcb->setCallArgEvalMap(std::move(named.source_to_param), named.result_size);
        return 0;
    }
    fcb->setRuntimeArgNames(std::move(named.names));
    // a function call resolved at run time by parameter name is of a class of its own
    if (FunctionCallNode* fcn = dot ? nullptr : dynamic_cast<FunctionCallNode*>(node)) {
        call = FunctionCallNode::makeRuntimeNamed(fcn);
    }
    return 0;
}

// ============================================================================
// FUNC_CALL (1)
// ============================================================================

static bool write_expr_func_call(AOTExprWriteCtx& ctx) {
    const AbstractQoreNode* node = ctx.expr.getInternalNode();
    if (auto* call = qore_get_function_call_node(node)) {
        ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::FUNC_CALL));
        // Emit the namespace-qualified name, not the bare base name.
        // Without qualification, a caller in namespace `OMQ` whose body
        // calls `Util::substitute_env_vars` serialized the same bare
        // string `"substitute_env_vars"` the runtime reader resolved
        // inside the current scope — which found `OMQ::substitute_env_vars`
        // (the calling wrapper itself) → infinite recursion, stack
        // overflow (observed live in `qrest -h` → `substitute_env_vars`
        // / `QorusClientBase.qmod`).  Qualified emission pins the
        // resolution to the same function the parser resolved at
        // compile time.
        const char* deferred_source_function = call->getAOTDeferredSourceFunction();
        const FunctionEntry* fe = deferred_source_function ? nullptr : call->getFunctionEntry();
        if (deferred_source_function) {
            ctx.writer.writeStringRef(deferred_source_function);
        } else if (fe && fe->getNamespace()) {
            // "Util::name"; "::name" in the root namespace
            std::string qualified = qore_aot_get_function_identity_name(fe);
            ctx.writer.writeStringRef(qualified.c_str());
        } else {
            // No resolved FE (rare — e.g. unresolved parse node) —
            // fall back to the bare name.  Reader tolerates both.
            ctx.writer.writeStringRef(call->getName());
        }
        if (!deferred_source_function) {
            // the arguments of a named call are written in source order (the order of their evaluation); the call
            // keeps the positions of their parameters (a call bound at parse time) or their names (a call resolved
            // at run time by parameter name) first
            ctx.writer.writeStringRef((qore_aot_named_call_arg_prefix(call)
                + qore_aot_get_function_call_signature_ref(call)).c_str());
        } else {
            ctx.writer.writeStringRef(QORE_AOT_DEFERRED_SOURCE_CALL_SLOT);
        }
        const QoreListNode* args = call->getArgs();
        const QoreParseListNode* pargs = call->getParseArgs();
        size_t arg_start = deferred_source_function ? 1 : 0;
        size_t total_args = args ? args->size() : (pargs ? pargs->size() : 0);
        size_t nargs = total_args > arg_start ? total_args - arg_start : 0;
        if (nargs > 255) {
            return false;
        }
        ctx.writer.writeU8(static_cast<uint8_t>(nargs));
        for (size_t j = 0; j < nargs; ++j) {
            const size_t arg_index = arg_start + j;
            const QoreValue arg = args ? args->retrieveEntry(arg_index) : pargs->get(arg_index);
            if (!::classifyAndWriteExpr(ctx.writer, arg,
                    ctx.parent_locals, ctx.parent_globals, ctx.const_reverse_map)) {
                return false;
            }
        }
        return true;
    }
    return false;
}

// ============================================================================
// SOURCE_LOCATION (122): the location of the call expression that follows (#5745)
// ============================================================================

//! not written through the registry: classifyAndWriteExpr() writes the location before a call
static bool write_expr_source_location(AOTExprWriteCtx& ctx) {
    return false;
}

//! Gives a call node read from an AOT image the location of the call
static void qore_aot_set_call_location(AbstractQoreNode* node, const QoreProgramLocation* loc) {
    if (auto* pn = dynamic_cast<ParseNode*>(node)) {
        pn->loc = loc;
    }
    // the frame of a method call through the dot operator is located at its method call node
    if (auto* dot = dynamic_cast<QoreDotEvalOperatorNode*>(node)) {
        if (MethodCallNode* m = dot->getMethodCall()) {
            m->loc = loc;
        }
    }
}

static QoreValue read_expr_source_location(AOTExprReadCtx& ctx) {
    const QoreProgramLocation* loc = qore_aot_read_source_location(ctx.reader, ctx.ptr, ctx.pgm);
    QoreValue v = readOneExpr(ctx.reader, ctx.ptr, ctx.end, ctx.error, ctx.pgm, ctx.locals, ctx.num_locals,
        ctx.globals, ctx.num_globals, ctx.local_owner_pgm);
    if (loc && ctx.error.empty() && v.hasNode()) {
        qore_aot_set_call_location(v.getInternalNode(), loc);
    }
    return v;
}

static QoreValue read_expr_func_call(AOTExprReadCtx& ctx) {
    const char* func_name = ctx.reader.readStringRef(ctx.ptr);
    const char* sig_ref = nullptr;
    if ((ctx.reader.getHeader().feature_flags & QORE_AOT_FEAT_FUNC_CALL_VARIANT) != 0) {
        sig_ref = ctx.reader.readStringRef(ctx.ptr);
    }
    QoreParseListNode* pln = nullptr;
    if ((ctx.reader.getHeader().feature_flags & QORE_AOT_FEAT_INLINE_CALL_ARGS) != 0) {
        uint8_t num_args = QoreAOTBinaryReader::readU8(ctx.ptr);
        if (num_args > 0) {
            pln = new QoreParseListNode(&loc_builtin);
            for (uint8_t j = 0; j < num_args; ++j) {
                std::string arg_err;
                QoreValue arg = readOneExpr(ctx.reader, ctx.ptr, ctx.end, arg_err, ctx.pgm,
                    ctx.locals, ctx.num_locals, ctx.globals, ctx.num_globals, ctx.local_owner_pgm);
                if (!arg_err.empty()) {
                    ctx.error = arg_err;
                    arg.discard(nullptr);
                    pln->deref();
                    return QoreValue();
                }
                pln->add(arg, &loc_builtin);
            }
        }
    }
    if (!func_name || !*func_name) {
        if (pln) {
            pln->deref();
        }
        ctx.error = "empty function name in inline FUNC_CALL expression";
        return QoreValue();
    }
    const FunctionEntry* fe = sig_ref && !strcmp(sig_ref, QORE_AOT_DEFERRED_SOURCE_CALL_SLOT)
        ? qore_aot_resolve_deferred_source_function_entry(ctx.pgm, func_name)
        : qore_aot_resolve_function_entry_for_slot(ctx.pgm, func_name);
    if (!fe) {
        QoreValue fallback = qore_aot_make_deferred_function_call(ctx.pgm, func_name, pln);
        pln = nullptr;
        if (!fallback.isNothing()) {
            return fallback;
        }
        ctx.error = "cannot resolve function '";
        ctx.error += func_name;
        ctx.error += "' in inline FUNC_CALL expression";
        return QoreValue();
    }
    // Match normal parsed calls: keep the resolved FunctionEntry, but do not
    // bake the deserialization program into the call node. Builtins must use
    // the active runtime program when they execute.
    FunctionCallNode* fcn = new FunctionCallNode(
        &loc_builtin, fe, pln);
    // the binding of the arguments of a named call is written first, before the signature and the explicit type
    // arguments (see qore_aot_named_call_arg_prefix())
    std::string sig_storage = sig_ref ? sig_ref : "";
    QoreAOTNamedCallArgs named;
    if (qore_aot_parse_named_call_arg_prefix(sig_storage, named)) {
        fcn->deref();
        ctx.error = "invalid named call arguments in inline FUNC_CALL expression for '";
        ctx.error += func_name;
        ctx.error += "'";
        return QoreValue();
    }
    if (sig_ref) {
        sig_ref = sig_storage.c_str();
    }
    // the signature reference: the variant, then the explicit type arguments of the call, if any (qore#5865)
    const char* type_args = qore_aot_find_call_type_args(sig_ref);
    const AbstractQoreFunctionVariant* variant = nullptr;
    if (sig_ref && strncmp(sig_ref, "sig:", 4) == 0) {
        std::string sig_text = type_args ? std::string(sig_ref + 4, type_args - sig_ref - 4) : std::string(sig_ref + 4);
        variant = fe->getFunction()->findVariantBySignatureText(sig_text.c_str());
        if (variant) {
            fcn->setVariant(variant);
        }
    }
    if (type_args) {
        const UserVariantBase* uvb = variant ? variant->getUserVariantBase() : nullptr;
        QoreTypeParamInstantiation inst;
        // the type arguments can name the type parameters of the code whose context is being built (qore#5733)
        if (!qore_aot_decode_call_type_args(ctx.pgm, type_args, uvb ? uvb->getUserSignature() : nullptr,
                qore_aot_get_type_param_owner(), inst)) {
            fcn->deref();
            ctx.error = "cannot resolve the explicit type arguments of the call of '";
            ctx.error += func_name;
            ctx.error += "' in inline FUNC_CALL expression";
            return QoreValue();
        }
        if (!inst.type_args.empty()) {
            fcn->setExplicitTypeParamInstantiation(std::move(inst));
        }
    }
    if (pln) {
        fcn->resolveParseArgs();
    }
    QoreValue rv(fcn);
    std::string named_error;
    if (qore_aot_apply_named_call_args(rv, named, named_error)) {
        rv.discard(nullptr);
        ctx.error = named_error + " in inline FUNC_CALL expression";
        return QoreValue();
    }
    return rv;
}

// ============================================================================
// SELF_METHOD_CALL (2)
// ============================================================================

static const QoreMethod* resolve_aot_self_method(const QoreClass* qc, const char* method_name,
        qore_class_private*& qcp) {
    qcp = qore_class_private::get(*const_cast<QoreClass*>(qc));
    // parseFindSelfMethod() calls initialize().  During AOT method/signature
    // deserialization that can commit a class before all of its methods have
    // been attached, which breaks later abstract-method registration.  Leave
    // pending AOT classes name-based until normal class commit/finalization.
    if (!qcp->initialized) {
        return nullptr;
    }
    const QoreMethod* m = qcp->parseFindSelfMethod(method_name);
    if (!m) {
        m = qc->findMethod(method_name);
        if (!m) {
            m = qc->findStaticMethod(method_name);
        }
    }
    return m;
}

static const char* aot_unqualified_method_name(const char* method_ref) {
    const char* method_name = method_ref;
    const char* last_sep = method_ref ? strrchr(method_ref, ':') : nullptr;
    if (last_sep && last_sep > method_ref && *(last_sep - 1) == ':') {
        method_name = last_sep + 1;
    }
    return method_name;
}

static const AbstractQoreFunctionVariant* resolve_aot_self_method_variant_by_ref(
        QoreProgram* pgm, const QoreMethod*& method, const QoreAOTStaticMethodRef& method_ref) {
    if (!method || !method_ref.sig_text) {
        return nullptr;
    }

    const QoreMethod* variant_method = method;
    if (method_ref.variant_class_path && *method_ref.variant_class_path) {
        const QoreClass* variant_qc = qore_aot_resolve_class_ref(pgm, method_ref.variant_class_path, false);
        if (variant_qc) {
            qore_class_private* variant_qcp = nullptr;
            const char* variant_method_name = aot_unqualified_method_name(method_ref.method_name);
            if (const QoreMethod* m = resolve_aot_self_method(variant_qc, variant_method_name, variant_qcp)) {
                variant_method = m;
            }
        }
    }

    MethodFunctionBase* mfb = qore_method_private::get(
        *const_cast<QoreMethod*>(variant_method))->getFunction();
    const AbstractQoreFunctionVariant* variant = mfb
        ? mfb->findVariantBySignatureText(method_ref.sig_text) : nullptr;
    if (variant) {
        method = variant_method;
    }
    return variant;
}

static QoreValue make_unresolved_aot_self_method_call(const char* method_ref, QoreParseListNode* pln,
        const QoreClass* qc, const qore_class_private* class_ctx) {
    SelfFunctionCallNode* sfcn = new SelfFunctionCallNode(&loc_builtin, strdup(method_ref), pln, qc, class_ctx);
    if (pln) {
        sfcn->resolveParseArgs();
    }
    return QoreValue(sfcn);
}

static bool write_expr_self_method_call(AOTExprWriteCtx& ctx) {
    const AbstractQoreNode* node = ctx.expr.getInternalNode();
    if (auto* call = qore_get_self_function_call_node(node)) {
        ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::SELF_METHOD_CALL));
        const QoreClass* qc = call->getRecordedClass();
        std::string class_ref = qore_aot_encode_class_ref(qc);
        ctx.writer.writeStringRef(class_ref.c_str());
        std::string method_ref = qore_aot_encode_self_method_ref(call, true);
        // the binding of the arguments of a named call is written first (see read_expr_method_call_named())
        method_ref.insert(0, qore_aot_named_call_arg_prefix(call));
        ctx.writer.writeStringRef(method_ref.c_str());
        const QoreListNode* args = call->getArgs();
        const QoreParseListNode* pargs = call->getParseArgs();
        size_t nargs = args ? args->size() : (pargs ? pargs->size() : 0);
        if (nargs > 255) {
            return false;
        }
        ctx.writer.writeU8(static_cast<uint8_t>(nargs));
        for (size_t j = 0; j < nargs; ++j) {
            const QoreValue arg = args ? args->retrieveEntry(j) : pargs->get(j);
            if (!::classifyAndWriteExpr(ctx.writer, arg,
                    ctx.parent_locals, ctx.parent_globals, ctx.const_reverse_map)) {
                return false;
            }
        }
        return true;
    }
    return false;
}

//! \a method_ref_str: the method reference without the binding of the arguments of a named call
static QoreValue read_expr_self_method_call_intern(AOTExprReadCtx& ctx, const char* method_ref_str) {
    const char* class_path = ctx.reader.readStringRef(ctx.ptr);
    ctx.reader.readStringRef(ctx.ptr);
    QoreAOTStaticMethodRef method_ref(method_ref_str);
    QoreParseListNode* pln = nullptr;
    if (ctx.reader.hasSelfCallArgs(false)) {
        uint8_t num_args = QoreAOTBinaryReader::readU8(ctx.ptr);
        if (num_args > 0) {
            pln = new QoreParseListNode(&loc_builtin);
            for (uint8_t j = 0; j < num_args; ++j) {
                std::string arg_err;
                QoreValue arg = readOneExpr(ctx.reader, ctx.ptr, ctx.end, arg_err, ctx.pgm,
                    ctx.locals, ctx.num_locals, ctx.globals, ctx.num_globals, ctx.local_owner_pgm);
                if (!arg_err.empty()) {
                    ctx.error = arg_err;
                    arg.discard(nullptr);
                    pln->deref();
                    return QoreValue();
                }
                pln->add(arg, &loc_builtin);
            }
        }
    }
    if (!method_ref.method_name || !*method_ref.method_name) {
        if (pln) {
            pln->deref();
        }
        return QoreValue();
    }
    const char* method_full_name = method_ref.method_name;
    const char* method_name = aot_unqualified_method_name(method_full_name);
    const QoreClass* qc = nullptr;
    if (class_path && *class_path) {
        qc = qore_aot_resolve_class_ref(ctx.pgm, class_path, false);
    }
    if (!qc) {
        if (pln) {
            pln->deref();
        }
        return QoreValue();
    }
    if (!strcmp(method_full_name, "copy")) {
        if (pln && pln->size()) {
            ctx.error = "implicit self copy() call cannot have arguments";
            pln->deref();
            return QoreValue();
        }
        return QoreValue(new SelfFunctionCallNode(&loc_builtin, strdup(method_full_name), pln, qc, true));
    }
    qore_class_private* qcp = nullptr;
    const QoreMethod* m = resolve_aot_self_method(qc, method_name, qcp);
    if (!m) {
        return make_unresolved_aot_self_method_call(method_full_name, pln, qc, qcp);
    }
    const AbstractQoreFunctionVariant* resolved_variant = nullptr;
    QoreTypeParamInstantiation type_param_instantiation;
    if (method_ref.sig_text) {
        resolved_variant = resolve_aot_self_method_variant_by_ref(ctx.pgm, m, method_ref);
    } else if (method_ref.arg_type_sig && *method_ref.arg_type_sig) {
        MethodFunctionBase* mfb = qore_method_private::get(*const_cast<QoreMethod*>(m))->getFunction();
        std::string variant_error;
        if (const AbstractQoreFunctionVariant* v = qore_aot_resolve_variant_from_arg_type_signature(ctx.pgm, mfb,
                method_ref.arg_type_sig, qcp, nullptr, &type_param_instantiation, variant_error)) {
            resolved_variant = v;
        }
    }
    if (m->isStatic()) {
        StaticMethodCallNode* smcn = new StaticMethodCallNode(&loc_builtin, m, pln);
        if (resolved_variant) {
            smcn->setVariant(resolved_variant);
            if (!type_param_instantiation.type_args.empty()) {
                smcn->setTypeParamInstantiation(std::move(type_param_instantiation));
            }
        }
        if (pln) {
            smcn->resolveParseArgs();
        }
        return QoreValue(smcn);
    }
    SelfFunctionCallNode* sfcn = new SelfFunctionCallNode(&loc_builtin, strdup(method_full_name), pln, m, qc, qcp);
    if (method_ref.abstract_self_call) {
        // as SelfFunctionCallNode::parseInitCall() marked it: a call to an abstract method is resolved at run time on
        // the object's class, with no variant (issue #5824)
        sfcn->setAbstractCall();
    } else if (resolved_variant && !static_cast<const MethodVariantBase*>(resolved_variant)->isAbstract()) {
        // an abstract variant is never bound to a call: parsing binds none
        sfcn->setVariant(resolved_variant);
        if (!type_param_instantiation.type_args.empty()) {
            sfcn->setTypeParamInstantiation(std::move(type_param_instantiation));
        }
    }
    if (pln) {
        sfcn->resolveParseArgs();
    }
    return QoreValue(sfcn);
}

// ============================================================================
// STATIC_METHOD_CALL (3)
// ============================================================================

static const QoreMethod* resolve_aot_static_method(const QoreClass* qc, const char* method_name) {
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
        if (++hierarchy_count % 100 == 0 && qore_check_cancel(nullptr, "AOT static method expression lookup")) {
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

static const QoreMethod* resolve_aot_instance_method(const QoreClass* qc, const char* method_name,
        const qore_class_private* class_ctx) {
    if (!qc || !method_name || !*method_name) {
        return nullptr;
    }

    ClassAccess access = Public;
    const qore_class_private* priv = qore_class_private::get(*qc);
    // A deferred Base::method() in a member initializer can name an instance method.  The loader has
    // registered the methods but has not initialized the classes yet (qore#9270).  As for method references,
    // find the method without initializing its class, retaining the runtime access check.
    if (!priv->initialized) {
        const QoreMethod* m = qore_aot_find_loading_method(qc, method_name, false);
        return m ? priv->doRuntimeMethodAccess(m, access, m->getAccess(), class_ctx) : nullptr;
    }
    return priv->runtimeFindCommittedMethod(method_name, access, class_ctx);
}

static constexpr const char* AOT_EXPR_CLASS_REF_MODULE_PREFIX = "@qore-module:";
static constexpr size_t AOT_EXPR_CLASS_REF_MODULE_PREFIX_LEN = 13;

static const char* aot_expr_class_ref_path(const char* class_ref) {
    if (!class_ref) {
        return nullptr;
    }
    if (!strncmp(class_ref, AOT_EXPR_CLASS_REF_MODULE_PREFIX, AOT_EXPR_CLASS_REF_MODULE_PREFIX_LEN)) {
        const char* module_start = class_ref + AOT_EXPR_CLASS_REF_MODULE_PREFIX_LEN;
        const char* sep = strchr(module_start, '\n');
        if (sep) {
            return sep + 1;
        }
    }
    return class_ref;
}

static QoreParseListNode* aot_expr_args_list_to_parse_args(QoreListNode*& args_list) {
    if (!args_list) {
        return nullptr;
    }

    QoreParseListNode* pln = new QoreParseListNode(&loc_builtin);
    ConstListIterator li(args_list);
    while (li.next()) {
        QoreValue v = li.getValue();
        v.refSelf();
        pln->add(v, &loc_builtin);
    }
    args_list->deref(nullptr);
    args_list = nullptr;
    return pln;
}

static QoreValue make_unresolved_aot_static_method_call(const char* class_path,
        const char* method_name, QoreListNode*& args_list) {
    const char* source_class_path = aot_expr_class_ref_path(class_path);
    if (!qore_aot_should_defer_source_symbol(&loc_builtin, source_class_path, QoreAOTSourceSymbolKind::Class)) {
        return QoreValue();
    }

    std::string scope_path(source_class_path);
    scope_path += "::";
    scope_path += method_name;
    QoreParseListNode* pln = aot_expr_args_list_to_parse_args(args_list);
    StaticMethodCallNode* smcn = new StaticMethodCallNode(&loc_builtin, new NamedScope(strdup(scope_path.c_str())),
        pln);
    if (pln) {
        smcn->resolveParseArgs();
    }
    return QoreValue(smcn);
}

static bool write_expr_static_method_call(AOTExprWriteCtx& ctx) {
    const AbstractQoreNode* node = ctx.expr.getInternalNode();
    if (auto* call = qore_get_static_method_call_node(node)) {
        ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::STATIC_METHOD_CALL));
        const QoreMethod* method = call->getMethod();
        if (method) {
            const QoreClass* qc = method->getClass();
            std::string class_ref = qore_aot_encode_class_ref(qc);
            ctx.writer.writeStringRef(class_ref.c_str());
        } else {
            std::string class_ref = call->getClassPath();
            ctx.writer.writeStringRef(class_ref.c_str());
        }
        const AbstractQoreFunctionVariant* variant = call->getVariant();
        std::string method_ref = qore_aot_encode_static_method_ref(call->getName(), variant,
            variant ? nullptr : &call->getParsedArgTypeInfo(), call->getExplicitTypeParamInstantiation());
        // the binding of the arguments of a named call is written first (see read_expr_method_call_named())
        method_ref.insert(0, qore_aot_named_call_arg_prefix(call));
        ctx.writer.writeStringRef(method_ref.c_str());
        if ((ctx.writer.feature_flags & QORE_AOT_FEAT_STATIC_CALL_RECEIVER_TYPE) != 0) {
            ctx.writer.writeStringRef(qore_get_aot_serializable_type_path(call->getReceiverTypeInfo()).c_str());
        }
        // Serialize method args
        const QoreListNode* args = call->getArgs();
        const QoreParseListNode* pargs = call->getParseArgs();
        size_t nargs = args ? args->size() : (pargs ? pargs->size() : 0);
        if (nargs > 255) {
            return false;
        }
        if (nargs > 0) {
            ctx.writer.writeU8(static_cast<uint8_t>(nargs));
            for (size_t j = 0; j < nargs; ++j) {
                const QoreValue arg = args ? args->retrieveEntry(j) : pargs->get(j);
                if (!::classifyAndWriteExpr(ctx.writer, arg,
                        ctx.parent_locals, ctx.parent_globals, ctx.const_reverse_map)) {
                    return false;
                }
            }
        } else {
            ctx.writer.writeU8(0);
        }
        return true;
    }
    return false;
}

//! \a method_ref_str: the method reference without the binding of the arguments of a named call
static QoreValue read_expr_static_method_call_intern(AOTExprReadCtx& ctx, const char* method_ref_str) {
    const char* class_path = ctx.reader.readStringRef(ctx.ptr);
    ctx.reader.readStringRef(ctx.ptr);
    QoreAOTStaticMethodRef method_ref(method_ref_str);
    const char* receiver_type_path = nullptr;
    if ((ctx.reader.getHeader().feature_flags & QORE_AOT_FEAT_STATIC_CALL_RECEIVER_TYPE) != 0) {
        receiver_type_path = ctx.reader.readStringRef(ctx.ptr);
    }
    uint8_t num_args = QoreAOTBinaryReader::readU8(ctx.ptr);
    QoreListNode* args_list = nullptr;
    if (num_args > 0) {
        args_list = qore_list_private::newList(true);
        for (uint8_t j = 0; j < num_args; ++j) {
            std::string arg_err;
            QoreValue arg = readOneExpr(ctx.reader, ctx.ptr, ctx.end, arg_err, ctx.pgm,
                ctx.locals, ctx.num_locals, ctx.globals, ctx.num_globals, ctx.local_owner_pgm);
            if (!arg_err.empty()) {
                ctx.error = arg_err;
                args_list->deref(nullptr);
                return QoreValue();
            }
            args_list->push(arg, nullptr);
        }
    }
    if (!class_path || !*class_path || !method_ref.method_name || !*method_ref.method_name) {
        if (args_list) {
            args_list->deref(nullptr);
        }
        ctx.error = "missing class or method in inline STATIC_METHOD_CALL expression";
        return QoreValue();
    }
    auto makeFunctionCall = [&](const FunctionEntry* fe) -> QoreValue {
        if (!fe) {
            return QoreValue();
        }
        QoreParseListNode* pln = aot_expr_args_list_to_parse_args(args_list);
        FunctionCallNode* fcn = new FunctionCallNode(&loc_builtin, fe, pln);
        QoreFunction* func = fe->getFunction();
        if (method_ref.sig_text) {
            if (const AbstractQoreFunctionVariant* v = func
                    ? func->findVariantBySignatureText(method_ref.sig_text) : nullptr) {
                fcn->setVariant(v);
            }
        } else if (method_ref.arg_type_sig && *method_ref.arg_type_sig) {
            QoreTypeParamInstantiation type_param_instantiation;
            std::string variant_error;
            if (const AbstractQoreFunctionVariant* v = qore_aot_resolve_variant_from_arg_type_signature(ctx.pgm,
                    func, method_ref.arg_type_sig, nullptr, nullptr, &type_param_instantiation, variant_error)) {
                fcn->setVariant(v);
                fcn->setTypeParamInstantiation(std::move(type_param_instantiation));
            }
        }
        if (pln) {
            fcn->resolveParseArgs();
        }
        return QoreValue(fcn);
    };

    const QoreClass* qc = qore_aot_resolve_class_ref(ctx.pgm, class_path, false);
    if (!qc) {
        if (const FunctionEntry* fe = qore_aot_resolve_function_entry_for_static_call_fallback(
                ctx.pgm, nullptr, class_path, method_ref.method_name)) {
            return makeFunctionCall(fe);
        }
        QoreValue deferred = make_unresolved_aot_static_method_call(class_path, method_ref.method_name, args_list);
        if (!deferred.isNothing()) {
            return deferred;
        }
        if (args_list) {
            args_list->deref(nullptr);
        }
        ctx.error = "cannot resolve class '";
        ctx.error += class_path;
        ctx.error += "' in inline STATIC_METHOD_CALL expression";
        return QoreValue();
    }
    const QoreMethod* m = qore_aot_local_static_call(qc, method_ref);
    if (!m) {
        m = resolve_aot_static_method(qc, method_ref.method_name);
    }
    if (!m) {
        m = resolve_aot_instance_method(qc, method_ref.method_name, nullptr);
    }
    if (!m) {
        if (const FunctionEntry* fe = qore_aot_resolve_function_entry_for_static_call_fallback(
                ctx.pgm, qc, class_path, method_ref.method_name)) {
            return makeFunctionCall(fe);
        }
        if (args_list) {
            args_list->deref(nullptr);
        }
        ctx.error = "cannot resolve class-qualified method '";
        ctx.error += class_path;
        ctx.error += "::";
        ctx.error += method_ref.method_name;
        ctx.error += "' in inline STATIC_METHOD_CALL expression";
        return QoreValue();
    }
    const AbstractQoreFunctionVariant* resolved_variant = nullptr;
    if (method_ref.sig_text) {
        resolved_variant = qore_aot_resolve_static_method_variant(ctx.pgm, m, method_ref, false);
    }
    const QoreTypeInfo* receiver_type_info = nullptr;
    if (receiver_type_path && *receiver_type_path) {
        QoreAOTTypeResolver type_resolver(ctx.pgm);
        std::string type_error;
        // the receiver of a call in a generic function can have its type parameters (qore#6308)
        receiver_type_info = type_resolver.resolveForSignature(receiver_type_path, type_error,
            qore_aot_get_type_param_owner());
        if (!receiver_type_info || !type_error.empty()) {
            ctx.error = "cannot resolve static method receiver type '";
            ctx.error += receiver_type_path;
            ctx.error += "'";
            if (!type_error.empty()) {
                ctx.error += ": ";
                ctx.error += type_error;
            }
            if (args_list) {
                args_list->deref(nullptr);
            }
            return QoreValue();
        }
    }
    QoreParseListNode* pln = nullptr;
    if (args_list) {
        pln = aot_expr_args_list_to_parse_args(args_list);
    }

    AbstractFunctionCallNode* call_node = nullptr;
    if (m->isStatic()) {
        StaticMethodCallNode* smcn = new StaticMethodCallNode(&loc_builtin, m, pln);
        smcn->setReceiverTypeInfo(receiver_type_info);
        call_node = smcn;
    } else {
        std::string qualified_method_name = qc->getNamespacePath();
        if (!qualified_method_name.empty()) {
            qualified_method_name += "::";
        }
        qualified_method_name += method_ref.method_name;
        call_node = new SelfFunctionCallNode(&loc_builtin, strdup(qualified_method_name.c_str()), pln, m, qc,
            qore_class_private::get(*const_cast<QoreClass*>(qc)));
    }
    if (pln) {
        call_node->resolveParseArgs();
    }
    if (method_ref.sig_text) {
        if (resolved_variant) {
            call_node->setVariant(resolved_variant);
        }
    } else if (method_ref.arg_type_sig && *method_ref.arg_type_sig) {
        MethodFunctionBase* mfb = qore_method_private::get(*const_cast<QoreMethod*>(m))->getFunction();
        QoreTypeParamInstantiation type_param_instantiation;
        std::string variant_error;
        if (const AbstractQoreFunctionVariant* v = qore_aot_resolve_variant_from_arg_type_signature(ctx.pgm, mfb,
                method_ref.arg_type_sig, nullptr, receiver_type_info, &type_param_instantiation, variant_error)) {
            call_node->setVariant(v);
            call_node->setTypeParamInstantiation(std::move(type_param_instantiation));
        }
    }
    return QoreValue(call_node);
}

//! Sets the explicit type arguments of a serialized method or static call on the call read (qore#5865)
/** @param method_ref_str the method reference of the call, which carries its explicit type arguments, if any
*/
static QoreValue aot_apply_method_ref_type_args(AOTExprReadCtx& ctx, QoreValue rv, const char* method_ref_str) {
    if (!rv.hasNode() || !method_ref_str) {
        return rv;
    }
    QoreAOTStaticMethodRef method_ref(method_ref_str);
    if (!method_ref.explicit_type_args_present) {
        return rv;
    }
    auto* call = dynamic_cast<FunctionCallBase*>(rv.getInternalNode());
    // the type arguments can name the type parameters of the code whose context is being built (qore#5733)
    if (!call || !qore_aot_apply_explicit_type_args(*call, method_ref, ctx.pgm, qore_aot_get_type_param_owner())) {
        rv.discard(nullptr);
        ctx.error = "cannot resolve the explicit type arguments of the call of '";
        ctx.error += method_ref.method_name ? method_ref.method_name : "";
        ctx.error += "' in an inline method call expression";
        return QoreValue();
    }
    return rv;
}

//! Reads a serialized self (SELF) or static method call: <class path> <method reference> ...
/** the method reference ends with the binding of the arguments of a named call, if any, which is removed before the
    reference is read and set on the call that is read (see qore_aot_named_call_arg_prefix())
*/
template <bool SELF>
static QoreValue read_expr_method_call_named(AOTExprReadCtx& ctx) {
    const uint8_t* refs = ctx.ptr;
    ctx.reader.readStringRef(refs);
    const char* method_ref_str = ctx.reader.readStringRef(refs);
    std::string method_ref_text = method_ref_str ? method_ref_str : "";
    QoreAOTNamedCallArgs named;
    if (qore_aot_parse_named_call_arg_prefix(method_ref_text, named)) {
        ctx.error = "invalid named call arguments in an inline method call expression";
        return QoreValue();
    }
    const char* ref = method_ref_str ? method_ref_text.c_str() : nullptr;
    QoreValue rv = SELF ? read_expr_self_method_call_intern(ctx, ref) : read_expr_static_method_call_intern(ctx, ref);
    rv = aot_apply_method_ref_type_args(ctx, rv, ref);
    if (!ctx.error.empty() || rv.isNothing()) {
        return rv;
    }
    std::string error;
    if (qore_aot_apply_named_call_args(rv, named, error)) {
        rv.discard(nullptr);
        ctx.error = error + " in an inline method call expression";
        return QoreValue();
    }
    return rv;
}

//! Reads a serialized self method call: <class path> <method reference> ...
static QoreValue read_expr_self_method_call(AOTExprReadCtx& ctx) {
    return read_expr_method_call_named<true>(ctx);
}

//! Reads a serialized static method call: <class path> <method reference> ...
static QoreValue read_expr_static_method_call(AOTExprReadCtx& ctx) {
    return read_expr_method_call_named<false>(ctx);
}


// ============================================================================
// NEW_OBJECT (4)
// ============================================================================

// Defaults can still be pending during AOT registration. Identify the overload by its declared types and ellipsis.
static std::string inline_constructor_key(const AbstractQoreFunctionVariant* variant) {
    return getVariantKey(variant->getSignature()->hasVarargs() ? "..." : "", variant);
}

std::string qore_aot_inline_constructor_ref(const FunctionCallBase* call, std::string class_ref,
        const char* deferred_signature) {
    std::string binding = qore_aot_named_call_arg_prefix(call);
    if (binding.empty()) {
        return class_ref;
    }
    binding += class_ref;
    // A name can select a different overload from the same positional values, even for an identity map.
    if (const AbstractQoreFunctionVariant* variant = call->getVariant()) {
        binding += '\n';
        binding += inline_constructor_key(variant);
    } else if (deferred_signature && *deferred_signature) {
        binding += '\n';
        binding += deferred_signature;
    }
    return binding;
}

const AbstractQoreFunctionVariant* qore_aot_find_constructor_variant(const QoreClass* qc, const char* signature) {
    const QoreMethod* method = qc->getConstructor();
    if (method) {
        QoreFunctionIterator i(*qore_method_private::get(*method)->getFunction());
        while (i.next()) {
            const AbstractQoreFunctionVariant* variant = i.getVariant();
            if (inline_constructor_key(variant) == signature) {
                return variant;
            }
        }
    }
    return nullptr;
}

static const AbstractQoreFunctionVariant* resolve_expr_constructor_variant(const QoreClass* qc,
        const QoreListNode* args, const char* class_path, std::string& error) {
    if (args && args->needs_eval()) {
        return nullptr;
    }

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

static bool write_expr_new_object(AOTExprWriteCtx& ctx) {
    const AbstractQoreNode* node = ctx.expr.getInternalNode();
    if (auto* vrn = dynamic_cast<const VarRefNewObjectNode*>(node)) {
        const QoreClass* qc = QoreTypeInfo::getUniqueReturnClass(vrn->getTypeInfo());
        if (qc) {
            ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::NEW_OBJECT));
            std::string class_ref = qore_aot_encode_class_ref(qc);
            ctx.writer.writeStringRef(qore_aot_inline_constructor_ref(vrn, std::move(class_ref)).c_str());
            if ((ctx.writer.feature_flags & QORE_AOT_FEAT_NEW_OBJECT_TYPEINFO) != 0) {
                ctx.writer.writeStringRef(qore_get_aot_serializable_type_path(vrn->getTypeInfo()).c_str());
            }
            const QoreListNode* args = vrn->getArgs();
            const QoreParseListNode* parse_args = vrn->getParseArgs();
            bool use_args = args && !args->empty();
            size_t nargs = use_args ? args->size() : (parse_args ? parse_args->size() : 0);
            if (nargs > 255) {
                return false;
            }
            ctx.writer.writeU8(static_cast<uint8_t>(nargs));
            for (size_t j = 0; j < nargs; ++j) {
                if (j && !(j % 100) && qore_check_cancel(nullptr, "AOT new-object argument serialization")) {
                    return false;
                }
                QoreValue arg = use_args ? args->retrieveEntry(j) : parse_args->get(j);
                if (!classifyAndWriteExpr(ctx.writer, arg,
                        ctx.parent_locals, ctx.parent_globals, ctx.const_reverse_map)) {
                    return false;
                }
            }
            return true;
        }
        if (vrn->isDynamicObjectConstruct()) {
            ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::NEW_OBJECT));
            ctx.writer.writeStringRef(qore_aot_inline_constructor_ref(vrn, vrn->getDynamicClassName()).c_str());
            if ((ctx.writer.feature_flags & QORE_AOT_FEAT_NEW_OBJECT_TYPEINFO) != 0) {
                ctx.writer.writeStringRef(qore_get_aot_serializable_type_path(vrn->getTypeInfo()).c_str());
            }
            const QoreListNode* args = vrn->getArgs();
            const QoreParseListNode* parse_args = vrn->getParseArgs();
            bool use_args = args && !args->empty();
            size_t nargs = use_args ? args->size() : (parse_args ? parse_args->size() : 0);
            if (nargs > 255) {
                return false;
            }
            ctx.writer.writeU8(static_cast<uint8_t>(nargs));
            for (size_t j = 0; j < nargs; ++j) {
                if (j && !(j % 100) && qore_check_cancel(nullptr, "AOT dynamic new-object argument serialization")) {
                    return false;
                }
                QoreValue arg = use_args ? args->retrieveEntry(j) : parse_args->get(j);
                if (!classifyAndWriteExpr(ctx.writer, arg,
                        ctx.parent_locals, ctx.parent_globals, ctx.const_reverse_map)) {
                    return false;
                }
            }
            return true;
        }
    }
    if (auto* no = dynamic_cast<const NewObjectCallNode*>(node)) {
        ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::NEW_OBJECT));
        const QoreClass* qc = no->getClass();
        std::string class_ref = qore_aot_encode_class_ref(qc);
        ctx.writer.writeStringRef(qore_aot_inline_constructor_ref(no, std::move(class_ref)).c_str());
        if ((ctx.writer.feature_flags & QORE_AOT_FEAT_NEW_OBJECT_TYPEINFO) != 0) {
            ctx.writer.writeStringRef(qore_get_aot_serializable_type_path(no->getObjectTypeInfo()).c_str());
        }
        const QoreListNode* args = no->getArgs();
        const QoreParseListNode* parse_args = no->getParseArgs();
        bool use_args = args && !args->empty();
        size_t nargs = use_args ? args->size() : (parse_args ? parse_args->size() : 0);
        if (nargs > 255) {
            return false;
        }
        ctx.writer.writeU8(static_cast<uint8_t>(nargs));
        for (size_t j = 0; j < nargs; ++j) {
            if (j && !(j % 100) && qore_check_cancel(nullptr, "AOT new-object argument serialization")) {
                return false;
            }
            QoreValue arg = use_args ? args->retrieveEntry(j) : parse_args->get(j);
            if (!classifyAndWriteExpr(ctx.writer, arg,
                    ctx.parent_locals, ctx.parent_globals, ctx.const_reverse_map)) {
                return false;
            }
        }
        return true;
    }
    return false;
}

static QoreValue make_deferred_object_call(AOTExprReadCtx& ctx, const char* class_path,
        QoreListNode* args_list, const QoreTypeInfo* object_type_info, const char* signature) {
    if (!class_path || !*class_path) {
        if (args_list) {
            args_list->deref(nullptr);
        }
        return QoreValue();
    }

    QoreParseListNode* pln = new QoreParseListNode(&loc_builtin);
    if (args_list) {
        ConstListIterator li(args_list);
        while (li.next()) {
            QoreValue v = li.getValue();
            v.refSelf();
            pln->add(v, &loc_builtin);
        }
        args_list->deref(nullptr);
    }

    ScopedObjectCallNode* socn = new ScopedObjectCallNode(&loc_builtin, class_path, pln, object_type_info, ctx.pgm);
    if (signature) {
        socn->aot_constructor_signature = signature;
    }
    if (pln) {
        socn->resolveParseArgs();
    }
    return QoreValue(socn);
}

static QoreValue read_inline_constructor(AOTExprReadCtx& ctx, const char* class_path, bool scoped,
        const char* signature = nullptr) {
    const QoreTypeInfo* object_type_info = nullptr;
    if (ctx.reader.hasNewObjectTypeInfo()) {
        const char* object_type_path = ctx.reader.readStringRef(ctx.ptr);
        if (object_type_path && *object_type_path) {
            QoreAOTTypeResolver type_resolver(ctx.pgm);
            std::string type_error;
            // a type parameter of the generic function that the code is in (B<U> b() in sub f<U>()) is resolved as that
            // function's, so that the call's type arguments replace it (qore#6261)
            object_type_info = type_resolver.resolveForSignature(object_type_path, type_error,
                qore_aot_get_type_param_owner());
            if (!object_type_info || !type_error.empty()) {
                ctx.error = scoped ? "cannot resolve scoped-new-object type path '"
                    : "cannot resolve new-object type path '";
                ctx.error += object_type_path;
                ctx.error += "'";
                if (!type_error.empty()) {
                    ctx.error += ": ";
                    ctx.error += type_error;
                }
                return QoreValue();
            }
        }
    }
    uint8_t num_args = QoreAOTBinaryReader::readU8(ctx.ptr);
    QoreListNode* args_list = nullptr;
    if (num_args > 0) {
        args_list = qore_list_private::newList(true);
        for (uint8_t j = 0; j < num_args; ++j) {
            std::string arg_err;
            QoreValue arg = readOneExpr(ctx.reader, ctx.ptr, ctx.end, arg_err, ctx.pgm,
                ctx.locals, ctx.num_locals, ctx.globals, ctx.num_globals, ctx.local_owner_pgm);
            if (!arg_err.empty()) {
                ctx.error = arg_err;
                args_list->deref(nullptr);
                return QoreValue();
            }
            args_list->push(arg, nullptr);
        }
    }
    if (!class_path || !*class_path) {
        if (args_list) {
            args_list->deref(nullptr);
        }
        return QoreValue();
    }
    const QoreClass* qc = qore_aot_resolve_class_ref(ctx.pgm, class_path, false);
    const AbstractQoreFunctionVariant* variant = qc && signature ? qore_aot_find_constructor_variant(qc, signature)
        : nullptr;
    if (!qc || (signature && !variant)) {
        return make_deferred_object_call(ctx, class_path, args_list, object_type_info, signature);
    }
    std::string variant_err;
    if (!variant) {
        variant = resolve_expr_constructor_variant(qc, args_list, class_path, variant_err);
    }
    if (!variant_err.empty()) {
        if (args_list) {
            args_list->deref(nullptr);
        }
        ctx.error = variant_err;
        return QoreValue();
    }
    if (!scoped) {
        NewObjectCallNode* nocn = new NewObjectCallNode(qc, args_list, object_type_info);
        if (variant) {
            nocn->setVariant(variant);
        }
        return QoreValue(nocn);
    }
    // ScopedObjectCallNode expects QoreParseListNode, not QoreListNode
    QoreParseListNode* pln = nullptr;
    if (args_list) {
        pln = new QoreParseListNode(&loc_builtin);
        ConstListIterator li(args_list);
        while (li.next()) {
            QoreValue v = li.getValue();
            v.refSelf();
            pln->add(v, &loc_builtin);
        }
        args_list->deref(nullptr);
    }
    ScopedObjectCallNode* socn = new ScopedObjectCallNode(&loc_builtin, qc, pln, object_type_info);
    // Convert parse_args to args so evalImpl() doesn't hit the assertion
    if (pln) {
        socn->resolveParseArgs();
    }
    if (variant) {
        socn->setVariant(variant);
    }
    return QoreValue(socn);
}

// The class reference of a nested constructor carries the same source-to-parameter binding as an inline
// function call. Install it on the finished node, including a call whose class resolves only when evaluated.
static QoreValue read_constructor_call(AOTExprReadCtx& ctx, bool scoped) {
    const char* class_path = ctx.reader.readStringRef(ctx.ptr);
    if (!class_path || *class_path != QORE_AOT_NAMED_CALL_DELIM) {
        return read_inline_constructor(ctx, class_path, scoped);
    }
    std::string ref(class_path);
    QoreAOTNamedCallArgs named;
    if (qore_aot_parse_named_call_arg_prefix(ref, named) || !named.has_map || ref.empty()) {
        ctx.error = "invalid named argument binding in an inline constructor call";
        return QoreValue();
    }
    const char* signature = qore_aot_find_class_ref_end(ref.c_str());
    if (signature) {
        ref[signature - ref.c_str()] = '\0';
        ++signature;
    }
    QoreValue rv = read_inline_constructor(ctx, ref.c_str(), scoped, signature);
    if (!rv.isNothing() && qore_aot_apply_named_call_args(rv, named, ctx.error)) {
        rv.discard(nullptr);
        return QoreValue();
    }
    return rv;
}

static QoreValue read_expr_new_object(AOTExprReadCtx& ctx) {
    return read_constructor_call(ctx, false);
}

// ============================================================================
// RUNTIME_CONST_REF (5)
// ============================================================================

static bool write_expr_runtime_const_ref(AOTExprWriteCtx& ctx) {
    const AbstractQoreNode* node = ctx.expr.getInternalNode();
    if (auto* rcr = qore_get_runtime_constant_ref_node(node)) {
        std::string path;
        if (qore_aot_resolve_runtime_constant_path(rcr, ctx.const_reverse_map, path)) {
            ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::RUNTIME_CONST_REF));
            ctx.writer.writeStringRef(path.c_str());
            return true;
        }
    }
    if (ctx.const_reverse_map) {
        auto it = ctx.const_reverse_map->find(node);
        if (it != ctx.const_reverse_map->end()) {
            ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::RUNTIME_CONST_REF));
            ctx.writer.writeStringRef(it->second.path.c_str());
            return true;
        }
    }
    return false;
}

static QoreValue read_expr_runtime_const_ref(AOTExprReadCtx& ctx) {
    const char* const_name = ctx.reader.readStringRef(ctx.ptr);
    if (!const_name || !*const_name) {
        return QoreValue();
    }
    bool resolved = false;
    // the reference is read as a reference to the constant (RuntimeConstantRefNode), also when the constant has its
    // value already, as when the context is built while the module is loaded: the context of a function built on its
    // first call held the value itself, which the Program releases with its constants, and a value that refers back to
    // the code that holds it (a hash of closures of a class constant, for example) then kept the class and the data of
    // its Program until the process ended (qore#8972)
    QoreValue rv = qore_aot_resolve_constant_path_value(ctx.pgm, const_name, true, true, &resolved);
    if (!resolved) {
        ctx.error = std::string("cannot resolve runtime constant reference '") + const_name
            + "' in the current program; if this reference came from qcc --stub, "
            "the runtime host must inject the external constant before loading the AOT binary";
        return QoreValue();
    }
    return rv;
}

// ============================================================================
// SELF_VARREF (6)
// ============================================================================

static bool write_expr_self_varref(AOTExprWriteCtx& ctx) {
    const AbstractQoreNode* node = ctx.expr.getInternalNode();
    if (auto* svn = dynamic_cast<const SelfVarrefNode*>(node)) {
        ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::SELF_VARREF));
        ctx.writer.writeStringRef(svn->str ? svn->str : "");
        return true;
    }
    return false;
}

static QoreValue read_expr_self_varref(AOTExprReadCtx& ctx) {
    const char* member_name = ctx.reader.readStringRef(ctx.ptr);
    SelfVarrefNode* svn = new SelfVarrefNode(&loc_builtin, strdup(member_name ? member_name : ""));
    return QoreValue(svn);
}

// ============================================================================
// LOCAL_VARREF (7)
// ============================================================================

static bool write_expr_local_varref(AOTExprWriteCtx& ctx) {
    const AbstractQoreNode* node = ctx.expr.getInternalNode();
    if (auto* varref = dynamic_cast<const VarRefNode*>(node)) {
        if (varref->getType() == VT_LOCAL || varref->getType() == VT_LOCAL_TS ||
                varref->getType() == VT_CLOSURE) {
            // First pass: match by pointer identity (handles same-named variables
            // in different scopes correctly)
            const void* var_ptr = varref->ref.id;
            if (var_ptr) {
                for (size_t i = 0; i < ctx.parent_locals.size(); ++i) {
                    if (ctx.parent_locals[i].local_var_ptr == var_ptr) {
                        ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::LOCAL_VARREF));
                        ctx.writer.writeStringRef(std::to_string(i).c_str());
                        return true;
                    }
                }
            }
            // Second pass: fall back to name match (for cases where pointer isn't available)
            for (size_t i = 0; i < ctx.parent_locals.size(); ++i) {
                if (varref->getName() && ctx.parent_locals[i].name == varref->getName()) {
                    ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::LOCAL_VARREF));
                    ctx.writer.writeStringRef(std::to_string(i).c_str());
                    return true;
                }
            }
            std::string top_ref;
            if (qore_aot_top_level_local_ref(ctx.writer, varref, top_ref)) {
                ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::LOCAL_VARREF));
                ctx.writer.writeStringRef(top_ref.c_str());
                return true;
            }
        }
    }
    return false;
}

//! The result of finding a top-level local of a Program from its serialized reference
enum class AOTTopLevelLocalResult {
    Found,
    //! the Program has no such top-level local yet: they exist when its top-level code is registered
    Deferred,
    Error,
};

//! Finds the top-level local of the Program that a reference "top:<index>:<name>" names (qore#5868)
/** The index names the variable if the name is that of the variable at the index; else the variable that has the
    name, if it is the only one (a name that two top-level locals have cannot be told apart).  \a ref is the text
    after "top:".
*/
static AOTTopLevelLocalResult aot_find_top_level_local(QoreProgram* pgm, const char* ref, LocalVar*& found,
        std::string& error) {
    char* end = nullptr;
    unsigned long index = strtoul(ref, &end, 10);
    if (!end || *end != ':' || !end[1]) {
        error = "invalid top-level local reference 'top:";
        error += ref;
        error += "'";
        return AOTTopLevelLocalResult::Error;
    }
    const char* name = end + 1;
    const LVList* top = pgm ? qore_program_private::get(*pgm)->sb.getLVList() : nullptr;
    found = nullptr;
    if (top) {
        if (index < top->size() && top->lv[index] && top->lv[index]->getName()
                && !strcmp(top->lv[index]->getName(), name)) {
            found = top->lv[index];
        } else {
            unsigned matches = 0;
            for (unsigned i = 0; i < top->size(); ++i) {
                if (top->lv[i] && top->lv[i]->getName() && !strcmp(top->lv[i]->getName(), name)) {
                    found = top->lv[i];
                    ++matches;
                }
            }
            if (matches > 1) {
                error = "ambiguous top-level local '";
                error += name;
                error += "'";
                return AOTTopLevelLocalResult::Error;
            }
        }
    }
    return found ? AOTTopLevelLocalResult::Found : AOTTopLevelLocalResult::Deferred;
}

static QoreValue read_expr_local_varref(AOTExprReadCtx& ctx) {
    const char* index_str = ctx.reader.readStringRef(ctx.ptr);
    if (!index_str) {
        return QoreValue();
    }
    if (!strncmp(index_str, "top:", 4)) {
        // a top-level local of the Program, by its index in the top-level local list and its name (qore#5868)
        LocalVar* found = nullptr;
        switch (aot_find_top_level_local(ctx.pgm, index_str + 4, found, ctx.error)) {
            case AOTTopLevelLocalResult::Error:
                return QoreValue();
            case AOTTopLevelLocalResult::Deferred:
                // the top-level locals exist when the top-level code is registered: the expression is read again then
                ctx.error = QORE_AOT_DEFER_TOP_LEVEL_LOCAL;
                return QoreValue();
            case AOTTopLevelLocalResult::Found:
                break;
        }
        return QoreValue(new VarRefNode(&loc_builtin, found->getName(), found, false));
    }
    int local_slot = std::atoi(index_str);
    if (local_slot < 0 || local_slot >= ctx.num_locals || !ctx.locals || !ctx.locals[local_slot]) {
        return QoreValue();
    }
    LocalVar* lv = ctx.locals[local_slot];
    // NOTE: always use false for in_closure — VT_LOCAL type calls ref.id->eval() which
    // internally checks closure_use and uses the correct lookup (local stack vs closure stack).
    // VT_CLOSURE uses thread_get_runtime_closure_var() (pointer-based runtime closure env lookup)
    // which returns null outside a closure execution context.
    VarRefNode* vrn = new VarRefNode(&loc_builtin, lv->getName(), lv, false);
    return QoreValue(vrn);
}

// ============================================================================
// GLOBAL_VARREF (8)
// ============================================================================

static bool is_numeric_global_slot_ref(const char* ref) {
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

static Var* resolve_global_varref_payload(const char* ref, QoreProgram* pgm,
        Var** globals, int num_globals) {
    if (!ref || !*ref) {
        return nullptr;
    }

    if (is_numeric_global_slot_ref(ref)) {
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
    return qore_root_ns_private::runtimeFindGlobalVar(*pp->RootNS, name, vns, LexicalSemanticPolicy{});
}

static bool write_expr_global_varref(AOTExprWriteCtx& ctx) {
    const AbstractQoreNode* node = ctx.expr.getInternalNode();
    if (auto* varref = dynamic_cast<const VarRefNode*>(node)) {
        if (varref->getType() == VT_GLOBAL || varref->getType() == VT_THREAD_LOCAL) {
            return qore_aot_write_global_varref(ctx.writer, varref->ref.var, nullptr, ctx.parent_globals);
        }
    }
    return false;
}

static QoreValue read_expr_global_varref(AOTExprReadCtx& ctx) {
    const char* index_str = ctx.reader.readStringRef(ctx.ptr);
    if (!index_str) {
        ctx.error = "missing global variable reference payload";
        return QoreValue();
    }
    Var* gvar = resolve_global_varref_payload(index_str, ctx.pgm, ctx.globals, ctx.num_globals);
    if (!gvar) {
        // A numeric slot reference that fails to resolve indicates genuine
        // corruption: the slot must exist in the supplied globals[] array, so
        // keep that a hard error.  A "name:"-keyed reference, however, may
        // simply not be registered yet -- globals declared with `our` in the
        // not-yet-committed target source (e.g. Qorus's `our hash Qorus`) are
        // not present in the root namespace during sibling .qo
        // cross-resolution, which only builds shells sufficient for the
        // following parseCommit().  Such references are bound when the
        // declaring fragment is committed/loaded; defer here (return NOTHING)
        // rather than aborting the whole cross-resolution pass.
        if (is_numeric_global_slot_ref(index_str)) {
            ctx.error = "cannot resolve global variable slot reference '" + std::string(index_str)
                + "' while deserializing native AOT expression";
        }
        return QoreValue();
    }
    GlobalVarRefNode* vrn = new GlobalVarRefNode(&loc_builtin, strdup(gvar->getName()), gvar);
    return QoreValue(vrn);
}

// ============================================================================
// CONST_NUMBER (9)
// ============================================================================

//! A number is its digits AND the precision it was computed at; neither alone reconstructs it.
/** `QoreNumberNode(const char*)` derives a precision from the string LENGTH -- `strlen(str) * 5` in
    `qore_number_private` -- which has nothing to do with the precision the value actually carries.  Writing
    the digits alone therefore rebuilt the constant at a precision decided by how wide it happened to print:
    `2n / 3n` prints 81 characters, so it came back at 405 bits where the runtime computes it at 256, and the
    folded constant compared unequal to the same value computed at run time.  The two operands display
    identically and their difference prints as `-0`, which is what made this read like a formatting quirk.
    See issue #5461.

    `toStringRoundTrip()` is the right digit form rather than `toString()`: it is the shortest significand
    that reconstructs the source binary value when parsed at `getPrec()` bits, and it preserves signed zero.
*/
static bool write_expr_const_number(AOTExprWriteCtx& ctx) {
    const AbstractQoreNode* node = ctx.expr.getInternalNode();
    if (auto* num = dynamic_cast<const QoreNumberNode*>(node)) {
        QoreString str;
        if (!qore_aot_format_number(*num, str)) {
            return false;
        }
        ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::CONST_NUMBER));
        ctx.writer.writeStringRef(str.c_str());
        ctx.writer.writeU32(static_cast<uint32_t>(num->getPrec()));
        return true;
    }
    return false;
}

static QoreValue read_expr_const_number(AOTExprReadCtx& ctx) {
    const char* num_str = ctx.reader.readStringRef(ctx.ptr);
    // the precision is only present from v18; a file written before it is read exactly as it was
    if (!ctx.reader.hasNumberPrecision()) {
        if (!num_str || !*num_str) {
            return QoreValue();
        }
        return QoreValue(new QoreNumberNode(num_str));
    }
    unsigned prec = static_cast<unsigned>(QoreAOTBinaryReader::readU32(ctx.ptr));
    if (!num_str || !*num_str) {
        return QoreValue();
    }
    return QoreValue(new QoreNumberNode(num_str, prec));
}

// ============================================================================
// CONST_BINARY (10)
// ============================================================================

static bool write_expr_const_binary(AOTExprWriteCtx& ctx) {
    const AbstractQoreNode* node = ctx.expr.getInternalNode();
    if (auto* bin = dynamic_cast<const BinaryNode*>(node)) {
        ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::CONST_BINARY));
        std::string hex;
        const unsigned char* data = static_cast<const unsigned char*>(bin->getPtr());
        size_t len = bin->size();
        hex.reserve(len * 2);
        for (size_t i = 0; i < len; ++i) {
            char buf[3];
            snprintf(buf, sizeof(buf), "%02x", data[i]);
            hex.append(buf);
        }
        ctx.writer.writeStringRef(hex.c_str());
        return true;
    }
    return false;
}

static QoreValue read_expr_const_binary(AOTExprReadCtx& ctx) {
    const char* hex_str = ctx.reader.readStringRef(ctx.ptr);
    if (!hex_str) {
        return QoreValue();
    }
    size_t hex_len = strlen(hex_str);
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
            sscanf(hex_str + i * 2, "%2x", &byte);
            dst[i] = static_cast<unsigned char>(byte);
        }
    }
    return QoreValue(bin.release());
}

// ============================================================================
// CLOSURE_CREATE (11)
// ============================================================================

static bool write_expr_closure_create(AOTExprWriteCtx& ctx) {
    // Closures in expression context are now serialized by classifyAndWriteExpr()
    // in QoreAOTBinary.cpp. This handler is only called from the expression registry
    // path which is not used for closure writes.
    return false;
}

static QoreValue read_expr_closure_create(AOTExprReadCtx& ctx) {
    // The closure record is read and the closure constructed in the closure's Program: the types and default values
    // of its parameters (a default can be an expression tree that calls a function of the Program, qore#5827), its
    // class and the closure itself.  This runs when a cold call or a closure's first call deserializes IR, so it
    // selects the Program without claiming parse ownership, like the CLOSURE_CREATE slot reader in
    // buildContextFromSlotMap(): a module loader can own parsing while waiting for this thread.  The caller keeps the
    // Program alive, and the Program's runtime metadata lock protects the locations, strings, and locals that the
    // closure signature allocates.  The record is only read and the closure constructed: no code of the Program
    // runs, so the Program is only made current, not entered (qore#6185).
    QoreProgramContextHelper closure_program_context(ctx.pgm);

    // the record is read with its bounds checked: a malformed record, or one that a default that cannot be read
    // left at the end of the data (QoreAOTBinaryReader::readValue()), fails with the read pointer at the end of the
    // data (qore#5848); the error of a default comes first
    std::vector<QoreValue> defaults;
    std::string default_error;
    auto have = [&ctx](size_t n) -> bool {
        return ctx.ptr <= ctx.end && static_cast<size_t>(ctx.end - ctx.ptr) >= n;
    };
    auto fail = [&ctx, &defaults, &default_error](const char* what) -> QoreValue {
        for (QoreValue& v : defaults) {
            v.discard(nullptr);
        }
        ctx.ptr = ctx.end;
        if (!default_error.empty()) {
            ctx.error = std::move(default_error);
        } else {
            ctx.error = "unexpected end of data reading closure ";
            ctx.error += what;
        }
        return QoreValue();
    };

    const bool has_native_body_key = (ctx.reader.getHeader().feature_flags & QORE_AOT_FEAT_NATIVE_CLOSURE_BODY) != 0;
    if (!have(has_native_body_key ? 16 : 12)) {
        return fail("flags");
    }
    // Read flags
    const char* flags_str = ctx.reader.readStringRef(ctx.ptr);
    const char* class_type_path = ctx.reader.readStringRef(ctx.ptr);
    if (has_native_body_key) {
        ctx.reader.readStringRef(ctx.ptr);  // native body key; fallback IR does not register it here
    }
    // the location of the closure's block (see v26), which its debug block gets: two lines, the offset and two string
    // refs, followed by the location of its signature (see v54, qore#7787), which its signature gets, and the return
    // type, which the size check above counted before the locations were added
    const QoreProgramLocation* closure_loc = nullptr;
    const QoreProgramLocation* closure_sig_loc = nullptr;
    const size_t loc_size = 2 * qore_aot_line_size(ctx.reader) + 8 + 8;
    if (ctx.reader.getHeader().version >= QORE_AOT_SOURCE_LOCATIONS_VERSION) {
        if (!have(loc_size + 4)) {
            return fail("location");
        }
        closure_loc = qore_aot_read_source_location(ctx.reader, ctx.ptr, ctx.pgm);
    }
    if (ctx.reader.getHeader().version >= QORE_AOT_CLOSURE_SIGNATURE_LOCATION_VERSION) {
        if (!have(loc_size + 4)) {
            return fail("signature location");
        }
        closure_sig_loc = qore_aot_read_source_location(ctx.reader, ctx.ptr, ctx.pgm);
    }

    bool is_lambda = false, is_in_method = false, needs_type_context = false, defaults_need_object = false;
    if (flags_str) {
        is_lambda = (flags_str[0] == '1');
        is_in_method = (strlen(flags_str) >= 3 && flags_str[2] == '1');
        needs_type_context = (strlen(flags_str) >= 5 && flags_str[4] == '1');
        // the fourth flag: the default values use the closure's object (issue #5931)
        defaults_need_object = (strlen(flags_str) >= 7 && flags_str[6] == '1');
    }

    // Read return type
    const char* ret_type_path = ctx.reader.readStringRef(ctx.ptr);
    std::string type_error;
    QoreAOTTypeResolver type_resolver(ctx.pgm);
    // the closure's types name the type parameters of the function whose context is being built (qore#5733)
    const UserSignature* closure_type_param_owner = qore_aot_get_type_param_owner();
    const QoreTypeInfo* ret_type = (ret_type_path && *ret_type_path)
        ? type_resolver.resolveForSignature(ret_type_path, type_error, closure_type_param_owner) : nullptr;

    // Read params
    if (!have(2)) {
        return fail("parameter count");
    }
    uint16_t closure_num_params = QoreAOTBinaryReader::readU16(ctx.ptr);
    std::vector<std::string> param_names(closure_num_params);
    std::vector<const QoreTypeInfo*> param_types(closure_num_params);
    defaults.resize(closure_num_params);
    for (uint16_t p = 0; p < closure_num_params; ++p) {
        if (!have(9)) {
            return fail("parameter");
        }
        const char* pname = ctx.reader.readStringRef(ctx.ptr);
        param_names[p] = pname ? pname : "";
        const char* ptype = ctx.reader.readStringRef(ctx.ptr);
        param_types[p] = (ptype && *ptype)
            ? type_resolver.resolveForSignature(ptype, type_error, closure_type_param_owner) : nullptr;
        uint8_t has_default = QoreAOTBinaryReader::readU8(ctx.ptr);
        if (has_default) {
            // a closure in the default value binds to the variables of this context, as the closure's own captures
            // do (issue #5903)
            QoreAOTValueLocalsHelper value_locals(ctx.locals, ctx.num_locals, ctx.globals, ctx.num_globals,
                ctx.local_owner_pgm);
            std::string val_error;
            defaults[p] = ctx.reader.readValue(ctx.ptr, ctx.end, val_error, ctx.pgm);
            if (!val_error.empty() && default_error.empty()) {
                // a closure without the default would run with another value
                default_error = "closure parameter '" + param_names[p] + "' default: " + val_error;
            }
        }
    }
    bool closure_sig_has_varargs = false;
    bool closure_synced = false;
    bool closure_reads_implicit_args = false;
    bool closure_has_parse_options = false;
    bool closure_parse_options_vary = false;
    QoreParseOptions closure_parse_options;
    int64 closure_code_flags = QCF_NO_FLAGS;
    const char* closure_deprecation_msg = nullptr;
    const bool has_varargs_flags = (ctx.reader.getHeader().feature_flags & QORE_AOT_FEAT_CLOSURE_VARARGS_FLAGS) != 0;
    if (!have(has_varargs_flags ? 2 : 1)) {
        return fail("flags");
    }
    auto fail_malformed = [&](const char* msg) -> QoreValue {
        for (QoreValue& v : defaults) {
            v.discard(nullptr);
        }
        ctx.error = std::string("malformed closure record: ") + msg;
        ctx.ptr = ctx.end;
        return QoreValue();
    };
    if (has_varargs_flags) {
        uint16_t closure_flags = QoreAOTBinaryReader::readU16(ctx.ptr);
        if (closure_flags & ~QORE_AOT_CLOSURE_FLAG_VALID_MASK) {
            return fail_malformed("unknown closure flags");
        }
        if ((closure_flags & QORE_AOT_CLOSURE_FLAG_HAS_DEPRECATION_MSG)
                && !(closure_flags & QORE_AOT_CLOSURE_FLAG_DEPRECATED)) {
            return fail_malformed("deprecation message on non-deprecated closure");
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
            if (!have(4)) {
                return fail("deprecation message");
            }
            closure_deprecation_msg = ctx.reader.readStringRef(ctx.ptr);
            if (!closure_deprecation_msg) {
                return fail_malformed("invalid deprecation message string ref");
            }
        }
        closure_has_parse_options = (closure_flags & QORE_AOT_CLOSURE_FLAG_PARSE_OPTIONS) != 0;
        closure_parse_options_vary = (closure_flags & QORE_AOT_CLOSURE_FLAG_PARSE_OPTIONS_VARY) != 0;
        if (closure_parse_options_vary && !closure_has_parse_options) {
            return fail_malformed("varying parse options without parse options");
        }
        if (closure_has_parse_options) {
            if (!have(16)) {
                return fail("parse options");
            }
            int64_t po_lo = QoreAOTBinaryReader::readI64(ctx.ptr);
            int64_t po_hi = QoreAOTBinaryReader::readI64(ctx.ptr);
            closure_parse_options = QoreParseOptions(po_lo, po_hi);
        }
    } else {
        bool old_varargs = QoreAOTBinaryReader::readU8(ctx.ptr) != 0;
        closure_sig_has_varargs = old_varargs;
        if (old_varargs) {
            closure_code_flags |= QCF_USES_EXTRA_ARGS;
        }
    }

    // Read captured variable names and parent slot indices
    if (!have(2)) {
        return fail("captures");
    }
    uint16_t num_captured = QoreAOTBinaryReader::readU16(ctx.ptr);
    std::vector<std::string> captured_names(num_captured);
    std::vector<int32_t> captured_parent_slots(num_captured, -1);
    // the top-level locals that the closure captures by their index (a closure in a default argument, qore#5998)
    std::vector<LocalVar*> captured_top_locals(num_captured, nullptr);
    for (uint16_t c = 0; c < num_captured; ++c) {
        if (!have(8)) {
            return fail("capture");
        }
        const char* cname = ctx.reader.readStringRef(ctx.ptr);
        captured_names[c] = cname ? cname : "";
        captured_parent_slots[c] = static_cast<int32_t>(QoreAOTBinaryReader::readU32(ctx.ptr));
        if (cname && !strncmp(cname, "top:", 4)) {
            std::string top_error;
            switch (aot_find_top_level_local(ctx.pgm, cname + 4, captured_top_locals[c], top_error)) {
                case AOTTopLevelLocalResult::Error:
                    for (QoreValue& v : defaults) {
                        v.discard(nullptr);
                    }
                    ctx.ptr = ctx.end;
                    ctx.error = std::move(top_error);
                    return QoreValue();
                case AOTTopLevelLocalResult::Deferred:
                    // the top-level locals exist when the top-level code is registered: the closure is read again then
                    for (QoreValue& v : defaults) {
                        v.discard(nullptr);
                    }
                    ctx.ptr = ctx.end;
                    ctx.error = QORE_AOT_DEFER_TOP_LEVEL_LOCAL;
                    return QoreValue();
                case AOTTopLevelLocalResult::Found:
                    captured_names[c] = captured_top_locals[c]->getName();
                    break;
            }
        }
    }

    // Read closure body IR
    if (!have(1)) {
        return fail("IR flag");
    }
    uint8_t has_ir = QoreAOTBinaryReader::readU8(ctx.ptr);
    if (!has_ir) {
        for (QoreValue& v : defaults) {
            v.discard(nullptr);
        }
        ctx.error = default_error.empty() ? std::string("closure has no IR data") : std::move(default_error);
        return QoreValue();
    }

    if (!have(4)) {
        return fail("IR size");
    }
    uint32_t ir_size = QoreAOTBinaryReader::readU32(ctx.ptr);
    // the IR must be in the data, as in the slot-map reader (buildContextFromSlotMap())
    if (ctx.ptr > ctx.end || ir_size > static_cast<size_t>(ctx.end - ctx.ptr)) {
        for (QoreValue& v : defaults) {
            v.discard(nullptr);
        }
        // at the end of the data, so that no reader reads the IR as an expression
        ctx.ptr = ctx.end;
        ctx.error = default_error.empty() ? std::string("closure IR range exceeds the expression data")
            : std::move(default_error);
        return QoreValue();
    }
    const uint8_t* ir_end_ptr = ctx.ptr + ir_size;
    if (!default_error.empty()) {
        for (QoreValue& v : defaults) {
            v.discard(nullptr);
        }
        ctx.ptr = ir_end_ptr;
        ctx.error = std::move(default_error);
        return QoreValue();
    }

    // Resolve the class for the method context (in the closure's Program; see closure_program_context above)
    const QoreClass* closure_class = nullptr;
    if (class_type_path && *class_type_path) {
        closure_class = qore_aot_resolve_class_ref(ctx.pgm, class_type_path, false);
    }
    // the class of a closure that is not in a method is the class it runs in, not a class type with self (#5907)
    const QoreClass* static_class = nullptr;
    if (flags_str && !is_in_method && class_type_path && *class_type_path) {
        static_class = QoreTypeInfo::getUniqueReturnClass(type_resolver.resolveForSignature(class_type_path,
            type_error, qore_aot_get_type_param_owner()));
        closure_class = nullptr;
    }

    // Construct UserClosureFunction + UserClosureVariant
    auto* ucf = new UserClosureFunction(nullptr, 0, 0, QoreValue(), nullptr, closure_synced, closure_code_flags);
    auto* closure_variant = static_cast<UserClosureVariant*>(
        const_cast<AbstractQoreFunctionVariant*>(ucf->first()));
    if (closure_deprecation_msg && (closure_code_flags & QCF_DEPRECATED)) {
        closure_variant->setDeprecationMessage(new QoreStringNode(closure_deprecation_msg));
    }
    // keeps the closure off the call paths that do not set its implicit arguments, as when parsed (qore#8613)
    if (closure_reads_implicit_args) {
        closure_variant->setReadsImplicitArgs();
    }
    if (closure_has_parse_options) {
        closure_variant->setAOTParseOptions(closure_parse_options, closure_parse_options_vary);
    }
    UserSignature* closure_sig = closure_variant->getUserSignature();
    closure_sig->enclosing_signature = closure_type_param_owner;
    closure_sig->setupFromAOTMetadata(
        ctx.pgm, ret_type,
        std::move(param_names), std::move(param_types), std::move(defaults),
        closure_sig_has_varargs, closure_class,
        closure_sig_loc ? closure_sig_loc->getFile() : (closure_loc ? closure_loc->getFile() : nullptr),
        closure_sig_loc ? closure_sig_loc->start_line : (closure_loc ? closure_loc->start_line : 0),
        closure_sig_loc ? closure_sig_loc->end_line : (closure_loc ? closure_loc->end_line : 0),
        std::vector<uint8_t>(), ctx.local_owner_pgm);
    closure_variant->setAOTBlockLocation(closure_loc);
    // the text of the signature is made when the closure is read
    closure_sig->getSignatureText();

    // Build enclosing locals map for IR deserialization
    std::unordered_map<std::string, LocalVar*> enclosing_locals;
    // 1. Parent function's locals
    for (int l = 0; l < ctx.num_locals; ++l) {
        if (ctx.locals[l] && ctx.locals[l]->getName()) {
            enclosing_locals[ctx.locals[l]->getName()] = ctx.locals[l];
        }
    }
    // 1b. Override with slot-indexed captured variables for disambiguation
    for (uint16_t ci = 0; ci < num_captured; ++ci) {
        int32_t parent_slot = captured_parent_slots[ci];
        if (parent_slot >= 0 && parent_slot < ctx.num_locals
                && ctx.locals[parent_slot]) {
            enclosing_locals[captured_names[ci]] = ctx.locals[parent_slot];
        } else if (captured_top_locals[ci]) {
            enclosing_locals[captured_names[ci]] = captured_top_locals[ci];
        }
    }
    // 1c. Top-level locals live in the program LVList, not in the enclosing
    // method/function context.  Add them as a fallback so closures created
    // inside methods can still capture program-scope locals.
    if (ctx.pgm) {
        if (const LVList* top_lvars = qore_program_private::get(*ctx.pgm)->sb.getLVList()) {
            for (unsigned i = 0; i < top_lvars->size(); ++i) {
                LocalVar* lv = top_lvars->lv[i];
                if (lv && lv->getName() && !enclosing_locals.count(lv->getName())) {
                    enclosing_locals[lv->getName()] = lv;
                }
            }
        }
    }
    // 2. Closure's own parameter locals from its signature
    for (unsigned p = 0; p < closure_sig->numParams(); ++p) {
        const char* pname = closure_sig->getName(p);
        if (pname && *pname) {
            enclosing_locals[pname] = closure_sig->lv[p];
        }
    }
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

    // Build the locals array used by EXPR_TREE blob deserialization.  Closure
    // body expressions are serialized against the closure IR local slot table;
    // deserializeIRFunction() fills this vector by slot ID after reading that
    // table and before reading instruction expression fields.
    std::vector<LocalVar*> closure_locals_vec;

    // Deserialize closure body IR
    std::string ir_error;
    auto readExprCb = [&ctx, &closure_locals_vec]
            (const QoreAOTBinaryReader& rdr, const uint8_t*& p,
            const uint8_t* e, std::string& err) -> QoreValue {
        LocalVar** arr = closure_locals_vec.empty()
            ? nullptr : closure_locals_vec.data();
        int cnt = static_cast<int>(closure_locals_vec.size());
        return readOneTopLevelIRExpr(rdr, p, e, err, ctx.pgm,
            arr, cnt, ctx.globals, ctx.num_globals, ctx.local_owner_pgm);
    };
    auto closure_ir = deserializeIRFunction(ctx.reader, ctx.ptr, ir_end_ptr, ctx.pgm,
        readExprCb, &enclosing_locals, ir_error,
        ctx.locals, ctx.num_locals, &closure_locals_vec, false, nullptr,
        ctx.local_owner_pgm);
    ctx.ptr = ir_end_ptr;  // Ensure we advance past IR data

    if (!closure_ir) {
        printd(2, "AOT: closure IR deser failed in expr context: %s\n", ir_error.c_str());
        delete ucf;
        ctx.error = "closure IR deserialization failed: " + ir_error;
        return QoreValue();
    }
    // Set up captured variables in LVarSet and ensure closureUse
    LVarSet* closure_vlist = ucf->getVList();
    for (uint16_t ci = 0; ci < num_captured; ++ci) {
        int32_t parent_slot = captured_parent_slots[ci];
        LocalVar* lv = nullptr;
        if (parent_slot >= 0 && parent_slot < ctx.num_locals
                && ctx.locals[parent_slot]) {
            lv = ctx.locals[parent_slot];
        } else if (captured_top_locals[ci]) {
            lv = captured_top_locals[ci];
        } else {
            auto it = enclosing_locals.find(captured_names[ci]);
            if (it != enclosing_locals.end()) {
                lv = it->second;
            }
        }
        // The lexical self of a closure created in a method is not a captured variable: the closure reaches its object
        // through its object context, which holds no strong reference to the object, as in every other execution
        // mode.  Binding self as a closure variable made the closure keep the object alive (and return it after it
        // would otherwise have been destroyed); it is bound only as the closure's selfid below.
        if (lv && !(lv->isSelf() || (lv->getName() && !strcmp(lv->getName(), "self")))) {
            closure_vlist->add(lv);
            if (!lv->closureUse()) {
                lv->setClosureUse();
            }
        } else if (lv) {
            // a closure that uses the self of the method that it is in takes the object when it is created, as a
            // closure of the method does (issue #5931): a closure in a default value of a method's closure, for one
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

    // Populate pre_instantiated_locals
    for (unsigned p = 0; p < closure_sig->numParams(); ++p) {
        if (closure_sig->lv[p]) {
            // IR local deserialization has already resolved the signature
            // LocalVar through enclosing_locals; restore analysis metadata.
            closure_ir->param_local_vars[static_cast<int>(p)] = closure_sig->lv[p];
            closure_ir->pre_instantiated_locals.insert(
                reinterpret_cast<const void*>(closure_sig->lv[p]));
        }
    }
    if (closure_sig->argvid) {
        closure_ir->pre_instantiated_locals.insert(
            reinterpret_cast<const void*>(closure_sig->argvid));
    }
    if (closure_selfid) {
        closure_ir->pre_instantiated_locals.insert(
            reinterpret_cast<const void*>(closure_selfid));
    }
    for (LocalVar* lv : closure_ir->all_body_locals) {
        closure_ir->pre_instantiated_locals.insert(
            reinterpret_cast<const void*>(lv));
    }

    // Build cached_pre_instantiated for the IR interpreter
    auto* cached_pre_inst = new std::unordered_set<const LocalVar*>();
    for (unsigned p = 0; p < closure_sig->numParams(); ++p) {
        if (closure_sig->lv[p]) {
            cached_pre_inst->insert(closure_sig->lv[p]);
        }
    }
    if (closure_sig->argvid) {
        cached_pre_inst->insert(closure_sig->argvid);
    }
    if (closure_selfid) {
        cached_pre_inst->insert(closure_selfid);
    }
    closure_ir->setCachedPreInstantiated(cached_pre_inst);

    // Set cached IR on variant
    makeExprDeserializedClosureIRNameUnique(*closure_ir, closure_variant);
    closure_ir->computeSlotIdsAndEmbed();
    closure_variant->setCachedIR(closure_ir.release());
    closure_variant->setProgram(ctx.pgm);

    // Set class type if in a method context
    if (!static_class && class_type_path && *class_type_path) {
        ucf->setClassType(type_resolver.resolveForSignature(class_type_path, type_error,
            qore_aot_get_type_param_owner()));
    }

    // Create QoreClosureParseNode
    auto* closure_node = new QoreClosureParseNode(nullptr, ucf, is_lambda, is_in_method);
    closure_node->setNeedsTypeContext(needs_type_context);
    if (defaults_need_object) {
        closure_node->setDefaultsNeedObject();
    }
    if (static_class) {
        closure_node->setStaticClass(qore_class_private::get(*static_class));
    }
    return QoreValue(closure_node);
}

// ============================================================================
// CALL_REF (12)
// ============================================================================

static bool write_expr_call_ref(AOTExprWriteCtx& ctx) {
    const AbstractQoreNode* node = ctx.expr.getInternalNode();
    if (auto* mcr = dynamic_cast<const LocalMethodCallReferenceNode*>(node)) {
        ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::BOUND_METHOD_REF));
        const QoreMethod* method = mcr->getMethod();
        const QoreClass* qc = method ? method->getClass() : nullptr;
        std::string class_ref = qore_aot_encode_class_ref(qc);
        ctx.writer.writeStringRef(class_ref.c_str());
        ctx.writer.writeStringRef(method ? method->getName() : "");
        return true;
    }
    if (auto* scr = dynamic_cast<const LocalStaticMethodCallReferenceNode*>(node)) {
        ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::STATIC_METHOD_REF));
        const QoreMethod* method = scr->getMethod();
        // the class that the reference names (qore#6285), and the method with the class that declares it
        // (qore#6679)
        const QoreClass* qc = scr->getScopeClass();
        std::string class_ref = qore_aot_encode_class_ref(qc);
        ctx.writer.writeStringRef(class_ref.c_str());
        ctx.writer.writeStringRef(qore_aot_encode_static_method_ref_target(method, qc).c_str());
        return true;
    }
    if (auto* dscr = dynamic_cast<const DeferredStaticMethodCallReferenceNode*>(node)) {
        ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::DEFERRED_STATIC_METHOD_REF));
        ctx.writer.writeStringRef(dscr->getClassPath().c_str());
        ctx.writer.writeStringRef(dscr->getMethodName().c_str());
        return true;
    }
    if (auto* dfcr = dynamic_cast<const DeferredFunctionCallReferenceNode*>(node)) {
        ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::DEFERRED_FUNCTION_REF));
        ctx.writer.writeStringRef(dfcr->getFunctionName().c_str());
        return true;
    }
    if (auto* fcr = dynamic_cast<const LocalFunctionCallReferenceNode*>(node)) {
        ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::FUNC_CALL_REF));
        std::string ref_name = qore_aot_get_function_ref_name(fcr);
        ctx.writer.writeStringRef(ref_name.c_str());
        return true;
    }
    return false;
}

static QoreValue read_expr_call_ref(AOTExprReadCtx& ctx) {
    const char* func_name = ctx.reader.readStringRef(ctx.ptr);
    if (!func_name || !*func_name) {
        ctx.error = "empty call reference function name";
        return QoreValue();
    }
    LocalFunctionCallReferenceNode* fcr = qore_aot_make_function_ref(ctx.pgm, func_name);
    if (!fcr) {
        ctx.error = std::string("cannot resolve function call reference '") + func_name + "'";
        return QoreValue();
    }
    return QoreValue(fcr);
}

bool qore_aot_write_callref_arg_names(QoreAOTBinaryWriter& writer, const name_vec_t& names) {
    if (names.size() > 255) {
        return false;
    }
    writer.writeU8(static_cast<uint8_t>(names.size()));
    for (const std::string& name : names) {
        writer.writeStringRef(name.c_str(), name.size());
    }
    return true;
}

const name_vec_t* qore_aot_read_callref_arg_names(const QoreAOTBinaryReader& reader, const uint8_t*& ptr,
        const uint8_t* end, std::string& error) {
    if (ptr >= end) {
        error = "truncated named call reference call: no argument name count";
        return nullptr;
    }
    uint8_t num = QoreAOTBinaryReader::readU8(ptr);
    name_vec_t names;
    names.reserve(num);
    for (uint8_t i = 0; i < num; ++i) {
        if (end - ptr < 4) {
            error = "truncated named call reference call: argument name " + std::to_string(i);
            return nullptr;
        }
        const char* name = reader.readStringRef(ptr);
        if (!name) {
            error = "invalid named call reference call: argument name " + std::to_string(i) + " is not in the "
                "string pool";
            return nullptr;
        }
        names.emplace_back(name);
    }
    return qore_intern_call_arg_names(std::move(names));
}

static bool write_expr_callref_call(AOTExprWriteCtx& ctx) {
    const AbstractQoreNode* node = ctx.expr.getInternalNode();
    auto* crc = dynamic_cast<const CallReferenceCallNode*>(node);
    if (!crc) {
        return false;
    }

    const QoreListNode* args = crc->getArgs();
    const QoreParseListNode* pargs = crc->getParseArgs();
    size_t nargs = args ? args->size() : (pargs ? pargs->size() : 0);
    if (nargs > 255) {
        return false;
    }

    // a named call is written with the names of its arguments after them (AOTExprKind::CALLREF_CALL_NAMED)
    const name_vec_t* arg_names = crc->getRuntimeArgNames();
    ctx.writer.writeU8(static_cast<uint8_t>(arg_names ? AOTExprKind::CALLREF_CALL_NAMED : AOTExprKind::CALLREF_CALL));
    if (!classifyAndWriteExpr(ctx.writer, crc->getExp(), ctx.parent_locals,
            ctx.parent_globals, ctx.const_reverse_map)) {
        return false;
    }
    ctx.writer.writeU8(static_cast<uint8_t>(nargs));
    for (size_t j = 0; j < nargs; ++j) {
        QoreValue arg = args ? args->retrieveEntry(j) : pargs->get(j);
        if (!classifyAndWriteExpr(ctx.writer, arg, ctx.parent_locals,
                ctx.parent_globals, ctx.const_reverse_map)) {
            return false;
        }
    }
    return !arg_names || qore_aot_write_callref_arg_names(ctx.writer, *arg_names);
}

static QoreValue read_expr_callref_call_intern(AOTExprReadCtx& ctx, bool named) {
    std::string callee_err;
    QoreValue callee = readOneExpr(ctx.reader, ctx.ptr, ctx.end, callee_err,
        ctx.pgm, ctx.locals, ctx.num_locals, ctx.globals, ctx.num_globals, ctx.local_owner_pgm);
    if (!callee_err.empty()) {
        ctx.error = "CALLREF_CALL callee: " + callee_err;
        return QoreValue();
    }
    if (ctx.ptr >= ctx.end) {
        callee.discard(nullptr);
        ctx.error = "truncated CALLREF_CALL argument count";
        return QoreValue();
    }
    uint8_t nargs = QoreAOTBinaryReader::readU8(ctx.ptr);
    QoreParseListNode* args = nullptr;
    if (nargs) {
        args = new QoreParseListNode(&loc_builtin);
        for (uint8_t i = 0; i < nargs; ++i) {
            std::string arg_err;
            QoreValue arg = readOneExpr(ctx.reader, ctx.ptr, ctx.end, arg_err,
                ctx.pgm, ctx.locals, ctx.num_locals, ctx.globals, ctx.num_globals, ctx.local_owner_pgm);
            if (!arg_err.empty()) {
                delete args;
                callee.discard(nullptr);
                arg.discard(nullptr);
                ctx.error = "CALLREF_CALL argument " + std::to_string(i) + ": " + arg_err;
                return QoreValue();
            }
            args->add(arg, &loc_builtin);
        }
    }
    const name_vec_t* arg_names = nullptr;
    if (named) {
        arg_names = qore_aot_read_callref_arg_names(ctx.reader, ctx.ptr, ctx.end, ctx.error);
        if (!arg_names) {
            delete args;
            callee.discard(nullptr);
            return QoreValue();
        }
    }
    auto* call = new CallReferenceCallNode(&loc_builtin, callee, args);
    call->resolveParseArgs();
    call->setRuntimeArgNames(arg_names);
    return QoreValue(call);
}

static QoreValue read_expr_callref_call(AOTExprReadCtx& ctx) {
    return read_expr_callref_call_intern(ctx, false);
}

static QoreValue read_expr_callref_call_named(AOTExprReadCtx& ctx) {
    return read_expr_callref_call_intern(ctx, true);
}

// ============================================================================
// OBJ_METHOD_REF (13)
// ============================================================================

static bool write_expr_obj_method_ref(AOTExprWriteCtx& ctx) {
    const AbstractQoreNode* node = ctx.expr.getInternalNode();
    if (auto* smr = dynamic_cast<const ParseSelfMethodReferenceNode*>(node)) {
        ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::SELF_METHOD_REF));
        ctx.writer.writeStringRef(smr->getMethodName().c_str());
        return true;
    }
    if (auto* omr = dynamic_cast<const ParseObjectMethodReferenceNode*>(node)) {
        ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::OBJ_METHOD_REF_EXPR));
        // with the method resolved when parsing (qore#6680)
        ctx.writer.writeStringRef(qore_aot_object_method_ref_name(omr).c_str());
        return classifyAndWriteExpr(ctx.writer, omr->getExp(), ctx.parent_locals,
            ctx.parent_globals, ctx.const_reverse_map);
    }
    return false;
}

static QoreValue read_expr_obj_method_ref(AOTExprReadCtx& ctx) {
    const char* method_name = ctx.reader.readStringRef(ctx.ptr);
    if (!method_name || !*method_name) {
        ctx.error = "empty object method reference name";
        return QoreValue();
    }
    return QoreValue(new ParseSelfMethodReferenceNode(&loc_builtin, strdup(method_name)));
}

static QoreValue read_aot_function_call_ref(AOTExprReadCtx& ctx) {
    const char* func_name = ctx.reader.readStringRef(ctx.ptr);
    if (!func_name || !*func_name) {
        ctx.error = "empty function call reference name";
        return QoreValue();
    }

    LocalFunctionCallReferenceNode* fcr = qore_aot_make_function_ref(ctx.pgm, func_name);
    if (!fcr) {
        ctx.error = std::string("cannot resolve function call reference '") + func_name + "'";
        return QoreValue();
    }
    return QoreValue(fcr);
}

// see QoreAOT.h
const QoreMethod* qore_aot_find_loading_method(const QoreClass* qc, const char* name, bool is_static) {
    // the hierarchy is walked depth first, each class before its base classes and the base classes in their order,
    // with a stack of its own instead of a recursion, as the depth of a hierarchy is not limited by the stack of the
    // thread that loads it (qore#7553); a class reached through more than one path is searched once, as a second
    // search could find nothing that the first one did not
    typedef std::pair<BCList::const_iterator, BCList::const_iterator> base_range_t;
    std::vector<base_range_t> bases;
    std::unordered_set<const QoreClass*> visited;
    while (qc) {
        const qore_class_private* qcp = qore_class_private::get(*qc);
        if (const QoreMethod* m = is_static ? qcp->parseFindLocalStaticMethod(name)
                : qcp->parseFindLocalMethod(name)) {
            return m;
        }
        if (const BCList* scl = qore_class_private::getBaseClassList(*qc)) {
            bases.emplace_back(scl->begin(), scl->end());
        }
        // the next class is the first base class not searched yet of the most recently searched class that has one
        qc = nullptr;
        while (!qc && !bases.empty()) {
            base_range_t& range = bases.back();
            if (range.first == range.second) {
                bases.pop_back();
                continue;
            }
            const BCNode* bcn = *range.first++;
            if (bcn && bcn->sclass && visited.insert(bcn->sclass).second) {
                qc = bcn->sclass;
            }
        }
    }
    return nullptr;
}

std::string qore_aot_encode_static_method_ref_target(const QoreMethod* method, const QoreClass* scope_qc) {
    if (!method) {
        return std::string();
    }
    std::string rv(method->getName());
    const QoreClass* decl_qc = method->getClass();
    if (decl_qc && decl_qc != scope_qc) {
        rv += "\n";
        rv += qore_aot_encode_class_ref(decl_qc);
    }
    return rv;
}

std::string qore_aot_static_method_ref_target_name(const char* target) {
    if (!target) {
        return std::string();
    }
    const char* nl = strchr(target, '\n');
    return nl ? std::string(target, nl - target) : std::string(target);
}

const QoreMethod* qore_aot_resolve_static_method_ref_target(QoreProgram* pgm, const QoreClass* scope_qc,
        const char* target, bool& have_class) {
    have_class = false;
    const char* nl = target ? strchr(target, '\n') : nullptr;
    if (!nl) {
        return nullptr;
    }
    have_class = true;
    std::string name(target, nl - target);
    const QoreClass* decl_qc = qore_aot_resolve_class_ref(pgm, nl + 1, false);
    if (!decl_qc || !scope_qc || name.empty()) {
        return nullptr;
    }
    // the class that declares the method is the named class or one of its parent classes
    if (decl_qc != scope_qc) {
        bool priv = false;
        if (scope_qc->getClass(*decl_qc, priv) != decl_qc) {
            return nullptr;
        }
    }
    // the method of the class itself, not of one of its parent classes; the compiler checked its access
    const QoreMethod* method = decl_qc->findLocalStaticMethod(name.c_str());
    if (!method) {
        method = decl_qc->findLocalMethod(name.c_str());
    }
    // a reference read while the class is being loaded, as in a static member's initial value, whose method is not
    // committed yet
    if (!method) {
        method = qore_aot_find_loading_method(decl_qc, name.c_str(), true);
        if (method && method->getClass() != decl_qc) {
            method = nullptr;
        }
    }
    return method;
}

static const QoreMethod* read_aot_method_ref_target(AOTExprReadCtx& ctx, const char* kind,
        bool prefer_static, const QoreClass** class_out = nullptr) {
    const char* class_path = ctx.reader.readStringRef(ctx.ptr);
    const char* method_name = ctx.reader.readStringRef(ctx.ptr);
    if (!class_path || !*class_path || !method_name || !*method_name) {
        ctx.error = std::string("empty ") + kind + " method reference metadata";
        return nullptr;
    }

    const QoreClass* qc = qore_aot_resolve_class_ref(ctx.pgm, class_path, false);
    if (!qc) {
        ctx.error = std::string("cannot resolve class '") + class_path + "' for "
            + kind + " method reference";
        return nullptr;
    }

    // the method of a static method call reference that the image records with the class that declares it
    // (qore#6679)
    if (prefer_static) {
        bool have_class;
        const QoreMethod* method = qore_aot_resolve_static_method_ref_target(ctx.pgm, qc, method_name, have_class);
        if (have_class) {
            if (!method) {
                ctx.error = std::string("cannot resolve ") + kind + " method reference '" + class_path + "::"
                    + qore_aot_static_method_ref_target_name(method_name) + "'";
            }
            if (class_out) {
                *class_out = qc;
            }
            return method;
        }
    }
    const QoreMethod* method = prefer_static
        ? qc->findStaticMethod(method_name) : qc->findMethod(method_name);
    if (!method) {
        method = prefer_static ? qc->findMethod(method_name) : qc->findStaticMethod(method_name);
    }
    // a reference read while the class is being loaded, as in a static member's initial value
    if (!method) {
        method = qore_aot_find_loading_method(qc, method_name, prefer_static);
    }
    if (!method) {
        method = qore_aot_find_loading_method(qc, method_name, !prefer_static);
    }
    if (!method) {
        ctx.error = std::string("cannot resolve ") + kind + " method reference '"
            + class_path + "::" + method_name + "'";
    }
    if (class_out) {
        *class_out = qc;
    }
    return method;
}

static bool write_expr_func_call_ref(AOTExprWriteCtx& ctx) {
    const AbstractQoreNode* node = ctx.expr.getInternalNode();
    auto* fcr = dynamic_cast<const LocalFunctionCallReferenceNode*>(node);
    if (!fcr) {
        return false;
    }
    ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::FUNC_CALL_REF));
    std::string ref_name = qore_aot_get_function_ref_name(fcr);
    ctx.writer.writeStringRef(ref_name.c_str());
    return true;
}

static QoreValue read_expr_func_call_ref(AOTExprReadCtx& ctx) {
    return read_aot_function_call_ref(ctx);
}

static bool write_expr_deferred_function_ref(AOTExprWriteCtx& ctx) {
    const AbstractQoreNode* node = ctx.expr.getInternalNode();
    auto* dfcr = dynamic_cast<const DeferredFunctionCallReferenceNode*>(node);
    if (!dfcr) {
        return false;
    }
    ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::DEFERRED_FUNCTION_REF));
    ctx.writer.writeStringRef(dfcr->getFunctionName().c_str());
    return true;
}

static QoreValue read_expr_deferred_function_ref(AOTExprReadCtx& ctx) {
    const char* function_name = ctx.reader.readStringRef(ctx.ptr);
    if (!function_name || !*function_name) {
        ctx.error = "empty deferred function call reference";
        return QoreValue();
    }
    return QoreValue(new DeferredFunctionCallReferenceNode(&loc_builtin, function_name));
}

static bool write_expr_bound_method_ref(AOTExprWriteCtx& ctx) {
    const AbstractQoreNode* node = ctx.expr.getInternalNode();
    auto* mcr = dynamic_cast<const LocalMethodCallReferenceNode*>(node);
    if (!mcr) {
        return false;
    }
    ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::BOUND_METHOD_REF));
    const QoreMethod* method = mcr->getMethod();
    const QoreClass* qc = method ? method->getClass() : nullptr;
    std::string class_ref = qore_aot_encode_class_ref(qc);
    ctx.writer.writeStringRef(class_ref.c_str());
    ctx.writer.writeStringRef(method ? method->getName() : "");
    return true;
}

static QoreValue read_expr_bound_method_ref(AOTExprReadCtx& ctx) {
    const QoreMethod* method = read_aot_method_ref_target(ctx, "bound", false);
    return method ? QoreValue(new LocalMethodCallReferenceNode(&loc_builtin, method)) : QoreValue();
}

static bool write_expr_static_method_ref(AOTExprWriteCtx& ctx) {
    const AbstractQoreNode* node = ctx.expr.getInternalNode();
    if (dynamic_cast<const LocalMethodCallReferenceNode*>(node)) {
        return false;
    }
    auto* scr = dynamic_cast<const LocalStaticMethodCallReferenceNode*>(node);
    if (!scr) {
        return false;
    }
    ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::STATIC_METHOD_REF));
    const QoreMethod* method = scr->getMethod();
    // the class that the reference names (qore#6285), and the method with the class that declares it (qore#6679)
    const QoreClass* qc = scr->getScopeClass();
    std::string class_ref = qore_aot_encode_class_ref(qc);
    ctx.writer.writeStringRef(class_ref.c_str());
    ctx.writer.writeStringRef(qore_aot_encode_static_method_ref_target(method, qc).c_str());
    return true;
}

static QoreValue read_expr_static_method_ref(AOTExprReadCtx& ctx) {
    const QoreClass* qc = nullptr;
    const QoreMethod* method = read_aot_method_ref_target(ctx, "static", true, &qc);
    return method ? QoreValue(new LocalStaticMethodCallReferenceNode(&loc_builtin, method, qc)) : QoreValue();
}

static bool write_expr_deferred_static_method_ref(AOTExprWriteCtx& ctx) {
    const AbstractQoreNode* node = ctx.expr.getInternalNode();
    auto* dscr = dynamic_cast<const DeferredStaticMethodCallReferenceNode*>(node);
    if (!dscr) {
        return false;
    }
    ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::DEFERRED_STATIC_METHOD_REF));
    ctx.writer.writeStringRef(dscr->getClassPath().c_str());
    ctx.writer.writeStringRef(dscr->getMethodName().c_str());
    return true;
}

static QoreValue read_expr_deferred_static_method_ref(AOTExprReadCtx& ctx) {
    const char* class_path = ctx.reader.readStringRef(ctx.ptr);
    const char* method_name = ctx.reader.readStringRef(ctx.ptr);
    if (!class_path || !*class_path || !method_name || !*method_name) {
        ctx.error = "empty deferred static method call reference";
        return QoreValue();
    }
    return QoreValue(new DeferredStaticMethodCallReferenceNode(&loc_builtin, class_path, method_name));
}

static bool write_expr_self_method_ref(AOTExprWriteCtx& ctx) {
    const AbstractQoreNode* node = ctx.expr.getInternalNode();
    auto* smr = dynamic_cast<const ParseSelfMethodReferenceNode*>(node);
    if (!smr) {
        return false;
    }
    ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::SELF_METHOD_REF));
    ctx.writer.writeStringRef(smr->getMethodName().c_str());
    return true;
}

static QoreValue read_expr_self_method_ref(AOTExprReadCtx& ctx) {
    const char* method_name = ctx.reader.readStringRef(ctx.ptr);
    if (!method_name || !*method_name) {
        ctx.error = "empty self method reference name";
        return QoreValue();
    }
    return QoreValue(new ParseSelfMethodReferenceNode(&loc_builtin, strdup(method_name)));
}

static bool write_expr_obj_method_ref_expr(AOTExprWriteCtx& ctx) {
    const AbstractQoreNode* node = ctx.expr.getInternalNode();
    auto* omr = dynamic_cast<const ParseObjectMethodReferenceNode*>(node);
    if (!omr) {
        return false;
    }
    ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::OBJ_METHOD_REF_EXPR));
    // with the method resolved when parsing (qore#6680)
    ctx.writer.writeStringRef(qore_aot_object_method_ref_name(omr).c_str());
    return classifyAndWriteExpr(ctx.writer, omr->getExp(), ctx.parent_locals,
        ctx.parent_globals, ctx.const_reverse_map);
}

static QoreValue read_expr_obj_method_ref_expr(AOTExprReadCtx& ctx) {
    const char* method_name = ctx.reader.readStringRef(ctx.ptr);
    if (!method_name || !*method_name) {
        ctx.error = "empty object method reference name";
        return QoreValue();
    }

    std::string target_err;
    QoreValue target = readOneExpr(ctx.reader, ctx.ptr, ctx.end, target_err, ctx.pgm,
        ctx.locals, ctx.num_locals, ctx.globals, ctx.num_globals, ctx.local_owner_pgm);
    if (!target_err.empty()) {
        ctx.error = target_err;
        target.discard(nullptr);
        return QoreValue();
    }
    // the method resolved when parsing is restored (qore#6680)
    ParseObjectMethodReferenceNode* omr = qore_aot_make_object_method_ref(ctx.pgm, target, method_name);
    if (!omr) {
        ctx.error = "invalid object method reference name";
        return QoreValue();
    }
    return QoreValue(omr);
}

// ============================================================================
// STATIC_VARREF (14)
// ============================================================================

static bool write_expr_static_varref(AOTExprWriteCtx& ctx) {
    const AbstractQoreNode* node = ctx.expr.getInternalNode();
    if (auto* sv = dynamic_cast<const StaticClassVarRefNode*>(node)) {
        ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::STATIC_VARREF));
        std::string class_ref = qore_aot_encode_class_ref(&sv->qc);
        ctx.writer.writeStringRef(class_ref.c_str());
        ctx.writer.writeStringRef(sv->str.c_str());
        return true;
    }
    if (auto* dsv = dynamic_cast<const DeferredStaticClassMemberRefNode*>(node)) {
        ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::STATIC_VARREF));
        ctx.writer.writeStringRef(dsv->class_path.c_str());
        ctx.writer.writeStringRef(dsv->member_name.c_str());
        return true;
    }
    return false;
}

static QoreValue read_expr_static_varref(AOTExprReadCtx& ctx) {
    const char* class_name = ctx.reader.readStringRef(ctx.ptr);
    const char* var_name = ctx.reader.readStringRef(ctx.ptr);
    if (!class_name || !var_name) {
        return QoreValue();
    }
    const QoreClass* qc = qore_aot_resolve_class_ref(ctx.pgm, class_name, false);
    if (!qc) {
        return QoreValue(new DeferredStaticClassMemberRefNode(&loc_builtin, class_name, var_name));
    }
    const QoreClass* owner_qc = qc;
    const QoreExternalStaticMember* m = qc->findLocalStaticMember(var_name);
    if (!m) {
        QoreClassHierarchyIterator hi(*qc);
        while (hi.next()) {
            const QoreClass& pqc = hi.get();
            m = pqc.findLocalStaticMember(var_name);
            if (m) {
                owner_qc = &pqc;
                break;
            }
        }
    }
    if (!m) {
        return QoreValue(new DeferredStaticClassMemberRefNode(&loc_builtin, class_name, var_name));
    }
    QoreVarInfo* vi = const_cast<QoreVarInfo*>(
        reinterpret_cast<const QoreVarInfo*>(m));
    StaticClassVarRefNode* node = new StaticClassVarRefNode(&loc_builtin, var_name,
        *owner_qc, *vi);
    return QoreValue(node);
}

// ============================================================================
// SCOPED_NEW_OBJECT (15)
// ============================================================================

static bool write_expr_scoped_new_object(AOTExprWriteCtx& ctx) {
    const AbstractQoreNode* node = ctx.expr.getInternalNode();
    if (auto* socn = dynamic_cast<const ScopedObjectCallNode*>(node)) {
        if (socn->oc || socn->isDynamicObjectConstruct()) {
            ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::SCOPED_NEW_OBJECT));
            std::string class_ref = socn->oc
                ? qore_aot_encode_class_ref(socn->oc)
                : socn->getDynamicClassName();
            ctx.writer.writeStringRef(qore_aot_inline_constructor_ref(socn, std::move(class_ref),
                    socn->aot_constructor_signature.c_str()).c_str());
            if ((ctx.writer.feature_flags & QORE_AOT_FEAT_NEW_OBJECT_TYPEINFO) != 0) {
                ctx.writer.writeStringRef(qore_get_aot_serializable_type_path(socn->getObjectTypeInfo()).c_str());
            }
            const QoreListNode* args = socn->getArgs();
            const QoreParseListNode* parse_args = socn->getParseArgs();
            bool use_args = args && !args->empty();
            size_t nargs = use_args ? args->size() : (parse_args ? parse_args->size() : 0);
            if (nargs > 255) {
                return false;
            }
            ctx.writer.writeU8(static_cast<uint8_t>(nargs));
            for (size_t j = 0; j < nargs; ++j) {
                if (j && !(j % 100) && qore_check_cancel(nullptr, "AOT scoped new-object argument serialization")) {
                    return false;
                }
                QoreValue arg = use_args ? args->retrieveEntry(j) : parse_args->get(j);
                if (!classifyAndWriteExpr(ctx.writer, arg,
                        ctx.parent_locals, ctx.parent_globals, ctx.const_reverse_map)) {
                    return false;
                }
            }
            return true;
        }
    }
    return false;
}

static QoreValue read_expr_scoped_new_object(AOTExprReadCtx& ctx) {
    return read_constructor_call(ctx, true);
}

// ============================================================================
// HASHDECL_NEW (16)
// ============================================================================

static bool write_expr_hashdecl_new(AOTExprWriteCtx& ctx) {
    const AbstractQoreNode* node = ctx.expr.getInternalNode();
    if (auto* nhd = dynamic_cast<const NewHashDeclNode*>(node)) {
        if (nhd->hd) {
            ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::HASHDECL_NEW));
            ctx.writer.writeStringRef(qore_aot_encode_expr_hashdecl_path(nhd->hd).c_str());
        } else if (nhd->isDynamicHashDeclConstruct()) {
            ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::HASHDECL_NEW));
            ctx.writer.writeStringRef(nhd->getDynamicHashDeclName().c_str());
        } else {
            return false;
        }
        // Serialize constructor args (typically a single hash initializer)
        size_t nargs = nhd->args ? nhd->args->size() : 0;
        if (nargs > 255) {
            return false;
        }
        if (nargs > 0) {
            ctx.writer.writeU8(static_cast<uint8_t>(nargs));
            for (size_t j = 0; j < nhd->args->size(); ++j) {
                if (!::classifyAndWriteExpr(ctx.writer, nhd->args->get(j),
                        ctx.parent_locals, ctx.parent_globals, ctx.const_reverse_map)) {
                    return false;
                }
            }
        } else {
            ctx.writer.writeU8(0);
        }
        return true;
    }
    if (auto* vrn = dynamic_cast<const VarRefNewObjectNode*>(node)) {
        if (vrn->isDynamicHashDeclConstruct()) {
            ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::HASHDECL_NEW));
            ctx.writer.writeStringRef(vrn->getDynamicHashDeclName().c_str());
            const QoreListNode* args = vrn->getArgs();
            const QoreParseListNode* parse_args = vrn->getParseArgs();
            bool use_args = args && !args->empty();
            size_t nargs = use_args ? args->size() : (parse_args ? parse_args->size() : 0);
            if (nargs > 255) {
                return false;
            }
            ctx.writer.writeU8(static_cast<uint8_t>(nargs));
            for (size_t j = 0; j < nargs; ++j) {
                if (j && !(j % 100) && qore_check_cancel(nullptr,
                        "AOT deferred hashdecl argument serialization")) {
                    return false;
                }
                QoreValue arg = use_args ? args->retrieveEntry(j) : parse_args->get(j);
                if (!::classifyAndWriteExpr(ctx.writer, arg,
                        ctx.parent_locals, ctx.parent_globals, ctx.const_reverse_map)) {
                    return false;
                }
            }
            return true;
        }
    }
    return false;
}

static QoreValue read_expr_hashdecl_new(AOTExprReadCtx& ctx) {
    const char* hashdecl_path = ctx.reader.readStringRef(ctx.ptr);
    if (!hashdecl_path || !*hashdecl_path) {
        ctx.error = "a hashdecl constructor has no type";
        return QoreValue();
    }
    uint8_t num_args = QoreAOTBinaryReader::readU8(ctx.ptr);
    QoreListNode* call_args = nullptr;
    if (num_args > 0) {
        call_args = qore_list_private::newList(true);
        for (uint8_t j = 0; j < num_args; ++j) {
            std::string arg_err;
            QoreValue arg = readOneExpr(ctx.reader, ctx.ptr, ctx.end, arg_err, ctx.pgm,
                ctx.locals, ctx.num_locals, ctx.globals, ctx.num_globals, ctx.local_owner_pgm);
            if (!arg_err.empty()) {
                arg.discard(nullptr);
                // the error of an argument is the error of the expression (qore#6125); the reader is at an unknown
                // position after it, so the remaining arguments are not read
                call_args->deref(nullptr);
                ctx.error = arg_err;
                return QoreValue();
            } else {
                call_args->push(arg, nullptr);
            }
        }
    }
    const TypedHashDecl* hd = qore_aot_decode_expr_hashdecl_path(ctx.pgm, hashdecl_path);
    // a hashdecl with type parameters that cannot be resolved now is resolved with the instantiation of the call when
    // the hash is made (qore#6173)
    if (!hd && !strstr(hashdecl_path, "typeparam<")) {
        if (call_args) {
            call_args->deref(nullptr);
        }
        ctx.error = std::string("cannot resolve the hashdecl '") + hashdecl_path + "' of a hashdecl constructor";
        return QoreValue();
    }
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
    }
    // the parse's key check is not serialized, so the keys are always checked when the hash is made; a hashdecl with
    // type parameters that cannot be resolved now is resolved by its path when the hash is made, which raises an
    // exception if it cannot be found then either (qore#6173)
    NewHashDeclNode* nhd = hd
        ? new NewHashDeclNode(&loc_builtin, hd, pln, true)
        : new NewHashDeclNode(&loc_builtin, hashdecl_path, hashTypeInfo, pln);
    return QoreValue(nhd);
}

// ============================================================================
// COMPLEX_HASH_NEW (17)
// ============================================================================

static bool write_expr_complex_hash_new(AOTExprWriteCtx& ctx) {
    const AbstractQoreNode* node = ctx.expr.getInternalNode();
    if (auto* nch = dynamic_cast<const NewComplexHashNode*>(node)) {
        if (nch->typeInfo) {
            ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::COMPLEX_HASH_NEW));
            ctx.writer.writeStringRef(qore_get_aot_serializable_type_path(nch->typeInfo).c_str());
            // Serialize constructor args
            size_t nargs = nch->args ? nch->args->size() : 0;
            if (nargs > 255) {
                return false;
            }
            if (nargs > 0) {
                ctx.writer.writeU8(static_cast<uint8_t>(nargs));
                for (size_t j = 0; j < nch->args->size(); ++j) {
                    if (!::classifyAndWriteExpr(ctx.writer, nch->args->get(j),
                            ctx.parent_locals, ctx.parent_globals, ctx.const_reverse_map)) {
                        return false;
                    }
                }
            } else {
                ctx.writer.writeU8(0);
            }
            return true;
        }
    }
    return false;
}

static QoreValue read_expr_complex_hash_new(AOTExprReadCtx& ctx) {
    const char* type_path = ctx.reader.readStringRef(ctx.ptr);
    if (!type_path || !*type_path) {
        ctx.error = "a complex hash constructor has no type";
        return QoreValue();
    }
    uint8_t num_args = QoreAOTBinaryReader::readU8(ctx.ptr);
    QoreListNode* call_args = nullptr;
    if (num_args > 0) {
        call_args = qore_list_private::newList(true);
        for (uint8_t j = 0; j < num_args; ++j) {
            std::string arg_err;
            QoreValue arg = readOneExpr(ctx.reader, ctx.ptr, ctx.end, arg_err, ctx.pgm,
                ctx.locals, ctx.num_locals, ctx.globals, ctx.num_globals, ctx.local_owner_pgm);
            if (!arg_err.empty()) {
                arg.discard(nullptr);
                // the error of an argument is the error of the expression (qore#6125); the reader is at an unknown
                // position after it, so the remaining arguments are not read
                call_args->deref(nullptr);
                ctx.error = arg_err;
                return QoreValue();
            } else {
                call_args->push(arg, nullptr);
            }
        }
    }
    std::string type_error;
    QoreAOTTypeResolver type_resolver(ctx.pgm);
    const QoreTypeInfo* ti = type_resolver.resolveForSignature(type_path, type_error, qore_aot_get_type_param_owner());
    if (!ti) {
        if (call_args) {
            call_args->deref(nullptr);
        }
        ctx.error = std::string("cannot resolve the type '") + type_path + "' of a complex hash constructor";
        if (!type_error.empty()) {
            ctx.error += ": " + type_error;
        }
        return QoreValue();
    }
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
    }
    NewComplexHashNode* nch = new NewComplexHashNode(&loc_builtin, ti, pln);
    return QoreValue(nch);
}

// ============================================================================
// COMPLEX_LIST_NEW (18)
// ============================================================================

static bool write_expr_complex_list_new(AOTExprWriteCtx& ctx) {
    const AbstractQoreNode* node = ctx.expr.getInternalNode();
    if (auto* ncl = dynamic_cast<const NewComplexListNode*>(node)) {
        if (ncl->typeInfo) {
            ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::COMPLEX_LIST_NEW));
            ctx.writer.writeStringRef(qore_get_aot_serializable_type_path(ncl->typeInfo).c_str());
            // Serialize constructor arg (single QoreValue)
            if (ncl->args.hasNode()) {
                ctx.writer.writeU8(1);
                if (!::classifyAndWriteExpr(ctx.writer, ncl->args,
                        ctx.parent_locals, ctx.parent_globals, ctx.const_reverse_map)) {
                    return false;
                }
            } else {
                ctx.writer.writeU8(0);
            }
            return true;
        }
    }
    return false;
}

static QoreValue read_expr_complex_list_new(AOTExprReadCtx& ctx) {
    const char* type_path = ctx.reader.readStringRef(ctx.ptr);
    if (!type_path || !*type_path) {
        ctx.error = "a complex list constructor has no type";
        return QoreValue();
    }
    uint8_t num_args = QoreAOTBinaryReader::readU8(ctx.ptr);
    QoreValue arg_val;
    if (num_args > 0) {
        std::string arg_err;
        arg_val = readOneExpr(ctx.reader, ctx.ptr, ctx.end, arg_err, ctx.pgm,
            ctx.locals, ctx.num_locals, ctx.globals, ctx.num_globals, ctx.local_owner_pgm);
        if (!arg_err.empty()) {
            arg_val.discard(nullptr);
            arg_val = QoreValue();
            // the error of the argument is the error of the expression (qore#6125)
            ctx.error = arg_err;
            return QoreValue();
        }
    }
    std::string type_error;
    QoreAOTTypeResolver type_resolver(ctx.pgm);
    const QoreTypeInfo* ti = type_resolver.resolveForSignature(type_path, type_error, qore_aot_get_type_param_owner());
    if (!ti) {
        arg_val.discard(nullptr);
        ctx.error = std::string("cannot resolve the type '") + type_path + "' of a complex list constructor";
        if (!type_error.empty()) {
            ctx.error += ": " + type_error;
        }
        return QoreValue();
    }
    NewComplexListNode* ncl = new NewComplexListNode(&loc_builtin, ti, arg_val);
    return QoreValue(ncl);
}

// ============================================================================
// COMPLEX_BUFFER_NEW (107)
// ============================================================================

static bool write_expr_complex_buffer_new(AOTExprWriteCtx& ctx) {
    const AbstractQoreNode* node = ctx.expr.getInternalNode();
    if (auto* ncb = dynamic_cast<const NewComplexBufferNode*>(node)) {
        if (ncb->typeInfo) {
            ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::COMPLEX_BUFFER_NEW));
            std::string type_ref = qore_aot_list_call_arg_eval_map_prefix(ncb->args)
                + qore_get_aot_serializable_type_path(ncb->typeInfo);
            ctx.writer.writeStringRef(type_ref.c_str());
            ctx.writer.writeU8(static_cast<uint8_t>(ncb->initKind));
            if (ncb->args.hasNode()) {
                ctx.writer.writeU8(1);
                return ::classifyAndWriteExpr(ctx.writer, ncb->args,
                    ctx.parent_locals, ctx.parent_globals, ctx.const_reverse_map);
            }
            ctx.writer.writeU8(0);
            return true;
        }
    }
    return false;
}

static QoreValue read_expr_complex_buffer_new(AOTExprReadCtx& ctx) {
    const char* raw_type_path = ctx.reader.readStringRef(ctx.ptr);
    if (!raw_type_path || !*raw_type_path) {
        ctx.error = "a complex buffer constructor has no type";
        return QoreValue();
    }
    std::string type_path(raw_type_path);
    QoreAOTNamedCallArgs named;
    if (qore_aot_parse_named_call_arg_prefix(type_path, named) || type_path.empty()) {
        ctx.error = "invalid named-argument prefix on complex buffer constructor";
        return QoreValue();
    }
    QoreComplexBufferInitKind init_kind = static_cast<QoreComplexBufferInitKind>(
        QoreAOTBinaryReader::readU8(ctx.ptr));
    uint8_t num_args = QoreAOTBinaryReader::readU8(ctx.ptr);
    QoreValue arg_val;
    if (num_args > 0) {
        std::string arg_err;
        arg_val = readOneExpr(ctx.reader, ctx.ptr, ctx.end, arg_err, ctx.pgm,
            ctx.locals, ctx.num_locals, ctx.globals, ctx.num_globals, ctx.local_owner_pgm);
        if (!arg_err.empty()) {
            arg_val.discard(nullptr);
            arg_val = QoreValue();
            // the error of the argument is the error of the expression (qore#6125)
            ctx.error = arg_err;
            return QoreValue();
        }
    }
    if (qore_aot_apply_list_call_arg_eval_map(arg_val, named, ctx.error)) {
        arg_val.discard(nullptr);
        return QoreValue();
    }
    std::string type_error;
    QoreAOTTypeResolver type_resolver(ctx.pgm);
    const QoreTypeInfo* ti = type_resolver.resolveForSignature(type_path.c_str(), type_error,
        qore_aot_get_type_param_owner());
    if (!ti) {
        arg_val.discard(nullptr);
        ctx.error = std::string("cannot resolve the type '") + type_path + "' of a complex buffer constructor";
        if (!type_error.empty()) {
            ctx.error += ": " + type_error;
        }
        return QoreValue();
    }
    NewComplexBufferNode* ncb = new NewComplexBufferNode(&loc_builtin, ti, arg_val, init_kind);
    return QoreValue(ncb);
}

// ============================================================================
// CONST_ENUM (19)
// ============================================================================

static bool write_expr_const_enum(AOTExprWriteCtx& ctx) {
    if (!ctx.expr.hasNode() && ctx.expr.isEnum()) {
        const QoreEnumMember* member = ctx.expr.getEnumMember();
        ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::CONST_ENUM));
        std::string ns_path = member->getEnumDecl()->getNamespacePath();
        ctx.writer.writeStringRef(ns_path.c_str());
        ctx.writer.writeStringRef(member->getName());
        return true;
    }
    return false;
}

static QoreValue read_expr_const_enum(AOTExprReadCtx& ctx) {
    const char* enum_path = ctx.reader.readStringRef(ctx.ptr);
    const char* member_name = ctx.reader.readStringRef(ctx.ptr);
    if (!enum_path || !member_name) {
        return QoreValue();
    }
    const QoreNamespace* pns = nullptr;
    const QoreEnumDecl* ed = qore_program_private::get(*ctx.pgm)->findEnumCanonical(enum_path, pns);
    if (!ed) {
        return QoreValue();
    }
    const QoreEnumMember* member = ed->findMember(member_name);
    if (!member) {
        return QoreValue();
    }
    return QoreValue::makeEnum(member);
}

// ============================================================================
// CONST_STRING (20)
// ============================================================================

static bool write_expr_const_string(AOTExprWriteCtx& ctx) {
    // a string that a CONST_STRING cannot represent is written as a value
    if (ctx.expr.getType() == NT_STRING && qore_aot_string_needs_value(ctx.expr)) {
        ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::CONST_VALUE));
        return ctx.writer.writeValue(ctx.expr);
    }
    if (ctx.expr.isShortString()) {
        char buf[8];
        ctx.expr.getShortString(buf);
        ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::CONST_STRING));
        ctx.writer.writeStringRef(buf, ctx.expr.shortStringLen());
        return true;
    }

    const AbstractQoreNode* node = ctx.expr.getInternalNode();
    // note: safe; the node of ctx.expr, whose inline short string is written above
    if (auto* str = dynamic_cast<const QoreStringNode*>(node)) {
        ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::CONST_STRING));
        ctx.writer.writeStringRef(str->c_str(), str->size());
        return true;
    }
    return false;
}

static QoreValue read_expr_const_string(AOTExprReadCtx& ctx) {
    const char* str_content = ctx.reader.readStringRef(ctx.ptr);
    return QoreValue::makeUtf8StringValue(str_content);
}

// ============================================================================
// HASH_LITERAL (21)
// ============================================================================

static bool write_expr_hash_literal(AOTExprWriteCtx& ctx) {
    const AbstractQoreNode* node = ctx.expr.getInternalNode();
    if (auto* qhn = dynamic_cast<const QoreHashNode*>(node)) {
        if (qhn->size() <= 255) {
            ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::HASH_LITERAL));
            ctx.writer.writeU8(static_cast<uint8_t>(qhn->size()));
            ConstHashIterator it(qhn);
            while (it.next()) {
                ctx.writer.writeStringRef(it.getKey());
                if (!classifyAndWriteExpr(ctx.writer, it.get(), ctx.parent_locals,
                        ctx.parent_globals, ctx.const_reverse_map)) {
                    return false;
                }
            }
            return true;
        }
    }
    if (auto* phn = dynamic_cast<const QoreParseHashNode*>(node)) {
        const QoreParseHashNode::nvec_t& keys = phn->getKeys();
        const QoreParseHashNode::nvec_t& vals = phn->getValues();
        if (keys.size() <= 255) {
            // hash keys are stored in the default encoding; a key that cannot be converted is not a literal
            std::vector<std::string> key_names(keys.size());
            for (size_t i = 0; i < keys.size(); ++i) {
                if (keys[i].needsEval() || QoreHashKeyHelper::getConstKey(keys[i], key_names[i])) {
                    return false;
                }
            }
            ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::HASH_LITERAL));
            ctx.writer.writeU8(static_cast<uint8_t>(keys.size()));
            for (size_t i = 0; i < keys.size(); ++i) {
                ctx.writer.writeStringRef(key_names[i].c_str());
                if (!classifyAndWriteExpr(ctx.writer, vals[i], ctx.parent_locals,
                        ctx.parent_globals, ctx.const_reverse_map)) {
                    return false;
                }
            }
            return true;
        }
    }
    return false;
}

static QoreValue read_expr_hash_literal(AOTExprReadCtx& ctx) {
    uint8_t num_pairs = QoreAOTBinaryReader::readU8(ctx.ptr);
    QoreParseHashNode* phn = new QoreParseHashNode(&loc_builtin);
    for (uint8_t j = 0; j < num_pairs; ++j) {
        const char* key_str = ctx.reader.readStringRef(ctx.ptr);
        std::string val_err;
        QoreValue val = readOneExpr(ctx.reader, ctx.ptr, ctx.end, val_err, ctx.pgm,
            ctx.locals, ctx.num_locals, ctx.globals, ctx.num_globals, ctx.local_owner_pgm);
        if (!val_err.empty()) {
            ctx.error = val_err;
            val.discard(nullptr);
            phn->deref(nullptr);
            return QoreValue();
        }
        phn->add(new QoreStringNode(key_str ? key_str : ""), val, &loc_builtin);
    }
    return QoreValue(phn);
}

// ============================================================================
// PARSE_HASH (44)
// ============================================================================

static bool write_expr_parse_hash(AOTExprWriteCtx& ctx) {
    const AbstractQoreNode* node = ctx.expr.getInternalNode();
    auto* phn = dynamic_cast<const QoreParseHashNode*>(node);
    if (!phn) {
        return false;
    }

    const QoreParseHashNode::nvec_t& keys = phn->getKeys();
    const QoreParseHashNode::nvec_t& vals = phn->getValues();
    if (keys.size() > 255 || keys.size() != vals.size()) {
        return false;
    }

    ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::PARSE_HASH));
    ctx.writer.writeU8(static_cast<uint8_t>(keys.size()));
    for (size_t i = 0; i < keys.size(); ++i) {
        if (!classifyAndWriteExpr(ctx.writer, keys[i], ctx.parent_locals,
                ctx.parent_globals, ctx.const_reverse_map)
                || !classifyAndWriteExpr(ctx.writer, vals[i], ctx.parent_locals,
                ctx.parent_globals, ctx.const_reverse_map)) {
            return false;
        }
    }
    return true;
}

static QoreValue read_expr_parse_hash(AOTExprReadCtx& ctx) {
    uint8_t num_pairs = QoreAOTBinaryReader::readU8(ctx.ptr);
    QoreParseHashNode* phn = new QoreParseHashNode(&loc_builtin);
    for (uint8_t j = 0; j < num_pairs; ++j) {
        std::string key_err;
        QoreValue key = readOneExpr(ctx.reader, ctx.ptr, ctx.end, key_err, ctx.pgm,
            ctx.locals, ctx.num_locals, ctx.globals, ctx.num_globals, ctx.local_owner_pgm);
        std::string val_err;
        QoreValue val = readOneExpr(ctx.reader, ctx.ptr, ctx.end, val_err, ctx.pgm,
            ctx.locals, ctx.num_locals, ctx.globals, ctx.num_globals, ctx.local_owner_pgm);
        if (!key_err.empty() || !val_err.empty()) {
            key.discard(nullptr);
            val.discard(nullptr);
            phn->deref(nullptr);
            ctx.error = !key_err.empty() ? key_err : val_err;
            return QoreValue();
        }
        phn->add(key, val, &loc_builtin);
    }
    return QoreValue(phn);
}

// ============================================================================
// HASH_DEREF (22)
// ============================================================================

static bool write_expr_hash_deref(AOTExprWriteCtx& ctx) {
    const AbstractQoreNode* node = ctx.expr.getInternalNode();
    if (auto* hd = dynamic_cast<const QoreHashObjectDereferenceOperatorNode*>(node)) {
        ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::HASH_DEREF));
        if ((ctx.writer.feature_flags & QORE_AOT_FEAT_HASH_DEREF_TYPEINFO) != 0) {
            ctx.writer.writeStringRef(qore_get_aot_serializable_type_path(hd->getTypeInfo()).c_str());
        }
        return classifyAndWriteExpr(ctx.writer, hd->getLeft(), ctx.parent_locals,
                ctx.parent_globals, ctx.const_reverse_map)
            && classifyAndWriteExpr(ctx.writer, hd->getRight(), ctx.parent_locals,
                ctx.parent_globals, ctx.const_reverse_map);
    }
    return false;
}

static QoreValue read_expr_hash_deref(AOTExprReadCtx& ctx) {
    const QoreTypeInfo* result_type_info = nullptr;
    if ((ctx.reader.getHeader().feature_flags & QORE_AOT_FEAT_HASH_DEREF_TYPEINFO) != 0) {
        const char* type_path = ctx.reader.readStringRef(ctx.ptr);
        if (type_path && *type_path) {
            QoreAOTTypeResolver type_resolver(ctx.pgm);
            std::string type_error;
            // the type can name the type parameters of the generic function that the expression is in (qore#6121)
            result_type_info = type_resolver.resolveForSignature(type_path, type_error,
                qore_aot_get_type_param_owner());
            if (!result_type_info || !type_error.empty()) {
                ctx.error = "cannot resolve hash-dereference result type '";
                ctx.error += type_path;
                ctx.error += "'";
                if (!type_error.empty()) {
                    ctx.error += ": ";
                    ctx.error += type_error;
                }
                return QoreValue();
            }
        }
    }
    std::string left_err;
    QoreValue left = readOneExpr(ctx.reader, ctx.ptr, ctx.end, left_err, ctx.pgm,
        ctx.locals, ctx.num_locals, ctx.globals, ctx.num_globals, ctx.local_owner_pgm);
    if (!left_err.empty()) {
        ctx.error = left_err;
        return QoreValue();
    }
    std::string right_err;
    QoreValue right = readOneExpr(ctx.reader, ctx.ptr, ctx.end, right_err, ctx.pgm,
        ctx.locals, ctx.num_locals, ctx.globals, ctx.num_globals, ctx.local_owner_pgm);
    if (!right_err.empty()) {
        ctx.error = right_err;
        left.discard(nullptr);
        return QoreValue();
    }
    return QoreValue(new QoreHashObjectDereferenceOperatorNode(&loc_builtin, left, right, result_type_info));
}

// ============================================================================
// PARSE_REF (23)
// ============================================================================

static bool write_expr_parse_ref(AOTExprWriteCtx& ctx) {
    const AbstractQoreNode* node = ctx.expr.getInternalNode();
    if (auto* prn = dynamic_cast<const ParseReferenceNode*>(node)) {
        ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::PARSE_REF));
        ctx.writer.writeStringRef(qore_get_aot_serializable_type_path(prn->getTypeInfo()).c_str());
        return qore_aot_write_parse_ref_lvalue(ctx.writer, prn->getLVExp(), ctx.parent_locals, ctx.parent_globals,
            ctx.const_reverse_map);
    }
    return false;
}

void qore_aot_normalize_parse_ref_lvalue(QoreValue& inner) {
    // Mirror the source parser's setThreadSafe() call (ReferenceNode.cpp:281) and reconstruct any
    // ASSIGN(GLOBAL_VARREF, init_expr) root emitted by qore_aot_write_parse_ref_lvalue() into an
    // AOTGlobalVarRefInitNode (qore#8291).
    QoreSquareBracketsOperatorNode* parent_sq = nullptr;
    QoreHashObjectDereferenceOperatorNode* parent_hd = nullptr;
    QoreValue n = inner;
    while (n.hasNode()) {
        qore_type_t ntype = n.getType();
        if (ntype == NT_VARREF) {
            VarRefNode* vr = n.get<VarRefNode>();
            if (vr->getType() == VT_LOCAL && vr->ref.id) {
                vr->setThreadSafe();
            }
            return;
        }
        if (ntype == NT_SELF_VARREF || ntype == NT_CLASS_VARREF || ntype != NT_OPERATOR) {
            return;
        }
        if (auto* assign = dynamic_cast<QoreAssignmentOperatorNode*>(n.getInternalNode())) {
            QoreValue lhs = assign->getLeft();
            if (lhs.hasNode() && lhs.getType() == NT_VARREF) {
                VarRefNode* vr = lhs.get<VarRefNode>();
                if ((vr->getType() == VT_GLOBAL || vr->getType() == VT_THREAD_LOCAL) && vr->ref.var) {
#ifdef DEBUG
                    if (qore_dbg_aot_parse_ref_alloc_fails()) {
                        throw std::bad_alloc();
                    }
#endif
                    std::unique_ptr<char, decltype(&free)> name_copy(strdup(vr->ref.var->getName()), &free);
                    if (!name_copy) {
                        throw std::bad_alloc();
                    }
                    AOTGlobalVarRefInitNode* init_node = new AOTGlobalVarRefInitNode(&loc_builtin,
                        name_copy.get(), vr->ref.var, QoreValue());
                    name_copy.release();
                    init_node->setInitExpr(assign->swapRight(QoreValue()));
                    QoreValue replacement(init_node);
                    QoreValue old_node;
                    if (parent_sq) {
                        old_node = parent_sq->swapLeft(replacement);
                    } else if (parent_hd) {
                        old_node = parent_hd->swapLeft(replacement);
                    } else {
                        old_node = inner;
                        inner = replacement;
                    }
                    old_node.discard(nullptr);
                }
            }
            return;
        }
        if (auto* sq = dynamic_cast<QoreSquareBracketsOperatorNode*>(n.getInternalNode())) {
            parent_sq = sq;
            parent_hd = nullptr;
            n = sq->getLeft();
            continue;
        }
        if (auto* hd = dynamic_cast<QoreHashObjectDereferenceOperatorNode*>(n.getInternalNode())) {
            parent_sq = nullptr;
            parent_hd = hd;
            n = hd->getLeft();
            continue;
        }
        return;
    }
}

static QoreValue read_expr_parse_ref(AOTExprReadCtx& ctx) {
    const char* type_path = nullptr;
    if ((ctx.reader.getHeader().feature_flags & QORE_AOT_FEAT_PARSE_REF_TYPE) != 0) {
        type_path = ctx.reader.readStringRef(ctx.ptr);
    }
    std::string inner_err;
    QoreValue inner = readOneExpr(ctx.reader, ctx.ptr, ctx.end, inner_err, ctx.pgm,
        ctx.locals, ctx.num_locals, ctx.globals, ctx.num_globals, ctx.local_owner_pgm);
    AOTQoreValueRootGuard inner_guard(inner);
    if (!inner_err.empty()) {
        ctx.error = inner_err;
        return QoreValue();
    }
    const QoreTypeInfo* ref_ti = referenceTypeInfo;
    if (type_path && *type_path) {
        std::string type_error;
        QoreAOTTypeResolver type_resolver(ctx.pgm);
        // the type of a reference to a local of a generic function can name its type parameters (qore#5885)
        ref_ti = type_resolver.resolveForSignature(type_path, type_error, qore_aot_get_type_param_owner());
        if (!ref_ti) {
            ctx.error = "cannot resolve parse-reference type '" + std::string(type_path) + "': " + type_error;
            return QoreValue();
        }
        if (!QoreTypeInfo::isReference(ref_ti)) {
            ctx.error = "resolved parse-reference type '" + std::string(type_path)
                + "' is not a reference type";
            return QoreValue();
        }
    }
    // Keep this reader aligned with the source parser and the other AOT
    // expression readers: \local{key} must resolve through the closure-var
    // reference chain, and ASSIGN(GLOBAL_VARREF, init_expr) roots reconstruct
    // AOTGlobalVarRefInitNode (qore#8291).
    qore_aot_normalize_parse_ref_lvalue(inner);
#ifdef DEBUG
    if (qore_dbg_aot_parse_ref_alloc_fails()) {
        throw std::bad_alloc();
    }
#endif
    ParseReferenceNode* prn = new ParseReferenceNode(&loc_builtin, inner, ref_ti);
    inner_guard.release();
    return QoreValue(prn);
}

// ============================================================================
// CAST_HASHDECL (24)
// ============================================================================

static bool write_expr_cast_inner(AOTExprWriteCtx& ctx, QoreValue inner) {
    ctx.writer.writeU8(1);
    return ::classifyAndWriteExpr(ctx.writer, inner,
        ctx.parent_locals, ctx.parent_globals, ctx.const_reverse_map);
}

static bool read_expr_cast_inner(AOTExprReadCtx& ctx, QoreValue& inner);

static std::string get_expr_cast_type_path(const QoreTypeInfo* ti) {
    return qore_get_aot_serializable_type_path(ti);
}

// ============================================================================
// CAST_SCALAR (96)
// ============================================================================

static bool write_expr_cast_scalar(AOTExprWriteCtx& ctx) {
    const AbstractQoreNode* node = ctx.expr.getInternalNode();
    if (auto* sc = dynamic_cast<const QoreScalarCastOperatorNode*>(node)) {
        ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::CAST_SCALAR));
        ctx.writer.writeStringRef(get_expr_cast_type_path(sc->getCastTypeInfo()).c_str());
        ctx.writer.writeU8(sc->isOrNothing() ? 1 : 0);
        return write_expr_cast_inner(ctx, sc->getExp());
    }
    return false;
}

//! Sets the error of a cast whose type cannot be read or resolved; the expression slot then fails with it (qore#6125)
static QoreValue set_cast_type_error(AOTExprReadCtx& ctx, QoreValue& inner, const char* kind, const char* type_path,
        const std::string& type_error, const char* detail = nullptr) {
    inner.discard(nullptr);
    if (!type_path || !*type_path) {
        ctx.error = std::string(kind) + " has no target type";
        return QoreValue();
    }
    ctx.error = std::string("cannot resolve the target type '") + type_path + "' of " + kind;
    if (detail) {
        ctx.error += ": ";
        ctx.error += detail;
    } else if (!type_error.empty()) {
        ctx.error += ": ";
        ctx.error += type_error;
    }
    return QoreValue();
}

static QoreValue read_expr_cast_scalar(AOTExprReadCtx& ctx) {
    const char* type_path = ctx.reader.readStringRef(ctx.ptr);
    uint8_t or_nothing = QoreAOTBinaryReader::readU8(ctx.ptr);
    QoreValue inner;
    if (!read_expr_cast_inner(ctx, inner)) {
        return QoreValue();
    }
    std::string type_error;
    if (!type_path || !*type_path) {
        return set_cast_type_error(ctx, inner, "a scalar cast", type_path, type_error);
    }
    QoreAOTTypeResolver type_resolver(ctx.pgm);
    // the type can name the type parameters of the generic function that the cast is in
    const QoreTypeInfo* ti = type_resolver.resolveForSignature(type_path, type_error,
        qore_aot_get_type_param_owner());
    if (!ti || !type_error.empty()) {
        return set_cast_type_error(ctx, inner, "a scalar cast", type_path, type_error);
    }
    if (!QoreScalarCastOperatorNode::isSupportedCastType(ti)) {
        return set_cast_type_error(ctx, inner, "a scalar cast", type_path, type_error,
            "it is not a scalar cast type");
    }
    return QoreValue(new QoreScalarCastOperatorNode(&loc_builtin, ti, inner, or_nothing != 0));
}

static bool read_expr_cast_inner(AOTExprReadCtx& ctx, QoreValue& inner) {
    uint8_t has_inner = QoreAOTBinaryReader::readU8(ctx.ptr);
    if (!has_inner) {
        return true;
    }
    std::string inner_err;
    inner = readOneExpr(ctx.reader, ctx.ptr, ctx.end, inner_err, ctx.pgm,
        ctx.locals, ctx.num_locals, ctx.globals, ctx.num_globals, ctx.local_owner_pgm);
    if (!inner_err.empty()) {
        ctx.error = inner_err;
        inner.discard(nullptr);
        inner = QoreValue();
        return false;
    }
    return true;
}

static bool write_expr_cast_hashdecl(AOTExprWriteCtx& ctx) {
    const AbstractQoreNode* node = ctx.expr.getInternalNode();
    if (auto* hdc = dynamic_cast<const QoreHashDeclCastOperatorNode*>(node)) {
        const TypedHashDecl* hd = QoreTypeInfo::getUniqueReturnHashDecl(hdc->getCastTypeInfo());
        if (hd || hdc->getCastTypeInfo() == hashTypeInfo || hdc->isDynamicHashDeclCast()) {
            ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::CAST_HASHDECL));
            ctx.writer.writeStringRef(hd ? qore_aot_encode_expr_hashdecl_path(hd).c_str()
                : (hdc->isDynamicHashDeclCast() ? hdc->getDynamicHashDeclName().c_str() : "hash"));
            ctx.writer.writeU8(hdc->isOrNothing() ? 1 : 0);
            return write_expr_cast_inner(ctx, hdc->getExp());
        }
    }
    return false;
}

static QoreValue read_expr_cast_hashdecl(AOTExprReadCtx& ctx) {
    const char* hashdecl_path = ctx.reader.readStringRef(ctx.ptr);
    uint8_t or_nothing = QoreAOTBinaryReader::readU8(ctx.ptr);
    QoreValue inner;
    if (!read_expr_cast_inner(ctx, inner)) {
        return QoreValue();
    }
    if (!hashdecl_path || !*hashdecl_path) {
        inner.discard(nullptr);
        return QoreValue();
    }
    // If no inner expression, use empty hash for the cast (common case: <HashdeclType>{})
    if (!inner.hasNode()) {
        inner = QoreValue(new QoreHashNode(autoTypeInfo));
    }
    if (!strcmp(hashdecl_path, "hash")) {
        return QoreValue(new QoreHashDeclCastOperatorNode(&loc_builtin,
            static_cast<const TypedHashDecl*>(nullptr), inner, or_nothing != 0));
    }
    const TypedHashDecl* hd = qore_aot_decode_expr_hashdecl_path(ctx.pgm, hashdecl_path);
    auto* node = hd
        ? new QoreHashDeclCastOperatorNode(&loc_builtin, hd, inner, or_nothing != 0)
        : new QoreHashDeclCastOperatorNode(&loc_builtin, hashdecl_path, inner, or_nothing != 0);
    return QoreValue(node);
}

// ============================================================================
// CAST_COMPLEX_HASH (25)
// ============================================================================

static bool write_expr_cast_complex_hash(AOTExprWriteCtx& ctx) {
    const AbstractQoreNode* node = ctx.expr.getInternalNode();
    if (auto* chc = dynamic_cast<const QoreComplexHashCastOperatorNode*>(node)) {
        ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::CAST_COMPLEX_HASH));
        ctx.writer.writeStringRef(qore_get_aot_serializable_type_path(chc->getCastTypeInfo()).c_str());
        ctx.writer.writeU8(chc->isOrNothing() ? 1 : 0);
        return write_expr_cast_inner(ctx, chc->getExp());
    }
    return false;
}

static QoreValue read_expr_cast_complex_hash(AOTExprReadCtx& ctx) {
    const char* type_path = ctx.reader.readStringRef(ctx.ptr);
    uint8_t or_nothing = QoreAOTBinaryReader::readU8(ctx.ptr);
    QoreValue inner;
    if (!read_expr_cast_inner(ctx, inner)) {
        return QoreValue();
    }
    std::string type_error;
    if (!type_path || !*type_path) {
        return set_cast_type_error(ctx, inner, "a hash cast", type_path, type_error);
    }
    QoreAOTTypeResolver type_resolver(ctx.pgm);
    // the type can name the type parameters of the generic function that the cast is in
    const QoreTypeInfo* ti = type_resolver.resolveForSignature(type_path, type_error,
        qore_aot_get_type_param_owner());
    if (!ti || !type_error.empty()) {
        return set_cast_type_error(ctx, inner, "a hash cast", type_path, type_error);
    }
    auto* node = new QoreComplexHashCastOperatorNode(&loc_builtin, ti, inner, or_nothing != 0);
    return QoreValue(node);
}

// ============================================================================
// CAST_COMPLEX_LIST (26)
// ============================================================================

static bool write_expr_cast_complex_list(AOTExprWriteCtx& ctx) {
    const AbstractQoreNode* node = ctx.expr.getInternalNode();
    if (auto* clc = dynamic_cast<const QoreComplexListCastOperatorNode*>(node)) {
        ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::CAST_COMPLEX_LIST));
        const QoreTypeInfo* ti = clc->getCastTypeInfo();
        ctx.writer.writeStringRef(ti ? qore_get_aot_serializable_type_path(ti).c_str() : "list");
        ctx.writer.writeU8(clc->isOrNothing() ? 1 : 0);
        return write_expr_cast_inner(ctx, clc->getExp());
    }
    return false;
}

static QoreValue read_expr_cast_complex_list(AOTExprReadCtx& ctx) {
    const char* type_path = ctx.reader.readStringRef(ctx.ptr);
    uint8_t or_nothing = QoreAOTBinaryReader::readU8(ctx.ptr);
    QoreValue inner;
    if (!read_expr_cast_inner(ctx, inner)) {
        return QoreValue();
    }
    std::string type_error;
    if (!type_path || !*type_path) {
        return set_cast_type_error(ctx, inner, "a list cast", type_path, type_error);
    }
    if (!strcmp(type_path, "list")) {
        return QoreValue(new QoreComplexListCastOperatorNode(&loc_builtin, nullptr, inner, or_nothing != 0));
    }
    QoreAOTTypeResolver type_resolver(ctx.pgm);
    // the type can name the type parameters of the generic function that the cast is in
    const QoreTypeInfo* ti = type_resolver.resolveForSignature(type_path, type_error,
        qore_aot_get_type_param_owner());
    if (!ti || !type_error.empty()) {
        return set_cast_type_error(ctx, inner, "a list cast", type_path, type_error);
    }
    auto* node = new QoreComplexListCastOperatorNode(&loc_builtin, ti, inner, or_nothing != 0);
    return QoreValue(node);
}

// ============================================================================
// CAST_CLASS (27)
// ============================================================================

static bool write_expr_cast_class(AOTExprWriteCtx& ctx) {
    const AbstractQoreNode* node = ctx.expr.getInternalNode();
    if (auto* cc = dynamic_cast<const QoreClassCastOperatorNode*>(node)) {
        ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::CAST_CLASS));
        ctx.writer.writeStringRef(qore_aot_encode_class_cast(*cc).c_str());
        ctx.writer.writeU8(cc->isOrNothing() ? 1 : 0);
        return write_expr_cast_inner(ctx, cc->getExp());
    }
    return false;
}

static QoreValue read_expr_cast_class(AOTExprReadCtx& ctx) {
    const char* class_path = ctx.reader.readStringRef(ctx.ptr);
    uint8_t or_nothing = QoreAOTBinaryReader::readU8(ctx.ptr);
    QoreValue inner;
    if (!read_expr_cast_inner(ctx, inner)) {
        return QoreValue();
    }
    std::string type_error;
    if (!class_path || !*class_path) {
        return set_cast_type_error(ctx, inner, "a class cast", class_path, type_error);
    }
    std::string type_path;
    class_path = qore_aot_split_class_cast(class_path, type_path);
    const QoreTypeInfo* cast_type = nullptr;
    if (!type_path.empty()) {
        QoreAOTTypeResolver type_resolver(ctx.pgm);
        // the type can name the type parameters of the generic function that the cast is in
        cast_type = type_resolver.resolveForSignature(type_path.c_str(), type_error, qore_aot_get_type_param_owner());
        if (!cast_type || !type_error.empty()) {
            return set_cast_type_error(ctx, inner, "a class cast", type_path.c_str(), type_error);
        }
    }
    if (!strcmp(class_path, "object")) {
        return QoreValue(new QoreClassCastOperatorNode(&loc_builtin, nullptr, inner, or_nothing != 0));
    }
    const QoreClass* qc = qore_aot_resolve_class_ref(ctx.pgm, class_path, false);
    if (!qc) {
        // an encoded class reference has the module that provides the class before the class path:
        // "@qore-module:<module>\n<class path>"
        std::string class_desc = class_path;
        size_t nl = class_desc.find('\n');
        if (nl != std::string::npos) {
            std::string origin = class_desc.substr(0, nl);
            class_desc = class_desc.substr(nl + 1);
            if (!origin.compare(0, 13, "@qore-module:")) {
                class_desc += " (module " + origin.substr(13) + ")";
            }
        }
        return set_cast_type_error(ctx, inner, "a class cast", class_desc.c_str(), type_error,
            "the class cannot be found");
    }
    auto* node = new QoreClassCastOperatorNode(&loc_builtin, qc, inner, or_nothing != 0, cast_type);
    return QoreValue(node);
}

// ============================================================================
// CAST_ENUM (28)
// ============================================================================

static bool write_expr_cast_enum(AOTExprWriteCtx& ctx) {
    const AbstractQoreNode* node = ctx.expr.getInternalNode();
    if (auto* ec = dynamic_cast<const QoreEnumCastOperatorNode*>(node)) {
        ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::CAST_ENUM));
        ctx.writer.writeStringRef(qore_get_aot_serializable_type_path(ec->getCastTypeInfo()).c_str());
        ctx.writer.writeU8(ec->isOrNothing() ? 1 : 0);
        return write_expr_cast_inner(ctx, ec->getExp());
    }
    return false;
}

static QoreValue read_expr_cast_enum(AOTExprReadCtx& ctx) {
    const char* enum_path = ctx.reader.readStringRef(ctx.ptr);
    uint8_t or_nothing = QoreAOTBinaryReader::readU8(ctx.ptr);
    QoreValue inner;
    if (!read_expr_cast_inner(ctx, inner)) {
        return QoreValue();
    }
    std::string type_error;
    if (!enum_path || !*enum_path) {
        return set_cast_type_error(ctx, inner, "an enum cast", enum_path, type_error);
    }
    QoreAOTTypeResolver type_resolver(ctx.pgm);
    const QoreTypeInfo* ti = type_resolver.resolveForSignature(enum_path, type_error,
        qore_aot_get_type_param_owner());
    if (!ti || !type_error.empty()) {
        return set_cast_type_error(ctx, inner, "an enum cast", enum_path, type_error);
    }
    // the type of an "or nothing" cast (*Enum) is not an enum itself; as when the cast is parsed
    const QoreEnumDecl* ed = or_nothing ? QoreTypeInfo::getReturnEnum(ti) : QoreTypeInfo::getUniqueReturnEnum(ti);
    if (!ed) {
        return set_cast_type_error(ctx, inner, "an enum cast", enum_path, type_error, "it is not an enum type");
    }
    auto* node = new QoreEnumCastOperatorNode(&loc_builtin, ed, ti, inner, or_nothing != 0);
    return QoreValue(node);
}

// ============================================================================
// CONST_INT (29)
// ============================================================================

static bool write_expr_const_int(AOTExprWriteCtx& ctx) {
    if (!ctx.expr.hasNode() && ctx.expr.getType() == NT_INT) {
        ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::CONST_INT));
        ctx.writer.writeI64(ctx.expr.getAsBigInt());
        return true;
    }
    if (ctx.expr.hasNode()) {
        if (auto* i = dynamic_cast<const QoreBigIntNode*>(ctx.expr.getInternalNode())) {
            ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::CONST_INT));
            ctx.writer.writeI64(i->getValue());
            return true;
        }
    }
    return false;
}

static QoreValue read_expr_const_int(AOTExprReadCtx& ctx) {
    return QoreValue(QoreAOTBinaryReader::readI64(ctx.ptr));
}

// ============================================================================
// CONST_FLOAT (30)
// ============================================================================

static bool write_expr_const_float(AOTExprWriteCtx& ctx) {
    if (!ctx.expr.hasNode() && ctx.expr.getType() == NT_FLOAT) {
        ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::CONST_FLOAT));
        ctx.writer.writeF64(ctx.expr.getAsFloat());
        return true;
    }
    if (ctx.expr.hasNode()) {
        if (auto* f = dynamic_cast<const QoreBigFloatNode*>(ctx.expr.getInternalNode())) {
            ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::CONST_FLOAT));
            ctx.writer.writeF64(f->getValue());
            return true;
        }
    }
    return false;
}

static QoreValue read_expr_const_float(AOTExprReadCtx& ctx) {
    return QoreValue(QoreAOTBinaryReader::readF64(ctx.ptr));
}

// ============================================================================
// CONST_BOOL (31)
// ============================================================================

static bool write_expr_const_bool(AOTExprWriteCtx& ctx) {
    if (!ctx.expr.hasNode() && ctx.expr.getType() == NT_BOOLEAN) {
        ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::CONST_BOOL));
        ctx.writer.writeU8(ctx.expr.getAsBool() ? 1 : 0);
        return true;
    }
    return false;
}

static QoreValue read_expr_const_bool(AOTExprReadCtx& ctx) {
    return QoreValue((bool)QoreAOTBinaryReader::readU8(ctx.ptr));
}

// ============================================================================
// CONST_NOTHING (32)
// ============================================================================

static bool write_expr_const_nothing(AOTExprWriteCtx& ctx) {
    if (!ctx.expr.hasNode() && ctx.expr.getType() == NT_NOTHING) {
        ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::CONST_NOTHING));
        return true;
    }
    if (ctx.expr.hasNode() && dynamic_cast<const QoreNothingNode*>(ctx.expr.getInternalNode())) {
        ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::CONST_NOTHING));
        return true;
    }
    return false;
}

static QoreValue read_expr_const_nothing(AOTExprReadCtx& ctx) {
    (void)ctx;
    return QoreValue();
}

// ============================================================================
// CONST_NULL (34)
// ============================================================================

static bool write_expr_const_null(AOTExprWriteCtx& ctx) {
    if ((!ctx.expr.hasNode() && ctx.expr.getType() == NT_NULL)
            || (ctx.expr.hasNode() && dynamic_cast<const QoreNullNode*>(ctx.expr.getInternalNode()))) {
        ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::CONST_NULL));
        return true;
    }
    return false;
}

static QoreValue read_expr_const_null(AOTExprReadCtx& ctx) {
    (void)ctx;
    return QoreValue(null());
}

// ============================================================================
// LIST_LITERAL (33)
// ============================================================================

static bool write_expr_list_literal(AOTExprWriteCtx& ctx) {
    const AbstractQoreNode* node = ctx.expr.getInternalNode();
    if (auto* qln = dynamic_cast<const QoreListNode*>(node)) {
        if (qln->size() <= 255) {
            ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::LIST_LITERAL));
            ctx.writer.writeU8(static_cast<uint8_t>(qln->size()));
            for (size_t i = 0; i < qln->size(); ++i) {
                if (!classifyAndWriteExpr(ctx.writer, qln->retrieveEntry(i),
                        ctx.parent_locals, ctx.parent_globals, ctx.const_reverse_map)) {
                    return false;
                }
            }
            return true;
        }
    }
    if (auto* pln = dynamic_cast<const QoreParseListNode*>(node)) {
        if (pln->size() <= 255) {
            ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::LIST_LITERAL));
            ctx.writer.writeU8(static_cast<uint8_t>(pln->size()));
            for (size_t i = 0; i < pln->size(); ++i) {
                if (!classifyAndWriteExpr(ctx.writer, pln->get(i), ctx.parent_locals,
                        ctx.parent_globals, ctx.const_reverse_map)) {
                    return false;
                }
            }
            return true;
        }
    }
    return false;
}

static QoreValue read_expr_list_literal(AOTExprReadCtx& ctx) {
    uint8_t count = QoreAOTBinaryReader::readU8(ctx.ptr);
    QoreParseListNode* pln = new QoreParseListNode(&loc_builtin);
    for (uint8_t j = 0; j < count; ++j) {
        std::string val_err;
        QoreValue val = readOneExpr(ctx.reader, ctx.ptr, ctx.end, val_err, ctx.pgm,
            ctx.locals, ctx.num_locals, ctx.globals, ctx.num_globals, ctx.local_owner_pgm);
        if (!val_err.empty()) {
            ctx.error = val_err;
            val.discard(nullptr);
            pln->deref();
            return QoreValue();
        }
        pln->add(val, &loc_builtin);
    }
    return QoreValue(pln);
}

// ============================================================================
// DOT_EVAL_TARGET (35)
// ============================================================================

static bool write_expr_dot_eval_target(AOTExprWriteCtx& ctx) {
    // Written by classifyAndWriteExpr in QoreAOTBinary.cpp when encountering a
    // QoreDotEvalOperatorNode as an inline sub-expression. The writer there is
    // responsible for emitting the full payload (class/method/is_pseudo + target
    // expression + args); this entry is only here so the registry has a symbol.
    ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::DOT_EVAL_TARGET));
    return true;
}

static QoreValue read_expr_dot_eval_target(AOTExprReadCtx& ctx) {
    QoreAOTDotTarget identity;
    if (!qore_aot_read_dot_target(ctx.reader, ctx.ptr, ctx.end, ctx.pgm, false, identity, ctx.error)) {
        return QoreValue();
    }
    const char* method_name = identity.name.c_str();

    // Target expression
    std::string target_err;
    QoreValue target = readOneExpr(ctx.reader, ctx.ptr, ctx.end, target_err, ctx.pgm,
        ctx.locals, ctx.num_locals, ctx.globals, ctx.num_globals, ctx.local_owner_pgm);
    if (!target_err.empty()) {
        ctx.error = "DOT_EVAL_TARGET target: " + target_err;
        target.discard(nullptr);
        return QoreValue();
    }

    // Args list
    uint8_t num_args = QoreAOTBinaryReader::readU8(ctx.ptr);
    QoreParseListNode* pln = nullptr;
    if (num_args > 0) {
        pln = new QoreParseListNode(&loc_builtin);
        for (uint8_t j = 0; j < num_args; ++j) {
            std::string arg_err;
            QoreValue arg = readOneExpr(ctx.reader, ctx.ptr, ctx.end, arg_err, ctx.pgm,
                ctx.locals, ctx.num_locals, ctx.globals, ctx.num_globals, ctx.local_owner_pgm);
            if (!arg_err.empty()) {
                ctx.error = "DOT_EVAL_TARGET arg " + std::to_string(j) + ": " + arg_err;
                arg.discard(nullptr);
                pln->deref();
                target.discard(nullptr);
                return QoreValue();
            }
            pln->add(arg, &loc_builtin);
        }
    }

    // Build MethodCallNode with parse_args list; call resolveParseArgs() to
    // populate the evaluated args list so AbstractMethodCallNode::exec can find
    // them at runtime (parseInit is never re-run for AOT-deserialized nodes).
    MethodCallNode* mc = new MethodCallNode(&loc_builtin, strdup(method_name), pln);

    if (identity.method) {
        mc->parseSetClassAndMethod(identity.receiver, identity.method);
        if (identity.flags & QORE_AOT_DOT_EVAL_TARGET_PSEUDO) {
            mc->setPseudo(identity.receiver->getTypeInfo());
        }
        if (identity.variant) {
            mc->setVariant(identity.variant);
        }
    }
    if (!identity.type_args.empty()) {
        // the variant is chosen when the call is made: the type arguments have no owner, as for a parsed call whose
        // variant is chosen at run time (qore#5791); they can name the type parameters of the code whose context is
        // being built (qore#5733)
        QoreTypeParamInstantiation inst;
        if (!qore_aot_decode_call_type_args(ctx.pgm, identity.type_args.c_str(), nullptr,
                qore_aot_get_type_param_owner(), inst)) {
            ctx.error = std::string("cannot resolve the explicit type arguments of the call of method '")
                + method_name + "' in an inline DOT_EVAL_TARGET expression";
            mc->deref();
            target.discard(nullptr);
            return QoreValue();
        }
        if (!inst.type_args.empty()) {
            mc->setExplicitTypeParamInstantiation(std::move(inst));
        }
    }
    mc->resolveParseArgs();
    // the binding has one entry for each argument
    auto& named = identity.named;
    size_t nargs = mc->getArgs() ? mc->getArgs()->size() : 0;
    if ((named.has_names && named.names.size() != nargs)
            || (named.has_map && named.source_to_param.size() != nargs)) {
        mc->deref(nullptr);
        target.discard(nullptr);
        ctx.error = "named call arguments that do not match the number of arguments in inline DOT_EVAL_TARGET "
            "expression";
        return QoreValue();
    }
    if (named.has_names) {
        mc->setRuntimeArgNames(std::move(named.names));
    } else if (named.has_map) {
        mc->setCallArgEvalMap(std::move(named.source_to_param), named.result_size);
    }

    return QoreValue(new QoreDotEvalOperatorNode(&loc_builtin, target, mc));
}

// ============================================================================
// AST_EXPR (103)
// ============================================================================

static bool write_expr_ast_expr(AOTExprWriteCtx& ctx) {
    ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::AST_EXPR));
    return classifyAndWriteExpr(ctx.writer, ctx.expr, ctx.parent_locals,
        ctx.parent_globals, ctx.const_reverse_map);
}

static QoreValue read_expr_ast_expr(AOTExprReadCtx& ctx) {
    return readOneExpr(ctx.reader, ctx.ptr, ctx.end, ctx.error, ctx.pgm,
        ctx.locals, ctx.num_locals, ctx.globals, ctx.num_globals, ctx.local_owner_pgm);
}

// ============================================================================
// CONST_VALUE (41)
// ============================================================================

static bool write_expr_const_value(AOTExprWriteCtx& ctx) {
    ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::CONST_VALUE));
    return ctx.writer.writeValue(ctx.expr);
}

static QoreValue read_expr_const_value(AOTExprReadCtx& ctx) {
    std::string value_error;
    // the Program resolves the hashdecls and types of typed container values (#5895); reading the value runs no code
    // of the Program, so it is only made current, not entered (qore#6185)
    QoreValue rv;
    {
        QoreProgramContextHelper value_pch(ctx.pgm);
        rv = ctx.reader.readValue(ctx.ptr, ctx.end, value_error, ctx.pgm);
    }
    if (!value_error.empty()) {
        ctx.error = value_error;
    }
    return rv;
}

// ============================================================================
// PLUS (42)
// ============================================================================

static bool write_expr_plus(AOTExprWriteCtx& ctx) {
    const AbstractQoreNode* node = ctx.expr.getInternalNode();
    auto* op = dynamic_cast<const QorePlusOperatorNode*>(node);
    if (!op) {
        return false;
    }

    ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::PLUS));
    ctx.writer.writeU8(qore_aot_timeout_flags(*op));
    return classifyAndWriteExpr(ctx.writer, op->getLeft(), ctx.parent_locals,
            ctx.parent_globals, ctx.const_reverse_map)
        && classifyAndWriteExpr(ctx.writer, op->getRight(), ctx.parent_locals,
            ctx.parent_globals, ctx.const_reverse_map);
}

static QoreValue read_expr_plus(AOTExprReadCtx& ctx) {
    if (ctx.ptr >= ctx.end) {
        ctx.error = "truncated PLUS expression";
        return QoreValue();
    }
    uint8_t timeout_flags = QoreAOTBinaryReader::readU8(ctx.ptr);
    if (timeout_flags & ~QORE_AOT_TIMEOUT_FLAGS_KNOWN) {
        ctx.error = "unknown timeout flags " + std::to_string(timeout_flags) + " of a PLUS expression";
        return QoreValue();
    }
    std::string left_err;
    QoreValue left = readOneExpr(ctx.reader, ctx.ptr, ctx.end, left_err, ctx.pgm,
        ctx.locals, ctx.num_locals, ctx.globals, ctx.num_globals, ctx.local_owner_pgm);
    std::string right_err;
    QoreValue right = readOneExpr(ctx.reader, ctx.ptr, ctx.end, right_err, ctx.pgm,
        ctx.locals, ctx.num_locals, ctx.globals, ctx.num_globals, ctx.local_owner_pgm);
    if (!left_err.empty() || !right_err.empty()) {
        left.discard(nullptr);
        right.discard(nullptr);
        ctx.error = !left_err.empty() ? left_err : right_err;
        return QoreValue();
    }
    QorePlusOperatorNode* op = new QorePlusOperatorNode(&loc_builtin, left, right);
    qore_aot_set_timeout_flags(*op, timeout_flags);
    return QoreValue(op);
}

// ============================================================================
// SQUARE_BRACKET (43)
// ============================================================================

static bool write_expr_square_bracket(AOTExprWriteCtx& ctx) {
    const AbstractQoreNode* node = ctx.expr.getInternalNode();
    auto* op = qore_exact_node_cast<QoreSquareBracketsOperatorNode>(node);
    if (!op) {
        return false;
    }

    ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::SQUARE_BRACKET));
    return classifyAndWriteExpr(ctx.writer, op->getLeft(), ctx.parent_locals,
            ctx.parent_globals, ctx.const_reverse_map)
        && classifyAndWriteExpr(ctx.writer, op->getRight(), ctx.parent_locals,
            ctx.parent_globals, ctx.const_reverse_map);
}

static QoreValue read_expr_square_bracket(AOTExprReadCtx& ctx) {
    std::string left_err;
    QoreValue left = readOneExpr(ctx.reader, ctx.ptr, ctx.end, left_err, ctx.pgm,
        ctx.locals, ctx.num_locals, ctx.globals, ctx.num_globals, ctx.local_owner_pgm);
    std::string right_err;
    QoreValue right = readOneExpr(ctx.reader, ctx.ptr, ctx.end, right_err, ctx.pgm,
        ctx.locals, ctx.num_locals, ctx.globals, ctx.num_globals, ctx.local_owner_pgm);
    if (!left_err.empty() || !right_err.empty()) {
        left.discard(nullptr);
        right.discard(nullptr);
        ctx.error = !left_err.empty() ? left_err : right_err;
        return QoreValue();
    }
    // compiled code is %modern: its operator has negative offsets (qore#6294)
    QoreSquareBracketsOperatorNode* node = new QoreSquareBracketsOperatorNode(&loc_builtin, left, right);
    node->setCompiledCodeOptions();
    return QoreValue(node);
}

static bool write_expr_square_bracket_range(AOTExprWriteCtx& ctx) {
    const AbstractQoreNode* node = ctx.expr.getInternalNode();
    auto* op = dynamic_cast<const QoreSquareBracketsRangeOperatorNode*>(node);
    if (!op) {
        return false;
    }

    ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::SQUARE_BRACKET_RANGE));
    return classifyAndWriteExpr(ctx.writer, op->get(0), ctx.parent_locals,
            ctx.parent_globals, ctx.const_reverse_map)
        && classifyAndWriteExpr(ctx.writer, op->get(1), ctx.parent_locals,
            ctx.parent_globals, ctx.const_reverse_map)
        && classifyAndWriteExpr(ctx.writer, op->get(2), ctx.parent_locals,
            ctx.parent_globals, ctx.const_reverse_map);
}

static QoreValue read_expr_square_bracket_range(AOTExprReadCtx& ctx) {
    std::string src_err;
    QoreValue src = readOneExpr(ctx.reader, ctx.ptr, ctx.end, src_err, ctx.pgm,
        ctx.locals, ctx.num_locals, ctx.globals, ctx.num_globals, ctx.local_owner_pgm);
    std::string start_err;
    QoreValue start = readOneExpr(ctx.reader, ctx.ptr, ctx.end, start_err, ctx.pgm,
        ctx.locals, ctx.num_locals, ctx.globals, ctx.num_globals, ctx.local_owner_pgm);
    std::string stop_err;
    QoreValue stop = readOneExpr(ctx.reader, ctx.ptr, ctx.end, stop_err, ctx.pgm,
        ctx.locals, ctx.num_locals, ctx.globals, ctx.num_globals, ctx.local_owner_pgm);
    if (!src_err.empty() || !start_err.empty() || !stop_err.empty()) {
        src.discard(nullptr);
        start.discard(nullptr);
        stop.discard(nullptr);
        ctx.error = !src_err.empty() ? src_err : (!start_err.empty() ? start_err : stop_err);
        return QoreValue();
    }
    return QoreValue(new QoreSquareBracketsRangeOperatorNode(&loc_builtin, src, start, stop));
}

// ============================================================================
// EXISTS (45)
// ============================================================================

static bool write_expr_exists(AOTExprWriteCtx& ctx) {
    const AbstractQoreNode* node = ctx.expr.getInternalNode();
    auto* op = dynamic_cast<const QoreExistsOperatorNode*>(node);
    if (!op) {
        return false;
    }

    ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::EXISTS));
    return classifyAndWriteExpr(ctx.writer, op->getExp(), ctx.parent_locals,
        ctx.parent_globals, ctx.const_reverse_map);
}

static QoreValue read_expr_exists(AOTExprReadCtx& ctx) {
    std::string operand_err;
    QoreValue operand = readOneExpr(ctx.reader, ctx.ptr, ctx.end, operand_err, ctx.pgm,
        ctx.locals, ctx.num_locals, ctx.globals, ctx.num_globals, ctx.local_owner_pgm);
    if (!operand_err.empty()) {
        operand.discard(nullptr);
        ctx.error = operand_err;
        return QoreValue();
    }
    return QoreValue(new QoreExistsOperatorNode(&loc_builtin, operand));
}

// ============================================================================
// IMPLICIT_ARG (46)
// ============================================================================

static bool write_expr_implicit_arg(AOTExprWriteCtx& ctx) {
    const AbstractQoreNode* node = ctx.expr.getInternalNode();
    auto* ia = dynamic_cast<const QoreImplicitArgumentNode*>(node);
    if (!ia) {
        return false;
    }

    ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::IMPLICIT_ARG));
    ctx.writer.writeI64(static_cast<int64_t>(ia->getOffset()));
    return true;
}

static QoreValue read_expr_implicit_arg(AOTExprReadCtx& ctx) {
    int64_t offset = QoreAOTBinaryReader::readI64(ctx.ptr);
    int ctor_offset;
    if (!qore_aot_implicit_arg_ctor_offset(offset, ctor_offset)) {
        ctx.error = "invalid implicit argument offset " + std::to_string(offset);
        return QoreValue();
    }
    return QoreValue(new QoreImplicitArgumentNode(&loc_builtin, ctor_offset));
}

// ============================================================================
// MINUS (47)
// ============================================================================

static bool write_expr_minus(AOTExprWriteCtx& ctx) {
    const AbstractQoreNode* node = ctx.expr.getInternalNode();
    auto* op = dynamic_cast<const QoreMinusOperatorNode*>(node);
    if (!op) {
        return false;
    }

    ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::MINUS));
    ctx.writer.writeU8(qore_aot_timeout_flags(*op));
    return classifyAndWriteExpr(ctx.writer, op->getLeft(), ctx.parent_locals,
            ctx.parent_globals, ctx.const_reverse_map)
        && classifyAndWriteExpr(ctx.writer, op->getRight(), ctx.parent_locals,
            ctx.parent_globals, ctx.const_reverse_map);
}

static QoreValue read_expr_minus(AOTExprReadCtx& ctx) {
    if (ctx.ptr >= ctx.end) {
        ctx.error = "truncated MINUS expression";
        return QoreValue();
    }
    uint8_t timeout_flags = QoreAOTBinaryReader::readU8(ctx.ptr);
    if (timeout_flags & ~QORE_AOT_TIMEOUT_FLAGS_KNOWN) {
        ctx.error = "unknown timeout flags " + std::to_string(timeout_flags) + " of a MINUS expression";
        return QoreValue();
    }
    std::string left_err;
    QoreValue left = readOneExpr(ctx.reader, ctx.ptr, ctx.end, left_err, ctx.pgm,
        ctx.locals, ctx.num_locals, ctx.globals, ctx.num_globals, ctx.local_owner_pgm);
    std::string right_err;
    QoreValue right = readOneExpr(ctx.reader, ctx.ptr, ctx.end, right_err, ctx.pgm,
        ctx.locals, ctx.num_locals, ctx.globals, ctx.num_globals, ctx.local_owner_pgm);
    if (!left_err.empty() || !right_err.empty()) {
        left.discard(nullptr);
        right.discard(nullptr);
        ctx.error = !left_err.empty() ? left_err : right_err;
        return QoreValue();
    }
    QoreMinusOperatorNode* op = new QoreMinusOperatorNode(&loc_builtin, left, right);
    qore_aot_set_timeout_flags(*op, timeout_flags);
    return QoreValue(op);
}

// ============================================================================
// MULTIPLY/DIVIDE/MODULO (49-51)
// ============================================================================

static bool write_expr_multiply(AOTExprWriteCtx& ctx) {
    const AbstractQoreNode* node = ctx.expr.getInternalNode();
    auto* op = dynamic_cast<const QoreMultiplicationOperatorNode*>(node);
    if (!op) {
        return false;
    }

    ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::MULTIPLY));
    return classifyAndWriteExpr(ctx.writer, op->getLeft(), ctx.parent_locals,
            ctx.parent_globals, ctx.const_reverse_map)
        && classifyAndWriteExpr(ctx.writer, op->getRight(), ctx.parent_locals,
            ctx.parent_globals, ctx.const_reverse_map);
}

static QoreValue read_expr_multiply(AOTExprReadCtx& ctx) {
    std::string left_err;
    QoreValue left = readOneExpr(ctx.reader, ctx.ptr, ctx.end, left_err, ctx.pgm,
        ctx.locals, ctx.num_locals, ctx.globals, ctx.num_globals, ctx.local_owner_pgm);
    std::string right_err;
    QoreValue right = readOneExpr(ctx.reader, ctx.ptr, ctx.end, right_err, ctx.pgm,
        ctx.locals, ctx.num_locals, ctx.globals, ctx.num_globals, ctx.local_owner_pgm);
    if (!left_err.empty() || !right_err.empty()) {
        left.discard(nullptr);
        right.discard(nullptr);
        ctx.error = !left_err.empty() ? left_err : right_err;
        return QoreValue();
    }
    return QoreValue(new QoreMultiplicationOperatorNode(&loc_builtin, left, right));
}

static bool write_expr_divide(AOTExprWriteCtx& ctx) {
    const AbstractQoreNode* node = ctx.expr.getInternalNode();
    auto* op = dynamic_cast<const QoreDivisionOperatorNode*>(node);
    if (!op) {
        return false;
    }

    ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::DIVIDE));
    return classifyAndWriteExpr(ctx.writer, op->getLeft(), ctx.parent_locals,
            ctx.parent_globals, ctx.const_reverse_map)
        && classifyAndWriteExpr(ctx.writer, op->getRight(), ctx.parent_locals,
            ctx.parent_globals, ctx.const_reverse_map);
}

static QoreValue read_expr_divide(AOTExprReadCtx& ctx) {
    std::string left_err;
    QoreValue left = readOneExpr(ctx.reader, ctx.ptr, ctx.end, left_err, ctx.pgm,
        ctx.locals, ctx.num_locals, ctx.globals, ctx.num_globals, ctx.local_owner_pgm);
    std::string right_err;
    QoreValue right = readOneExpr(ctx.reader, ctx.ptr, ctx.end, right_err, ctx.pgm,
        ctx.locals, ctx.num_locals, ctx.globals, ctx.num_globals, ctx.local_owner_pgm);
    if (!left_err.empty() || !right_err.empty()) {
        left.discard(nullptr);
        right.discard(nullptr);
        ctx.error = !left_err.empty() ? left_err : right_err;
        return QoreValue();
    }
    return QoreValue(new QoreDivisionOperatorNode(&loc_builtin, left, right));
}

static bool write_expr_modulo(AOTExprWriteCtx& ctx) {
    const AbstractQoreNode* node = ctx.expr.getInternalNode();
    auto* op = dynamic_cast<const QoreModuloOperatorNode*>(node);
    if (!op) {
        return false;
    }

    ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::MODULO));
    return classifyAndWriteExpr(ctx.writer, op->getLeft(), ctx.parent_locals,
            ctx.parent_globals, ctx.const_reverse_map)
        && classifyAndWriteExpr(ctx.writer, op->getRight(), ctx.parent_locals,
            ctx.parent_globals, ctx.const_reverse_map);
}

static QoreValue read_expr_modulo(AOTExprReadCtx& ctx) {
    std::string left_err;
    QoreValue left = readOneExpr(ctx.reader, ctx.ptr, ctx.end, left_err, ctx.pgm,
        ctx.locals, ctx.num_locals, ctx.globals, ctx.num_globals, ctx.local_owner_pgm);
    std::string right_err;
    QoreValue right = readOneExpr(ctx.reader, ctx.ptr, ctx.end, right_err, ctx.pgm,
        ctx.locals, ctx.num_locals, ctx.globals, ctx.num_globals, ctx.local_owner_pgm);
    if (!left_err.empty() || !right_err.empty()) {
        left.discard(nullptr);
        right.discard(nullptr);
        ctx.error = !left_err.empty() ? left_err : right_err;
        return QoreValue();
    }
    return QoreValue(new QoreModuloOperatorNode(&loc_builtin, left, right));
}

// ============================================================================
// KEYS (48)
// ============================================================================

static bool write_expr_keys(AOTExprWriteCtx& ctx) {
    const AbstractQoreNode* node = ctx.expr.getInternalNode();
    auto* op = dynamic_cast<const QoreKeysOperatorNode*>(node);
    if (!op) {
        return false;
    }

    ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::KEYS));
    return classifyAndWriteExpr(ctx.writer, op->getExp(), ctx.parent_locals,
        ctx.parent_globals, ctx.const_reverse_map);
}

static QoreValue read_expr_keys(AOTExprReadCtx& ctx) {
    std::string operand_err;
    QoreValue operand = readOneExpr(ctx.reader, ctx.ptr, ctx.end, operand_err, ctx.pgm,
        ctx.locals, ctx.num_locals, ctx.globals, ctx.num_globals, ctx.local_owner_pgm);
    if (!operand_err.empty()) {
        operand.discard(nullptr);
        ctx.error = operand_err;
        return QoreValue();
    }
    return QoreValue(new QoreKeysOperatorNode(&loc_builtin, operand));
}

// ============================================================================
// IMPLICIT_ELEM (52)
// ============================================================================

static bool write_expr_implicit_elem(AOTExprWriteCtx& ctx) {
    const AbstractQoreNode* node = ctx.expr.getInternalNode();
    auto* ien = dynamic_cast<const QoreImplicitElementNode*>(node);
    if (!ien) {
        return false;
    }

    ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::IMPLICIT_ELEM));
    return true;
}

static QoreValue read_expr_implicit_elem(AOTExprReadCtx& ctx) {
    (void)ctx;
    return QoreValue(new QoreImplicitElementNode(&loc_builtin));
}

// ============================================================================
// INSTANCEOF (53)
// ============================================================================

static bool write_expr_instanceof(AOTExprWriteCtx& ctx) {
    const AbstractQoreNode* node = ctx.expr.getInternalNode();
    auto* inst = dynamic_cast<const QoreInstanceOfOperatorNode*>(node);
    if (!inst) {
        return false;
    }
    const QoreTypeInfo* ti = inst->getInstanceTypeInfo();
    std::string type_path = qore_get_aot_serializable_type_path(ti);
    if (type_path.empty()) {
        return false;
    }

    ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::INSTANCEOF));
    ctx.writer.writeStringRef(type_path.c_str());
    return classifyAndWriteExpr(ctx.writer, inst->getExp(), ctx.parent_locals,
        ctx.parent_globals, ctx.const_reverse_map);
}

static QoreValue read_expr_instanceof(AOTExprReadCtx& ctx) {
    const char* type_path = ctx.reader.readStringRef(ctx.ptr);
    std::string operand_err;
    QoreValue operand = readOneExpr(ctx.reader, ctx.ptr, ctx.end, operand_err, ctx.pgm,
        ctx.locals, ctx.num_locals, ctx.globals, ctx.num_globals, ctx.local_owner_pgm);
    if (!operand_err.empty()) {
        operand.discard(nullptr);
        ctx.error = operand_err;
        return QoreValue();
    }
    if (!type_path || !*type_path) {
        operand.discard(nullptr);
        ctx.error = "missing INSTANCEOF type path";
        return QoreValue();
    }
    std::string type_error;
    QoreAOTTypeResolver type_resolver(ctx.pgm);
    const QoreTypeInfo* ti = type_resolver.resolveForSignature(type_path, type_error, qore_aot_get_type_param_owner());
    if (!ti) {
        operand.discard(nullptr);
        ctx.error = "cannot resolve INSTANCEOF type '" + std::string(type_path)
            + "': " + type_error;
        return QoreValue();
    }
    return QoreValue(new QoreInstanceOfOperatorNode(&loc_builtin, operand, ti));
}

// ============================================================================
// REGEX_MATCH/REGEX_NMATCH/REGEX_EXTRACT (54-56)
// ============================================================================

static bool write_regex_match_payload(AOTExprWriteCtx& ctx, const QoreRegexMatchOperatorNode* op,
        AOTExprKind kind) {
    QoreRegex* re = op->getRegex();
    const char* pattern = re ? re->getPatternCStr() : nullptr;
    if (!pattern) {
        return false;
    }
    ctx.writer.writeU8(static_cast<uint8_t>(kind));
    ctx.writer.writeStringRef(pattern);
    ctx.writer.writeI64(re->getOptions() | (re->isGlobal() ? QRE_GLOBAL : 0));
    return classifyAndWriteExpr(ctx.writer, op->getExp(), ctx.parent_locals,
        ctx.parent_globals, ctx.const_reverse_map);
}

static bool write_expr_regex_match(AOTExprWriteCtx& ctx) {
    const AbstractQoreNode* node = ctx.expr.getInternalNode();
    auto* op = dynamic_cast<const QoreRegexMatchOperatorNode*>(node);
    if (!op || dynamic_cast<const QoreRegexNMatchOperatorNode*>(node)
            || dynamic_cast<const QoreRegexExtractOperatorNode*>(node)) {
        return false;
    }
    return write_regex_match_payload(ctx, op, AOTExprKind::REGEX_MATCH);
}

static bool write_expr_regex_nmatch(AOTExprWriteCtx& ctx) {
    const AbstractQoreNode* node = ctx.expr.getInternalNode();
    auto* op = dynamic_cast<const QoreRegexNMatchOperatorNode*>(node);
    if (!op) {
        return false;
    }
    return write_regex_match_payload(ctx, op, AOTExprKind::REGEX_NMATCH);
}

static bool write_expr_regex_extract(AOTExprWriteCtx& ctx) {
    const AbstractQoreNode* node = ctx.expr.getInternalNode();
    auto* op = dynamic_cast<const QoreRegexExtractOperatorNode*>(node);
    if (!op) {
        return false;
    }
    return write_regex_match_payload(ctx, op, AOTExprKind::REGEX_EXTRACT);
}

static QoreValue read_regex_match_payload(AOTExprReadCtx& ctx, AOTExprKind kind) {
    const char* pattern = ctx.reader.readStringRef(ctx.ptr);
    int64_t options = QoreAOTBinaryReader::readI64(ctx.ptr);
    std::string operand_err;
    QoreValue operand = readOneExpr(ctx.reader, ctx.ptr, ctx.end, operand_err, ctx.pgm,
        ctx.locals, ctx.num_locals, ctx.globals, ctx.num_globals, ctx.local_owner_pgm);
    if (!operand_err.empty()) {
        operand.discard(nullptr);
        ctx.error = operand_err;
        return QoreValue();
    }
    if (!pattern) {
        operand.discard(nullptr);
        ctx.error = "missing regex pattern";
        return QoreValue();
    }
    ExceptionSink xsink;
    QoreRegex* re = new QoreRegex(pattern, options, &xsink);
    if (xsink) {
        delete re;
        operand.discard(nullptr);
        ctx.error = "regex compile error for pattern '" + std::string(pattern) + "'";
        return QoreValue();
    }
    if (kind == AOTExprKind::REGEX_NMATCH) {
        return QoreValue(new QoreRegexNMatchOperatorNode(&loc_builtin, operand, re));
    }
    if (kind == AOTExprKind::REGEX_EXTRACT) {
        return QoreValue(new QoreRegexExtractOperatorNode(&loc_builtin, operand, re));
    }
    return QoreValue(new QoreRegexMatchOperatorNode(&loc_builtin, operand, re));
}

static QoreValue read_expr_regex_match(AOTExprReadCtx& ctx) {
    return read_regex_match_payload(ctx, AOTExprKind::REGEX_MATCH);
}

static QoreValue read_expr_regex_nmatch(AOTExprReadCtx& ctx) {
    return read_regex_match_payload(ctx, AOTExprKind::REGEX_NMATCH);
}

static QoreValue read_expr_regex_extract(AOTExprReadCtx& ctx) {
    return read_regex_match_payload(ctx, AOTExprKind::REGEX_EXTRACT);
}

// ============================================================================
// PRE_INC/PRE_DEC/POST_INC/POST_DEC (57-60)
// ============================================================================

static bool write_expr_pre_inc(AOTExprWriteCtx& ctx) {
    const AbstractQoreNode* node = ctx.expr.getInternalNode();
    auto* op = dynamic_cast<const QorePreIncrementOperatorNode*>(node);
    if (!op || dynamic_cast<const QorePreDecrementOperatorNode*>(node)) {
        return false;
    }
    ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::PRE_INC));
    return classifyAndWriteExpr(ctx.writer, op->getExp(), ctx.parent_locals,
        ctx.parent_globals, ctx.const_reverse_map);
}

static bool write_expr_pre_dec(AOTExprWriteCtx& ctx) {
    const AbstractQoreNode* node = ctx.expr.getInternalNode();
    auto* op = dynamic_cast<const QorePreDecrementOperatorNode*>(node);
    if (!op) {
        return false;
    }
    ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::PRE_DEC));
    return classifyAndWriteExpr(ctx.writer, op->getExp(), ctx.parent_locals,
        ctx.parent_globals, ctx.const_reverse_map);
}

static bool write_expr_post_inc(AOTExprWriteCtx& ctx) {
    const AbstractQoreNode* node = ctx.expr.getInternalNode();
    if (dynamic_cast<const QorePostDecrementOperatorNode*>(node)
            || dynamic_cast<const QoreIntPostDecrementOperatorNode*>(node)) {
        return false;
    }
    QoreValue operand;
    if (auto* op = dynamic_cast<const QoreIntPostIncrementOperatorNode*>(node)) {
        operand = op->getExp();
    } else if (auto* op = dynamic_cast<const QorePostIncrementOperatorNode*>(node)) {
        operand = op->getExp();
    } else {
        return false;
    }
    ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::POST_INC));
    return classifyAndWriteExpr(ctx.writer, operand, ctx.parent_locals,
        ctx.parent_globals, ctx.const_reverse_map);
}

static bool write_expr_post_dec(AOTExprWriteCtx& ctx) {
    const AbstractQoreNode* node = ctx.expr.getInternalNode();
    QoreValue operand;
    if (auto* op = dynamic_cast<const QoreIntPostDecrementOperatorNode*>(node)) {
        operand = op->getExp();
    } else if (auto* op = dynamic_cast<const QorePostDecrementOperatorNode*>(node)) {
        operand = op->getExp();
    } else {
        return false;
    }
    ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::POST_DEC));
    return classifyAndWriteExpr(ctx.writer, operand, ctx.parent_locals,
        ctx.parent_globals, ctx.const_reverse_map);
}

static QoreValue read_expr_pre_inc(AOTExprReadCtx& ctx) {
    std::string operand_err;
    QoreValue operand = readOneExpr(ctx.reader, ctx.ptr, ctx.end, operand_err, ctx.pgm,
        ctx.locals, ctx.num_locals, ctx.globals, ctx.num_globals, ctx.local_owner_pgm);
    if (!operand_err.empty()) {
        operand.discard(nullptr);
        ctx.error = operand_err;
        return QoreValue();
    }
    return QoreValue(new QorePreIncrementOperatorNode(&loc_builtin, operand));
}

static QoreValue read_expr_pre_dec(AOTExprReadCtx& ctx) {
    std::string operand_err;
    QoreValue operand = readOneExpr(ctx.reader, ctx.ptr, ctx.end, operand_err, ctx.pgm,
        ctx.locals, ctx.num_locals, ctx.globals, ctx.num_globals, ctx.local_owner_pgm);
    if (!operand_err.empty()) {
        operand.discard(nullptr);
        ctx.error = operand_err;
        return QoreValue();
    }
    return QoreValue(new QorePreDecrementOperatorNode(&loc_builtin, operand));
}

static QoreValue read_expr_post_inc(AOTExprReadCtx& ctx) {
    std::string operand_err;
    QoreValue operand = readOneExpr(ctx.reader, ctx.ptr, ctx.end, operand_err, ctx.pgm,
        ctx.locals, ctx.num_locals, ctx.globals, ctx.num_globals, ctx.local_owner_pgm);
    if (!operand_err.empty()) {
        operand.discard(nullptr);
        ctx.error = operand_err;
        return QoreValue();
    }
    return QoreValue(new QorePostIncrementOperatorNode(&loc_builtin, operand));
}

static QoreValue read_expr_post_dec(AOTExprReadCtx& ctx) {
    std::string operand_err;
    QoreValue operand = readOneExpr(ctx.reader, ctx.ptr, ctx.end, operand_err, ctx.pgm,
        ctx.locals, ctx.num_locals, ctx.globals, ctx.num_globals, ctx.local_owner_pgm);
    if (!operand_err.empty()) {
        operand.discard(nullptr);
        ctx.error = operand_err;
        return QoreValue();
    }
    return QoreValue(new QorePostDecrementOperatorNode(&loc_builtin, operand));
}

// ============================================================================
// LOG_EQ/LOG_NE (61-62)
// ============================================================================

template <typename NodeT>
static bool write_binary_expr(AOTExprWriteCtx& ctx, AOTExprKind kind) {
    const AbstractQoreNode* node = ctx.expr.getInternalNode();
    auto* op = dynamic_cast<const NodeT*>(node);
    if (!op) {
        return false;
    }
    ctx.writer.writeU8(static_cast<uint8_t>(kind));
    return classifyAndWriteExpr(ctx.writer, op->getLeft(), ctx.parent_locals,
            ctx.parent_globals, ctx.const_reverse_map)
        && classifyAndWriteExpr(ctx.writer, op->getRight(), ctx.parent_locals,
            ctx.parent_globals, ctx.const_reverse_map);
}

template <typename NodeT>
static QoreValue read_binary_expr(AOTExprReadCtx& ctx) {
    std::string left_err;
    QoreValue left = readOneExpr(ctx.reader, ctx.ptr, ctx.end, left_err, ctx.pgm,
        ctx.locals, ctx.num_locals, ctx.globals, ctx.num_globals, ctx.local_owner_pgm);
    std::string right_err;
    QoreValue right = readOneExpr(ctx.reader, ctx.ptr, ctx.end, right_err, ctx.pgm,
        ctx.locals, ctx.num_locals, ctx.globals, ctx.num_globals, ctx.local_owner_pgm);
    if (!left_err.empty() || !right_err.empty()) {
        left.discard(nullptr);
        right.discard(nullptr);
        ctx.error = !left_err.empty() ? left_err : right_err;
        return QoreValue();
    }
    return QoreValue(new NodeT(&loc_builtin, left, right));
}

static bool write_expr_bit_and(AOTExprWriteCtx& ctx) {
    return write_binary_expr<QoreBinaryAndOperatorNode>(ctx, AOTExprKind::BIT_AND);
}

static bool write_expr_bit_or(AOTExprWriteCtx& ctx) {
    return write_binary_expr<QoreBinaryOrOperatorNode>(ctx, AOTExprKind::BIT_OR);
}

static bool write_expr_bit_xor(AOTExprWriteCtx& ctx) {
    return write_binary_expr<QoreBinaryXorOperatorNode>(ctx, AOTExprKind::BIT_XOR);
}

static bool write_expr_shift_left(AOTExprWriteCtx& ctx) {
    return write_binary_expr<QoreShiftLeftOperatorNode>(ctx, AOTExprKind::SHIFT_LEFT);
}

static bool write_expr_shift_right(AOTExprWriteCtx& ctx) {
    return write_binary_expr<QoreShiftRightOperatorNode>(ctx, AOTExprKind::SHIFT_RIGHT);
}

static QoreValue read_expr_bit_and(AOTExprReadCtx& ctx) {
    return read_binary_expr<QoreBinaryAndOperatorNode>(ctx);
}

static QoreValue read_expr_bit_or(AOTExprReadCtx& ctx) {
    return read_binary_expr<QoreBinaryOrOperatorNode>(ctx);
}

static QoreValue read_expr_bit_xor(AOTExprReadCtx& ctx) {
    return read_binary_expr<QoreBinaryXorOperatorNode>(ctx);
}

static QoreValue read_expr_shift_left(AOTExprReadCtx& ctx) {
    return read_binary_expr<QoreShiftLeftOperatorNode>(ctx);
}

static QoreValue read_expr_shift_right(AOTExprReadCtx& ctx) {
    return read_binary_expr<QoreShiftRightOperatorNode>(ctx);
}

// Compound-assignment operators (native AOTExprKind encodings; lvalue + value children).
static bool write_expr_plus_eq(AOTExprWriteCtx& ctx) {
    return write_binary_expr<QorePlusEqualsOperatorNode>(ctx, AOTExprKind::PLUS_EQ);
}
static QoreValue read_expr_plus_eq(AOTExprReadCtx& ctx) {
    return read_binary_expr<QorePlusEqualsOperatorNode>(ctx);
}
static bool write_expr_minus_eq(AOTExprWriteCtx& ctx) {
    return write_binary_expr<QoreMinusEqualsOperatorNode>(ctx, AOTExprKind::MINUS_EQ);
}
static QoreValue read_expr_minus_eq(AOTExprReadCtx& ctx) {
    return read_binary_expr<QoreMinusEqualsOperatorNode>(ctx);
}
static bool write_expr_multiply_eq(AOTExprWriteCtx& ctx) {
    return write_binary_expr<QoreMultiplyEqualsOperatorNode>(ctx, AOTExprKind::MULTIPLY_EQ);
}
static QoreValue read_expr_multiply_eq(AOTExprReadCtx& ctx) {
    return read_binary_expr<QoreMultiplyEqualsOperatorNode>(ctx);
}
static bool write_expr_divide_eq(AOTExprWriteCtx& ctx) {
    return write_binary_expr<QoreDivideEqualsOperatorNode>(ctx, AOTExprKind::DIVIDE_EQ);
}
static QoreValue read_expr_divide_eq(AOTExprReadCtx& ctx) {
    return read_binary_expr<QoreDivideEqualsOperatorNode>(ctx);
}
static bool write_expr_modulo_eq(AOTExprWriteCtx& ctx) {
    return write_binary_expr<QoreModuloEqualsOperatorNode>(ctx, AOTExprKind::MODULO_EQ);
}
static QoreValue read_expr_modulo_eq(AOTExprReadCtx& ctx) {
    return read_binary_expr<QoreModuloEqualsOperatorNode>(ctx);
}
static bool write_expr_and_eq(AOTExprWriteCtx& ctx) {
    return write_binary_expr<QoreAndEqualsOperatorNode>(ctx, AOTExprKind::AND_EQ);
}
static QoreValue read_expr_and_eq(AOTExprReadCtx& ctx) {
    return read_binary_expr<QoreAndEqualsOperatorNode>(ctx);
}
static bool write_expr_or_eq(AOTExprWriteCtx& ctx) {
    return write_binary_expr<QoreOrEqualsOperatorNode>(ctx, AOTExprKind::OR_EQ);
}
static QoreValue read_expr_or_eq(AOTExprReadCtx& ctx) {
    return read_binary_expr<QoreOrEqualsOperatorNode>(ctx);
}
static bool write_expr_xor_eq(AOTExprWriteCtx& ctx) {
    return write_binary_expr<QoreXorEqualsOperatorNode>(ctx, AOTExprKind::XOR_EQ);
}
static QoreValue read_expr_xor_eq(AOTExprReadCtx& ctx) {
    return read_binary_expr<QoreXorEqualsOperatorNode>(ctx);
}
static bool write_expr_shl_eq(AOTExprWriteCtx& ctx) {
    return write_binary_expr<QoreShiftLeftEqualsOperatorNode>(ctx, AOTExprKind::SHL_EQ);
}
static QoreValue read_expr_shl_eq(AOTExprReadCtx& ctx) {
    return read_binary_expr<QoreShiftLeftEqualsOperatorNode>(ctx);
}
static bool write_expr_shr_eq(AOTExprWriteCtx& ctx) {
    return write_binary_expr<QoreShiftRightEqualsOperatorNode>(ctx, AOTExprKind::SHR_EQ);
}
static QoreValue read_expr_shr_eq(AOTExprReadCtx& ctx) {
    return read_binary_expr<QoreShiftRightEqualsOperatorNode>(ctx);
}

// ============================================================================
// SPLICE/EXTRACT (122-123)
// ============================================================================

//! Writes a splice or extract operator: its lvalue, offset, length and new value expressions (issue #5947)
/** a length or a new value that the expression does not have is NOTHING, which is written as a constant
*/
template <typename NodeT>
static bool write_splice_extract_expr(AOTExprWriteCtx& ctx, AOTExprKind kind) {
    auto* op = dynamic_cast<const NodeT*>(ctx.expr.getInternalNode());
    if (!op) {
        return false;
    }
    ctx.writer.writeU8(static_cast<uint8_t>(kind));
    for (const QoreValue& v : {op->getLValue(), op->getOffset(), op->getLength(), op->getNewValue()}) {
        if (!classifyAndWriteExpr(ctx.writer, v, ctx.parent_locals, ctx.parent_globals, ctx.const_reverse_map)) {
            return false;
        }
    }
    return true;
}

template <typename NodeT>
static QoreValue read_splice_extract_expr(AOTExprReadCtx& ctx) {
    QoreValue v[4];
    for (unsigned i = 0; i < 4; ++i) {
        std::string err;
        v[i] = readOneExpr(ctx.reader, ctx.ptr, ctx.end, err, ctx.pgm, ctx.locals, ctx.num_locals, ctx.globals,
            ctx.num_globals, ctx.local_owner_pgm);
        if (!err.empty()) {
            for (unsigned j = 0; j <= i; ++j) {
                v[j].discard(nullptr);
            }
            ctx.error = err;
            return QoreValue();
        }
    }
    return QoreValue(new NodeT(&loc_builtin, v[0], v[1], v[2], v[3]));
}

static bool write_expr_splice(AOTExprWriteCtx& ctx) {
    return write_splice_extract_expr<QoreSpliceOperatorNode>(ctx, AOTExprKind::SPLICE);
}
static QoreValue read_expr_splice(AOTExprReadCtx& ctx) {
    return read_splice_extract_expr<QoreSpliceOperatorNode>(ctx);
}
static bool write_expr_extract(AOTExprWriteCtx& ctx) {
    return write_splice_extract_expr<QoreExtractOperatorNode>(ctx, AOTExprKind::EXTRACT);
}
static QoreValue read_expr_extract(AOTExprReadCtx& ctx) {
    return read_splice_extract_expr<QoreExtractOperatorNode>(ctx);
}

// ============================================================================
// REGEX_SUBST/TRANSLIT (124-125)
// ============================================================================

QoreValue qore_aot_make_regex_subst(const char* pattern, const char* replacement, int64_t options, bool global,
        QoreValue operand, std::string& error) {
    if (!pattern) {
        operand.discard(nullptr);
        error = "missing regex substitution pattern";
        return QoreValue();
    }
    QoreRegexSubst* rs = new QoreRegexSubst();
    // all options of the pattern (i, s, x, m, u, U)
    rs->addOptions(static_cast<int>(options));
    ExceptionSink xsink;
    if (rs->parseRT(pattern, &xsink)) {
        xsink.clear();
        delete rs;
        operand.discard(nullptr);
        error = "regex substitution compile error for pattern '" + std::string(pattern) + "'";
        return QoreValue();
    }
    if (global) {
        rs->setGlobal();
    }
    for (const char* c = replacement; c && *c; ++c) {
        rs->concatTarget(*c);
    }
    return QoreValue(new QoreRegexSubstOperatorNode(&loc_builtin, operand, rs));
}

QoreValue qore_aot_make_transliteration(const char* source, const char* target, QoreValue operand) {
    QoreTransliteration* tr = new QoreTransliteration(&loc_builtin);
    for (const char* c = source; c && *c; ++c) {
        tr->concatSource(*c);
    }
    tr->finishSource();
    for (const char* c = target; c && *c; ++c) {
        tr->concatTarget(*c);
    }
    tr->finishTarget();
    return QoreValue(new QoreTransliterationOperatorNode(&loc_builtin, operand, tr));
}

//! Writes a regex substitution operator, which modifies its lvalue (issue #5947)
static bool write_expr_regex_subst(AOTExprWriteCtx& ctx) {
    auto* op = dynamic_cast<const QoreRegexSubstOperatorNode*>(ctx.expr.getInternalNode());
    if (!op) {
        return false;
    }
    QoreRegexSubst* rs = op->getRegexSubst();
    const QoreString* repl = rs ? rs->getNewStr() : nullptr;
    if (!rs || !rs->getPatternCStr() || !qore_aot_regex_string_ok(repl)) {
        return false;
    }
    ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::REGEX_SUBST));
    ctx.writer.writeStringRef(rs->getPatternCStr());
    ctx.writer.writeStringRef(repl ? repl->c_str() : "");
    ctx.writer.writeI64(rs->getOptions());
    ctx.writer.writeU8(rs->isGlobal() ? 1 : 0);
    return classifyAndWriteExpr(ctx.writer, op->getExp(), ctx.parent_locals, ctx.parent_globals,
        ctx.const_reverse_map);
}

static QoreValue read_expr_regex_subst(AOTExprReadCtx& ctx) {
    const char* pattern = ctx.reader.readStringRef(ctx.ptr);
    const char* replacement = ctx.reader.readStringRef(ctx.ptr);
    int64_t options = QoreAOTBinaryReader::readI64(ctx.ptr);
    bool global = QoreAOTBinaryReader::readU8(ctx.ptr) != 0;
    std::string err;
    QoreValue operand = readOneExpr(ctx.reader, ctx.ptr, ctx.end, err, ctx.pgm, ctx.locals, ctx.num_locals,
        ctx.globals, ctx.num_globals, ctx.local_owner_pgm);
    if (!err.empty()) {
        operand.discard(nullptr);
        ctx.error = err;
        return QoreValue();
    }
    return qore_aot_make_regex_subst(pattern, replacement, options, global, operand, ctx.error);
}

//! Writes a transliteration operator, which modifies its lvalue (issue #5947)
static bool write_expr_translit(AOTExprWriteCtx& ctx) {
    auto* op = dynamic_cast<const QoreTransliterationOperatorNode*>(ctx.expr.getInternalNode());
    if (!op) {
        return false;
    }
    QoreTransliteration* tr = op->getTransliteration();
    if (!tr || !qore_aot_regex_string_ok(&tr->getSource()) || !qore_aot_regex_string_ok(&tr->getTarget())) {
        return false;
    }
    ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::TRANSLIT));
    ctx.writer.writeStringRef(tr->getSource().c_str());
    ctx.writer.writeStringRef(tr->getTarget().c_str());
    return classifyAndWriteExpr(ctx.writer, op->getExp(), ctx.parent_locals, ctx.parent_globals,
        ctx.const_reverse_map);
}

static QoreValue read_expr_translit(AOTExprReadCtx& ctx) {
    const char* source = ctx.reader.readStringRef(ctx.ptr);
    const char* target = ctx.reader.readStringRef(ctx.ptr);
    std::string err;
    QoreValue operand = readOneExpr(ctx.reader, ctx.ptr, ctx.end, err, ctx.pgm, ctx.locals, ctx.num_locals,
        ctx.globals, ctx.num_globals, ctx.local_owner_pgm);
    if (!err.empty()) {
        operand.discard(nullptr);
        ctx.error = err;
        return QoreValue();
    }
    return qore_aot_make_transliteration(source, target, operand);
}

static bool write_expr_log_eq(AOTExprWriteCtx& ctx) {
    if (dynamic_cast<const QoreLogicalNotEqualsOperatorNode*>(ctx.expr.getInternalNode())) {
        return false;
    }
    return write_binary_expr<QoreLogicalEqualsOperatorNode>(ctx, AOTExprKind::LOG_EQ);
}

static bool write_expr_log_ne(AOTExprWriteCtx& ctx) {
    return write_binary_expr<QoreLogicalNotEqualsOperatorNode>(ctx, AOTExprKind::LOG_NE);
}

static bool write_expr_log_aeq(AOTExprWriteCtx& ctx) {
    if (dynamic_cast<const QoreLogicalAbsoluteNotEqualsOperatorNode*>(ctx.expr.getInternalNode())) {
        return false;
    }
    return write_binary_expr<QoreLogicalAbsoluteEqualsOperatorNode>(ctx, AOTExprKind::LOG_AEQ);
}

static bool write_expr_log_ane(AOTExprWriteCtx& ctx) {
    return write_binary_expr<QoreLogicalAbsoluteNotEqualsOperatorNode>(ctx, AOTExprKind::LOG_ANE);
}

static QoreValue read_expr_log_eq(AOTExprReadCtx& ctx) {
    return read_binary_expr<QoreLogicalEqualsOperatorNode>(ctx);
}

static QoreValue read_expr_log_ne(AOTExprReadCtx& ctx) {
    return read_binary_expr<QoreLogicalNotEqualsOperatorNode>(ctx);
}

static QoreValue read_expr_log_aeq(AOTExprReadCtx& ctx) {
    return read_binary_expr<QoreLogicalAbsoluteEqualsOperatorNode>(ctx);
}

static QoreValue read_expr_log_ane(AOTExprReadCtx& ctx) {
    return read_binary_expr<QoreLogicalAbsoluteNotEqualsOperatorNode>(ctx);
}

static bool write_expr_range(AOTExprWriteCtx& ctx) {
    return write_binary_expr<QoreRangeOperatorNode>(ctx, AOTExprKind::RANGE);
}

static QoreValue read_expr_range(AOTExprReadCtx& ctx) {
    return read_binary_expr<QoreRangeOperatorNode>(ctx);
}

static bool write_expr_assign(AOTExprWriteCtx& ctx) {
    const AbstractQoreNode* node = ctx.expr.getInternalNode();
    if (dynamic_cast<const QoreWeakAssignmentOperatorNode*>(node)) {
        return false;
    }
    return write_binary_expr<QoreAssignmentOperatorNode>(ctx, AOTExprKind::ASSIGN);
}

static QoreValue read_expr_assign(AOTExprReadCtx& ctx) {
    return read_binary_expr<QoreAssignmentOperatorNode>(ctx);
}

static bool write_expr_log_lt(AOTExprWriteCtx& ctx) {
    return write_binary_expr<QoreLogicalLessThanOperatorNode>(ctx, AOTExprKind::LOG_LT);
}

static bool write_expr_log_gt(AOTExprWriteCtx& ctx) {
    return write_binary_expr<QoreLogicalGreaterThanOperatorNode>(ctx, AOTExprKind::LOG_GT);
}

static bool write_expr_log_le(AOTExprWriteCtx& ctx) {
    return write_binary_expr<QoreLogicalLessThanOrEqualsOperatorNode>(ctx, AOTExprKind::LOG_LE);
}

static bool write_expr_log_ge(AOTExprWriteCtx& ctx) {
    return write_binary_expr<QoreLogicalGreaterThanOrEqualsOperatorNode>(ctx, AOTExprKind::LOG_GE);
}

static QoreValue read_expr_log_lt(AOTExprReadCtx& ctx) {
    return read_binary_expr<QoreLogicalLessThanOperatorNode>(ctx);
}

static QoreValue read_expr_log_gt(AOTExprReadCtx& ctx) {
    return read_binary_expr<QoreLogicalGreaterThanOperatorNode>(ctx);
}

static QoreValue read_expr_log_le(AOTExprReadCtx& ctx) {
    return read_binary_expr<QoreLogicalLessThanOrEqualsOperatorNode>(ctx);
}

static QoreValue read_expr_log_ge(AOTExprReadCtx& ctx) {
    return read_binary_expr<QoreLogicalGreaterThanOrEqualsOperatorNode>(ctx);
}

static bool write_expr_log_and(AOTExprWriteCtx& ctx) {
    if (dynamic_cast<const QoreLogicalOrOperatorNode*>(ctx.expr.getInternalNode())) {
        return false;
    }
    return write_binary_expr<QoreLogicalAndOperatorNode>(ctx, AOTExprKind::LOG_AND);
}

static bool write_expr_log_or(AOTExprWriteCtx& ctx) {
    return write_binary_expr<QoreLogicalOrOperatorNode>(ctx, AOTExprKind::LOG_OR);
}

static QoreValue read_expr_log_and(AOTExprReadCtx& ctx) {
    return read_binary_expr<QoreLogicalAndOperatorNode>(ctx);
}

static QoreValue read_expr_log_or(AOTExprReadCtx& ctx) {
    return read_binary_expr<QoreLogicalOrOperatorNode>(ctx);
}

// ============================================================================
// LOG_NOT (63)
// ============================================================================

static bool write_expr_log_not(AOTExprWriteCtx& ctx) {
    const AbstractQoreNode* node = ctx.expr.getInternalNode();
    auto* op = dynamic_cast<const QoreLogicalNotOperatorNode*>(node);
    if (!op) {
        return false;
    }
    ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::LOG_NOT));
    return classifyAndWriteExpr(ctx.writer, op->getExp(), ctx.parent_locals,
        ctx.parent_globals, ctx.const_reverse_map);
}

static QoreValue read_expr_log_not(AOTExprReadCtx& ctx) {
    std::string operand_err;
    QoreValue operand = readOneExpr(ctx.reader, ctx.ptr, ctx.end, operand_err, ctx.pgm,
        ctx.locals, ctx.num_locals, ctx.globals, ctx.num_globals, ctx.local_owner_pgm);
    if (!operand_err.empty()) {
        operand.discard(nullptr);
        ctx.error = operand_err;
        return QoreValue();
    }
    return QoreValue(new QoreLogicalNotOperatorNode(&loc_builtin, operand));
}

// ============================================================================
// UNARY_MINUS (104)
// ============================================================================

static bool write_expr_unary_minus(AOTExprWriteCtx& ctx) {
    const AbstractQoreNode* node = ctx.expr.getInternalNode();
    auto* op = dynamic_cast<const QoreUnaryMinusOperatorNode*>(node);
    if (!op) {
        return false;
    }
    ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::UNARY_MINUS));
    return classifyAndWriteExpr(ctx.writer, op->getExp(), ctx.parent_locals,
        ctx.parent_globals, ctx.const_reverse_map);
}

static QoreValue read_expr_unary_minus(AOTExprReadCtx& ctx) {
    std::string operand_err;
    QoreValue operand = readOneExpr(ctx.reader, ctx.ptr, ctx.end, operand_err, ctx.pgm,
        ctx.locals, ctx.num_locals, ctx.globals, ctx.num_globals, ctx.local_owner_pgm);
    if (!operand_err.empty()) {
        operand.discard(nullptr);
        ctx.error = operand_err;
        return QoreValue();
    }
    return QoreValue(new QoreUnaryMinusOperatorNode(&loc_builtin, operand));
}

// ============================================================================
// UNARY_PLUS (129)
// ============================================================================

static bool write_expr_unary_plus(AOTExprWriteCtx& ctx) {
    const AbstractQoreNode* node = ctx.expr.getInternalNode();
    auto* op = dynamic_cast<const QoreUnaryPlusOperatorNode*>(node);
    if (!op) {
        return false;
    }
    ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::UNARY_PLUS));
    return classifyAndWriteExpr(ctx.writer, op->getExp(), ctx.parent_locals,
        ctx.parent_globals, ctx.const_reverse_map);
}

static QoreValue read_expr_unary_plus(AOTExprReadCtx& ctx) {
    std::string operand_err;
    QoreValue operand = readOneExpr(ctx.reader, ctx.ptr, ctx.end, operand_err, ctx.pgm,
        ctx.locals, ctx.num_locals, ctx.globals, ctx.num_globals, ctx.local_owner_pgm);
    if (!operand_err.empty()) {
        operand.discard(nullptr);
        ctx.error = operand_err;
        return QoreValue();
    }
    return QoreValue(new QoreUnaryPlusOperatorNode(&loc_builtin, operand));
}

// ============================================================================
// BIT_NOT (130)
// ============================================================================

static bool write_expr_bit_not(AOTExprWriteCtx& ctx) {
    const AbstractQoreNode* node = ctx.expr.getInternalNode();
    auto* op = dynamic_cast<const QoreBinaryNotOperatorNode*>(node);
    if (!op) {
        return false;
    }
    ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::BIT_NOT));
    return classifyAndWriteExpr(ctx.writer, op->getExp(), ctx.parent_locals,
        ctx.parent_globals, ctx.const_reverse_map);
}

static QoreValue read_expr_bit_not(AOTExprReadCtx& ctx) {
    std::string operand_err;
    QoreValue operand = readOneExpr(ctx.reader, ctx.ptr, ctx.end, operand_err, ctx.pgm,
        ctx.locals, ctx.num_locals, ctx.globals, ctx.num_globals, ctx.local_owner_pgm);
    if (!operand_err.empty()) {
        operand.discard(nullptr);
        ctx.error = operand_err;
        return QoreValue();
    }
    return QoreValue(new QoreBinaryNotOperatorNode(&loc_builtin, operand));
}

// ============================================================================
// LOG_CMP (131), LIST_ASSIGN (132)
// ============================================================================

static bool write_expr_log_cmp(AOTExprWriteCtx& ctx) {
    return write_binary_expr<QoreLogicalComparisonOperatorNode>(ctx, AOTExprKind::LOG_CMP);
}

static QoreValue read_expr_log_cmp(AOTExprReadCtx& ctx) {
    return read_binary_expr<QoreLogicalComparisonOperatorNode>(ctx);
}

static bool write_expr_list_assign(AOTExprWriteCtx& ctx) {
    return write_binary_expr<QoreListAssignmentOperatorNode>(ctx, AOTExprKind::LIST_ASSIGN);
}

static QoreValue read_expr_list_assign(AOTExprReadCtx& ctx) {
    std::string left_err;
    QoreValue left = readOneExpr(ctx.reader, ctx.ptr, ctx.end, left_err, ctx.pgm,
        ctx.locals, ctx.num_locals, ctx.globals, ctx.num_globals, ctx.local_owner_pgm);
    std::string right_err;
    QoreValue right = readOneExpr(ctx.reader, ctx.ptr, ctx.end, right_err, ctx.pgm,
        ctx.locals, ctx.num_locals, ctx.globals, ctx.num_globals, ctx.local_owner_pgm);
    if (!left_err.empty() || !right_err.empty() || left.getType() != NT_PARSE_LIST) {
        ctx.error = !left_err.empty() ? left_err : (!right_err.empty() ? right_err
            : std::string("LIST_ASSIGN lvalue is not a list"));
        left.discard(nullptr);
        right.discard(nullptr);
        return QoreValue();
    }
    return QoreValue(new QoreListAssignmentOperatorNode(&loc_builtin, left, right));
}

// ============================================================================
// BACKQUOTE (133)
// ============================================================================

static bool write_expr_backquote(AOTExprWriteCtx& ctx) {
    auto* bq = dynamic_cast<const BackquoteNode*>(ctx.expr.getInternalNode());
    if (!bq) {
        return false;
    }
    ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::BACKQUOTE));
    ctx.writer.writeStringRef(bq->str ? bq->str : "");
    return true;
}

static QoreValue read_expr_backquote(AOTExprReadCtx& ctx) {
    const char* cmd = ctx.reader.readStringRef(ctx.ptr);
    return QoreValue(new BackquoteNode(&loc_builtin, strdup(cmd ? cmd : "")));
}

// ============================================================================
// READ_REFERENCE (134)
// ============================================================================

//! Writes a read through a reference element (qore#6662)
static bool write_expr_read_reference(AOTExprWriteCtx& ctx) {
    const AbstractQoreNode* node = ctx.expr.getInternalNode();
    auto* op = dynamic_cast<const QoreReadReferenceOperatorNode*>(node);
    if (!op) {
        return false;
    }
    ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::READ_REFERENCE));
    return classifyAndWriteExpr(ctx.writer, op->getExp(), ctx.parent_locals,
        ctx.parent_globals, ctx.const_reverse_map);
}

//! Reads a read through a reference element (qore#6662)
static QoreValue read_expr_read_reference(AOTExprReadCtx& ctx) {
    std::string operand_err;
    QoreValue operand = readOneExpr(ctx.reader, ctx.ptr, ctx.end, operand_err, ctx.pgm,
        ctx.locals, ctx.num_locals, ctx.globals, ctx.num_globals, ctx.local_owner_pgm);
    if (!operand_err.empty()) {
        operand.discard(nullptr);
        ctx.error = operand_err;
        return QoreValue();
    }
    return QoreValue(new QoreReadReferenceOperatorNode(&loc_builtin, operand));
}

// ============================================================================
// NULL_COAL/VALUE_COAL (77-78)
// ============================================================================

static bool write_expr_null_coal(AOTExprWriteCtx& ctx) {
    return write_binary_expr<QoreNullCoalescingOperatorNode>(ctx, AOTExprKind::NULL_COAL);
}

static bool write_expr_value_coal(AOTExprWriteCtx& ctx) {
    return write_binary_expr<QoreValueCoalescingOperatorNode>(ctx, AOTExprKind::VALUE_COAL);
}

static QoreValue read_expr_null_coal(AOTExprReadCtx& ctx) {
    return read_binary_expr<QoreNullCoalescingOperatorNode>(ctx);
}

static QoreValue read_expr_value_coal(AOTExprReadCtx& ctx) {
    return read_binary_expr<QoreValueCoalescingOperatorNode>(ctx);
}

// ============================================================================
// QUESTION (79)
// ============================================================================

static bool write_expr_question(AOTExprWriteCtx& ctx) {
    const AbstractQoreNode* node = ctx.expr.getInternalNode();
    auto* op = dynamic_cast<const QoreQuestionMarkOperatorNode*>(node);
    if (!op) {
        return false;
    }
    ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::QUESTION));
    return classifyAndWriteExpr(ctx.writer, op->get(0), ctx.parent_locals,
            ctx.parent_globals, ctx.const_reverse_map)
        && classifyAndWriteExpr(ctx.writer, op->get(1), ctx.parent_locals,
            ctx.parent_globals, ctx.const_reverse_map)
        && classifyAndWriteExpr(ctx.writer, op->get(2), ctx.parent_locals,
            ctx.parent_globals, ctx.const_reverse_map);
}

static QoreValue read_expr_question(AOTExprReadCtx& ctx) {
    std::string cond_err;
    QoreValue cond = readOneExpr(ctx.reader, ctx.ptr, ctx.end, cond_err, ctx.pgm,
        ctx.locals, ctx.num_locals, ctx.globals, ctx.num_globals, ctx.local_owner_pgm);
    std::string true_err;
    QoreValue true_expr = readOneExpr(ctx.reader, ctx.ptr, ctx.end, true_err, ctx.pgm,
        ctx.locals, ctx.num_locals, ctx.globals, ctx.num_globals, ctx.local_owner_pgm);
    std::string false_err;
    QoreValue false_expr = readOneExpr(ctx.reader, ctx.ptr, ctx.end, false_err, ctx.pgm,
        ctx.locals, ctx.num_locals, ctx.globals, ctx.num_globals, ctx.local_owner_pgm);
    if (!cond_err.empty() || !true_err.empty() || !false_err.empty()) {
        cond.discard(nullptr);
        true_expr.discard(nullptr);
        false_expr.discard(nullptr);
        ctx.error = !cond_err.empty() ? cond_err : (!true_err.empty() ? true_err : false_err);
        return QoreValue();
    }
    return QoreValue(new QoreQuestionMarkOperatorNode(&loc_builtin, cond, true_expr, false_expr));
}

// ============================================================================
// FOLDL/FOLDR (80-81)
// ============================================================================

static bool write_expr_foldl(AOTExprWriteCtx& ctx) {
    if (dynamic_cast<const QoreFoldrOperatorNode*>(ctx.expr.getInternalNode())) {
        return false;
    }
    return write_binary_expr<QoreFoldlOperatorNode>(ctx, AOTExprKind::FOLDL);
}

static bool write_expr_foldr(AOTExprWriteCtx& ctx) {
    return write_binary_expr<QoreFoldrOperatorNode>(ctx, AOTExprKind::FOLDR);
}

static QoreValue read_expr_foldl(AOTExprReadCtx& ctx) {
    return read_binary_expr<QoreFoldlOperatorNode>(ctx);
}

static QoreValue read_expr_foldr(AOTExprReadCtx& ctx) {
    return read_binary_expr<QoreFoldrOperatorNode>(ctx);
}

// ============================================================================
// MAP/MAP_SELECT/HASH_MAP/HASH_MAP_SELECT (82-85)
// ============================================================================

static bool write_expr_map(AOTExprWriteCtx& ctx) {
    return write_binary_expr<QoreMapOperatorNode>(ctx, AOTExprKind::MAP);
}

static bool write_expr_map_select(AOTExprWriteCtx& ctx) {
    const AbstractQoreNode* node = ctx.expr.getInternalNode();
    auto* op = dynamic_cast<const QoreMapSelectOperatorNode*>(node);
    if (!op) {
        return false;
    }
    ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::MAP_SELECT));
    return classifyAndWriteExpr(ctx.writer, op->get(0), ctx.parent_locals,
            ctx.parent_globals, ctx.const_reverse_map)
        && classifyAndWriteExpr(ctx.writer, op->get(1), ctx.parent_locals,
            ctx.parent_globals, ctx.const_reverse_map)
        && classifyAndWriteExpr(ctx.writer, op->get(2), ctx.parent_locals,
            ctx.parent_globals, ctx.const_reverse_map);
}

static bool write_expr_hash_map(AOTExprWriteCtx& ctx) {
    const AbstractQoreNode* node = ctx.expr.getInternalNode();
    auto* op = dynamic_cast<const QoreHashMapOperatorNode*>(node);
    if (!op || dynamic_cast<const QoreHashMapSelectOperatorNode*>(node)) {
        return false;
    }
    ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::HASH_MAP_OP));
    return classifyAndWriteExpr(ctx.writer, op->get(0), ctx.parent_locals,
            ctx.parent_globals, ctx.const_reverse_map)
        && classifyAndWriteExpr(ctx.writer, op->get(1), ctx.parent_locals,
            ctx.parent_globals, ctx.const_reverse_map)
        && classifyAndWriteExpr(ctx.writer, op->get(2), ctx.parent_locals,
            ctx.parent_globals, ctx.const_reverse_map);
}

static bool write_expr_hash_map_select(AOTExprWriteCtx& ctx) {
    const AbstractQoreNode* node = ctx.expr.getInternalNode();
    auto* op = dynamic_cast<const QoreHashMapSelectOperatorNode*>(node);
    if (!op) {
        return false;
    }
    ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::HASH_MAP_SELECT_OP));
    return classifyAndWriteExpr(ctx.writer, op->get(0), ctx.parent_locals,
            ctx.parent_globals, ctx.const_reverse_map)
        && classifyAndWriteExpr(ctx.writer, op->get(1), ctx.parent_locals,
            ctx.parent_globals, ctx.const_reverse_map)
        && classifyAndWriteExpr(ctx.writer, op->get(2), ctx.parent_locals,
            ctx.parent_globals, ctx.const_reverse_map)
        && classifyAndWriteExpr(ctx.writer, op->get(3), ctx.parent_locals,
            ctx.parent_globals, ctx.const_reverse_map);
}

static QoreValue read_expr_map(AOTExprReadCtx& ctx) {
    return read_binary_expr<QoreMapOperatorNode>(ctx);
}

static QoreValue read_expr_map_select(AOTExprReadCtx& ctx) {
    std::string map_err;
    QoreValue map_expr = readOneExpr(ctx.reader, ctx.ptr, ctx.end, map_err, ctx.pgm,
        ctx.locals, ctx.num_locals, ctx.globals, ctx.num_globals, ctx.local_owner_pgm);
    std::string source_err;
    QoreValue source = readOneExpr(ctx.reader, ctx.ptr, ctx.end, source_err, ctx.pgm,
        ctx.locals, ctx.num_locals, ctx.globals, ctx.num_globals, ctx.local_owner_pgm);
    std::string where_err;
    QoreValue where_expr = readOneExpr(ctx.reader, ctx.ptr, ctx.end, where_err, ctx.pgm,
        ctx.locals, ctx.num_locals, ctx.globals, ctx.num_globals, ctx.local_owner_pgm);
    if (!map_err.empty() || !source_err.empty() || !where_err.empty()) {
        map_expr.discard(nullptr);
        source.discard(nullptr);
        where_expr.discard(nullptr);
        ctx.error = !map_err.empty() ? map_err : (!source_err.empty() ? source_err : where_err);
        return QoreValue();
    }
    return QoreValue(new QoreMapSelectOperatorNode(&loc_builtin, map_expr, source, where_expr));
}

static QoreValue read_expr_hash_map(AOTExprReadCtx& ctx) {
    std::string key_err;
    QoreValue key_expr = readOneExpr(ctx.reader, ctx.ptr, ctx.end, key_err, ctx.pgm,
        ctx.locals, ctx.num_locals, ctx.globals, ctx.num_globals, ctx.local_owner_pgm);
    std::string val_err;
    QoreValue val_expr = readOneExpr(ctx.reader, ctx.ptr, ctx.end, val_err, ctx.pgm,
        ctx.locals, ctx.num_locals, ctx.globals, ctx.num_globals, ctx.local_owner_pgm);
    std::string source_err;
    QoreValue source = readOneExpr(ctx.reader, ctx.ptr, ctx.end, source_err, ctx.pgm,
        ctx.locals, ctx.num_locals, ctx.globals, ctx.num_globals, ctx.local_owner_pgm);
    if (!key_err.empty() || !val_err.empty() || !source_err.empty()) {
        key_expr.discard(nullptr);
        val_expr.discard(nullptr);
        source.discard(nullptr);
        ctx.error = !key_err.empty() ? key_err : (!val_err.empty() ? val_err : source_err);
        return QoreValue();
    }
    return QoreValue(new QoreHashMapOperatorNode(&loc_builtin, key_expr, val_expr, source));
}

static QoreValue read_expr_hash_map_select(AOTExprReadCtx& ctx) {
    std::string key_err;
    QoreValue key_expr = readOneExpr(ctx.reader, ctx.ptr, ctx.end, key_err, ctx.pgm,
        ctx.locals, ctx.num_locals, ctx.globals, ctx.num_globals, ctx.local_owner_pgm);
    std::string val_err;
    QoreValue val_expr = readOneExpr(ctx.reader, ctx.ptr, ctx.end, val_err, ctx.pgm,
        ctx.locals, ctx.num_locals, ctx.globals, ctx.num_globals, ctx.local_owner_pgm);
    std::string source_err;
    QoreValue source = readOneExpr(ctx.reader, ctx.ptr, ctx.end, source_err, ctx.pgm,
        ctx.locals, ctx.num_locals, ctx.globals, ctx.num_globals, ctx.local_owner_pgm);
    std::string where_err;
    QoreValue where_expr = readOneExpr(ctx.reader, ctx.ptr, ctx.end, where_err, ctx.pgm,
        ctx.locals, ctx.num_locals, ctx.globals, ctx.num_globals, ctx.local_owner_pgm);
    if (!key_err.empty() || !val_err.empty() || !source_err.empty() || !where_err.empty()) {
        key_expr.discard(nullptr);
        val_expr.discard(nullptr);
        source.discard(nullptr);
        where_expr.discard(nullptr);
        ctx.error = !key_err.empty() ? key_err
            : (!val_err.empty() ? val_err : (!source_err.empty() ? source_err : where_err));
        return QoreValue();
    }
    return QoreValue(new QoreHashMapSelectOperatorNode(&loc_builtin,
        key_expr, val_expr, source, where_expr));
}

static bool write_expr_select(AOTExprWriteCtx& ctx) {
    return write_binary_expr<QoreSelectOperatorNode>(ctx, AOTExprKind::SELECT);
}

static QoreValue read_expr_select(AOTExprReadCtx& ctx) {
    return read_binary_expr<QoreSelectOperatorNode>(ctx);
}

// ============================================================================
// ITERATE/STREAMING (108-109)
// ============================================================================

static bool write_expr_iterate(AOTExprWriteCtx& ctx) {
    const AbstractQoreNode* node = ctx.expr.getInternalNode();
    auto* op = dynamic_cast<const QoreIterateOperatorNode*>(node);
    if (!op) {
        return false;
    }
    ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::ITERATE));
    return classifyAndWriteExpr(ctx.writer, op->getExp(),
        ctx.parent_locals, ctx.parent_globals, ctx.const_reverse_map);
}

static QoreValue read_expr_iterate(AOTExprReadCtx& ctx) {
    std::string source_err;
    QoreValue source = readOneExpr(ctx.reader, ctx.ptr, ctx.end, source_err, ctx.pgm,
        ctx.locals, ctx.num_locals, ctx.globals, ctx.num_globals, ctx.local_owner_pgm);
    if (!source_err.empty()) {
        source.discard(nullptr);
        ctx.error = source_err;
        return QoreValue();
    }
    return QoreValue(new QoreIterateOperatorNode(&loc_builtin, source));
}

static bool write_expr_streaming(AOTExprWriteCtx& ctx) {
    const AbstractQoreNode* node = ctx.expr.getInternalNode();
    auto* op = dynamic_cast<const QoreStreamingOperatorNode*>(node);
    if (!op) {
        return false;
    }
    ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::STREAMING));
    ctx.writer.writeU8(static_cast<uint8_t>(op->getKind()));
    return classifyAndWriteExpr(ctx.writer, op->getPredicate(),
            ctx.parent_locals, ctx.parent_globals, ctx.const_reverse_map)
        && classifyAndWriteExpr(ctx.writer, op->getSource(),
            ctx.parent_locals, ctx.parent_globals, ctx.const_reverse_map);
}

static QoreValue read_expr_streaming(AOTExprReadCtx& ctx) {
    auto kind = static_cast<QoreStreamingOperatorNode::Kind>(
        QoreAOTBinaryReader::readU8(ctx.ptr));
    std::string predicate_err;
    QoreValue predicate = readOneExpr(ctx.reader, ctx.ptr, ctx.end, predicate_err, ctx.pgm,
        ctx.locals, ctx.num_locals, ctx.globals, ctx.num_globals, ctx.local_owner_pgm);
    std::string source_err;
    QoreValue source = readOneExpr(ctx.reader, ctx.ptr, ctx.end, source_err, ctx.pgm,
        ctx.locals, ctx.num_locals, ctx.globals, ctx.num_globals, ctx.local_owner_pgm);
    if (!predicate_err.empty() || !source_err.empty()) {
        predicate.discard(nullptr);
        source.discard(nullptr);
        ctx.error = !predicate_err.empty() ? predicate_err : source_err;
        return QoreValue();
    }
    return QoreValue(new QoreStreamingOperatorNode(&loc_builtin, kind, predicate, source));
}

// ============================================================================
// FIND (127)
// ============================================================================

static bool write_expr_find(AOTExprWriteCtx& ctx) {
    const AbstractQoreNode* node = ctx.expr.getInternalNode();
    auto* op = dynamic_cast<const FindNode*>(node);
    if (!op) {
        return false;
    }
    ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::FIND));
    ctx.writer.writeU8(static_cast<uint8_t>(op->getMode()));
    return classifyAndWriteExpr(ctx.writer, op->exp, ctx.parent_locals, ctx.parent_globals, ctx.const_reverse_map)
        && classifyAndWriteExpr(ctx.writer, op->find_exp, ctx.parent_locals, ctx.parent_globals,
            ctx.const_reverse_map)
        && classifyAndWriteExpr(ctx.writer, op->where, ctx.parent_locals, ctx.parent_globals,
            ctx.const_reverse_map);
}

static QoreValue read_expr_find(AOTExprReadCtx& ctx) {
    uint8_t mode_byte = QoreAOTBinaryReader::readU8(ctx.ptr);
    if (mode_byte > static_cast<uint8_t>(FindNode::One)) {
        ctx.error = "invalid find expression mode " + std::to_string(mode_byte);
        return QoreValue();
    }
    QoreValue operands[3];
    for (unsigned i = 0; i < 3; ++i) {
        std::string err;
        operands[i] = readOneExpr(ctx.reader, ctx.ptr, ctx.end, err, ctx.pgm, ctx.locals, ctx.num_locals,
            ctx.globals, ctx.num_globals, ctx.local_owner_pgm);
        if (!err.empty()) {
            for (unsigned j = 0; j <= i; ++j) {
                operands[j].discard(nullptr);
            }
            ctx.error = err;
            return QoreValue();
        }
    }
    return QoreValue(new FindNode(&loc_builtin, operands[0], operands[1], operands[2],
        static_cast<FindNode::Mode>(mode_byte)));
}

// ============================================================================
// TRIM/CHOMP/POP/SHIFT/PUSH/UNSHIFT (64-69)
// ============================================================================

template <typename NodeT>
static bool write_unary_expr(AOTExprWriteCtx& ctx, AOTExprKind kind) {
    const AbstractQoreNode* node = ctx.expr.getInternalNode();
    auto* op = dynamic_cast<const NodeT*>(node);
    if (!op) {
        return false;
    }
    ctx.writer.writeU8(static_cast<uint8_t>(kind));
    return classifyAndWriteExpr(ctx.writer, op->getExp(), ctx.parent_locals,
        ctx.parent_globals, ctx.const_reverse_map);
}

template <typename NodeT>
static QoreValue read_unary_expr(AOTExprReadCtx& ctx) {
    std::string operand_err;
    QoreValue operand = readOneExpr(ctx.reader, ctx.ptr, ctx.end, operand_err, ctx.pgm,
        ctx.locals, ctx.num_locals, ctx.globals, ctx.num_globals, ctx.local_owner_pgm);
    if (!operand_err.empty()) {
        operand.discard(nullptr);
        ctx.error = operand_err;
        return QoreValue();
    }
    return QoreValue(new NodeT(&loc_builtin, operand));
}

static bool write_expr_trim(AOTExprWriteCtx& ctx) {
    return write_unary_expr<QoreTrimOperatorNode>(ctx, AOTExprKind::TRIM);
}

static bool write_expr_chomp(AOTExprWriteCtx& ctx) {
    return write_unary_expr<QoreChompOperatorNode>(ctx, AOTExprKind::CHOMP);
}

static bool write_expr_pop(AOTExprWriteCtx& ctx) {
    return write_unary_expr<QorePopOperatorNode>(ctx, AOTExprKind::POP);
}

static bool write_expr_shift(AOTExprWriteCtx& ctx) {
    if (dynamic_cast<const QorePopOperatorNode*>(ctx.expr.getInternalNode())) {
        return false;
    }
    return write_unary_expr<QoreShiftOperatorNode>(ctx, AOTExprKind::SHIFT);
}

static bool write_expr_push(AOTExprWriteCtx& ctx) {
    return write_binary_expr<QorePushOperatorNode>(ctx, AOTExprKind::PUSH);
}

static bool write_expr_unshift(AOTExprWriteCtx& ctx) {
    if (dynamic_cast<const QorePushOperatorNode*>(ctx.expr.getInternalNode())) {
        return false;
    }
    return write_binary_expr<QoreUnshiftOperatorNode>(ctx, AOTExprKind::UNSHIFT);
}

static bool write_expr_elements(AOTExprWriteCtx& ctx) {
    return write_unary_expr<QoreElementsOperatorNode>(ctx, AOTExprKind::ELEMENTS);
}

static bool write_expr_delete(AOTExprWriteCtx& ctx) {
    return write_unary_expr<QoreDeleteOperatorNode>(ctx, AOTExprKind::DELETE);
}

static bool write_expr_remove(AOTExprWriteCtx& ctx) {
    return write_unary_expr<QoreRemoveOperatorNode>(ctx, AOTExprKind::REMOVE);
}

static bool write_expr_background(AOTExprWriteCtx& ctx) {
    return write_unary_expr<QoreBackgroundOperatorNode>(ctx, AOTExprKind::BACKGROUND);
}

static QoreValue read_expr_trim(AOTExprReadCtx& ctx) {
    return read_unary_expr<QoreTrimOperatorNode>(ctx);
}

static QoreValue read_expr_chomp(AOTExprReadCtx& ctx) {
    return read_unary_expr<QoreChompOperatorNode>(ctx);
}

static QoreValue read_expr_pop(AOTExprReadCtx& ctx) {
    return read_unary_expr<QorePopOperatorNode>(ctx);
}

static QoreValue read_expr_shift(AOTExprReadCtx& ctx) {
    return read_unary_expr<QoreShiftOperatorNode>(ctx);
}

static QoreValue read_expr_push(AOTExprReadCtx& ctx) {
    return read_binary_expr<QorePushOperatorNode>(ctx);
}

static QoreValue read_expr_unshift(AOTExprReadCtx& ctx) {
    return read_binary_expr<QoreUnshiftOperatorNode>(ctx);
}

static QoreValue read_expr_elements(AOTExprReadCtx& ctx) {
    return read_unary_expr<QoreElementsOperatorNode>(ctx);
}

static QoreValue read_expr_delete(AOTExprReadCtx& ctx) {
    return read_unary_expr<QoreDeleteOperatorNode>(ctx);
}

static QoreValue read_expr_remove(AOTExprReadCtx& ctx) {
    return read_unary_expr<QoreRemoveOperatorNode>(ctx);
}

static QoreValue read_expr_background(AOTExprReadCtx& ctx) {
    return read_unary_expr<QoreBackgroundOperatorNode>(ctx);
}

// ============================================================================
// CONTEXT_REF/CONTEXT_ROW/COMPLEX_CONTEXT_REF (74-76)
// ============================================================================

static bool write_expr_context_ref(AOTExprWriteCtx& ctx) {
    const AbstractQoreNode* node = ctx.expr.getInternalNode();
    auto* cr = dynamic_cast<const ContextrefNode*>(node);
    if (!cr) {
        return false;
    }
    ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::CONTEXT_REF));
    ctx.writer.writeStringRef(cr->str ? cr->str : "");
    return true;
}

static bool write_expr_context_row(AOTExprWriteCtx& ctx) {
    if (!dynamic_cast<const ContextRowNode*>(ctx.expr.getInternalNode())) {
        return false;
    }
    ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::CONTEXT_ROW));
    return true;
}

static bool write_expr_complex_context_ref(AOTExprWriteCtx& ctx) {
    const AbstractQoreNode* node = ctx.expr.getInternalNode();
    auto* ccr = dynamic_cast<const ComplexContextrefNode*>(node);
    if (!ccr) {
        return false;
    }
    ctx.writer.writeU8(static_cast<uint8_t>(AOTExprKind::COMPLEX_CONTEXT_REF));
    ctx.writer.writeStringRef(ccr->name ? ccr->name : "");
    ctx.writer.writeStringRef(ccr->member ? ccr->member : "");
    ctx.writer.writeI64(static_cast<int64_t>(ccr->stack_offset));
    return true;
}

static QoreValue read_expr_context_ref(AOTExprReadCtx& ctx) {
    const char* member = ctx.reader.readStringRef(ctx.ptr);
    return QoreValue(new ContextrefNode(&loc_builtin, strdup(member ? member : "")));
}

static QoreValue read_expr_context_row(AOTExprReadCtx& ctx) {
    return QoreValue(new ContextRowNode(&loc_builtin));
}

static QoreValue read_expr_complex_context_ref(AOTExprReadCtx& ctx) {
    const char* name = ctx.reader.readStringRef(ctx.ptr);
    const char* member = ctx.reader.readStringRef(ctx.ptr);
    int64_t stack_offset = QoreAOTBinaryReader::readI64(ctx.ptr);
    if (!qore_aot_valid_context_stack_offset(stack_offset)) {
        ctx.error = "invalid context stack offset " + std::to_string(stack_offset);
        return QoreValue();
    }

    std::string spec = name ? name : "";
    spec += ":";
    spec += member ? member : "";
    auto* node = new ComplexContextrefNode(&loc_builtin, strdup(spec.c_str()));
    node->stack_offset = static_cast<int>(stack_offset);
    return QoreValue(node);
}

// ============================================================================
// EXPR_TREE (254)
// ============================================================================

static bool write_expr_expr_tree(AOTExprWriteCtx& ctx) {
    // EXPR_TREE is kept for reading older binaries only.  New AOT output must
    // use native AOTExprKind payloads or fail during serialization.
    return false;
}

static QoreValue read_expr_expr_tree(AOTExprReadCtx& ctx) {
    // Read length-prefixed EXPR_TREE blob and deserialize
    uint32_t blob_size = QoreAOTBinaryReader::readU32(ctx.ptr);
    if (blob_size == 0 || ctx.end < ctx.ptr || blob_size > static_cast<size_t>(ctx.end - ctx.ptr)) {
        ctx.error = "invalid EXPR_TREE blob size";
        return QoreValue();
    }
    const uint8_t* blob_data = ctx.ptr;
    ctx.ptr += blob_size;
    QoreValue result = deserializeExprTreeFromBlob(
        blob_data, blob_size, ctx.pgm, ctx.locals, ctx.num_locals);
    if (result.isNothing()) {
        ctx.error = "EXPR_TREE deserialization failed";
    }
    return result;
}

// ============================================================================
// GENERIC_EVAL (255)
// ============================================================================

static bool write_expr_generic_eval(AOTExprWriteCtx& ctx) {
    // GENERIC_EVAL is kept for reading older binaries only.  New AOT output
    // must fail before this marker is emitted.
    return false;
}

static QoreValue read_expr_generic_eval(AOTExprReadCtx& ctx) {
    // Signal that this expression cannot be deserialized — the calling code
    // must set has_unsupported so the function is rejected.
    // Without this error, GENERIC_EVAL in nested expressions (e.g., constructor args)
    // silently becomes NOTHING, corrupting argument lists at runtime.
    ctx.error = "unsupported nested expression (GENERIC_EVAL)";
    return QoreValue();
}
