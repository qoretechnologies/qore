/* -*- mode: c++ -*- */
/*
  QoreAOTExprNodeHandlers.cpp

  Read handlers for expression tree nodes in AOT binary deserialization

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

// This file is #include'd from QoreAOTExprNodeRegistry.cpp and compiled in the SCU context
// after QoreAOTRuntime.cpp. All necessary type definitions (VarRefNode, QoreStringNode, etc.)
// are available from the SCU context. NO #include directives needed here.

namespace {

// ---- Binary read helpers (free functions taking const uint8_t*& ptr, const uint8_t* end) ----

inline uint8_t readU8(const uint8_t*& ptr, const uint8_t* end) {
    if (ptr >= end) return 0;
    return *ptr++;
}

inline uint16_t readU16(const uint8_t*& ptr, const uint8_t* end) {
    if (ptr + 2 > end) return 0;
    uint16_t v = ptr[0] | (static_cast<uint16_t>(ptr[1]) << 8);
    ptr += 2;
    return v;
}

inline uint32_t readU32(const uint8_t*& ptr, const uint8_t* end) {
    if (ptr + 4 > end) return 0;
    uint32_t v = ptr[0] | (static_cast<uint32_t>(ptr[1]) << 8)
        | (static_cast<uint32_t>(ptr[2]) << 16) | (static_cast<uint32_t>(ptr[3]) << 24);
    ptr += 4;
    return v;
}

inline int32_t readI32(const uint8_t*& ptr, const uint8_t* end) {
    if (ptr + 4 > end) return 0;
    uint32_t v = ptr[0] | (ptr[1] << 8) | (ptr[2] << 16) | (ptr[3] << 24);
    ptr += 4;
    int32_t r;
    memcpy(&r, &v, sizeof(r));
    return r;
}

inline int64_t readI64(const uint8_t*& ptr, const uint8_t* end) {
    if (ptr + 8 > end) return 0;
    uint64_t v = 0;
    for (int i = 0; i < 8; ++i) {
        v |= static_cast<uint64_t>(ptr[i]) << (i * 8);
    }
    ptr += 8;
    int64_t r;
    memcpy(&r, &v, sizeof(r));
    return r;
}

inline double readF64(const uint8_t*& ptr, const uint8_t* end) {
    if (ptr + 8 > end) return 0.0;
    uint64_t v = 0;
    for (int i = 0; i < 8; ++i) {
        v |= static_cast<uint64_t>(ptr[i]) << (i * 8);
    }
    ptr += 8;
    double r;
    memcpy(&r, &v, sizeof(r));
    return r;
}

inline std::string readStr(const uint8_t*& ptr, const uint8_t* end) {
    uint16_t len = readU16(ptr, end);
    if (len == 0 || end < ptr || len > static_cast<size_t>(end - ptr)) {
        if (len > 0) ptr = end;  // mark exhausted
        return {};
    }
    std::string s(reinterpret_cast<const char*>(ptr), len);
    ptr += len;
    return s;
}

// ---- Class resolution helper ----

static const QoreClass* en_resolveClass(QoreProgram* pgm, const std::string& name) {
    if (name.empty()) return nullptr;
    qore_program_private* pp = qore_program_private::get(*pgm);
    const qore_ns_private* found_ns = nullptr;
    // Strip leading :: from class path (compile vs runtime namespace prefix)
    const char* path = name.c_str();
    if (path[0] == ':' && path[1] == ':') {
        path += 2;
    }
    return qore_root_ns_private::runtimeFindClass(*pp->RootNS, path, found_ns, LexicalSemanticPolicy{});
}

static const QoreMethod* en_resolveSelfMethod(const QoreClass* qc, const char* method_name,
        qore_class_private*& qcp) {
    qcp = qore_class_private::get(*const_cast<QoreClass*>(qc));
    const QoreMethod* m = qcp->parseFindSelfMethod(method_name);
    if (!m) {
        m = qc->findMethod(method_name);
        if (!m) {
            m = qc->findStaticMethod(method_name);
        }
    }
    return m;
}

static const AbstractQoreFunctionVariant* en_resolveMethodVariantByRef(
        QoreProgram* pgm, const QoreMethod*& method, const QoreAOTStaticMethodRef& method_ref) {
    if (!method || !method_ref.sig_text) {
        return nullptr;
    }

    const QoreMethod* variant_method = method;
    if (method_ref.variant_class_path && *method_ref.variant_class_path) {
        const QoreClass* variant_qc = qore_aot_resolve_class_ref(pgm, method_ref.variant_class_path, false);
        if (variant_qc) {
            qore_class_private* variant_qcp = nullptr;
            if (const QoreMethod* m = en_resolveSelfMethod(variant_qc, method_ref.method_name, variant_qcp)) {
                variant_method = m;
            }
        }
    }

    MethodFunctionBase* mfb = qore_method_private::get(*const_cast<QoreMethod*>(variant_method))->getFunction();
    const AbstractQoreFunctionVariant* variant = mfb
        ? mfb->findVariantBySignatureText(method_ref.sig_text) : nullptr;
    if (variant) {
        method = variant_method;
    }
    return variant;
}

// ============================================================================
// Category 1: Leaf Constants (10 handlers)
// ============================================================================

static QoreValue read_node_EN_NOTHING(AOTExprNodeReadCtx& ctx) {
    readU16(ctx.ptr, ctx.end);  // num_children (0)
    return QoreValue();
}

static QoreValue read_node_EN_NULL(AOTExprNodeReadCtx& ctx) {
    readU16(ctx.ptr, ctx.end);
    return QoreValue(null());
}

static QoreValue read_node_EN_INT(AOTExprNodeReadCtx& ctx) {
    int64_t v = readI64(ctx.ptr, ctx.end);
    readU16(ctx.ptr, ctx.end);
    return QoreValue(v);
}

static QoreValue read_node_EN_FLOAT(AOTExprNodeReadCtx& ctx) {
    double v = readF64(ctx.ptr, ctx.end);
    readU16(ctx.ptr, ctx.end);
    return QoreValue(v);
}

static QoreValue read_node_EN_STRING(AOTExprNodeReadCtx& ctx) {
    std::string s = readStr(ctx.ptr, ctx.end);
    readU16(ctx.ptr, ctx.end);
    return QoreValue::makeStringValue(s);
}

static QoreValue read_node_EN_BOOL(AOTExprNodeReadCtx& ctx) {
    uint8_t v = readU8(ctx.ptr, ctx.end);
    readU16(ctx.ptr, ctx.end);
    return QoreValue((bool)v);
}

static QoreValue read_node_EN_NUMBER(AOTExprNodeReadCtx& ctx) {
    std::string s = readStr(ctx.ptr, ctx.end);
    readU16(ctx.ptr, ctx.end);
    return QoreValue(new QoreNumberNode(s.c_str()));
}

static QoreValue read_node_EN_BINARY(AOTExprNodeReadCtx& ctx) {
    uint32_t len = readU32(ctx.ptr, ctx.end);
    SimpleRefHolder<BinaryNode> bin(new BinaryNode);
    if (len > 0 && ctx.end >= ctx.ptr && len <= static_cast<size_t>(ctx.end - ctx.ptr)) {
        bin->append(ctx.ptr, len);
        ctx.ptr += len;
    }
    readU16(ctx.ptr, ctx.end);
    return QoreValue(bin.release());
}

static QoreValue read_node_EN_DATE(AOTExprNodeReadCtx& ctx) {
    uint8_t is_relative = readU8(ctx.ptr, ctx.end);
    if (is_relative) {
        int32_t year = readI32(ctx.ptr, ctx.end);
        int32_t month = readI32(ctx.ptr, ctx.end);
        int32_t day = readI32(ctx.ptr, ctx.end);
        int32_t hour = readI32(ctx.ptr, ctx.end);
        int32_t minute = readI32(ctx.ptr, ctx.end);
        int32_t second = readI32(ctx.ptr, ctx.end);
        int32_t us = readI32(ctx.ptr, ctx.end);
        readU16(ctx.ptr, ctx.end);
        return QoreValue(DateTimeNode::makeRelativeUnnormalized(
            year, month, day, hour, minute, second, us));
    } else {
        int64_t epoch = readI64(ctx.ptr, ctx.end);
        int32_t us = readI32(ctx.ptr, ctx.end);
        std::string zname = readStr(ctx.ptr, ctx.end);
        readU16(ctx.ptr, ctx.end);
        ExceptionSink tz_xsink;
        if (zname.find('\0') != std::string::npos) {
            ctx.failed = true;
            return QoreValue();
        }
        const AbstractQoreZoneInfo* zone = qore_aot_date_zone(zname.c_str(), ctx.pgm, &tz_xsink);
        if (tz_xsink) {
            tz_xsink.clear();
            ctx.failed = true;
            return QoreValue();
        }
        return QoreValue(DateTimeNode::makeAbsolute(
            zone, epoch, us));
    }
}

static QoreValue read_node_EN_ENUM(AOTExprNodeReadCtx& ctx) {
    std::string enum_path = readStr(ctx.ptr, ctx.end);
    std::string member_name = readStr(ctx.ptr, ctx.end);
    readU16(ctx.ptr, ctx.end);
    const QoreNamespace* pns = nullptr;
    const QoreEnumDecl* ed = qore_program_private::get(*ctx.pgm)->findEnumCanonical(enum_path.c_str(), pns);
    if (!ed) {
        printd(0, "AOT expr tree: cannot resolve enum '%s'\n", enum_path.c_str());
        return QoreValue();
    }
    const QoreEnumMember* member = ed->findMember(member_name.c_str());
    if (!member) {
        printd(0, "AOT expr tree: cannot find enum member '%s::%s'\n",
            enum_path.c_str(), member_name.c_str());
        return QoreValue();
    }
    return QoreValue::makeEnum(member);
}

// ============================================================================
// Category 2: Variable References (5 handlers)
// ============================================================================

static QoreValue read_node_EN_LOCAL_VAR(AOTExprNodeReadCtx& ctx) {
    uint16_t slot = readU16(ctx.ptr, ctx.end);
    readU16(ctx.ptr, ctx.end);
    if (ctx.aot_ctx && slot < ctx.aot_ctx->num_locals && ctx.aot_ctx->locals[slot]) {
        LocalVar* lv = ctx.aot_ctx->locals[slot];
        return QoreValue(new VarRefNode(&loc_builtin, lv->getName(), lv, false));
    }
    printd(0, "AOT EXPR_TREE: invalid local slot %d\n", slot);
    ctx.failed = true;
    return QoreValue();
}

static QoreValue read_node_EN_GLOBAL_VAR(AOTExprNodeReadCtx& ctx) {
    std::string name = readStr(ctx.ptr, ctx.end);
    readU16(ctx.ptr, ctx.end);
    if (!name.empty()) {
        qore_program_private* pp = qore_program_private::get(*ctx.pgm);
        const qore_ns_private* found_ns = nullptr;
        Var* v = qore_root_ns_private::runtimeFindGlobalVar(
            *pp->RootNS, name.c_str(), found_ns, LexicalSemanticPolicy{});
        if (!v) {
            qore_ns_private* root_ns = qore_ns_private::get(*pp->RootNS);
            v = root_ns->var_list.runtimeFindVar(name.c_str());
        }
        if (v) {
            return QoreValue(new GlobalVarRefNode(&loc_builtin, strdup(name.c_str()), v));
        }
        printd(0, "AOT EXPR_TREE: cannot resolve global var '%s'\n", name.c_str());
    }
    ctx.failed = true;
    return QoreValue();
}

static QoreValue read_node_EN_SELF_REF(AOTExprNodeReadCtx& ctx) {
    std::string name = readStr(ctx.ptr, ctx.end);
    readU16(ctx.ptr, ctx.end);
    return QoreValue(new SelfVarrefNode(&loc_builtin, strdup(name.c_str())));
}

static QoreValue read_node_EN_STATIC_VAR(AOTExprNodeReadCtx& ctx) {
    std::string class_name = readStr(ctx.ptr, ctx.end);
    std::string var_name = readStr(ctx.ptr, ctx.end);
    readU16(ctx.ptr, ctx.end);
    const QoreClass* qc = en_resolveClass(ctx.pgm, class_name);
    if (qc) {
        const QoreExternalStaticMember* m = qc->findLocalStaticMember(var_name.c_str());
        if (m) {
            QoreVarInfo* vi = const_cast<QoreVarInfo*>(
                reinterpret_cast<const QoreVarInfo*>(m));
            return QoreValue(new StaticClassVarRefNode(&loc_builtin, var_name.c_str(),
                *qc, *vi));
        }
    }
    return QoreValue(new DeferredStaticClassMemberRefNode(&loc_builtin, class_name.c_str(), var_name.c_str()));
}

static QoreValue read_node_EN_CONST_REF(AOTExprNodeReadCtx& ctx) {
    std::string name = readStr(ctx.ptr, ctx.end);
    readU16(ctx.ptr, ctx.end);
    if (!name.empty()) {
        bool resolved = false;
        QoreValue rv = qore_aot_resolve_constant_path_value(ctx.pgm, name.c_str(), true, false, &resolved);
        if (resolved) {
            return rv;
        }
        printd(0, "AOT EXPR_TREE: cannot resolve constant '%s'\n", name.c_str());
    }
    ctx.failed = true;
    return QoreValue();
}

static QoreValue read_node_EN_CONTEXT_REF(AOTExprNodeReadCtx& ctx) {
    std::string member = readStr(ctx.ptr, ctx.end);
    readU16(ctx.ptr, ctx.end);
    return QoreValue(new ContextrefNode(&loc_builtin, strdup(member.c_str())));
}

static QoreValue read_node_EN_CONTEXT_ROW(AOTExprNodeReadCtx& ctx) {
    readU16(ctx.ptr, ctx.end);
    return QoreValue(new ContextRowNode(&loc_builtin));
}

static QoreValue read_node_EN_COMPLEX_CONTEXT_REF(AOTExprNodeReadCtx& ctx) {
    std::string name = readStr(ctx.ptr, ctx.end);
    std::string member = readStr(ctx.ptr, ctx.end);
    uint32_t stack_offset = readU32(ctx.ptr, ctx.end);
    readU16(ctx.ptr, ctx.end);
    if (!qore_aot_valid_context_stack_offset(stack_offset)) {
        printd(0, "AOT EXPR_TREE: invalid context stack offset %u\n", stack_offset);
        ctx.failed = true;
        return QoreValue();
    }

    std::string spec = name + ":" + member;
    auto* node = new ComplexContextrefNode(&loc_builtin, strdup(spec.c_str()));
    node->stack_offset = static_cast<int>(stack_offset);
    return QoreValue(node);
}

// ============================================================================
// Category 3: Call Nodes (7 handlers)
// ============================================================================

static QoreValue read_node_EN_FUNC_CALL(AOTExprNodeReadCtx& ctx) {
    std::string name = readStr(ctx.ptr, ctx.end);
    // the binding of the arguments of a named call precedes the name
    QoreAOTNamedCallArgs named;
    if (qore_aot_parse_named_call_arg_prefix(name, named)) {
        printd(0, "AOT EXPR_TREE: invalid named call arguments for function '%s'\n", name.c_str());
        ctx.failed = true;
        return QoreValue();
    }
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    SimpleRefHolder<QoreParseListNode> pln;
    if (num_children > 0) {
        pln = new QoreParseListNode(&loc_builtin);
        for (uint16_t i = 0; i < num_children && !ctx.failed; ++i) {
            pln->add(ctx.recurse(ctx), &loc_builtin);
        }
    }
    if (ctx.failed) {
        return QoreValue();
    }
    const FunctionEntry* fe = qore_aot_resolve_function_entry_for_slot(ctx.pgm, name.c_str());
    if (!fe) {
        // a deferred call is resolved and evaluated with its arguments by position
        if (named.has_map || named.has_names) {
            printd(0, "AOT EXPR_TREE: cannot resolve function '%s' of a named call\n", name.c_str());
            ctx.failed = true;
            return QoreValue();
        }
        QoreValue fallback = qore_aot_make_deferred_function_call(ctx.pgm, name.c_str(), pln.release());
        if (!fallback.isNothing()) {
            return fallback;
        }
        printd(0, "AOT EXPR_TREE: cannot resolve function '%s'\n", name.c_str());
        ctx.failed = true;
        return QoreValue();
    }
    FunctionCallNode* fcn = new FunctionCallNode(&loc_builtin, fe, pln.release());
    fcn->resolveParseArgs();
    // the binding has one entry for each argument
    size_t nargs = fcn->getArgs() ? fcn->getArgs()->size() : 0;
    if ((named.has_names && named.names.size() != nargs)
            || (named.has_map && named.source_to_param.size() != nargs)) {
        fcn->deref(nullptr);
        printd(0, "AOT EXPR_TREE: named call arguments that do not match the arguments of '%s'\n", name.c_str());
        ctx.failed = true;
        return QoreValue();
    }
    if (named.has_names) {
        fcn->setRuntimeArgNames(std::move(named.names));
        return QoreValue(FunctionCallNode::makeRuntimeNamed(fcn));
    }
    if (named.has_map) {
        fcn->setCallArgEvalMap(std::move(named.source_to_param), named.result_size);
    }
    return QoreValue(fcn);
}

static QoreValue read_node_EN_SELF_CALL_body(AOTExprNodeReadCtx& ctx, QoreAOTNamedCallArgs& named) {
    std::string class_name = readStr(ctx.ptr, ctx.end);
    std::string method_ref_str = readStr(ctx.ptr, ctx.end);
    if (qore_aot_parse_named_call_arg_prefix(method_ref_str, named)) {
        printd(0, "AOT EXPR_TREE: invalid named call arguments\n");
        ctx.failed = true;
        return QoreValue();
    }
    QoreAOTStaticMethodRef method_ref(method_ref_str.c_str());
    const char* method_full_name = method_ref.method_name;
    const char* method_name = method_full_name;
    const char* last_sep = method_full_name ? strrchr(method_full_name, ':') : nullptr;
    if (last_sep && last_sep > method_full_name && *(last_sep - 1) == ':') {
        method_name = last_sep + 1;
    }
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    // the arguments are released if the call cannot be built (std::bad_alloc; qore#8772)
    ReferenceHolder<QoreListNode> ql(nullptr);
    if (num_children > 0) {
        ql = qore_list_private::newList(true);
        for (uint16_t i = 0; i < num_children && !ctx.failed; ++i) {
            QoreValue v = ctx.recurse(ctx);
            if (ctx.failed) {
                if (v.needsRef()) {
                    v.discard(nullptr);
                }
                break;
            }
            ql->push(v, nullptr);
        }
    }
    if (ctx.failed) {
        return QoreValue();
    }
    // the call is made with the arguments as a temporary list, which is passed as it is; the arguments of a named call
    // bound at parse time are therefore put at the positions of their parameters here (no value for a parameter that
    // no argument is bound to)
    if (named.has_map) {
        size_t nargs = ql ? ql->size() : 0;
        if (named.source_to_param.size() != nargs) {
            printd(0, "AOT EXPR_TREE: named call arguments that do not match the arguments of a self call\n");
            ctx.failed = true;
            return QoreValue();
        }
        ReferenceHolder<QoreListNode> positional(qore_list_private::newList(true), nullptr);
        for (size_t i = 0; i < named.result_size; ++i) {
            positional->push(QoreValue(), nullptr);
        }
        for (size_t i = 0; i < nargs; ++i) {
            QoreValue v = ql->retrieveEntry(i);
            positional->setEntry(named.source_to_param[i], v.refSelf(), nullptr);
        }
        ql = positional.release();
        named.has_map = false;
        named.source_to_param.clear();
    }
    const QoreClass* qc = en_resolveClass(ctx.pgm, class_name);
    if (!qc) {
        printd(0, "AOT EXPR_TREE: cannot resolve class '%s' for self call '%s'\n",
            class_name.c_str(), method_full_name ? method_full_name : "");
        ctx.failed = true;
        return QoreValue();
    }
    qore_class_private* qcp = nullptr;
    if (method_full_name && !strcmp(method_full_name, "copy")) {
        if (ql && !ql->empty()) {
            printd(0, "AOT EXPR_TREE: implicit self copy() call cannot have arguments\n");
            ctx.failed = true;
            return QoreValue();
        }
        return QoreValue(new SelfFunctionCallNode(&loc_builtin,
            strdup(method_full_name), nullptr, qc, true));
    }
    const QoreMethod* m = en_resolveSelfMethod(qc, method_name, qcp);
    if (!m) {
        printd(1, "AOT EXPR_TREE: cannot find method '%s::%s'\n",
            class_name.c_str(), method_name ? method_name : "");
        ctx.failed = true;
        return QoreValue();
    }
    const AbstractQoreFunctionVariant* resolved_variant = nullptr;
    QoreTypeParamInstantiation type_param_instantiation;
    if (method_ref.sig_text) {
        resolved_variant = en_resolveMethodVariantByRef(ctx.pgm, m, method_ref);
    } else if (method_ref.arg_type_sig && *method_ref.arg_type_sig) {
        MethodFunctionBase* mfb = qore_method_private::get(*const_cast<QoreMethod*>(m))->getFunction();
        std::string variant_error;
        if (const AbstractQoreFunctionVariant* v = qore_aot_resolve_variant_from_arg_type_signature(ctx.pgm, mfb,
                method_ref.arg_type_sig, qcp, nullptr, &type_param_instantiation, variant_error)) {
            resolved_variant = v;
        }
    }
    printd(5, "AOT EXPR_TREE: resolved self call '%s::%s' args=%d -> %p\n",
        class_name.c_str(), method_name ? method_name : "", static_cast<int>(num_children), m);
    if (m->isStatic()) {
        StaticMethodCallNode base(&loc_builtin, m, nullptr);
        StaticMethodCallNode* smcn = new StaticMethodCallNode(base, ql.release());
        if (resolved_variant) {
            smcn->setVariant(resolved_variant);
            if (!type_param_instantiation.type_args.empty()) {
                smcn->setTypeParamInstantiation(std::move(type_param_instantiation));
            }
        }
        return QoreValue(smcn);
    }
    SelfFunctionCallNode* base = new SelfFunctionCallNode(&loc_builtin,
        strdup(method_full_name), nullptr, m,
        qc, qcp);
    SelfFunctionCallNode* sfcn = new SelfFunctionCallNode(*base, ql.release());
    base->deref(nullptr);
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
    return QoreValue(sfcn);
}


// the binding of the arguments of a named call precedes the name of the method (see
// qore_aot_named_call_arg_prefix())
static QoreValue read_node_EN_SELF_CALL(AOTExprNodeReadCtx& ctx) {
    QoreAOTNamedCallArgs named;
    QoreValue rv = read_node_EN_SELF_CALL_body(ctx, named);
    if (ctx.failed || rv.isNothing()) {
        return rv;
    }
    std::string error;
    if (qore_aot_apply_named_call_args(rv, named, error)) {
        printd(0, "AOT EXPR_TREE: %s\n", error.c_str());
        rv.discard(nullptr);
        ctx.failed = true;
        return QoreValue();
    }
    return rv;
}

static QoreValue read_node_EN_STATIC_CALL_body(AOTExprNodeReadCtx& ctx, QoreAOTNamedCallArgs& named) {
    std::string class_name = readStr(ctx.ptr, ctx.end);
    std::string method_name = readStr(ctx.ptr, ctx.end);
    if (qore_aot_parse_named_call_arg_prefix(method_name, named)) {
        printd(0, "AOT EXPR_TREE: invalid named call arguments\n");
        ctx.failed = true;
        return QoreValue();
    }
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    SimpleRefHolder<QoreParseListNode> pln;
    if (num_children > 0) {
        pln = new QoreParseListNode(&loc_builtin);
        for (uint16_t i = 0; i < num_children && !ctx.failed; ++i) {
            pln->add(ctx.recurse(ctx), &loc_builtin);
        }
    }
    if (ctx.failed) {
        return QoreValue();
    }
    const QoreClass* qc = en_resolveClass(ctx.pgm, class_name);
    if (!qc) {
        if (qore_aot_should_defer_source_symbol(&loc_builtin, class_name.c_str(), QoreAOTSourceSymbolKind::Class)) {
            std::string scope_path(class_name);
            scope_path += "::";
            scope_path += method_name;
            QoreParseListNode* args = pln.release();
            StaticMethodCallNode* smcn = new StaticMethodCallNode(&loc_builtin,
                new NamedScope(strdup(scope_path.c_str())), args);
            if (args) {
                smcn->resolveParseArgs();
            }
            return QoreValue(smcn);
        }
        printd(0, "AOT EXPR_TREE: cannot resolve class '%s' for static call '%s'\n",
            class_name.c_str(), method_name.c_str());
        ctx.failed = true;
        return QoreValue();
    }
    // This expression stores only a name. Keep the local overloads for the caller's access check.
    const QoreMethod* m = qore_aot_local_static_call(qc, QoreAOTStaticMethodRef(method_name.c_str()));
    if (!m) {
        m = qc->findStaticMethod(method_name.c_str());
    }
    if (!m) {
        m = qore_class_private::get(*qc)->parseFindLocalStaticMethod(method_name.c_str());
    }
    if (!m) {
        printd(0, "AOT EXPR_TREE: cannot find static method '%s::%s'\n",
            class_name.c_str(), method_name.c_str());
        ctx.failed = true;
        return QoreValue();
    }
    StaticMethodCallNode* smcn = new StaticMethodCallNode(&loc_builtin, m, pln.release());
    smcn->resolveParseArgs();
    return QoreValue(smcn);
}


// the binding of the arguments of a named call precedes the name of the method (see
// qore_aot_named_call_arg_prefix())
static QoreValue read_node_EN_STATIC_CALL(AOTExprNodeReadCtx& ctx) {
    QoreAOTNamedCallArgs named;
    QoreValue rv = read_node_EN_STATIC_CALL_body(ctx, named);
    if (ctx.failed || rv.isNothing()) {
        return rv;
    }
    std::string error;
    if (qore_aot_apply_named_call_args(rv, named, error)) {
        printd(0, "AOT EXPR_TREE: %s\n", error.c_str());
        rv.discard(nullptr);
        ctx.failed = true;
        return QoreValue();
    }
    return rv;
}

static QoreValue read_node_EN_DOT_EVAL_body(AOTExprNodeReadCtx& ctx, QoreAOTNamedCallArgs& named) {
    std::string method_name = readStr(ctx.ptr, ctx.end);
    if (qore_aot_parse_named_call_arg_prefix(method_name, named)) {
        printd(0, "AOT EXPR_TREE: invalid named call arguments\n");
        ctx.failed = true;
        return QoreValue();
    }
    std::string class_path = readStr(ctx.ptr, ctx.end);
    uint8_t is_pseudo = readU8(ctx.ptr, ctx.end);
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue target;
    SimpleRefHolder<QoreParseListNode> pln;
    if (num_children > 0) {
        target = ctx.recurse(ctx);
        if (num_children > 1) {
            pln = new QoreParseListNode(&loc_builtin);
            for (uint16_t i = 1; i < num_children && !ctx.failed; ++i) {
                pln->add(ctx.recurse(ctx), &loc_builtin);
            }
        }
    }
    if (ctx.failed) {
        target.discard(nullptr);
        return QoreValue();
    }
    MethodCallNode* mc = new MethodCallNode(&loc_builtin,
        strdup(method_name.c_str()), pln.release());
    // AOT deserialization: parse_args contain already-evaluated constants from the
    // serialized EXPR_TREE.  Resolve them into evaluated args so that exec() finds
    // them — exec() uses args (QoreListNode), not parse_args (QoreParseListNode).
    mc->resolveParseArgs();
    if (!class_path.empty()) {
        const QoreClass* dot_qc = en_resolveClass(ctx.pgm, class_path);
        if (dot_qc) {
            const QoreMethod* dot_method = is_pseudo
                ? dot_qc->findMethod(method_name.c_str())
                : dot_qc->findMethod(method_name.c_str());
            if (dot_method) {
                mc->parseSetClassAndMethod(dot_qc, dot_method);
            }
        }
    }
    return QoreValue(new QoreDotEvalOperatorNode(&loc_builtin, target, mc));
}

//! splits the class reference of an EN_NEW / EN_SCOPED_NEW node into the class and the object type of a generic class
/** @return false if the object type cannot be resolved
*/
static bool en_splitObjectClassRef(AOTExprNodeReadCtx& ctx, std::string& class_name,
        const QoreTypeInfo*& object_type_info) {
    static constexpr const char* type_marker = "\ntype:";
    size_t pos = class_name.find(type_marker);
    object_type_info = nullptr;
    if (pos == std::string::npos) {
        return true;
    }
    std::string path = class_name.substr(pos + strlen(type_marker));
    class_name.erase(pos);
    QoreAOTTypeResolver resolver(ctx.pgm);
    std::string error;
    object_type_info = resolver.resolve(path.c_str(), error);
    if (!object_type_info || !error.empty()) {
        printd(0, "AOT EXPR_TREE: cannot resolve object type '%s' for new: %s\n", path.c_str(), error.c_str());
        return false;
    }
    return true;
}

