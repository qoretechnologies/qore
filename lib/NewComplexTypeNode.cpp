/* -*- indent-tabs-mode: nil -*- */
/*
    NewComplexTypeNode.cpp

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
#include "qore/intern/typed_hash_decl_private.h"
#include "qore/intern/ScopedObjectCallNode.h"
#include "qore/intern/QoreHashNodeIntern.h"
#include "qore/intern/QoreAOTBinary.h"
#include "qore/intern/QoreLibIntern.h"
#include "qore/intern/qore_list_private.h"
#include "qore/intern/qore_aot_deps.h"
#include "qore/intern/qore_program_private.h"
#include "qore/intern/QoreAllocFailure.h"
#include "qore/intern/QoreBufferNodePrivate.h"

static std::string qore_new_complex_aot_deferred_hashdecl_type_path(const QoreTypeInfo* typeInfo) {
    if (!qore_type_info_is_aot_deferred(typeInfo)
            || QoreTypeInfo::parseReturns(typeInfo, NT_HASH) == QTI_NOT_EQUAL) {
        return std::string();
    }

    std::string path = qore_get_aot_serializable_type_path(typeInfo);
    return (!strncmp(path.c_str(), "hash<", 5) || !strncmp(path.c_str(), "*hash<", 6))
        ? path : std::string();
}

int ParseNewComplexTypeNode::parseInitImpl(QoreValue& val, QoreParseContext& parse_context) {
    int err = 0;
    parse_context.typeInfo = QoreParseTypeInfo::resolveAndDelete(pti, loc, err);
    pti = nullptr;

    {
        const QoreClass* qc = QoreTypeInfo::getUniqueReturnClass(parse_context.typeInfo);
        if (qc) {
            ParseNodeReplaceHolder holder(this, val);
            const QoreTypeInfo* object_type_info = parse_context.typeInfo;
            val = qore_make_function_call<ScopedObjectCallNode>(getSemanticPolicy(), loc, qc, takeArgs(),
                object_type_info);
            ParseNode::bindSemanticPolicy(val, getSemanticPolicy());
            parse_context.typeInfo = nullptr;
            parse_context.analysis.clear();
            if (parse_init_value(val, parse_context) && !err) {
                err = -1;
            }
            return err;
        }
    }
    {
        // Check complex hash BEFORE hashdecl, since hash<HashdeclType> has both
        const QoreTypeInfo* ti = QoreTypeInfo::getUniqueReturnComplexHash(parse_context.typeInfo);
        if (ti) {
            ParseNodeReplaceHolder holder(this, val);
            const QoreTypeInfo* returnTypeInfo = parse_context.typeInfo;
            // the elements can be converted to a hashdecl, whose member initializers can be code (qore#9207)
            typed_hash_decl_private::parseRecordUserCode(ti, parse_context);
            parse_context.typeInfo = ti;
            if (qore_hash_private::parseInitComplexHashInitialization(loc, parse_context, args) && !err) {
                err = -1;
            }
            parse_context.typeInfo = returnTypeInfo;
            val = qore_make_new_complex<NewComplexHashNode>(getSemanticPolicy(), loc, parse_context.typeInfo, takeArgs());
            return err;
        }
    }
    {
        const TypedHashDecl* hd = QoreTypeInfo::getUniqueReturnHashDecl(parse_context.typeInfo);
        if (hd) {
            ParseNodeReplaceHolder holder(this, val);
            bool runtime_check;
            const QoreTypeInfo* returnTypeInfo = parse_context.typeInfo;
            if (typed_hash_decl_private::get(*hd)->parseInitHashDeclInitialization(loc, parse_context, args,
                runtime_check) && !err) {
                err = -1;
            }
            parse_context.typeInfo = returnTypeInfo;
            val = qore_make_new_complex<NewHashDeclNode>(getSemanticPolicy(), loc, hd, takeArgs(), runtime_check);
            return err;
        }
    }
    {
        std::string hashdecl_path;
        if (qore_aot_source_parse_active()
                && !(hashdecl_path = qore_new_complex_aot_deferred_hashdecl_type_path(
                    parse_context.typeInfo)).empty()) {
            ParseNodeReplaceHolder holder(this, val);
            const QoreTypeInfo* returnTypeInfo = parse_context.typeInfo;
            // the initializer is checked as for a hashdecl bound at parse time, except for its keys, which are
            // checked when the hash is constructed (the NewHashDeclNode sets runtime_check for this form)
            parse_context.typeInfo = nullptr;
            QoreValue arg{};
            qore_hash_private::parseInitHashInitialization(loc, parse_context, args, arg, err);
            parse_context.typeInfo = returnTypeInfo;
            val = qore_make_new_complex<NewHashDeclNode>(getSemanticPolicy(), loc, hashdecl_path.c_str(), returnTypeInfo, takeArgs());
            return err;
        }
    }
    {
        const QoreTypeInfo* ti = QoreTypeInfo::getUniqueReturnComplexList(parse_context.typeInfo);
        if (ti) {
            ParseNodeReplaceHolder holder(this, val);
            QoreValue new_args{};
            const QoreTypeInfo* returnTypeInfo = parse_context.typeInfo;
            // the elements can be converted to a hashdecl, whose member initializers can be code (qore#9207)
            typed_hash_decl_private::parseRecordUserCode(ti, parse_context);
            parse_context.typeInfo = ti;
            if (qore_list_private::parseInitComplexListInitialization(loc, parse_context, takeArgs(), new_args)
                && !err) {
                err = -1;
            }
            parse_context.typeInfo = returnTypeInfo;
            val = qore_make_new_complex<NewComplexListNode>(getSemanticPolicy(), loc, parse_context.typeInfo, new_args);
            return err;
        }
    }
    {
        const QoreTypeInfo* ti = QoreTypeInfo::getUniqueReturnComplexBuffer(parse_context.typeInfo);
        if (ti) {
            ParseNodeReplaceHolder holder(this, val);
            QoreValue new_args{};
            type_vec_t arg_types;
            const QoreTypeInfo* returnTypeInfo = parse_context.typeInfo;
            parse_context.typeInfo = nullptr;
            int init_err = 0;
            SimpleRefHolder<QoreParseListNode> parse_args(takeArgs());
            if (parse_args && parse_args->hasNamedArgs()) {
                parseException(*loc, "PARSE-TYPE-ERROR", "named arguments are not supported for '%s' initialization",
                    QoreTypeInfo::getName(returnTypeInfo));
                init_err = -1;
            } else if (parse_args) {
                QoreListNode* arg_list = nullptr;
                init_err = parse_args->initArgs(parse_context, arg_types, arg_list);
                // released by initArgs()
                parse_args.release();
                if (!init_err) {
                    new_args = arg_list;
                } else if (arg_list) {
                    arg_list->deref(nullptr);
                }
            }
            if (!init_err) {
                const QoreComplexBufferTypeInfo* bti = QoreTypeInfo::getComplexBufferType(ti);
                const QoreTypeInfo* element_type = bti ? bti->getElementTypeInfo() : autoTypeInfo;
                if (arg_types.size() > 1) {
                    parseException(*loc, "PARSE-TYPE-ERROR", "cannot initialize '%s' with %d arguments; "
                        "buffer<T> construction takes zero arguments or exactly one list argument",
                        QoreTypeInfo::getName(returnTypeInfo), (int)arg_types.size());
                    init_err = -1;
                } else if (arg_types.size() == 1) {
                    const QoreTypeInfo* arg_type = arg_types[0];
                    if (QoreTypeInfo::parseReturns(arg_type, NT_LIST) == QTI_NOT_EQUAL) {
                        parseException(*loc, "PARSE-TYPE-ERROR", "cannot initialize '%s' with argument type "
                            "'%s'; expected a list argument", QoreTypeInfo::getName(returnTypeInfo),
                            QoreTypeInfo::getName(arg_type));
                        init_err = -1;
                    } else {
                        const QoreListNode* args_list = new_args.get<const QoreListNode>();
                        QoreValue arg = args_list->retrieveEntry(0);
                        if (arg.getType() != NT_LIST && arg.getType() != NT_PARSE_LIST) {
                            if (qore_list_private::parseCheckComplexListInitialization(loc, element_type, arg_type,
                                    arg, "initialize buffer", true)) {
                                init_err = -1;
                            }
                        }
                    }
                }
            }
            if (init_err && !err) {
                err = -1;
            }
            parse_context.typeInfo = returnTypeInfo;
            val = new NewComplexBufferNode(loc, parse_context.typeInfo, new_args);
            return err;
        }
    }

    if (!err) {
        parse_error(*loc, "type '%s' does not support instantiation with the new operator",
            QoreTypeInfo::getName(parse_context.typeInfo));
    }
    return -1;
}

QoreValue NewHashDeclNode::evalImpl(bool& needs_deref, ExceptionSink* xsink) const {
    return evalImplInternal<false>(needs_deref, xsink);
}

QoreValue NewHashDeclNode::evalLexical(bool& needs_deref, ExceptionSink* xsink) const {
    return evalImplInternal<true>(needs_deref, xsink);
}

QORE_INTERN_NOINLINE const TypedHashDecl* NewHashDeclNode::resolveRuntimeHashDecl(ExceptionSink* xsink) const {
    // a hashdecl with type parameters in generic code, such as HD<U>, is the hashdecl of the running instantiation,
    // such as HD<int>, as in VarRefNewObjectNode::constructValue() (qore#5720)
    if (hd) {
        const TypedHashDecl* rv = qore_substitute_hashdecl_type_params(hd);
        if (!rv) {
            qore_raise_hashdecl_stack_error(xsink, hd);
        }
        return rv;
    }
    QoreProgram* pgm = getProgram();
    if (!pgm) {
        xsink->raiseException("HASHDECL-ERROR",
            "cannot resolve hashdecl '%s' for instantiation: no program context",
            dynamic_hashdecl_name.c_str());
        return nullptr;
    }
    const TypedHashDecl* resolved_hd = qore_aot_resolve_call_hashdecl_path(pgm, dynamic_hashdecl_name.c_str(),
        qore_get_current_receiver_type_info(), xsink);
    if (!resolved_hd && !*xsink) {
        xsink->raiseException("HASHDECL-ERROR", "cannot resolve hashdecl '%s' for instantiation",
            dynamic_hashdecl_name.c_str());
    }
    return resolved_hd;
}

template <bool Lexical>
QORE_INTERN_ALWAYS_INLINE QoreValue NewHashDeclNode::evalImplInternal(bool& needs_deref, ExceptionSink* xsink) const {
    const TypedHashDecl* resolved_hd = concrete_hd;
    if (!resolved_hd) {
        resolved_hd = resolveRuntimeHashDecl(xsink);
        if (!resolved_hd) {
            return QoreValue();
        }
    }
    if constexpr (Lexical) {
        return typed_hash_decl_private::get(*resolved_hd)->newHash(args, runtime_check, xsink, getSemanticPolicy());
    } else {
        return typed_hash_decl_private::get(*resolved_hd)->newHash(args, runtime_check, xsink);
    }
}

QoreValue NewComplexHashNode::evalLexical(bool& needs_deref, ExceptionSink* xsink) const {
    return qore_hash_private::newComplexHash(
        needs_substitution ? qore_substitute_type_params_if_needed(typeInfo) : typeInfo, args, xsink,
        getSemanticPolicy());
}

QoreValue NewComplexHashNode::evalImpl(bool& needs_deref, ExceptionSink* xsink) const {
    // in generic code the type has type parameters (hash<string, T>) that are substituted with the types of the
    // instantiation that is running, as for VarRefNewObjectNode::constructValue()
    return qore_hash_private::newComplexHash(
        needs_substitution ? qore_substitute_type_params_if_needed_inline(typeInfo) : typeInfo, args, xsink);
}

QoreValue NewComplexListNode::evalLexical(bool& needs_deref, ExceptionSink* xsink) const {
    return qore_list_private::newComplexList(
        needs_substitution ? qore_substitute_type_params_if_needed(typeInfo) : typeInfo, args, xsink,
        getSemanticPolicy());
}

QoreValue NewComplexListNode::evalImpl(bool& needs_deref, ExceptionSink* xsink) const {
    return qore_list_private::newComplexList(
        needs_substitution ? qore_substitute_type_params_if_needed(typeInfo) : typeInfo, args, xsink);
}

static int qore_get_buffer_factory_size(const QoreListNode* args_list, const char* factory, ExceptionSink* xsink,
        size_t& size) {
    QoreValue size_arg = args_list->retrieveEntry(0);
    if (size_arg.getType() != NT_INT) {
        xsink->raiseException("BUFFER-CONSTRUCTOR-ERROR", "buffer<T>::%s() expects argument 'size' to be an int; "
            "got type '%s'", factory, size_arg.getFullTypeName());
        return -1;
    }

    int64 count = size_arg.getAsBigInt();
    if (count < 0) {
        xsink->raiseException("BUFFER-SIZE-ERROR", "buffer<T>::%s() expects argument 'size' to be >= 0; got " QLLD,
            factory, count);
        return -1;
    }
    size = static_cast<size_t>(count);
    return 0;
}

static const QoreListNode* qore_get_buffer_factory_args(QoreValue val, const char* factory, size_t expected_args,
        ExceptionSink* xsink) {
    if (val.getType() != NT_LIST) {
        xsink->raiseException("BUFFER-CONSTRUCTOR-ERROR", "buffer<T>::%s() expects %d argument%s; got type '%s'",
            factory, (int)expected_args, expected_args == 1 ? "" : "s", val.getFullTypeName());
        return nullptr;
    }

    const QoreListNode* args_list = val.get<const QoreListNode>();
    if (args_list->size() != expected_args) {
        xsink->raiseException("BUFFER-CONSTRUCTOR-ERROR", "buffer<T>::%s() expects %d argument%s; got %d",
            factory, (int)expected_args, expected_args == 1 ? "" : "s", (int)args_list->size());
        return nullptr;
    }
    return args_list;
}

//! Makes the buffer; \a val is released in any case; throws std::bad_alloc if memory cannot be allocated
static QoreBufferNode* qore_new_complex_buffer_from_value_intern(const QoreTypeInfo* typeInfo, QoreValue val,
        ExceptionSink* xsink, QoreComplexBufferInitKind initKind) {
    ValueHolder holder(val, xsink);
    const QoreComplexBufferTypeInfo* bti = QoreTypeInfo::getComplexBufferType(typeInfo);
    if (!bti) {
        xsink->raiseException("BUFFER-TYPE-ERROR", "cannot construct invalid buffer type '%s'",
            QoreTypeInfo::getName(typeInfo));
        return nullptr;
    }

    if (initKind == QoreComplexBufferInitKind::Sized || initKind == QoreComplexBufferInitKind::Filled) {
        const char* factory = initKind == QoreComplexBufferInitKind::Sized ? "sized" : "filled";
        const QoreListNode* args_list = qore_get_buffer_factory_args(val, factory,
            initKind == QoreComplexBufferInitKind::Sized ? 1 : 2, xsink);
        if (!args_list) {
            return nullptr;
        }

        size_t size = 0;
        if (qore_get_buffer_factory_size(args_list, factory, xsink, size)) {
            return nullptr;
        }

        if (qore_buffer_node_private::checkSize(bti->getBufferElementType(), bti->hasNullableElements(), size,
                xsink)) {
            return nullptr;
        }
        ReferenceHolder<QoreBufferNode> rv(new QoreBufferNode(bti->getBufferElementType(), bti->hasNullableElements(),
            size), xsink);
        if (initKind == QoreComplexBufferInitKind::Filled) {
            QoreValue fill_value = args_list->retrieveEntry(1);
            if ((*rv)->fill(fill_value, xsink)) {
                return nullptr;
            }
        }
        return rv.release();
    }

    if (val.isNothing()) {
        return new QoreBufferNode(bti->getBufferElementType(), bti->hasNullableElements());
    }

    if (val.getType() != NT_LIST) {
        xsink->raiseException("BUFFER-CONSTRUCTOR-ERROR", "buffer<T> construction expects zero arguments or exactly "
            "one list argument; got type '%s'", val.getFullTypeName());
        return nullptr;
    }

    const QoreListNode* args_list = val.get<const QoreListNode>();
    if (args_list->empty()) {
        return new QoreBufferNode(bti->getBufferElementType(), bti->hasNullableElements());
    }
    if (args_list->size() != 1 || args_list->retrieveEntry(0).getType() != NT_LIST) {
        xsink->raiseException("BUFFER-CONSTRUCTOR-ERROR", "buffer<T> construction expects zero arguments or exactly "
            "one list argument; got %d argument%s", (int)args_list->size(), args_list->size() == 1 ? "" : "s");
        return nullptr;
    }

    ReferenceHolder<QoreBufferNode> rv(new QoreBufferNode(bti->getBufferElementType(), bti->hasNullableElements(),
        args_list->retrieveEntry(0).get<const QoreListNode>(), xsink), xsink);
    // compiled code takes no value from a call that raised an exception
    if (*xsink) {
        return nullptr;
    }
    return rv.release();
}

QoreBufferNode* qore_new_complex_buffer_from_value(const QoreTypeInfo* typeInfo, QoreValue val,
        ExceptionSink* xsink, QoreComplexBufferInitKind initKind) {
    try {
        return qore_new_complex_buffer_from_value_intern(typeInfo, val, xsink, initKind);
    } catch (const std::bad_alloc&) {
        // compiled code calls this function, which no C++ exception may leave
        qore_raise_allocation_failure(xsink, "a buffer");
        return nullptr;
    }
}

static QoreBufferNode* qore_new_complex_buffer(const QoreTypeInfo* typeInfo, const QoreValue args,
        ExceptionSink* xsink, QoreComplexBufferInitKind initKind) {
    QoreValue val{};
    if (!args.isNothing()) {
        ValueEvalOptimizedRefHolder a(args, xsink);
        if (*xsink) {
            return nullptr;
        }
        val = a.takeReferencedValue();
    }
    return qore_new_complex_buffer_from_value(typeInfo, val, xsink, initKind);
}

QoreValue NewComplexBufferNode::evalImpl(bool& needs_deref, ExceptionSink* xsink) const {
    return qore_new_complex_buffer(typeInfo, args, xsink, initKind);
}