// the binding of the arguments of a named call precedes the name of the method (see
// qore_aot_named_call_arg_prefix())
static QoreValue read_node_EN_DOT_EVAL(AOTExprNodeReadCtx& ctx) {
    QoreAOTNamedCallArgs named;
    QoreValue rv = read_node_EN_DOT_EVAL_body(ctx, named);
    if (ctx.failed || rv.isNothing()) {
        return rv;
    }
    std::string error;
    if (qore_aot_apply_named_call_args(rv, named, error)) {
        printd(0, "AOT EXPR_TREE: %s\n", error.c_str());
        rv.discard(nullptr);
        ctx.failed = true;
        return QoreValue();
    }
    return rv;
}

static QoreValue read_node_EN_NEW(AOTExprNodeReadCtx& ctx) {
    std::string class_name = readStr(ctx.ptr, ctx.end);
    const QoreTypeInfo* object_type_info = nullptr;
    if (!en_splitObjectClassRef(ctx, class_name, object_type_info)) {
        ctx.failed = true;
        return QoreValue();
    }
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    ReferenceHolder<QoreListNode> args_list(nullptr, nullptr);
    if (num_children > 0) {
        // Use newList(true) to create a list that needs evaluation — deserialized args
        // may contain AST sub-expression nodes (e.g., StaticMethodCallNode) that must be
        // evaluated at runtime by CodeEvaluationHelper::evalList().
        // Matches the pattern in read_node_EN_SELF_CALL.
        args_list = qore_list_private::newList(true);
        for (uint16_t i = 0; i < num_children && !ctx.failed; ++i) {
            QoreValue v = ctx.recurse(ctx);
            args_list->push(v, nullptr);
        }
    }
    if (ctx.failed) {
        return QoreValue();
    }
    const QoreClass* qc = en_resolveClass(ctx.pgm, class_name);
    if (!qc) {
        printd(0, "AOT EXPR_TREE: cannot resolve class '%s' for new\n",
            class_name.c_str());
        ctx.failed = true;
        return QoreValue();
    }
    {
        const QoreMethod* cons = qc->getConstructor();
        printd(5, "AOT EXPR_TREE EN_NEW: class='%s' id=%d nargs=%d constructor=%p\n",
            qc->getName(), qc->getID(), static_cast<int>(num_children), static_cast<const void*>(cons));
        if (cons) {
            printd(5, "  constructor vlist=%d\n",
                static_cast<int>(qore_method_private::get(*cons)->getFunction()->numVariants()));
        }
    }
    NewObjectCallNode* nocn = new NewObjectCallNode(qc, args_list.release(), object_type_info);
    printd(5, "  nocn variant=%p\n", (void*)nocn->getVariant());
    return QoreValue(nocn);
}

static QoreValue read_node_EN_SCOPED_NEW(AOTExprNodeReadCtx& ctx) {
    std::string class_name = readStr(ctx.ptr, ctx.end);
    const QoreTypeInfo* object_type_info = nullptr;
    if (!en_splitObjectClassRef(ctx, class_name, object_type_info)) {
        ctx.failed = true;
        return QoreValue();
    }
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    SimpleRefHolder<QoreParseListNode> pln;
    if (num_children > 0) {
        pln = new QoreParseListNode(&loc_builtin);
        for (uint16_t i = 0; i < num_children && !ctx.failed; ++i) {
            pln->add(ctx.recurse(ctx), &loc_builtin);
        }
    }
    if (ctx.failed) {
        return QoreValue();
    }
    const QoreClass* qc = en_resolveClass(ctx.pgm, class_name);
    if (!qc) {
        printd(0, "AOT EXPR_TREE: cannot resolve class '%s' for scoped new\n",
            class_name.c_str());
        ctx.failed = true;
        return QoreValue();
    }
    ScopedObjectCallNode* socn = new ScopedObjectCallNode(&loc_builtin, qc, pln.release(), object_type_info);
    socn->resolveParseArgs();
    return QoreValue(socn);
}

static QoreValue read_node_EN_CALLREF_CALL_intern(AOTExprNodeReadCtx& ctx, const name_vec_t* arg_names) {
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue callref_expr;
    SimpleRefHolder<QoreParseListNode> pln;
    if (num_children > 0) {
        callref_expr = ctx.recurse(ctx);
        if (num_children > 1) {
            pln = new QoreParseListNode(&loc_builtin);
            for (uint16_t i = 1; i < num_children && !ctx.failed; ++i) {
                pln->add(ctx.recurse(ctx), &loc_builtin);
            }
        }
    }
    if (ctx.failed) {
        callref_expr.discard(nullptr);
        return QoreValue();
    }
    CallReferenceCallNode* crcn = new CallReferenceCallNode(&loc_builtin, callref_expr, pln.release());
    crcn->resolveParseArgs();
    crcn->setRuntimeArgNames(arg_names);
    return QoreValue(crcn);
}

static QoreValue read_node_EN_CALLREF_CALL(AOTExprNodeReadCtx& ctx) {
    return read_node_EN_CALLREF_CALL_intern(ctx, nullptr);
}

//! a named call reference call: the names of the arguments come before the children (M4 phase 3)
static QoreValue read_node_EN_CALLREF_CALL_NAMED(AOTExprNodeReadCtx& ctx) {
    uint16_t num_names = readU16(ctx.ptr, ctx.end);
    // each name takes at least its two-byte length
    if (static_cast<size_t>(ctx.end - ctx.ptr) < static_cast<size_t>(num_names) * 2) {
        ctx.failed = true;
        return QoreValue();
    }
    name_vec_t names;
    names.reserve(num_names);
    for (uint16_t i = 0; i < num_names; ++i) {
        uint16_t len = readU16(ctx.ptr, ctx.end);
        if (static_cast<size_t>(ctx.end - ctx.ptr) < len) {
            ctx.failed = true;
            return QoreValue();
        }
        names.emplace_back(reinterpret_cast<const char*>(ctx.ptr), len);
        ctx.ptr += len;
    }
    return read_node_EN_CALLREF_CALL_intern(ctx, qore_intern_call_arg_names(std::move(names)));
}

// ============================================================================
// Category 4: Access Operators (2 handlers)
// ============================================================================

static QoreValue read_node_EN_HASH_DEREF(AOTExprNodeReadCtx& ctx) {
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue left, right;
    if (num_children >= 1) {
        left = ctx.recurse(ctx);
    }
    if (num_children >= 2) {
        right = ctx.recurse(ctx);
    }
    return QoreValue(new QoreHashObjectDereferenceOperatorNode(&loc_builtin, left, right));
}

static QoreValue read_node_EN_SQUARE_BRKT(AOTExprNodeReadCtx& ctx) {
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue left, right;
    if (num_children >= 1) {
        left = ctx.recurse(ctx);
    }
    if (num_children >= 2) {
        right = ctx.recurse(ctx);
    }
    // compiled code is %modern: its operator has negative offsets (qore#6294)
    QoreSquareBracketsOperatorNode* node = new QoreSquareBracketsOperatorNode(&loc_builtin, left, right);
    node->setCompiledCodeOptions();
    return QoreValue(node);
}

// ============================================================================
// Category 5: Unary Operators (15 handlers)
// ============================================================================

static QoreValue read_node_EN_KEYS(AOTExprNodeReadCtx& ctx) {
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue operand;
    if (num_children >= 1) {
        operand = ctx.recurse(ctx);
    }
    for (uint16_t i = 1; i < num_children; ++i) {
        ctx.recurse(ctx).discard(nullptr);
    }
    return QoreValue(new QoreKeysOperatorNode(&loc_builtin, operand));
}

static QoreValue read_node_EN_ELEMENTS(AOTExprNodeReadCtx& ctx) {
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue operand;
    if (num_children >= 1) {
        operand = ctx.recurse(ctx);
    }
    for (uint16_t i = 1; i < num_children; ++i) {
        ctx.recurse(ctx).discard(nullptr);
    }
    return QoreValue(new QoreElementsOperatorNode(&loc_builtin, operand));
}

static QoreValue read_node_EN_EXISTS(AOTExprNodeReadCtx& ctx) {
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue operand;
    if (num_children >= 1) {
        operand = ctx.recurse(ctx);
    }
    for (uint16_t i = 1; i < num_children; ++i) {
        ctx.recurse(ctx).discard(nullptr);
    }
    return QoreValue(new QoreExistsOperatorNode(&loc_builtin, operand));
}

static QoreValue read_node_EN_DELETE(AOTExprNodeReadCtx& ctx) {
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue operand;
    if (num_children >= 1) {
        operand = ctx.recurse(ctx);
    }
    for (uint16_t i = 1; i < num_children; ++i) {
        ctx.recurse(ctx).discard(nullptr);
    }
    return QoreValue(new QoreDeleteOperatorNode(&loc_builtin, operand));
}

static QoreValue read_node_EN_REMOVE(AOTExprNodeReadCtx& ctx) {
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue operand;
    if (num_children >= 1) {
        operand = ctx.recurse(ctx);
    }
    for (uint16_t i = 1; i < num_children; ++i) {
        ctx.recurse(ctx).discard(nullptr);
    }
    return QoreValue(new QoreRemoveOperatorNode(&loc_builtin, operand));
}

static QoreValue read_node_EN_BACKGROUND(AOTExprNodeReadCtx& ctx) {
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue operand;
    if (num_children >= 1) {
        operand = ctx.recurse(ctx);
    }
    for (uint16_t i = 1; i < num_children; ++i) {
        ctx.recurse(ctx).discard(nullptr);
    }
    return QoreValue(new QoreBackgroundOperatorNode(&loc_builtin, operand));
}

static QoreValue read_node_EN_TRIM(AOTExprNodeReadCtx& ctx) {
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue operand;
    if (num_children >= 1) {
        operand = ctx.recurse(ctx);
    }
    for (uint16_t i = 1; i < num_children; ++i) {
        ctx.recurse(ctx).discard(nullptr);
    }
    return QoreValue(new QoreTrimOperatorNode(&loc_builtin, operand));
}

static QoreValue read_node_EN_CHOMP(AOTExprNodeReadCtx& ctx) {
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue operand;
    if (num_children >= 1) {
        operand = ctx.recurse(ctx);
    }
    for (uint16_t i = 1; i < num_children; ++i) {
        ctx.recurse(ctx).discard(nullptr);
    }
    return QoreValue(new QoreChompOperatorNode(&loc_builtin, operand));
}

static QoreValue read_node_EN_POP(AOTExprNodeReadCtx& ctx) {
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue operand;
    if (num_children >= 1) {
        operand = ctx.recurse(ctx);
    }
    for (uint16_t i = 1; i < num_children; ++i) {
        ctx.recurse(ctx).discard(nullptr);
    }
    return QoreValue(new QorePopOperatorNode(&loc_builtin, operand));
}

static QoreValue read_node_EN_INSTANCEOF(AOTExprNodeReadCtx& ctx) {
    std::string type_path = readStr(ctx.ptr, ctx.end);
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue operand;
    if (num_children >= 1) {
        operand = ctx.recurse(ctx);
    }
    if (!type_path.empty()) {
        std::string type_error;
        QoreAOTTypeResolver type_resolver(ctx.pgm);
        const QoreTypeInfo* ti = type_resolver.resolve(type_path.c_str(), type_error);
        if (ti) {
            return QoreValue(new QoreInstanceOfOperatorNode(&loc_builtin, operand, ti));
        }
        printd(0, "AOT EXPR_TREE: cannot resolve type '%s' for instanceof\n",
            type_path.c_str());
    }
    operand.discard(nullptr);
    ctx.failed = true;
    return QoreValue();
}

static QoreValue read_node_EN_UNARY_MINUS(AOTExprNodeReadCtx& ctx) {
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue operand;
    if (num_children >= 1) {
        operand = ctx.recurse(ctx);
    }
    for (uint16_t i = 1; i < num_children; ++i) {
        ctx.recurse(ctx).discard(nullptr);
    }
    return QoreValue(new QoreUnaryMinusOperatorNode(&loc_builtin, operand));
}

static QoreValue read_node_EN_UNARY_PLUS(AOTExprNodeReadCtx& ctx) {
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue operand;
    if (num_children >= 1) {
        operand = ctx.recurse(ctx);
    }
    for (uint16_t i = 1; i < num_children; ++i) {
        ctx.recurse(ctx).discard(nullptr);
    }
    return QoreValue(new QoreUnaryPlusOperatorNode(&loc_builtin, operand));
}

//! Reads a read through a reference element (qore#6662)
static QoreValue read_node_EN_READ_REFERENCE(AOTExprNodeReadCtx& ctx) {
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue operand;
    if (num_children >= 1) {
        operand = ctx.recurse(ctx);
    }
    for (uint16_t i = 1; i < num_children; ++i) {
        ctx.recurse(ctx).discard(nullptr);
    }
    return QoreValue(new QoreReadReferenceOperatorNode(&loc_builtin, operand));
}

static QoreValue read_node_EN_LOG_NOT(AOTExprNodeReadCtx& ctx) {
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue operand;
    if (num_children >= 1) {
        operand = ctx.recurse(ctx);
    }
    for (uint16_t i = 1; i < num_children; ++i) {
        ctx.recurse(ctx).discard(nullptr);
    }
    return QoreValue(new QoreLogicalNotOperatorNode(&loc_builtin, operand));
}

static QoreValue read_node_EN_BIT_NOT(AOTExprNodeReadCtx& ctx) {
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue operand;
    if (num_children >= 1) {
        operand = ctx.recurse(ctx);
    }
    for (uint16_t i = 1; i < num_children; ++i) {
        ctx.recurse(ctx).discard(nullptr);
    }
    return QoreValue(new QoreBinaryNotOperatorNode(&loc_builtin, operand));
}

static QoreValue read_node_EN_SHIFT(AOTExprNodeReadCtx& ctx) {
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue operand;
    if (num_children >= 1) {
        operand = ctx.recurse(ctx);
    }
    for (uint16_t i = 1; i < num_children; ++i) {
        ctx.recurse(ctx).discard(nullptr);
    }
    return QoreValue(new QoreShiftOperatorNode(&loc_builtin, operand));
}

// ---- Binary operators & assignments (grouped case with inner switch in original) ----

static QoreValue read_node_EN_PUSH(AOTExprNodeReadCtx& ctx) {
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue left, right;
    if (num_children >= 1) {
        left = ctx.recurse(ctx);
    }
    if (num_children >= 2) {
        right = ctx.recurse(ctx);
    }
    return QoreValue(new QorePushOperatorNode(&loc_builtin, left, right));
}

static QoreValue read_node_EN_UNSHIFT(AOTExprNodeReadCtx& ctx) {
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue left, right;
    if (num_children >= 1) {
        left = ctx.recurse(ctx);
    }
    if (num_children >= 2) {
        right = ctx.recurse(ctx);
    }
    return QoreValue(new QoreUnshiftOperatorNode(&loc_builtin, left, right));
}

static QoreValue read_node_EN_LIST_ASSIGN(AOTExprNodeReadCtx& ctx) {
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue left, right;
    if (num_children >= 1) {
        left = ctx.recurse(ctx);
    }
    if (num_children >= 2) {
        right = ctx.recurse(ctx);
    }
    return QoreValue(new QoreListAssignmentOperatorNode(&loc_builtin, left, right));
}

static QoreValue read_node_EN_PLUS(AOTExprNodeReadCtx& ctx) {
    uint8_t timeout_flags = readU8(ctx.ptr, ctx.end);
    if (timeout_flags & ~QORE_AOT_TIMEOUT_FLAGS_KNOWN) {
        printd(0, "AOT EXPR_TREE: unknown timeout flags %d of an EN_PLUS node\n", static_cast<int>(timeout_flags));
        ctx.failed = true;
        return QoreValue();
    }
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue left, right;
    if (num_children >= 1) {
        left = ctx.recurse(ctx);
    }
    if (num_children >= 2) {
        right = ctx.recurse(ctx);
    }
    QorePlusOperatorNode* op = new QorePlusOperatorNode(&loc_builtin, left, right);
    qore_aot_set_timeout_flags(*op, timeout_flags);
    return QoreValue(op);
}

static QoreValue read_node_EN_MINUS(AOTExprNodeReadCtx& ctx) {
    uint8_t timeout_flags = readU8(ctx.ptr, ctx.end);
    if (timeout_flags & ~QORE_AOT_TIMEOUT_FLAGS_KNOWN) {
        printd(0, "AOT EXPR_TREE: unknown timeout flags %d of an EN_MINUS node\n", static_cast<int>(timeout_flags));
        ctx.failed = true;
        return QoreValue();
    }
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue left, right;
    if (num_children >= 1) {
        left = ctx.recurse(ctx);
    }
    if (num_children >= 2) {
        right = ctx.recurse(ctx);
    }
    QoreMinusOperatorNode* op = new QoreMinusOperatorNode(&loc_builtin, left, right);
    qore_aot_set_timeout_flags(*op, timeout_flags);
    return QoreValue(op);
}

static QoreValue read_node_EN_MULTIPLY(AOTExprNodeReadCtx& ctx) {
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue left, right;
    if (num_children >= 1) {
        left = ctx.recurse(ctx);
    }
    if (num_children >= 2) {
        right = ctx.recurse(ctx);
    }
    return QoreValue(new QoreMultiplicationOperatorNode(&loc_builtin, left, right));
}

static QoreValue read_node_EN_DIVIDE(AOTExprNodeReadCtx& ctx) {
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue left, right;
    if (num_children >= 1) {
        left = ctx.recurse(ctx);
    }
    if (num_children >= 2) {
        right = ctx.recurse(ctx);
    }
    return QoreValue(new QoreDivisionOperatorNode(&loc_builtin, left, right));
}

static QoreValue read_node_EN_MODULO(AOTExprNodeReadCtx& ctx) {
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue left, right;
    if (num_children >= 1) {
        left = ctx.recurse(ctx);
    }
    if (num_children >= 2) {
        right = ctx.recurse(ctx);
    }
    return QoreValue(new QoreModuloOperatorNode(&loc_builtin, left, right));
}

static QoreValue read_node_EN_SHIFT_LEFT(AOTExprNodeReadCtx& ctx) {
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue left, right;
    if (num_children >= 1) {
        left = ctx.recurse(ctx);
    }
    if (num_children >= 2) {
        right = ctx.recurse(ctx);
    }
    return QoreValue(new QoreShiftLeftOperatorNode(&loc_builtin, left, right));
}

static QoreValue read_node_EN_SHIFT_RIGHT(AOTExprNodeReadCtx& ctx) {
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue left, right;
    if (num_children >= 1) {
        left = ctx.recurse(ctx);
    }
    if (num_children >= 2) {
        right = ctx.recurse(ctx);
    }
    return QoreValue(new QoreShiftRightOperatorNode(&loc_builtin, left, right));
}

static QoreValue read_node_EN_BIT_AND(AOTExprNodeReadCtx& ctx) {
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue left, right;
    if (num_children >= 1) {
        left = ctx.recurse(ctx);
    }
    if (num_children >= 2) {
        right = ctx.recurse(ctx);
    }
    return QoreValue(new QoreBinaryAndOperatorNode(&loc_builtin, left, right));
}

static QoreValue read_node_EN_BIT_OR(AOTExprNodeReadCtx& ctx) {
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue left, right;
    if (num_children >= 1) {
        left = ctx.recurse(ctx);
    }
    if (num_children >= 2) {
        right = ctx.recurse(ctx);
    }
    return QoreValue(new QoreBinaryOrOperatorNode(&loc_builtin, left, right));
}

static QoreValue read_node_EN_BIT_XOR(AOTExprNodeReadCtx& ctx) {
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue left, right;
    if (num_children >= 1) {
        left = ctx.recurse(ctx);
    }
    if (num_children >= 2) {
        right = ctx.recurse(ctx);
    }
    return QoreValue(new QoreBinaryXorOperatorNode(&loc_builtin, left, right));
}

static QoreValue read_node_EN_LOG_CMP(AOTExprNodeReadCtx& ctx) {
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue left, right;
    if (num_children >= 1) {
        left = ctx.recurse(ctx);
    }
    if (num_children >= 2) {
        right = ctx.recurse(ctx);
    }
    return QoreValue(new QoreLogicalComparisonOperatorNode(&loc_builtin, left, right));
}

static QoreValue read_node_EN_LOG_AND(AOTExprNodeReadCtx& ctx) {
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue left, right;
    if (num_children >= 1) {
        left = ctx.recurse(ctx);
    }
    if (num_children >= 2) {
        right = ctx.recurse(ctx);
    }
    return QoreValue(new QoreLogicalAndOperatorNode(&loc_builtin, left, right));
}

static QoreValue read_node_EN_LOG_OR(AOTExprNodeReadCtx& ctx) {
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue left, right;
    if (num_children >= 1) {
        left = ctx.recurse(ctx);
    }
    if (num_children >= 2) {
        right = ctx.recurse(ctx);
    }
    return QoreValue(new QoreLogicalOrOperatorNode(&loc_builtin, left, right));
}

static QoreValue read_node_EN_LOG_EQ(AOTExprNodeReadCtx& ctx) {
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue left, right;
    if (num_children >= 1) {
        left = ctx.recurse(ctx);
    }
    if (num_children >= 2) {
        right = ctx.recurse(ctx);
    }
    return QoreValue(new QoreLogicalEqualsOperatorNode(&loc_builtin, left, right));
}

static QoreValue read_node_EN_LOG_NE(AOTExprNodeReadCtx& ctx) {
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue left, right;
    if (num_children >= 1) {
        left = ctx.recurse(ctx);
    }
    if (num_children >= 2) {
        right = ctx.recurse(ctx);
    }
    return QoreValue(new QoreLogicalNotEqualsOperatorNode(&loc_builtin, left, right));
}

static QoreValue read_node_EN_LOG_AEQ(AOTExprNodeReadCtx& ctx) {
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue left, right;
    if (num_children >= 1) {
        left = ctx.recurse(ctx);
    }
    if (num_children >= 2) {
        right = ctx.recurse(ctx);
    }
    return QoreValue(new QoreLogicalAbsoluteEqualsOperatorNode(&loc_builtin, left, right));
}

static QoreValue read_node_EN_LOG_ANE(AOTExprNodeReadCtx& ctx) {
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue left, right;
    if (num_children >= 1) {
        left = ctx.recurse(ctx);
    }
    if (num_children >= 2) {
        right = ctx.recurse(ctx);
    }
    return QoreValue(new QoreLogicalAbsoluteNotEqualsOperatorNode(&loc_builtin, left, right));
}

static QoreValue read_node_EN_LOG_LT(AOTExprNodeReadCtx& ctx) {
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue left, right;
    if (num_children >= 1) {
        left = ctx.recurse(ctx);
    }
    if (num_children >= 2) {
        right = ctx.recurse(ctx);
    }
    return QoreValue(new QoreLogicalLessThanOperatorNode(&loc_builtin, left, right));
}

static QoreValue read_node_EN_LOG_GT(AOTExprNodeReadCtx& ctx) {
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue left, right;
    if (num_children >= 1) {
        left = ctx.recurse(ctx);
    }
    if (num_children >= 2) {
        right = ctx.recurse(ctx);
    }
    return QoreValue(new QoreLogicalGreaterThanOperatorNode(&loc_builtin, left, right));
}

static QoreValue read_node_EN_LOG_LE(AOTExprNodeReadCtx& ctx) {
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue left, right;
    if (num_children >= 1) {
        left = ctx.recurse(ctx);
    }
    if (num_children >= 2) {
        right = ctx.recurse(ctx);
    }
    return QoreValue(new QoreLogicalLessThanOrEqualsOperatorNode(&loc_builtin, left, right));
}

static QoreValue read_node_EN_LOG_GE(AOTExprNodeReadCtx& ctx) {
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue left, right;
    if (num_children >= 1) {
        left = ctx.recurse(ctx);
    }
    if (num_children >= 2) {
        right = ctx.recurse(ctx);
    }
    return QoreValue(new QoreLogicalGreaterThanOrEqualsOperatorNode(&loc_builtin, left, right));
}

static QoreValue read_node_EN_NULL_COAL(AOTExprNodeReadCtx& ctx) {
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue left, right;
    if (num_children >= 1) {
        left = ctx.recurse(ctx);
    }
    if (num_children >= 2) {
        right = ctx.recurse(ctx);
    }
    return QoreValue(new QoreNullCoalescingOperatorNode(&loc_builtin, left, right));
}

static QoreValue read_node_EN_VAL_COAL(AOTExprNodeReadCtx& ctx) {
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue left, right;
    if (num_children >= 1) {
        left = ctx.recurse(ctx);
    }
    if (num_children >= 2) {
        right = ctx.recurse(ctx);
    }
    return QoreValue(new QoreValueCoalescingOperatorNode(&loc_builtin, left, right));
}

static QoreValue read_node_EN_ASSIGN(AOTExprNodeReadCtx& ctx) {
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue left, right;
    if (num_children >= 1) {
        left = ctx.recurse(ctx);
    }
    if (num_children >= 2) {
        right = ctx.recurse(ctx);
    }
    return QoreValue(new QoreAssignmentOperatorNode(&loc_builtin, left, right));
}

static QoreValue read_node_EN_PLUS_EQ(AOTExprNodeReadCtx& ctx) {
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue left, right;
    if (num_children >= 1) {
        left = ctx.recurse(ctx);
    }
    if (num_children >= 2) {
        right = ctx.recurse(ctx);
    }
    return QoreValue(new QorePlusEqualsOperatorNode(&loc_builtin, left, right));
}

static QoreValue read_node_EN_MINUS_EQ(AOTExprNodeReadCtx& ctx) {
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue left, right;
    if (num_children >= 1) {
        left = ctx.recurse(ctx);
    }
    if (num_children >= 2) {
        right = ctx.recurse(ctx);
    }
    return QoreValue(new QoreMinusEqualsOperatorNode(&loc_builtin, left, right));
}

static QoreValue read_node_EN_MULTIPLY_EQ(AOTExprNodeReadCtx& ctx) {
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue left, right;
    if (num_children >= 1) {
        left = ctx.recurse(ctx);
    }
    if (num_children >= 2) {
        right = ctx.recurse(ctx);
    }
    return QoreValue(new QoreMultiplyEqualsOperatorNode(&loc_builtin, left, right));
}

static QoreValue read_node_EN_DIVIDE_EQ(AOTExprNodeReadCtx& ctx) {
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue left, right;
    if (num_children >= 1) {
        left = ctx.recurse(ctx);
    }
    if (num_children >= 2) {
        right = ctx.recurse(ctx);
    }
    return QoreValue(new QoreDivideEqualsOperatorNode(&loc_builtin, left, right));
}

static QoreValue read_node_EN_MODULO_EQ(AOTExprNodeReadCtx& ctx) {
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue left, right;
    if (num_children >= 1) {
        left = ctx.recurse(ctx);
    }
    if (num_children >= 2) {
        right = ctx.recurse(ctx);
    }
    return QoreValue(new QoreModuloEqualsOperatorNode(&loc_builtin, left, right));
}

static QoreValue read_node_EN_AND_EQ(AOTExprNodeReadCtx& ctx) {
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue left, right;
    if (num_children >= 1) {
        left = ctx.recurse(ctx);
    }
    if (num_children >= 2) {
        right = ctx.recurse(ctx);
    }
    return QoreValue(new QoreAndEqualsOperatorNode(&loc_builtin, left, right));
}

static QoreValue read_node_EN_OR_EQ(AOTExprNodeReadCtx& ctx) {
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue left, right;
    if (num_children >= 1) {
        left = ctx.recurse(ctx);
    }
    if (num_children >= 2) {
        right = ctx.recurse(ctx);
    }
    return QoreValue(new QoreOrEqualsOperatorNode(&loc_builtin, left, right));
}

static QoreValue read_node_EN_XOR_EQ(AOTExprNodeReadCtx& ctx) {
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue left, right;
    if (num_children >= 1) {
        left = ctx.recurse(ctx);
    }
    if (num_children >= 2) {
        right = ctx.recurse(ctx);
    }
    return QoreValue(new QoreXorEqualsOperatorNode(&loc_builtin, left, right));
}

static QoreValue read_node_EN_SHL_EQ(AOTExprNodeReadCtx& ctx) {
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue left, right;
    if (num_children >= 1) {
        left = ctx.recurse(ctx);
    }
    if (num_children >= 2) {
        right = ctx.recurse(ctx);
    }
    return QoreValue(new QoreShiftLeftEqualsOperatorNode(&loc_builtin, left, right));
}

static QoreValue read_node_EN_SHR_EQ(AOTExprNodeReadCtx& ctx) {
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue left, right;
    if (num_children >= 1) {
        left = ctx.recurse(ctx);
    }
    if (num_children >= 2) {
        right = ctx.recurse(ctx);
    }
    return QoreValue(new QoreShiftRightEqualsOperatorNode(&loc_builtin, left, right));
}

// ---- Ternary and range operators ----

static QoreValue read_node_EN_QUESTION(AOTExprNodeReadCtx& ctx) {
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue cond, true_expr, false_expr;
    if (num_children >= 1) {
        cond = ctx.recurse(ctx);
    }
    if (num_children >= 2) {
        true_expr = ctx.recurse(ctx);
    }
    if (num_children >= 3) {
        false_expr = ctx.recurse(ctx);
    }
    return QoreValue(new QoreQuestionMarkOperatorNode(&loc_builtin,
        cond, true_expr, false_expr));
}

static QoreValue read_node_EN_RANGE(AOTExprNodeReadCtx& ctx) {
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue left, right;
    if (num_children >= 1) {
        left = ctx.recurse(ctx);
    }
    if (num_children >= 2) {
        right = ctx.recurse(ctx);
    }
    return QoreValue(new QoreRangeOperatorNode(&loc_builtin, left, right));
}

// ---- Regex operators ----

static QoreValue read_node_EN_REGEX_MATCH(AOTExprNodeReadCtx& ctx) {
    std::string pattern = readStr(ctx.ptr, ctx.end);
    int64_t options = readI64(ctx.ptr, ctx.end);
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue operand;
    if (num_children >= 1) {
        operand = ctx.recurse(ctx);
    }
    if (ctx.failed) {
        operand.discard(nullptr);
        return QoreValue();
    }
    ExceptionSink xsink;
    QoreRegex* re = new QoreRegex(pattern.c_str(), options, &xsink);
    if (xsink) {
        printd(0, "AOT EXPR_TREE: regex compile error for pattern '%s'\n",
            pattern.c_str());
        operand.discard(nullptr);
        ctx.failed = true;
        return QoreValue();
    }
    return QoreValue(new QoreRegexMatchOperatorNode(&loc_builtin, operand, re));
}

static QoreValue read_node_EN_REGEX_EXTRACT(AOTExprNodeReadCtx& ctx) {
    std::string pattern = readStr(ctx.ptr, ctx.end);
    int64_t options = readI64(ctx.ptr, ctx.end);
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue operand;
    if (num_children >= 1) {
        operand = ctx.recurse(ctx);
    }
    if (ctx.failed) {
        operand.discard(nullptr);
        return QoreValue();
    }
    ExceptionSink xsink;
    QoreRegex* re = new QoreRegex(pattern.c_str(), options, &xsink);
    if (xsink) {
        printd(0, "AOT EXPR_TREE: regex compile error for pattern '%s'\n",
            pattern.c_str());
        operand.discard(nullptr);
        ctx.failed = true;
        return QoreValue();
    }
    return QoreValue(new QoreRegexExtractOperatorNode(&loc_builtin, operand, re));
}

static QoreValue read_node_EN_REGEX_NMATCH(AOTExprNodeReadCtx& ctx) {
    std::string pattern = readStr(ctx.ptr, ctx.end);
    int64_t options = readI64(ctx.ptr, ctx.end);
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue operand;
    if (num_children >= 1) {
        operand = ctx.recurse(ctx);
    }
    if (ctx.failed) {
        operand.discard(nullptr);
        return QoreValue();
    }
    ExceptionSink xsink;
    QoreRegex* re = new QoreRegex(pattern.c_str(), options, &xsink);
    if (xsink) {
        operand.discard(nullptr);
        ctx.failed = true;
        return QoreValue();
    }
    return QoreValue(new QoreRegexNMatchOperatorNode(&loc_builtin, operand, re));
}

static QoreValue read_node_EN_REGEX_SUBST(AOTExprNodeReadCtx& ctx) {
    std::string pattern = readStr(ctx.ptr, ctx.end);
    std::string replacement = readStr(ctx.ptr, ctx.end);
    int64_t options = readI64(ctx.ptr, ctx.end);
    uint8_t global = readU8(ctx.ptr, ctx.end);
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue operand;
    if (num_children >= 1) {
        operand = ctx.recurse(ctx);
    }
    if (ctx.failed) {
        operand.discard(nullptr);
        return QoreValue();
    }
    QoreRegexSubst* rs = new QoreRegexSubst();
    if (options & PCRE2_CASELESS) {
        rs->setCaseInsensitive();
    }
    if (options & PCRE2_DOTALL) {
        rs->setDotAll();
    }
    if (options & PCRE2_EXTENDED) {
        rs->setExtended();
    }
    if (options & PCRE2_MULTILINE) {
        rs->setMultiline();
    }
    ExceptionSink xsink;
    if (rs->parseRT(pattern.c_str(), &xsink)) {
        printd(0, "AOT EXPR_TREE: regex subst compile error for pattern '%s'\n",
            pattern.c_str());
        delete rs;
        operand.discard(nullptr);
        ctx.failed = true;
        return QoreValue();
    }
    if (global) {
        rs->setGlobal();
    }
    for (char c : replacement) {
        rs->concatTarget(c);
    }
    return QoreValue(new QoreRegexSubstOperatorNode(&loc_builtin, operand, rs));
}

static QoreValue read_node_EN_TRANSLIT(AOTExprNodeReadCtx& ctx) {
    std::string source = readStr(ctx.ptr, ctx.end);
    std::string target = readStr(ctx.ptr, ctx.end);
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue operand;
    if (num_children >= 1) {
        operand = ctx.recurse(ctx);
    }
    QoreTransliteration* tr = new QoreTransliteration(&loc_builtin);
    for (char c : source) {
        tr->concatSource(c);
    }
    tr->finishSource();
    for (char c : target) {
        tr->concatTarget(c);
    }
    tr->finishTarget();
    return QoreValue(new QoreTransliterationOperatorNode(&loc_builtin, operand, tr));
}

// ---- Cast operator ----

static QoreValue read_node_EN_CAST(AOTExprNodeReadCtx& ctx) {
    std::string type_path = readStr(ctx.ptr, ctx.end);
    uint8_t or_nothing = readU8(ctx.ptr, ctx.end);
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue operand;
    if (num_children >= 1) {
        operand = ctx.recurse(ctx);
    }
    std::string type_error;
    QoreAOTTypeResolver type_resolver(ctx.pgm);
    const QoreTypeInfo* ti = type_resolver.resolve(type_path.c_str(), type_error);
    if (!ti) {
        printd(0, "AOT EXPR_TREE: cannot resolve cast type '%s': %s\n",
            type_path.c_str(), type_error.c_str());
        operand.discard(nullptr);
        ctx.failed = true;
        return QoreValue();
    }
    if (qore_aot_deferred_class_path(ti)) {
        return QoreValue(new QoreClassCastOperatorNode(&loc_builtin, nullptr, operand, or_nothing != 0, ti));
    }
    const QoreClass* qc = or_nothing ? QoreTypeInfo::getReturnClass(ti) : QoreTypeInfo::getUniqueReturnClass(ti);
    if (qc) {
        return QoreValue(new QoreClassCastOperatorNode(&loc_builtin, qc, operand,
            or_nothing != 0, ti));
    }
    if (QoreTypeInfo::isType(ti, NT_OBJECT)) {
        return QoreValue(new QoreClassCastOperatorNode(&loc_builtin, nullptr, operand,
            or_nothing != 0));
    }
    qore_type_t bt = QoreTypeInfo::getBaseType(ti);
    if (bt == NT_HASH) {
        const QoreTypeInfo* ch = QoreTypeInfo::getUniqueReturnComplexHash(ti);
        if (ch) {
            return QoreValue(new QoreComplexHashCastOperatorNode(&loc_builtin, ti, operand,
                or_nothing != 0));
        }
        if (type_path == "hash") {
            return QoreValue(new QoreHashDeclCastOperatorNode(&loc_builtin,
                static_cast<const TypedHashDecl*>(nullptr), operand, or_nothing != 0));
        }
    }
    if (bt == NT_LIST) {
        const QoreTypeInfo* cl = QoreTypeInfo::getUniqueReturnComplexList(ti);
        if (cl) {
            return QoreValue(new QoreComplexListCastOperatorNode(&loc_builtin, ti, operand,
                or_nothing != 0));
        }
        if (type_path == "list") {
            return QoreValue(new QoreComplexListCastOperatorNode(&loc_builtin, nullptr, operand,
                or_nothing != 0));
        }
    }
    const TypedHashDecl* hd = QoreTypeInfo::getUniqueReturnHashDecl(ti);
    if (hd) {
        return QoreValue(new QoreHashDeclCastOperatorNode(&loc_builtin, hd, operand,
            or_nothing != 0));
    }
    if ((!strncmp(type_path.c_str(), "hash<", 5) || !strncmp(type_path.c_str(), "*hash<", 6))
            && type_path.size() > (type_path[0] == '*' ? 7 : 6)) {
        size_t start = type_path[0] == '*' ? 6 : 5;
        size_t end = type_path.rfind('>');
        if (end != std::string::npos && end > start) {
            return QoreValue(new QoreHashDeclCastOperatorNode(&loc_builtin,
                type_path.substr(start, end - start).c_str(), operand, or_nothing != 0));
        }
    }
    if (QoreScalarCastOperatorNode::isSupportedCastType(ti)) {
        return QoreValue(new QoreScalarCastOperatorNode(&loc_builtin, ti, operand,
            or_nothing != 0));
    }
    operand.discard(nullptr);
    ctx.failed = true;
    return QoreValue();
}

// ---- Pre/post increment/decrement ----

static QoreValue read_node_EN_PRE_INC(AOTExprNodeReadCtx& ctx) {
    uint16_t n = readU16(ctx.ptr, ctx.end);
    QoreValue op;
    if (n >= 1) {
        op = ctx.recurse(ctx);
    }
    return QoreValue(new QorePreIncrementOperatorNode(&loc_builtin, op));
}

static QoreValue read_node_EN_PRE_DEC(AOTExprNodeReadCtx& ctx) {
    uint16_t n = readU16(ctx.ptr, ctx.end);
    QoreValue op;
    if (n >= 1) {
        op = ctx.recurse(ctx);
    }
    return QoreValue(new QorePreDecrementOperatorNode(&loc_builtin, op));
}

static QoreValue read_node_EN_POST_INC(AOTExprNodeReadCtx& ctx) {
    uint16_t n = readU16(ctx.ptr, ctx.end);
    QoreValue op;
    if (n >= 1) {
        op = ctx.recurse(ctx);
    }
    return QoreValue(new QorePostIncrementOperatorNode(&loc_builtin, op));
}

static QoreValue read_node_EN_POST_DEC(AOTExprNodeReadCtx& ctx) {
    uint16_t n = readU16(ctx.ptr, ctx.end);
    QoreValue op;
    if (n >= 1) {
        op = ctx.recurse(ctx);
    }
    return QoreValue(new QorePostDecrementOperatorNode(&loc_builtin, op));
}

// ---- Multi-child operators ----

static QoreValue read_node_EN_EXTRACT(AOTExprNodeReadCtx& ctx) {
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue lvalue, offset, length, new_val;
    if (num_children >= 1) {
        lvalue = ctx.recurse(ctx);
    }
    if (num_children >= 2) {
        offset = ctx.recurse(ctx);
    }
    if (num_children >= 3) {
        length = ctx.recurse(ctx);
    }
    if (num_children >= 4) {
        new_val = ctx.recurse(ctx);
    }
    return QoreValue(new QoreExtractOperatorNode(&loc_builtin,
        lvalue, offset, length, new_val));
}

static QoreValue read_node_EN_SPLICE(AOTExprNodeReadCtx& ctx) {
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue lvalue, offset, length, new_val;
    if (num_children >= 1) {
        lvalue = ctx.recurse(ctx);
    }
    if (num_children >= 2) {
        offset = ctx.recurse(ctx);
    }
    if (num_children >= 3) {
        length = ctx.recurse(ctx);
    }
    if (num_children >= 4) {
        new_val = ctx.recurse(ctx);
    }
    return QoreValue(new QoreSpliceOperatorNode(&loc_builtin,
        lvalue, offset, length, new_val));
}

static QoreValue read_node_EN_PARSE_LIST(AOTExprNodeReadCtx& ctx) {
    uint16_t count = readU16(ctx.ptr, ctx.end);
    QoreParseListNode* pln = new QoreParseListNode(&loc_builtin);
    for (uint16_t i = 0; i < count; ++i) {
        pln->add(ctx.recurse(ctx), &loc_builtin);
    }
    return QoreValue(pln);
}

// ---- Special method reference nodes ----

static QoreValue read_node_EN_OBJ_METH_REF(AOTExprNodeReadCtx& ctx) {
    std::string method_name = readStr(ctx.ptr, ctx.end);
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue target;
    if (num_children >= 1) {
        target = ctx.recurse(ctx);
    }
    // the method resolved when parsing is restored (qore#6680)
    ParseObjectMethodReferenceNode* omr = qore_aot_make_object_method_ref(ctx.pgm, target, method_name.c_str());
    if (!omr) {
        ctx.failed = true;
        return QoreValue();
    }
    return QoreValue(omr);
}

static QoreValue read_node_EN_SELF_METH_REF(AOTExprNodeReadCtx& ctx) {
    std::string method_name = readStr(ctx.ptr, ctx.end);
    readU16(ctx.ptr, ctx.end);  // 0 children
    return QoreValue(new ParseSelfMethodReferenceNode(&loc_builtin,
        strdup(method_name.c_str())));
}

static QoreValue read_node_EN_FUNC_REF(AOTExprNodeReadCtx& ctx) {
    std::string name = readStr(ctx.ptr, ctx.end);
    readU16(ctx.ptr, ctx.end);  // 0 children
    // a call reference (\func()), not a function call (func()); an explicit type argument can be a type parameter of
    // the function that is read
    if (LocalFunctionCallReferenceNode* fcr = qore_aot_make_function_ref(ctx.pgm, name.c_str(),
            qore_aot_get_type_param_owner())) {
        return QoreValue(fcr);
    }
    printd(0, "AOT EXPR_TREE: cannot resolve function ref '%s'\n", name.c_str());
    ctx.failed = true;
    return QoreValue();
}

static QoreValue read_node_EN_STATIC_METH_REF(AOTExprNodeReadCtx& ctx) {
    std::string class_path = readStr(ctx.ptr, ctx.end);
    std::string method_name = readStr(ctx.ptr, ctx.end);
    readU16(ctx.ptr, ctx.end);  // 0 children
    ExceptionSink xsink;
    const QoreClass* qc = qore_program_private::get(*ctx.pgm)->findClassCanonical(class_path.c_str(), &xsink);
    if (xsink.isException()) {
        xsink.clear();
    }
    // the method that the image records with the class that declares it (qore#6679)
    bool have_class = false;
    if (qc) {
        if (const QoreMethod* m = qore_aot_resolve_static_method_ref_target(ctx.pgm, qc, method_name.c_str(),
                have_class)) {
            return QoreValue(new LocalStaticMethodCallReferenceNode(&loc_builtin, m, qc));
        }
    }
    if (qc && !have_class) {
        const QoreMethod* m = qc->findStaticMethod(method_name.c_str());
        if (!m) {
            m = qc->findMethod(method_name.c_str());
        }
        // a reference read while the class is being loaded, as in a static member's initial value
        if (!m) {
            m = qore_aot_find_loading_method(qc, method_name.c_str(), true);
        }
        if (m) {
            return QoreValue(new LocalStaticMethodCallReferenceNode(&loc_builtin, m, qc));
        }
    }
    printd(0, "AOT EXPR_TREE: cannot resolve static method ref '%s::%s'\n",
        class_path.c_str(), method_name.c_str());
    ctx.failed = true;
    return QoreValue();
}

static QoreValue read_node_EN_BOUND_METH_REF(AOTExprNodeReadCtx& ctx) {
    std::string class_path = readStr(ctx.ptr, ctx.end);
    std::string method_name = readStr(ctx.ptr, ctx.end);
    readU16(ctx.ptr, ctx.end);  // 0 children
    ExceptionSink xsink;
    const QoreClass* qc = qore_program_private::get(*ctx.pgm)->findClassCanonical(class_path.c_str(), &xsink);
    if (xsink.isException()) {
        xsink.clear();
    }
    if (qc) {
        const QoreMethod* m = qc->findMethod(method_name.c_str());
        if (!m) {
            m = qc->findStaticMethod(method_name.c_str());
        }
        if (m) {
            return QoreValue(new LocalMethodCallReferenceNode(&loc_builtin, m));
        }
    }
    printd(0, "AOT EXPR_TREE: cannot resolve bound method ref '%s::%s'\n",
        class_path.c_str(), method_name.c_str());
    ctx.failed = true;
    return QoreValue();
}

static QoreValue read_node_EN_CLOSURE(AOTExprNodeReadCtx& ctx) {
    uint32_t slot = readU32(ctx.ptr, ctx.end);
    readU16(ctx.ptr, ctx.end);  // 0 children
    if (ctx.aot_ctx && slot < static_cast<uint32_t>(ctx.aot_ctx->num_exprs) &&
        ctx.aot_ctx->exprs[slot]) {
        QoreValue v;
        memcpy(&v, &ctx.aot_ctx->exprs[slot], sizeof(v));
        return v.refSelf();
    }
    printd(0, "AOT EXPR_TREE: cannot resolve closure expr slot %u\n", slot);
    ctx.failed = true;
    return QoreValue();
}

// ---- Collection and container operators ----

static QoreValue read_node_EN_LIST(AOTExprNodeReadCtx& ctx) {
    uint16_t count = readU16(ctx.ptr, ctx.end);
    ReferenceHolder<QoreListNode> list(new QoreListNode(autoTypeInfo), nullptr);
    for (uint16_t i = 0; i < count; ++i) {
        list->push(ctx.recurse(ctx), nullptr);
    }
    return QoreValue(list.release());
}

static QoreValue read_node_EN_HASH(AOTExprNodeReadCtx& ctx) {
    uint16_t count = readU16(ctx.ptr, ctx.end);
    ReferenceHolder<QoreHashNode> hash(new QoreHashNode(autoTypeInfo), nullptr);
    for (uint16_t i = 0; i < count; ++i) {
        std::string key = readStr(ctx.ptr, ctx.end);
        QoreValue val = ctx.recurse(ctx);
        hash->setKeyValue(key.c_str(), val, nullptr);
    }
    return QoreValue(hash.release());
}

static QoreValue read_node_EN_PARSE_HASH(AOTExprNodeReadCtx& ctx) {
    uint16_t count = readU16(ctx.ptr, ctx.end);
    QoreParseHashNode* phn = new QoreParseHashNode(&loc_builtin);
    for (uint16_t i = 0; i < count; ++i) {
        QoreValue key = ctx.recurse(ctx);
        QoreValue val = ctx.recurse(ctx);
        phn->add(key, val, &loc_builtin);
    }
    return QoreValue(phn);
}

static QoreValue read_node_EN_IMPLICIT_ARG(AOTExprNodeReadCtx& ctx) {
    int16_t offset;
    uint16_t raw = readU16(ctx.ptr, ctx.end);
    memcpy(&offset, &raw, sizeof(offset));
    readU16(ctx.ptr, ctx.end);  // 0 children
    int ctor_offset;
    if (!qore_aot_implicit_arg_ctor_offset(offset, ctor_offset)) {
        printd(0, "AOT EXPR_TREE: invalid implicit argument offset %d\n", offset);
        ctx.failed = true;
        return QoreValue();
    }
    return QoreValue(new QoreImplicitArgumentNode(&loc_builtin, ctor_offset));
}

static QoreValue read_node_EN_IMPLICIT_ELEM(AOTExprNodeReadCtx& ctx) {
    readU16(ctx.ptr, ctx.end);  // 0 children
    return QoreValue(new QoreImplicitElementNode(&loc_builtin));
}

static QoreValue read_node_EN_REF_TO_LVALUE(AOTExprNodeReadCtx& ctx) {
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue lv_exp;
    if (num_children >= 1) {
        lv_exp = ctx.recurse(ctx);
    }
    // Mirror the source parser's setThreadSafe() call (ReferenceNode.cpp:281):
    // walk down through hash-deref/square-bracket operators to find the root
    // VarRefNode and mark it VT_LOCAL_TS + closure_use.  Without this,
    // ParseReferenceNode::doPartialEval takes the VT_LOCAL fallthrough path
    // which returns the VarRefNode itself instead of resolving through the
    // closure-var reference chain — causing CIRCULAR-REFERENCE-ERROR on
    // recursive reference<auto> parameters in AOT standalone mode.
    {
        QoreValue n = lv_exp;
        while (n.hasNode()) {
            qore_type_t ntype = n.getType();
            if (ntype == NT_VARREF) {
                VarRefNode* vr = n.get<VarRefNode>();
                if (vr->getType() == VT_LOCAL && vr->ref.id) {
                    vr->setThreadSafe();
                }
                break;
            }
            if (ntype == NT_SELF_VARREF || ntype == NT_CLASS_VARREF) {
                break;
            }
            if (ntype != NT_OPERATOR) {
                break;
            }
            auto* sq = dynamic_cast<QoreSquareBracketsOperatorNode*>(n.getInternalNode());
            if (sq) {
                n = sq->getLeft();
                continue;
            }
            auto* hd = dynamic_cast<QoreHashObjectDereferenceOperatorNode*>(n.getInternalNode());
            if (hd) {
                n = hd->getLeft();
                continue;
            }
            break;
        }
    }
    return QoreValue(new ParseReferenceNode(&loc_builtin, lv_exp));
}

static QoreValue read_node_EN_SQ_BRKT_RANGE(AOTExprNodeReadCtx& ctx) {
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue target, start, end_val;
    if (num_children >= 1) {
        target = ctx.recurse(ctx);
    }
    if (num_children >= 2) {
        start = ctx.recurse(ctx);
    }
    if (num_children >= 3) {
        end_val = ctx.recurse(ctx);
    }
    return QoreValue(new QoreSquareBracketsRangeOperatorNode(&loc_builtin,
        target, start, end_val));
}

// ---- Map and fold operators ----

static QoreValue read_node_EN_MAP(AOTExprNodeReadCtx& ctx) {
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue map_expr, source;
    if (num_children >= 1) {
        map_expr = ctx.recurse(ctx);
    }
    if (num_children >= 2) {
        source = ctx.recurse(ctx);
    }
    return QoreValue(new QoreMapOperatorNode(&loc_builtin, map_expr, source));
}

static QoreValue read_node_EN_MAP_SELECT(AOTExprNodeReadCtx& ctx) {
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue map_expr, source, where_expr;
    if (num_children >= 1) {
        map_expr = ctx.recurse(ctx);
    }
    if (num_children >= 2) {
        source = ctx.recurse(ctx);
    }
    if (num_children >= 3) {
        where_expr = ctx.recurse(ctx);
    }
    return QoreValue(new QoreMapSelectOperatorNode(&loc_builtin,
        map_expr, source, where_expr));
}

static QoreValue read_node_EN_HASH_MAP(AOTExprNodeReadCtx& ctx) {
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue key_expr, val_expr, source;
    if (num_children >= 1) {
        key_expr = ctx.recurse(ctx);
    }
    if (num_children >= 2) {
        val_expr = ctx.recurse(ctx);
    }
    if (num_children >= 3) {
        source = ctx.recurse(ctx);
    }
    return QoreValue(new QoreHashMapOperatorNode(&loc_builtin,
        key_expr, val_expr, source));
}

static QoreValue read_node_EN_HASH_MAP_SELECT(AOTExprNodeReadCtx& ctx) {
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue key_expr, val_expr, source, where_expr;
    if (num_children >= 1) {
        key_expr = ctx.recurse(ctx);
    }
    if (num_children >= 2) {
        val_expr = ctx.recurse(ctx);
    }
    if (num_children >= 3) {
        source = ctx.recurse(ctx);
    }
    if (num_children >= 4) {
        where_expr = ctx.recurse(ctx);
    }
    return QoreValue(new QoreHashMapSelectOperatorNode(&loc_builtin,
        key_expr, val_expr, source, where_expr));
}

static QoreValue read_node_EN_FOLDL(AOTExprNodeReadCtx& ctx) {
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue left, right;
    if (num_children >= 1) {
        left = ctx.recurse(ctx);
    }
    if (num_children >= 2) {
        right = ctx.recurse(ctx);
    }
    return QoreValue(new QoreFoldlOperatorNode(&loc_builtin, left, right));
}

static QoreValue read_node_EN_FOLDR(AOTExprNodeReadCtx& ctx) {
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue left, right;
    if (num_children >= 1) {
        left = ctx.recurse(ctx);
    }
    if (num_children >= 2) {
        right = ctx.recurse(ctx);
    }
    return QoreValue(new QoreFoldrOperatorNode(&loc_builtin, left, right));
}

static QoreValue read_node_EN_ITERATE(AOTExprNodeReadCtx& ctx) {
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue source;
    if (num_children >= 1) {
        source = ctx.recurse(ctx);
    }
    return QoreValue(new QoreIterateOperatorNode(&loc_builtin, source));
}

static QoreValue read_node_EN_FIND(AOTExprNodeReadCtx& ctx) {
    uint8_t mode_byte = readU8(ctx.ptr, ctx.end);
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue operands[3];
    // the children are read (also when the node is invalid) so that the stream stays aligned for the error
    for (unsigned i = 0; i < num_children; ++i) {
        QoreValue child = ctx.recurse(ctx);
        if (i < 3) {
            operands[i] = child;
        } else {
            child.discard(nullptr);
        }
    }
    if (num_children != 3 || mode_byte > static_cast<uint8_t>(FindNode::One) || ctx.failed) {
        printd(0, "AOT EXPR_TREE: invalid find expression (mode %d, %d children)\n", (int)mode_byte,
            (int)num_children);
        for (auto& v : operands) {
            v.discard(nullptr);
        }
        ctx.failed = true;
        return QoreValue();
    }
    return QoreValue(new FindNode(&loc_builtin, operands[0], operands[1], operands[2],
        static_cast<FindNode::Mode>(mode_byte)));
}

static QoreValue read_node_EN_STREAMING(AOTExprNodeReadCtx& ctx) {
    auto kind = static_cast<QoreStreamingOperatorNode::Kind>(readU8(ctx.ptr, ctx.end));
    uint16_t num_children = readU16(ctx.ptr, ctx.end);
    QoreValue predicate, source;
    if (num_children >= 1) {
        predicate = ctx.recurse(ctx);
    }
    if (num_children >= 2) {
        source = ctx.recurse(ctx);
    }
    return QoreValue(new QoreStreamingOperatorNode(&loc_builtin, kind, predicate, source));
}


} // anonymous namespace
