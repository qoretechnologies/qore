/*
    FunctionCallNode.cpp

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
#include "qore/intern/QoreRuntimeDiagnostic.h"
#include "qore/intern/QoreClassIntern.h"
#include "qore/intern/QoreNamespaceIntern.h"
#include "qore/intern/ConstantList.h"
#include "qore/intern/qore_program_private.h"
#include "qore/intern/RuntimeConfig.h"
#include "qore/intern/qore_list_private.h"
#include "qore/intern/QoreParseTypeInfo.h"
#include "qore/intern/NewComplexTypeNode.h"
#include "qore/intern/QoreAOT.h"
#include "qore/intern/qore_aot_deps.h"
#include "qore/intern/CallReferenceNode.h"
#include "qore/intern/QorePseudoMethods.h"
#include "qore/intern/QoreProgramObjectLockOps.h"
#include "qore/intern/QoreMiscMembersOps.h"
#include "qore/intern/QoreAllocFailure.h"
#include "qore/intern/QoreForkHandlers.h"
#include "qore/intern/typed_hash_decl_private.h"

#include <string>
#include <vector>
#include <mutex>
#include <set>

static int raise_missing_new_constructor(QoreProgram* pgm, const QoreProgramLocation* loc,
        const QoreClass& qclass, const char* written_name) {
    QoreStringMaker replacement("new %s(...)", written_name);
    QoreDiagnosticMetadata metadata("MISSING-NEW-CONSTRUCTOR",
        "object construction in an expression requires the 'new' keyword");
    metadata.addFact("className", qclass.getNamespacePath(false).c_str());
    metadata.addFact("requiredKeyword", "new");
    metadata.addSuggestion(replacement.c_str());
    bool has_exact_location = loc->start_line >= 0 && loc->start_column >= 0;
    QoreDiagnosticFix& fix = metadata.addFix("insert 'new' before the class name",
        has_exact_location ? "machine-applicable" : "review-required");
    if (has_exact_location) {
        QoreProgramLocation insert_loc(*loc);
        insert_loc.end_line = insert_loc.start_line;
        insert_loc.end_column = insert_loc.start_column;
        fix.addEdit(insert_loc, "new ");
    }
    QoreStringNode* desc = new QoreStringNodeMaker("'%s()' names class '%s', not a function; "
        "construct the object with 'new %s(...)'", written_name, qclass.getName(), written_name);
    qore_program_private::makeParseException(pgm, *loc, "PARSE-EXCEPTION", desc, metadata);
    return -1;
}

static bool static_scope_has_parameterized_receiver(const NamedScope& scope) {
    if (scope.size() < 2) {
        return false;
    }
    for (unsigned i = 0, e = scope.size() - 1; i < e; ++i) {
        if (strchr(scope[i], '<')) {
            return true;
        }
    }
    return false;
}

static std::string get_static_scope_receiver_type_path(const NamedScope& scope) {
    std::string rv;
    for (unsigned i = 0, e = scope.size() - 1; i < e; ++i) {
        if (i) {
            rv += "::";
        }
        rv += scope[i];
    }
    return rv;
}

static void record_source_parse_reflection_class_for_name_import(QoreProgram* pgm, const QoreProgramLocation* loc,
        const QoreMethod* method, const QoreParseListNode* parse_args) {
    if (!qore_aot_source_parse_active() || !pgm || !method || strcmp(method->getName(), "forName") || !parse_args
            || parse_args->size() != 1) {
        return;
    }

    const QoreClass* qc = method->getClass();
    if (!qc || qc->getNamespacePath(false) != "Qore::Reflection::Class") {
        return;
    }

    QoreValue arg = parse_args->get(0);
    if (arg.getType() != NT_STRING) {
        return;
    }

    // note: the value can be held in inline short string storage, which has no QoreStringNode, so
    // the data helper must be used to read the bytes
    QoreStringDataHelper class_name(arg);
    if (!class_name || !class_name.size()) {
        return;
    }

    std::string type_path = "object<";
    type_path += class_name.c_str();
    type_path += '>';
    const QoreProgramLocation* arg_loc = parse_args->getLocation(0);
    qore_program_private::recordSourceParseTypeImport(pgm, arg_loc ? arg_loc : loc, class_name.c_str(),
        type_path.c_str(), false, false);
}

//! Returns the receiver of an implicit call in a method of \a class_ctx to \a m, or nullptr if it needs none
/** The receiver of a call to a method of a generic base class from a class that inherits a specialization of it is that
    class, as for an explicit self.method() call: the type parameters of the base class are then substituted with the
    type arguments of the specialization at parse time and when the variant is resolved at run time (ex: T is Foo in a
    method of class FooBox inherits Box<Foo>).  In a generic class, the type parameters of the base class stay those of
    the class (issue #5769).
*/
static const QoreTypeInfo* implicit_self_call_receiver(const QoreMethod* m, const qore_class_private* class_ctx) {
    if (!m || !class_ctx || class_ctx->hasTypeParams()) {
        return nullptr;
    }
    const QoreClass* mcls = m->getClass();
    return mcls && mcls != class_ctx->cls && mcls->hasTypeParameters() ? class_ctx->cls->getTypeInfo() : nullptr;
}

static const QoreTypeInfo* resolve_static_scope_receiver_type(const QoreProgramLocation* loc, const NamedScope& scope,
        int& err) {
    std::string type_path = get_static_scope_receiver_type_path(scope);
    QoreParseTypeInfo* pti = qore_parse_type_string_to_pti(type_path.c_str());
    if (!pti) {
        parseException(*loc, "PARSE-TYPE-ERROR", "cannot resolve static method receiver type '%s'",
            type_path.c_str());
        err = -1;
        return autoTypeInfo;
    }
    const QoreTypeInfo* rv = QoreParseTypeInfo::resolveAny(pti, loc, err);
    delete pti;
    if (err) {
        return autoTypeInfo;
    }
    if (!QoreTypeInfo::getParameterizedClassType(rv) && !QoreTypeInfo::getComplexBufferType(rv)) {
        parseException(*loc, "PARSE-TYPE-ERROR", "static generic method call target '%s' must resolve to a "
            "parameterized class type or a built-in buffer<T> factory type; use 'Class<...>::method()' for generic "
            "static methods, 'Class::method()' for non-generic static methods, or "
            "'buffer<T>::sized()/filled()' for dense buffer factories", type_path.c_str());
        err = -1;
        return autoTypeInfo;
    }
    return rv;
}

static std::string get_static_scope_class_path(const NamedScope& scope) {
    std::string rv;
    unsigned count = scope.size();
    assert(count >= 2);
    for (unsigned i = 0; i + 1 < count; ++i) {
        if (i) {
            rv += "::";
        }
        rv += scope[i];
    }
    return rv;
}

static size_t qore_buffer_factory_arg_count(const QoreValue& args) {
    switch (args.getType()) {
        case NT_PARSE_LIST:
            return args.get<const QoreParseListNode>()->size();
        case NT_LIST:
            return args.get<const QoreListNode>()->size();
        case NT_NOTHING:
            return 0;
        default:
            return 1;
    }
}

static const QoreTypeInfo* qore_buffer_factory_arg_type(const QoreValue& args, size_t index,
        const type_vec_t* arg_types = nullptr) {
    if (arg_types) {
        assert(index < arg_types->size());
        return (*arg_types)[index];
    }

    switch (args.getType()) {
        case NT_PARSE_LIST: {
            const QoreParseListNode* pln = args.get<const QoreParseListNode>();
            assert(index < pln->getValueTypes().size());
            return pln->getValueTypes()[index];
        }
        case NT_LIST: {
            const QoreListNode* list = args.get<const QoreListNode>();
            assert(index < list->size());
            return list->retrieveEntry(index).getFullTypeInfo();
        }
        default:
            return args.getFullTypeInfo();
    }
}

static const char* qore_buffer_factory_find_expected_arg(const char* name, const char* const* expected_names,
        size_t expected_args, size_t& target) {
    assert(name && *name);
    for (size_t i = 0; i < expected_args; ++i) {
        if (!strcmp(name, expected_names[i])) {
            target = i;
            return nullptr;
        }
    }
    return expected_args == 1 ? expected_names[0] : "size, value";
}

struct QoreBufferFactoryArgBinding {
    bool named = false;
    std::vector<size_t> source_to_param;
    size_t result_size = 0;
};

static int qore_buffer_factory_bind_named_args(const QoreProgramLocation* loc, const QoreTypeInfo* buffer_type_info,
        const char* factory, const QoreParseListNode* parse_args, const char* const* expected_names,
        size_t expected_args, QoreBufferFactoryArgBinding& binding) {
    if (!parse_args || !parse_args->hasNamedArgs()) {
        return 0;
    }

    binding.named = true;
    binding.source_to_param.assign(parse_args->size(), 0);
    binding.result_size = expected_args;
    std::vector<bool> supplied(expected_args, false);
    bool seen_named = false;
    size_t positional = 0;

    for (size_t i = 0, e = parse_args->size(); i < e; ++i) {
        const char* name = parse_args->getArgName(i);
        size_t target;
        if (!name) {
            if (seen_named) {
                parseException(*loc, "PARSE-TYPE-ERROR", "cannot call '%s::%s()' with a positional argument after "
                    "a named argument", QoreTypeInfo::getName(buffer_type_info), factory);
                return -1;
            }
            target = positional++;
        } else {
            seen_named = true;
            const char* expected = qore_buffer_factory_find_expected_arg(name, expected_names, expected_args, target);
            if (expected) {
                parseException(*loc, "PARSE-TYPE-ERROR", "unknown named argument '%s' in call to '%s::%s()'; "
                    "expected %s", name, QoreTypeInfo::getName(buffer_type_info), factory, expected);
                return -1;
            }
            if (target < positional) {
                parseException(*loc, "PARSE-TYPE-ERROR", "named argument '%s' in call to '%s::%s()' would overwrite "
                    "a positional argument", name, QoreTypeInfo::getName(buffer_type_info), factory);
                return -1;
            }
            if (supplied[target]) {
                parseException(*loc, "PARSE-TYPE-ERROR", "duplicate named argument '%s' in call to '%s::%s()'",
                    name, QoreTypeInfo::getName(buffer_type_info), factory);
                return -1;
            }
        }

        if (target >= expected_args) {
            parseException(*loc, "PARSE-TYPE-ERROR", "'%s::%s()' expects %d argument%s; got %d",
                QoreTypeInfo::getName(buffer_type_info), factory, (int)expected_args, expected_args == 1 ? "" : "s",
                (int)parse_args->size());
            return -1;
        }

        binding.source_to_param[i] = target;
        supplied[target] = true;
    }

    for (size_t i = 0; i < expected_args; ++i) {
        if (!supplied[i]) {
            parseException(*loc, "PARSE-TYPE-ERROR", "missing required argument '%s' in call to '%s::%s()'",
                expected_names[i], QoreTypeInfo::getName(buffer_type_info), factory);
            return -1;
        }
    }
    return 0;
}

static int parse_init_complex_buffer_factory(const QoreProgramLocation* loc, const QoreTypeInfo* buffer_type_info,
        const char* factory, QoreParseListNode* parse_args, QoreValue& val, QoreParseContext& parse_context) {
    QoreComplexBufferInitKind init_kind;
    size_t expected_args;
    const char* sized_args[] = { "size" };
    const char* filled_args[] = { "size", "value" };
    const char* const* expected_names;
    if (!strcmp(factory, "sized")) {
        init_kind = QoreComplexBufferInitKind::Sized;
        expected_args = 1;
        expected_names = sized_args;
    } else if (!strcmp(factory, "filled")) {
        init_kind = QoreComplexBufferInitKind::Filled;
        expected_args = 2;
        expected_names = filled_args;
    } else {
        parseException(*loc, "PARSE-TYPE-ERROR", "cannot resolve buffer factory '%s::%s()'; supported factories are "
            "'%s::sized(int size)' and '%s::filled(int size, %s value)'",
            QoreTypeInfo::getName(buffer_type_info), factory, QoreTypeInfo::getName(buffer_type_info),
            QoreTypeInfo::getName(buffer_type_info),
            QoreTypeInfo::getName(QoreTypeInfo::getComplexBufferType(buffer_type_info)->getElementTypeInfo()));
        delete parse_args;
        return -1;
    }

    QoreBufferFactoryArgBinding named_binding;
    if (qore_buffer_factory_bind_named_args(loc, buffer_type_info, factory, parse_args, expected_names,
            expected_args, named_binding)) {
        delete parse_args;
        return -1;
    }

    QoreValue new_args{};
    type_vec_t ordered_arg_types;
    int err = 0;
    const QoreTypeInfo* return_type_info = parse_context.typeInfo;
    parse_context.typeInfo = nullptr;
    if (named_binding.named) {
        type_vec_t source_arg_types;
        QoreListNode* arg_list = nullptr;
        err = parse_args->initArgs(parse_context, source_arg_types, arg_list);
        parse_args = nullptr;
        if (!err) {
            assert(source_arg_types.size() == named_binding.source_to_param.size());
            ordered_arg_types.resize(expected_args, nullptr);
            for (size_t i = 0, e = source_arg_types.size(); i < e; ++i) {
                size_t target = named_binding.source_to_param[i];
                assert(target < expected_args);
                ordered_arg_types[target] = source_arg_types[i];
            }
            qore_list_private::get(arg_list)->setCallArgEvalMap(std::move(named_binding.source_to_param),
                named_binding.result_size);
            new_args = arg_list;
        } else if (arg_list) {
            arg_list->deref(nullptr);
        }
    } else {
        QoreListNode* arg_list = nullptr;
        err = parse_args->initArgs(parse_context, ordered_arg_types, arg_list);
        parse_args = nullptr;
        if (!err) {
            new_args = arg_list;
        } else if (arg_list) {
            arg_list->deref(nullptr);
        }
    }
    parse_context.typeInfo = return_type_info;
    if (err) {
        new_args.discard(nullptr);
        return -1;
    }

    size_t arg_count = qore_buffer_factory_arg_count(new_args);
    if (arg_count != expected_args) {
        parseException(*loc, "PARSE-TYPE-ERROR", "'%s::%s()' expects %d argument%s; got %d",
            QoreTypeInfo::getName(buffer_type_info), factory, (int)expected_args, expected_args == 1 ? "" : "s",
            (int)arg_count);
        new_args.discard(nullptr);
        return -1;
    }

    const type_vec_t* named_arg_types = ordered_arg_types.empty() ? nullptr : &ordered_arg_types;
    const QoreTypeInfo* size_arg_type = qore_buffer_factory_arg_type(new_args, 0, named_arg_types);
    if (QoreTypeInfo::parseReturns(size_arg_type, NT_INT) == QTI_NOT_EQUAL) {
        parseException(*loc, "PARSE-TYPE-ERROR", "'%s::%s()' argument 'size' expects int; got '%s'",
            QoreTypeInfo::getName(buffer_type_info), factory, QoreTypeInfo::getName(size_arg_type));
        new_args.discard(nullptr);
        return -1;
    }

    if (init_kind == QoreComplexBufferInitKind::Filled) {
        const QoreComplexBufferTypeInfo* bti = QoreTypeInfo::getComplexBufferType(buffer_type_info);
        assert(bti);
        const QoreTypeInfo* value_type_info = qore_buffer_factory_arg_type(new_args, 1, named_arg_types);
        bool may_not_match = false;
        qore_type_result_e res = QoreTypeInfo::parseAccepts(bti->getElementTypeInfo(), value_type_info,
            may_not_match);
        if (!res || (res != QTI_IDENT && may_not_match)) {
            parseException(*loc, "PARSE-TYPE-ERROR", "'%s::filled()' argument 'value' expects '%s'; got '%s'",
                QoreTypeInfo::getName(buffer_type_info), QoreTypeInfo::getName(bti->getElementTypeInfo()),
                QoreTypeInfo::getName(value_type_info));
            new_args.discard(nullptr);
            return -1;
        }
    }

    val = new NewComplexBufferNode(loc, buffer_type_info, new_args, init_kind);
    return parse_init_value(val, parse_context);
}

// raises the exception for a method call on a deleted object
/** Outlined from AbstractMethodCallNode::exec(), whose frame is on the stack at every level of a recursion of a
    method (issue #5852)
*/
static QORE_INTERN_NOINLINE void raise_method_call_deleted_object(ExceptionSink* xsink, const QoreObject* obj,
        const QoreClass* qc, const QoreMethod* method, const AbstractQoreFunctionVariant* variant) {
    if (variant) {
        qore_raise_deleted_object_for(xsink, obj, "cannot call %s::%s(%s) on an object that has already been deleted",
            qc->getName(), method->getName(), variant->getSignature()->getSignatureText());
    } else {
        qore_raise_deleted_object_for(xsink, obj, "cannot call %s::%s() on an object that has already been deleted",
            qc->getName(), method->getName());
    }
}

//! returns the method to call for an object of a copy of the class resolved at parse time, or nullptr
/** The object's class is neither \a qc nor the class of \a method, but it can be a copy of one of them in another
    Program, such as a class that a Program imports or inherits from another one, which is the same class: the method
    and variant resolved at parse time, which the parser checked against the code's parse options, are used, as the
    IR, JIT and AOT method dispatch (dispatch_method_on_object()) use them, with the method of the object's class of
    the name if there is one (qore#7578).  A subclass is not the same class: its method is resolved by name, as before.

    Outlined from AbstractMethodCallNode::execImpl(): only a call on an object of another class than the one resolved
    gets here (issue #5852).
*/
static QORE_INTERN_NOINLINE const QoreMethod* get_same_class_copy_method(const QoreObject* o, const QoreClass* qc,
        const QoreMethod* method) {
    const QoreClass* oc = o->getClass();
    assert(oc != qc && oc != method->getClass());
    // the call on a deleted object raises the exception of the dispatch by name, as before
    if (!o->isValid()) {
        return nullptr;
    }
    qore_classid_t id = oc->getID();
    if (id != qc->getID() && id != method->getClass()->getID()) {
        return nullptr;
    }
    const QoreMethod* own = oc->findLocalMethod(method->getName());
    return own ? own : method;
}

// Only a reusable background call needs to own an argument-list copy.  Outlining its lifetime keeps the holder
// and its exception-cleanup state out of every ordinary recursive call, including calls with a lexical policy.
template <bool Lexical>
QORE_INTERN_NOINLINE QoreValue AbstractMethodCallNode::execReusableTmpArgs(LexicalSemanticPolicy policy,
        const QoreMethod& target, RuntimeConfig& rc, QoreObject* o, const qore_class_private* ctx,
        const AbstractQoreFunctionVariant* call_variant, ExceptionSink* xsink) const {
    assert(tmp_args && reusable_tmp_args && args);
    // the copy keeps the parameter positions of the arguments of a named call bound at parse time
    ReferenceHolder<QoreListNode> args_copy(xsink);
    copyEvalTmpArgs(args_copy);
    return qore_method_private::evalTmpArgsWithPolicy<Lexical>(policy, target, xsink, rc, o, *args_copy, ctx,
        call_variant, nullptr, getExplicitTypeParamInstantiation());
}

// eval method against an object where the assumed qoreclass and method were saved at parse time
template <bool Lexical>
QORE_INTERN_ALWAYS_INLINE QoreValue AbstractMethodCallNode::execImpl(LexicalSemanticPolicy policy, QoreObject* o, const char* c_str, const qore_class_private* ctx,
        ExceptionSink* xsink) const {
    // Assert: if parse_args is set but args is null, resolveParseArgs() was not called.
    // This catches AOT deserialization bugs where parse_init was skipped.
    assert(!parse_args || args || tmp_args
        || !"AbstractMethodCallNode::exec(): parse_args set but args is null; "
           "call resolveParseArgs() after AOT deserialization");
    //QORE_TRACE("AbstractMethodCallNode::exec()");
    RuntimeConfig& rc = rc_get_current_ref();
    // the location of this call is the location of the call stack frame of the called code
    QoreRcCallSiteHelper call_site(rc, loc);

    /* the class and method saved at parse time are used here for this run-time
        optimization: the method pointer saved at parse time is used to execute the
        method directly if the object used at run-time is of the same class as
        either the method or the parse-time class.  Actually any class between the
        parse-time class and the method's class could be used, however I'd have to
        check and make sure that search would be quicker than the quick check
        implemented below on average
    */
    // a static method called through an object is bound to the receiver's declared class, whatever the class of the
    // object, as Class::method() is (qore#5990); an object of a copy of the class in another Program is of the same
    // class (qore#7578)
    const QoreMethod* call_method = method;
    if (qc && method && (o->getClass() == qc || o->getClass() == method->getClass() || method->isStatic()
            || (call_method = get_same_class_copy_method(o, qc, method)))) {
        //printd(5, "AbstractMethodCallNode::exec() using parse info for %s::%s() qc: %s (o: %s) v: %p\n",
        //    method->getClassName(), method->getName(), qc->getName(), o->getClass()->getName(), variant);
        assert(method);
        if (!o->isValid()) {
            raise_method_call_deleted_object(xsink, o, qc, method, variant);
            return QoreValue();
        }

        const QoreTypeParamInstantiation* explicit_inst = getExplicitTypeParamInstantiation();
        // When tmp_args is true (clone from IR interpreter), use evalTmpArgs to preserve
        // ReferenceNode values in the arg list. The eval() path goes through
        // CodeEvaluationHelper with const args, which calls evalList() and dereferences
        // ReferenceNodes.
        if (tmp_args) {
            // a named call resolved at run time by parameter name has no variant; a call with a variant pays nothing
            // for it
            if (!variant && runtime_arg_names) {
                return execNamed(policy, o, call_method, c_str, ctx, rc, xsink);
            }
            if (reusable_tmp_args && args) {
                return execReusableTmpArgs<Lexical>(policy, *call_method, rc, o, ctx, variant, xsink);
            }
            return qore_method_private::evalTmpArgsWithPolicy<Lexical>(policy, *call_method, xsink, rc, o, args, ctx,
                variant, nullptr, explicit_inst);
        }
        if (variant) {
            return qore_method_private::evalNormalVariantWithPolicy<Lexical>(policy, *call_method, xsink, rc, o,
                reinterpret_cast<const QoreExternalMethodVariant*>(variant), args, explicit_inst);
        }
        if (runtime_arg_names) {
            return execNamed(policy, o, call_method, c_str, ctx, rc, xsink);
        }
        // a static method called through an object (not through self in a method: s()) checks the object after the
        // arguments, as the call of a variant resolved at parse time does above (issue #6056)
        if (qore_method_private::get(*call_method)->static_flag && getType() != NT_SELF_CALL) {
            return qore_method_private::evalStaticOnObject<Lexical>(policy, *call_method, xsink, rc, o, args, ctx,
                nullptr, explicit_inst);
        }
        return qore_method_private::evalWithPolicy<Lexical>(policy, *call_method, xsink, rc, o, args, ctx, nullptr,
            nullptr, explicit_inst);
    }
    return execByNameImpl<Lexical>(policy, o, c_str, ctx, rc, xsink);
}

template <bool Lexical>
QORE_INTERN_ALWAYS_INLINE QoreValue AbstractMethodCallNode::execByNameImpl(LexicalSemanticPolicy policy, QoreObject* o,
        const char* c_str, const qore_class_private* ctx, RuntimeConfig& rc, ExceptionSink* xsink) const {
    // the method is looked up by name in the class of the object
    if (runtime_arg_names) {
        // resolved on the method of the class of the object, as a call with positional arguments (see execNamed())
        return execNamed(policy, o, nullptr, c_str, ctx, rc, xsink);
    }
    //printd(5, "AbstractMethodCallNode::exec() calling QoreObject::evalMethod() for %s::%s()\n", o->getClassName(),
    //    c_str);
    const QoreTypeParamInstantiation* explicit_inst = getExplicitTypeParamInstantiation();
    // issue #5917: a copy() call (which takes no arguments; see QoreDotEvalOperatorNode::parseInitImpl()) is
    // dispatched by qore_class_private::evalMethod() below to the copy constructor of the class, also when the call is
    // the background copy of a call with pre-evaluated arguments: its variant is a copy variant, which cannot be called
    // as a normal method
    if (tmp_args && strcmp(c_str, "copy")) {
        // Dynamic dispatch with pre-evaluated args: look up the method on the actual class
        // and use evalTmpArgs to preserve ReferenceNode values
        // an object that has been deleted raises the error of qore_class_private::evalMethod(), which names the class
        // of the object, before the method is looked up (issue #6168)
        if (!o->isValid()) {
            qore_raise_deleted_method_call(xsink, o, c_str, nullptr, nullptr, nullptr);
            return QoreValue();
        }
        const qore_class_private* priv = qore_class_private::get(*o->getClass());
        if (priv->mayNeedCrossProgramDispatchEntry(o->getProgram())) {
            // out of line: the dispatch entry would enlarge the frame of exec()
            return execByNameTmpArgsDispatchEntry<Lexical>(policy, o, c_str, ctx, rc, xsink);
        }
        const QoreMethod* w = priv->getMethodForEval(c_str, o->getProgram(), ctx, xsink);
        if (*xsink) {
            return QoreValue();
        }
        if (w) {
            if (reusable_tmp_args && args) {
                return execReusableTmpArgs<Lexical>(policy, *w, rc, o, ctx, nullptr, xsink);
            }
            return qore_method_private::evalTmpArgsWithPolicy<Lexical>(policy, *w, xsink, rc, o, args, ctx, nullptr,
                nullptr, explicit_inst);
        }
    }
    return qore_class_private::get(*o->getClass())->evalMethodWithPolicy<Lexical>(policy, o, c_str, args, ctx, rc, xsink, explicit_inst);
}

// documented in FunctionCallNode.h
template <bool Lexical>
QORE_INTERN_NOINLINE QoreValue AbstractMethodCallNode::execByNameTmpArgsDispatchEntry(LexicalSemanticPolicy policy,
        QoreObject* o, const char* c_str, const qore_class_private* ctx, RuntimeConfig& rc, ExceptionSink* xsink)
        const {
    const QoreTypeParamInstantiation* explicit_inst = getExplicitTypeParamInstantiation();
    const qore_class_private* priv = qore_class_private::get(*o->getClass());
    {
        // released before the fallback below, as when the method is not found
        QoreMethodDispatchEntry dispatch_entry(xsink);
        const QoreMethod* w = priv->getMethodForEval(c_str, o->getProgram(), ctx, xsink, &dispatch_entry);
        if (*xsink) {
            return QoreValue();
        }
        if (w) {
            if (reusable_tmp_args && args) {
                return execReusableTmpArgs<Lexical>(policy, *w, rc, o, ctx, nullptr, xsink);
            }
            return qore_method_private::evalTmpArgsWithPolicy<Lexical>(policy, *w, xsink, rc, o, args, ctx, nullptr,
                nullptr, explicit_inst);
        }
    }
    return priv->evalMethodWithPolicy<Lexical>(policy, o, c_str, args, ctx, rc, xsink, explicit_inst);
}

QoreValue AbstractMethodCallNode::exec(QoreObject* o, const char* c_str, const qore_class_private* ctx,
        ExceptionSink* xsink) const {
    return execImpl<false>({}, o, c_str, ctx, xsink);
}

QoreValue AbstractMethodCallNode::exec(LexicalSemanticPolicy policy, QoreObject* o, const char* c_str, const qore_class_private* ctx,
        ExceptionSink* xsink) const {
    return execImpl<true>(policy, o, c_str, ctx, xsink);
}

// a named call resolved at run time by parameter name; outside of exec(), whose calls with positional arguments are
// hot
/* qore#5990: a named call is resolved as the call with positional arguments that it spells out: on the method of the
   class of the object (unless the call names the class of the method, as Base::m() does), whose classes are searched
   from the class of the object, and the first class with a variant that accepts the names and the arguments is used;
   a variant whose parameters do not have the names of the arguments is not a candidate
*/
__attribute__((noinline, cold)) QoreValue AbstractMethodCallNode::execNamed(LexicalSemanticPolicy policy,
        QoreObject* o, const QoreMethod* m, const char* c_str, const qore_class_private* ctx, RuntimeConfig& rc,
        ExceptionSink* xsink) const {
    assert(runtime_arg_names);
    assert(!variant);
    if (!o->isValid()) {
        qore_raise_deleted_object_for(xsink, o, "cannot call %s::%s() on an object that has already been deleted",
            o->getClassName(), c_str);
        return QoreValue();
    }
    std::optional<QoreMethodDispatchEntry> dispatch_entry;
    if (!m) {
        // the method of the class of the object, which inherits or overrides the method that the call was parsed with
        const qore_class_private* cls = qore_class_private::get(*o->getClass());
        dispatch_entry.emplace(xsink);
        m = cls->getMethodForEval(c_str, o->getProgram(), ctx, xsink, &*dispatch_entry);
        if (*xsink) {
            return QoreValue();
        }
        if (!m) {
            // a member of the name that holds code: the names bind the arguments to the parameters of the code
            // (qore#6361), as for a named call of a call reference or closure
            {
                ValueHolder code(cls->getMemberCode(o, c_str, ctx, xsink), xsink);
                if (*xsink) {
                    return QoreValue();
                }
                if (code) {
                    const ResolvedCallReferenceNode* ref =
                        static_cast<const ResolvedCallReferenceNode*>(code->getInternalNode());
                    if (tmp_args) {
                        ReferenceHolder<QoreListNode> args_copy(xsink);
                        QoreListNode* call_args = getEvalTmpArgs(args_copy);
                        // the code takes the values over, as a method that is called with them does
                        QoreCallArgsOffer offer(call_args);
                        return qore_call_ref_invoke_named(ref, call_args, *runtime_arg_names, policy, xsink);
                    }
                    // the object is checked again after the arguments (issue #6056)
                    QoreListNodeEvalOptionalRefHolder call_args(xsink);
                    if (evalArgsCheckObject(o, c_str, ctx, call_args, xsink)) {
                        return QoreValue();
                    }
                    QoreCallArgsOffer offer(call_args);
                    return qore_call_ref_invoke_named(ref, *call_args, *runtime_arg_names, policy, xsink);
                }
            }
            // otherwise the pseudo-method of the name, with the names bound to its parameters (as
            // MethodCallNode::execPseudoNamed() calls it)
            QoreClass* pseudo_class = nullptr;
            if (const QoreMethod* pm = pseudo_classes_find_method(NT_OBJECT, c_str, pseudo_class)) {
                ReferenceHolder<QoreListNode> args_copy(xsink);
                if (tmp_args) {
                    return NMETHF(qore_method_private::get(*pm)->func)->evalPseudoMethodNamed(xsink, rc,
                        QoreValue(o), getEvalTmpArgs(args_copy), true, ctx, *runtime_arg_names, policy);
                }
                // the object is checked again after the arguments (issue #6056)
                QoreListNodeEvalOptionalRefHolder call_args(xsink);
                if (evalArgsCheckObject(o, c_str, ctx, call_args, xsink)) {
                    return QoreValue();
                }
                return NMETHF(qore_method_private::get(*pm)->func)->evalPseudoMethodNamed(xsink, rc, QoreValue(o),
                    *call_args, false, ctx, *runtime_arg_names, policy);
            }
            // a method of the name is handled by the class's methodGate() method, which takes its arguments by
            // position: a named call of it is refused, as at parse time
            if (cls->methodGate) {
                xsink->raiseException("NAMED-CALL-NOT-SUPPORTED", "cannot call %s::%s() with named arguments: the "
                    "class has no method of the name, and its methodGate() method takes the arguments of the call by "
                    "position", o->getClassName(), c_str);
                return QoreValue();
            }
            xsink->raiseException("METHOD-DOES-NOT-EXIST", "no method %s::%s() has been defined",
                o->getClassName(), c_str);
            return QoreValue();
        }
    }
    const QoreTypeParamInstantiation* explicit_inst = getExplicitTypeParamInstantiation();
    // a static method called through an object (not through self in a method: s()) checks the object after the
    // arguments (issue #6056)
    bool check_receiver = getType() != NT_SELF_CALL;
    if (tmp_args) {
        ReferenceHolder<QoreListNode> args_copy(xsink);
        return qore_method_private::evalNamed(*m, xsink, rc, o, getEvalTmpArgs(args_copy), true, ctx, nullptr,
            explicit_inst, *runtime_arg_names, policy, nullptr, check_receiver);
    }
    return qore_method_private::evalNamed(*m, xsink, rc, o, args, false, ctx, nullptr, explicit_inst,
        *runtime_arg_names, policy, nullptr, check_receiver);
}

int AbstractMethodCallNode::evalArgsCheckObject(QoreObject* o, const char* c_str, const qore_class_private* ctx,
        QoreListNodeEvalOptionalRefHolder& call_args, ExceptionSink* xsink) const {
    call_args.assignEval(args);
    if (*xsink) {
        return -1;
    }
    if (!o->isValid()) {
        qore_raise_deleted_missing_method_call_after_args(o, c_str, ctx, xsink);
        return -1;
    }
    return 0;
}

const QoreTypeInfo* qore_get_call_arg_value_type(const type_vec_t& arg_types, const QoreParseListNode* parse_args,
        const QoreListNode* args, size_t i) {
    assert(i < arg_types.size());
    if ((parse_args && i < parse_args->size() && ParseNode::valueHasNarrowedType(parse_args->get(i)))
            || (args && i < args->size() && ParseNode::valueHasNarrowedType(args->retrieveEntry(i)))) {
        return autoTypeInfo;
    }
    return arg_types[i];
}

// documented in FunctionCallNode.h
bool qore_call_args_may_change_variant(const QoreFunction* func, const QoreParseListNode* parse_args,
        const QoreListNode* args) {
    // inherited variants count too
    if (func && func->hasSingleCallVariant()) {
        return false;
    }
    if (parse_args) {
        for (size_t i = 0, e = parse_args->size(); i < e; ++i) {
            if (ParseNode::valueHasNarrowedType(parse_args->get(i))) {
                return true;
            }
        }
    }
    if (args) {
        for (size_t i = 0, e = args->size(); i < e; ++i) {
            if (ParseNode::valueHasNarrowedType(args->retrieveEntry(i))) {
                return true;
            }
        }
    }
    return false;
}

bool FunctionCallBase::parseTypeIsDeclaredReturnType(const QoreTypeInfo* ti) const {
    return variant && !variant_may_change && QoreTypeInfo::hasType(ti) && ti == variant->parseGetReturnTypeInfo()
        && !qore_type_contains_type_parameter(ti);
}

const type_vec_t* FunctionCallBase::parseGetReadonlyCheckArgTypes() const {
    return (args && qore_list_private::get(*args)->hasCallArgEvalMap()) ? nullptr : &parsed_arg_type_info;
}

void FunctionCallBase::parseGetReadonlyCheckArgsWithValue(arg_value_vec_t& out) const {
    out.clear();
    if (!args || qore_list_private::get(*args)->hasCallArgEvalMap()) {
        return;
    }
    out.reserve(args->size());
    for (size_t i = 0, e = args->size(); i < e; ++i) {
        out.push_back(parse_arg_always_has_value(args->retrieveEntry(i)));
    }
}

int FunctionCallBase::parseCheckReadonlyReceiver(const QoreProgramLocation* loc, const char* name,
        const QoreFunction* func) const {
    const MethodVariantBase* mv = static_cast<const MethodVariantBase*>(getParseCheckVariant());
    const type_vec_t* arg_types = parseGetReadonlyCheckArgTypes();
    const name_vec_t* arg_names = runtime_arg_names;
    if (!arg_names && named_bound_variant) {
        arg_names = &virtual_named_names;
    }
    arg_value_vec_t args_with_value;
    parseGetReadonlyCheckArgsWithValue(args_with_value);
    type_vec_t param_types;
    if (mv && !arg_types) {
        // a named call bound at parse time passes its arguments by position, in the order of the parameters of its
        // variant; a parameter without an argument gets no value
        const qore_list_private* l = qore_list_private::get(*args);
        const std::vector<size_t>& source_to_param = *l->getCallArgEvalMap();
        param_types.assign(l->getCallArgEvalResultSize(), nothingTypeInfo);
        args_with_value.assign(param_types.size(), false);
        for (size_t i = 0, e = source_to_param.size(); i < e; ++i) {
            const size_t pi = source_to_param[i];
            if (pi < param_types.size() && i < parsed_arg_type_info.size() && i < args->size()) {
                param_types[pi] = parsed_arg_type_info[i];
                args_with_value[pi] = parse_arg_always_has_value(args->retrieveEntry(i));
            }
        }
        arg_types = &param_types;
        arg_names = nullptr;
    }
    const qore_class_private* class_ctx = parse_get_class_priv();
    if (check_readonly_receiver_method_call(loc, name, mv, func, arg_types, arg_names, &args_with_value, class_ctx)) {
        return -1;
    }
    // the variant above is only the first one that a named call resolved at run time can select
    return mv && named_bound_deferred
        ? check_readonly_receiver_method_call(loc, name, nullptr, func, arg_types, arg_names, &args_with_value,
            class_ctx)
        : 0;
}

const QoreTypeInfo* FunctionCallBase::getCallReturnTypeInfo(QoreFunction* func) const {
    const QoreTypeInfo* rv = variant
        ? variant->parseGetReturnTypeInfo()
        : (func
            ? func->parseRuntimeCallReturnType(nullptr, receiver_type_info,
                has_explicit_type_args ? &explicit_runtime_type_param_instantiation.type_args : nullptr, true)
            : nullptr);
    return qore_substitute_type_params_if_needed(rv, receiver_type_info, getTypeParamInstantiation());
}

const QoreTypeInfo* AbstractMethodCallNode::getTypeInfo() const {
    return getCallReturnTypeInfo(method ? qore_method_private::get(*method)->getFunction() : nullptr);
}

static void invalid_access(const QoreProgramLocation* loc, QoreFunction* func, const QoreParseOptions& denied,
        bool user, int64 dom = QDOM_DEFAULT) {
    const char* class_name = func->className();
    // the restriction classes of an uncontrolled API whose runtime does not enforce them (qore#7832)
    parse_error(*loc, "parse options do not allow access to %s%s '%s%s%s()'; functional domain: %s%s",
        user ? "" : "builtin ", class_name ? "method" : "function", class_name ? class_name : "",
        class_name ? "::" : "", func->getName(), qore_describe_source_domains(denied.getLo()).c_str(),
        qore_uncontrolled_api_denial_note(denied.getLo() & ~dom).c_str());
}

static void warn_retval_ignored(const QoreProgramLocation* loc, QoreFunction* func, bool is_bg_call = false) {
    const char* class_name = func->className();
    qore_program_private::makeParseWarning(
        getProgram(),
        *loc,
        QP_WARN_RETURN_VALUE_IGNORED,
        "RETURN-VALUE-IGNORED",
        "%s %s %s%s%s() does not have any side effects and the return value is ignored; to disable this warning, " \
            "use '%%disable-warning return-value-ignored' in your code",
            is_bg_call ? "background call to" : "call to",
            class_name ? "method" : "function",
            class_name ? class_name : "",
            class_name ? "::" : "",
            func->getName());
}

static void warn_only_may_throw_and_retval_ignored(const QoreProgramLocation* loc, QoreFunction* func,
        bool is_bg_call = false) {
    const char* class_name = func->className();
    qore_program_private::makeParseWarning(
        getProgram(),
        *loc,
        QP_WARN_RETURN_VALUE_IGNORED,
        "RETURN-VALUE-IGNORED",
        "%s %s %s%s%s() does not have any side effects except that it may throw an exception and the return value " \
            "is ignored; to disable this warning, use '%%disable-warning return-value-ignored' in your code",
            is_bg_call ? "background call to" : "call to",
            class_name ? "method" : "function",
            class_name ? class_name : "",
            class_name ? "::" : "",
            func->getName());
}

//! raises the DEPRECATED warning for a call; \a msg is the message of the deprecated("...") modifier or nullptr
static void warn_deprecated(const QoreProgramLocation* loc, QoreFunction* func, const QoreStringNode* msg) {
    const char* class_name = func->className();
    qore_program_private::makeParseWarning(getProgram(), *loc, QP_WARN_DEPRECATED, "DEPRECATED", "call to " \
        "deprecated %s %s%s%s()%s%s; to disable this warning, use '%%disable-warning deprecated' in your code",
        class_name ? "method" : "function", class_name ? class_name : "", class_name ? "::" : "", func->getName(),
        msg ? ": " : "", msg ? msg->c_str() : "");
}

//! checks the flags of a call; \a variant is the variant the call is resolved to at parse time, if any, and
//! \a class_ctx the class context of a call that is not resolved to one variant (qore#8201)
static void check_flags(const QoreProgramLocation* loc, QoreFunction* func, int64 flags, int64 pflag,
        const AbstractQoreFunctionVariant* variant, const qore_class_private* class_ctx = nullptr) {
    // the background operator sets both flags for its expression; an operator that uses the value of an operand
    // turns off PF_RETURN_VALUE_IGNORED for it, but PF_BACKGROUND stays set in the whole expression, so only the
    // former decides whether the value of the call is ignored, and the latter only names it a background call
    // (qore#6143)
    if (pflag & PF_RETURN_VALUE_IGNORED) {
        bool is_bg_call = (pflag & PF_BACKGROUND);
        // the stronger diagnostic is warranted when the call neither has side effects nor can raise
        // a domain exception.  QCF_CONSTANT is the legacy, unchecked spelling of that pair;
        // QCF_RET_VALUE_ONLY + QCF_NO_DOMAIN_THROW is the explicit one, so a variant flagged
        // QCF_TOTAL must not be demoted to the weaker "may throw" wording just because it does not
        // also carry the legacy flag.  both halves must be tested: QCF_NO_DOMAIN_THROW on its own
        // is a legal claim for a function that does have side effects, and such a call must not be
        // described as having none
        if ((flags & QCF_CONSTANT) == QCF_CONSTANT
            || ((flags & QCF_RET_VALUE_ONLY) && (flags & QCF_NO_DOMAIN_THROW))) {
            warn_retval_ignored(loc, func, is_bg_call);
        } else if (flags & QCF_RET_VALUE_ONLY && (pflag & PF_RETURN_VALUE_IGNORED)) {
            warn_only_may_throw_and_retval_ignored(loc, func, is_bg_call);
        }
    }
    if (flags & QCF_DEPRECATED) {
        // the message of the variant, or the message all the variants the call can resolve to share (qore#96)
        const QoreStringNode* msg;
        if (variant) {
            const UserVariantBase* uvb = variant->getUserVariantBase();
            msg = uvb ? uvb->getDeprecationMessage() : nullptr;
        } else {
            msg = func->parseGetUniqueDeprecationMessage(class_ctx);
        }
        warn_deprecated(loc, func, msg);
    }
}

void FunctionCallBase::copyExplicitParseTypeArgs(const ptype_vec_t& src) {
    assert(!src.empty());
    assert(explicit_parse_type_args.empty());
    try {
#ifdef DEBUG
        if (qore_dbg_call_setup_fails()) {
            throw std::bad_alloc();
        }
#endif
        explicit_parse_type_args.reserve(src.size());
        for (const QoreParseTypeInfo* pti : src) {
#ifdef DEBUG
            if (pti && qore_dbg_call_setup_fails()) {
                throw std::bad_alloc();
            }
#endif
            // cannot grow the vector: it has room for every copy
            explicit_parse_type_args.push_back(pti ? pti->copy() : nullptr);
        }
    } catch (...) {
        for (QoreParseTypeInfo* pti : explicit_parse_type_args) {
            delete pti;
        }
        explicit_parse_type_args.clear();
        throw;
    }
}

#ifdef DEBUG
void FunctionCallBase::dbgFailCopy() const {
    for (size_t n : {type_param_instantiation.type_args.size(), explicit_type_args.size(),
            parsed_arg_type_info.size(), explicit_runtime_type_param_instantiation.type_args.size()}) {
        if (n && qore_dbg_call_setup_fails()) {
            throw std::bad_alloc();
        }
    }
}
#endif

void FunctionCallBase::resolveParseArgs() {
    if (!parse_args || args) {
        return;
    }
    // Check if any parse_args entry contains an AST node that needs evaluation.
    // AOT EXPR_TREE deserialization may produce sub-expression nodes (e.g.,
    // StaticMethodCallNode for TypedHash::forName("StatInfo")) as argument values.
    // When such nodes exist, create the args list with needs_eval_flag=true so that
    // CodeEvaluationHelper::evalList() properly evaluates each entry at runtime.
    // This matches the pattern used by read_node_EN_SELF_CALL.
    bool has_eval_entries = false;
    for (size_t i = 0; i < parse_args->size(); ++i) {
        if (parse_args->get(i).needsEval()) {
            has_eval_entries = true;
            break;
        }
    }
    args = has_eval_entries
        ? qore_list_private::newList(true)
        : new QoreListNode(autoTypeInfo);
    for (size_t i = 0; i < parse_args->size(); ++i) {
        QoreValue v = parse_args->get(i);
        v.refSelf();
        args->push(v, nullptr);
    }
}

int FunctionCallBase::resolveExplicitTypeArgs(const QoreProgramLocation* loc) {
    if (!has_explicit_type_args || explicit_parse_type_args.empty()) {
        return 0;
    }

    int err = 0;
    explicit_type_args.clear();
    explicit_type_args.reserve(explicit_parse_type_args.size());
    for (QoreParseTypeInfo* pti : explicit_parse_type_args) {
        explicit_type_args.push_back(QoreParseTypeInfo::resolveAny(pti, loc, err));
        delete pti;
    }
    explicit_parse_type_args.clear();
    explicit_runtime_type_param_instantiation.owner = nullptr;
    explicit_runtime_type_param_instantiation.type_args = explicit_type_args;
    return err;
}

//! Raises a parse error for each argument that is a read of a local variable proven unassigned whose parameter does
//! not accept NOTHING and has no default value, with %strict-parse-errors (qore#5937)
/** @return -1 if an error was raised, 0 if not
*/
static int qore_parse_check_unassigned_args(QoreProgram* pgm, const QoreProgramLocation* loc, const QoreListNode& args,
        const AbstractFunctionSignature& sig) {
    int err = 0;
    unsigned num_params = sig.numParams();
    for (unsigned i = 0, e = args.size(); i < e && i < num_params; ++i) {
        // a parameter with a default value takes the default value for NOTHING
        if (sig.hasDefaultArg(i)) {
            continue;
        }
        const name_vec_t& names = sig.getParamNames();
        QoreStringMaker desc("argument %d%s%s%s", i + 1, names.size() > i ? " ('" : "",
            names.size() > i ? names[i].c_str() : "", names.size() > i ? "')" : "");
        if (qore_parse_check_unassigned_read(pgm, loc, args.retrieveEntry(i), sig.getParamTypeInfo(i),
                desc.c_str())) {
            err = -1;
        }
    }
    return err;
}

namespace {
//! the lists of the names of call arguments that are shared; never destroyed, so that a list stays valid and can be
//! interned also by code that runs while static objects are destroyed at exit (qore#8424)
struct CallArgNames {
    std::mutex lck;
    //! a set does not move its elements, so the pointer to an interned list stays valid
    std::set<name_vec_t> lists;
    //! a child process created with fork() uses the lock also if another thread held it (qore#10143)
    QoreForkStdMutex fork_handler{lck, QFLR_LEAF, "call_arg_names"};
};

QoreNeverDestroyed<CallArgNames> call_arg_names;
}

const name_vec_t* qore_intern_call_arg_names(name_vec_t&& names) {
    CallArgNames& c = call_arg_names.value;
    std::lock_guard<std::mutex> lock(c.lck);
    return &*c.lists.insert(std::move(names)).first;
}

void FunctionCallBase::setCallArgEvalMap(std::vector<size_t>&& source_to_param, size_t result_size) {
    assert(args);
    qore_list_private::setNeedsEval(*args);
    qore_list_private::get(args)->setCallArgEvalMap(std::move(source_to_param), result_size);
}

//! returns true if a child class can have a variant of the method \a func that a named call whose names select the
//! variant \a v in the receiver's static type would select instead (an override or an overload of it), so the call is
//! resolved at run time on the class of the object (qore#5990)
static bool named_call_may_call_override(const QoreFunction* func, const AbstractQoreFunctionVariant* v) {
    if (!v) {
        return false;
    }
    // a static method called through an object is dispatched on the class of the object too
    const MethodFunctionBase* mf = dynamic_cast<const MethodFunctionBase*>(func);
    if (!mf) {
        return false;
    }
    const QoreClass* cls = mf->getClass();
    if (cls && cls->isFinal()) {
        return false;
    }
    return !static_cast<const MethodVariantBase*>(v)->isFinal();
}

int FunctionCallBase::parseCommitVirtualNamedCall() {
    if (!named_bound_variant || runtime_arg_names) {
        return 0;
    }
    runtime_arg_names = qore_intern_call_arg_names(std::move(virtual_named_names));
    virtual_named_names.clear();
    type_param_instantiation.clear();
    return 1;
}

int FunctionCallBase::parseArgsVariant(const QoreProgramLocation* loc, QoreParseContext& parse_context,
        QoreFunction* func, qore_ns_private* ns, bool infer_class_receiver_from_args,
        const char* receiver_inference_call_desc, int64* out_call_flags) {
    QoreParseCallArgs call_args;
    int err = parseInitCallArgs(parse_context, call_args);
    if (parseFindCallVariant(loc, parse_context, func, ns, call_args, infer_class_receiver_from_args,
            receiver_inference_call_desc, false, out_call_flags) && !err) {
        err = -1;
    }
    return err;
}

int FunctionCallBase::parseInitCallArgs(QoreParseContext& parse_context, QoreParseCallArgs& call_args) {
    int err = 0;

    // number of arguments in call
    unsigned num_args = parse_args ? parse_args->size() : 0;
    call_args.named_args = parse_args && parse_args->hasNamedArgs();
    if (call_args.named_args) {
        const QoreParseListNode::arg_name_vec_t& names = parse_args->getArgNamesVector();
        call_args.arg_names.assign(names.begin(), names.end());
    }

    // argument type list
    type_vec_t& argTypeInfo = call_args.arg_type_info;

    // initialize arguments and setup argument type list (argTypeInfo)
    if (num_args) {
        // issue #2993: do not initialize args with the "return value ignored" parse flag set; an argument is not the
        // expression that a background operator runs (PF_BACKGROUND), but it is part of it: PF_BACKGROUND_EXPR stays
        // set, as an argument may not modify the local variables of the code that starts the thread either (#5698)
        QoreParseContextFlagHelper fh(parse_context);
        fh.unsetFlags(PF_RETURN_VALUE_IGNORED | PF_BACKGROUND);
        {
            QoreParseContextAnalysisHelper ah(parse_context);
            err = parse_args->initArgs(parse_context, argTypeInfo, args);
            call_args.arg_analysis = parse_context.analysis;
        }
        parsed_arg_type_info = argTypeInfo;
        parse_args = nullptr;
        if (args) {
            call_args.args_with_value.reserve(args->size());
            for (size_t i = 0, e = args->size(); i < e; ++i) {
                call_args.args_with_value.push_back(parse_arg_always_has_value(args->retrieveEntry(i)));
            }
        }
    }
    parse_context.typeInfo = nullptr;
    return err;
}

// A variable's declaration alone does not guarantee a value (a member can be unassigned, for example).
static bool parse_has_string_result(QoreValue arg, bool allow_local) {
    if (arg.getType() == NT_STRING) {
        return true;
    }
    if (!arg.hasNode()) {
        return false;
    }
    const AbstractQoreNode* n = arg.getInternalNode();
    if (n->getType() == NT_VARREF) {
        auto* var = static_cast<const VarRefNode*>(n);
        return allow_local && var->parseIsDefinitelyAssignedLocal() && var->getTypeInfo() == stringTypeInfo;
    }
    // A literal forces concatenation even when the other operand is NOTHING. Require the parser's string
    // result as well, since a list or buffer takes precedence. Do not rely on a variable to force concatenation
    // with e.g. an integer: a later loop iteration may have removed the variable (qore#9765).
    if (auto* plus = dynamic_cast<const QorePlusOperatorNode*>(n)) {
        return plus->getTypeInfo() == stringTypeInfo
            && (plus->getLeft().getType() == NT_STRING || plus->getRight().getType() == NT_STRING);
    }
    // A range of a string gives a string even when the range is empty, unlike a single index.
    if (auto* range = dynamic_cast<const QoreSquareBracketsRangeOperatorNode*>(n)) {
        // An absent sequence raises an exception before the call.
        return range->getTypeInfo() == stringTypeInfo && parse_has_string_result(range->get(0), true);
    }
    if (auto* qm = dynamic_cast<const QoreQuestionMarkOperatorNode*>(n)) {
        return parse_has_string_result(qm->getExpression(1), allow_local)
            && parse_has_string_result(qm->getExpression(2), allow_local);
    }
    return false;
}

// Only recheck the reason for deferral. Preserve the parse type and keep generic, abstract, restricted and
// excess-argument calls on their original dispatch paths.
static bool parse_can_bind_string_call(const AbstractQoreFunctionVariant* candidate, const QoreTypeInfo* return_type,
        const QoreListNode& args, const QoreParseCallArgs& call, const QoreFunction& func,
        const qore_class_private* class_ctx, const QoreTypeInfo* receiver_type_info) {
    const MethodVariantBase* method = candidate->getMethodVariantBase();
    const UserVariantBase* user = candidate->getUserVariantBase();
    if (!method || !user || method->getAccess() != Public || method->isAbstract()
            || candidate->getFunctionality() || (candidate->getFlags() & QCF_CONDITIONAL_ACCESS)
            || candidate->getSignature()->needsTypeParameterSubstitution()
            || user->getUserSignature()->declaresTypeParameters() || candidate->parseGetReturnTypeInfo() != return_type
            || args.size() > candidate->getSignature()->numParams()) {
        return false;
    }
    arg_value_vec_t present;
    for (size_t i = 0; i < call.args_with_value.size(); ++i) {
        if (call.args_with_value[i] || call.arg_type_info[i] != stringTypeInfo) {
            continue;
        }
        // A bare local in a conditional arm can be absent on a later loop iteration. Only allow that arm
        // when the sole local overload takes either value at this position before any inherited overload.
        bool allow_local = func.numVariants() == 1 && func.first() == candidate
            && candidate->getSignature()->getParamTypeInfo(i) == autoTypeInfo;
        if (!parse_has_string_result(args.retrieveEntry(i), allow_local)) {
            continue;
        }
        if (present.empty()) {
            present = call.args_with_value;
        }
        present[i] = true;
    }
    return !present.empty() && !func.parseOtherVariantMayMatch(candidate, receiver_type_info, nullptr,
        call.arg_type_info, class_ctx, parse_get_parse_options(), &present);
}

int FunctionCallBase::parseFindCallVariant(const QoreProgramLocation* loc, QoreParseContext& parse_context,
        QoreFunction* func, qore_ns_private* ns, QoreParseCallArgs& call_args, bool infer_class_receiver_from_args,
        const char* receiver_inference_call_desc, bool dispatch_on_receiver, int64* out_call_flags) {
    if (out_call_flags) {
        *out_call_flags = QCF_NO_FLAGS;
    }
    int err = 0;
    const QoreParseAnalysis& arg_analysis = call_args.arg_analysis;
    const bool named_args = call_args.named_args;
    name_vec_t& arg_names = call_args.arg_names;
    const type_vec_t& argTypeInfo = call_args.arg_type_info;
    const arg_value_vec_t& args_with_value = call_args.args_with_value;
    parse_context.typeInfo = nullptr;

    if (resolveExplicitTypeArgs(loc) && !err) {
        err = -1;
    }

    //printd(5, "FunctionCallBase::parseArgsVariant() this: %p args: %p '%s' func: %p\n", this, args,
    //    args ? get_full_type_name(args) : "n/a", func);

    // a call of a user function or method in an expression that may not use user code is recorded (qore#9207)
    if (func && parse_context.user_code && parse_context.user_code->empty() && func->parseHasUserVariant()) {
        if (const QoreClass* uqc = func->getClass()) {
            std::string mpath = uqc->getName();
            mpath += "::";
            mpath += func->getName();
            parse_context.recordUserCode("calls user method", mpath.c_str(), "()");
        } else {
            parse_context.recordUserCode("calls user function", func->getName(), "()");
        }
        // the value of a member of an enum is refused (qore_enum_decl_private::parseInitMember()); the code of the
        // function is not initialized for it, as it would be while the members of the enum are initialized
        if (parse_context.enum_ctx) {
            return -1;
        }
    }

    // the arguments of a call of builtin code are converted to the types of its parameters, which can be made of the
    // type arguments of the receiver or of the call (qore#9207); an inferred type argument is made from the types
    // of the arguments and accepts each of them as it is, so that nothing is converted to a hashdecl
    if (parse_context.user_code && parse_context.user_code->empty()) {
        typed_hash_decl_private::parseRecordReceiverUserCode(receiver_type_info, parse_context);
        for (const QoreTypeInfo* type_arg : explicit_type_args) {
            typed_hash_decl_private::parseRecordUserCode(type_arg, parse_context);
        }
    }

    // resolves pending signatures unconditionally
    if (func) {
        func->resolvePendingSignatures(func->getClass() ? nullptr : ns);

        // initialize function or class immediately for possible error messages later (also in case of constant
        // expressions for immediate evaluation)
        //
        // While folding a constant value (qore_parse_in_constant_init()), do NOT eagerly parse-initialize the
        // callee's BODY here: type-checking this call needs only the callee's signature (return type), already
        // resolved above by resolvePendingSignatures().  Parse-initializing the body during constant folding
        // would force value-initialization of every constant the body references - including on code paths not
        // executed to build this constant - which manufactures spurious, commit-order (file-glob) dependent
        // "recursive constant reference" cycles.  The body is parse-initialized in the normal function/class
        // parse-init phase (qore_ns_private::parseInit), which runs before constant values are evaluated at
        // parseCommitRuntimeInit, so deferral is safe.
        const bool defer_body = qore_parse_in_constant_init();
        const QoreClass* qc = func->getClass();
        if (qc) {
            if (qore_class_private::get(*const_cast<QoreClass*>(qc))->parseInitPartial() && !err) {
                err = -1;
            }
            if (!defer_body) {
                // parse time: the parse lock of the Program of the class is held
                qore_ns_private* clsns = qore_class_private::get(*qc)->getDeclaringNamespace();
                NamespaceParseContextHelper nspch(clsns);
                QoreParseClassHelper qpch(const_cast<QoreClass*>(qc));
                if (func->parseInit(clsns) && !err) {
                    err = -1;
                }
            }
        } else if (!defer_body) {
            func->parseInit(ns);
        }

        const qore_class_private* class_ctx = qc ? parse_get_class_priv() : nullptr;
        if (class_ctx && !qore_class_private::parseCheckPrivateClassAccess(*qc, class_ctx)) {
            class_ctx = nullptr;
        }

        if (!receiver_type_info && qc && qc->hasTypeParameters()) {
            bool constructor_call = !strcmp(func->getName(), "constructor");
            const QoreTypeInfo* inferred_receiver = func->parseInferClassReceiverTypeInfo(loc, argTypeInfo,
                named_args ? &arg_names : nullptr, class_ctx, err, parse_context.expected_type_info,
                constructor_call || infer_class_receiver_from_args,
                has_explicit_type_args ? &explicit_type_args : nullptr,
                receiver_inference_call_desc
                    ? receiver_inference_call_desc
                    : (constructor_call ? "constructor call" : "generic class call"));
            if (inferred_receiver) {
                receiver_type_info = inferred_receiver;
            }
        }

        // find variant: the private variants that a class that sandboxed code declared may select in the variant
        // search of this call only, which the call set before its arguments were parsed (qore#6843)
        QoreSandboxSuperCallHelper super_call(qore_class_private::getSandboxSuperCallPending(this));
        QoreNamedArgBinding named_binding;
        type_param_instantiation.clear();
        // the return type of a call whose variant is resolved at run time only because another variant could match
        const QoreTypeInfo* deferred_rt = nullptr;
        const AbstractQoreFunctionVariant* candidate = nullptr;
        // Read compatibility rule (qore#10455): when an argument is a hash<auto>/list<auto> local (or c ? h1 : h2 of
        // two such locals) and no variant accepts the declared argument types, retry with the effective inferred types
        // while keeping parsed_arg_type_info as the declared types and checking other possible variants against the
        // declared types so the runtime checks and dispatches the actual value.
        bool used_narrowed_compat = false;
        type_vec_t compat_arg_types;
        if (args && args->size() == argTypeInfo.size()) {
            bool has_inferred = false;
            for (size_t i = 0, e = args->size(); i < e; ++i) {
                const QoreTypeInfo* inferred = qore_get_read_inferred_type(args->retrieveEntry(i));
                if (inferred && inferred != argTypeInfo[i]) {
                    if (!has_inferred) {
                        compat_arg_types = argTypeInfo;
                        has_inferred = true;
                    }
                    compat_arg_types[i] = inferred;
                }
            }
            if (has_inferred) {
                if (named_args) {
                    if (!func->parseHasNamedVariantMatch(argTypeInfo, arg_names, class_ctx, receiver_type_info,
                            has_explicit_type_args ? &explicit_type_args : nullptr)
                        && func->parseHasNamedVariantMatch(compat_arg_types, arg_names, class_ctx, receiver_type_info,
                            has_explicit_type_args ? &explicit_type_args : nullptr)) {
                        used_narrowed_compat = true;
                    }
                } else {
                    bool declared_runtime_possible = false;
                    const AbstractQoreFunctionVariant* declared_v = func->parseFindVariantNoDiagnostics(argTypeInfo,
                        class_ctx, receiver_type_info, nullptr,
                        has_explicit_type_args ? &explicit_type_args : nullptr, &declared_runtime_possible);
                    if (!declared_v && !declared_runtime_possible) {
                        bool compat_runtime_possible = false;
                        const AbstractQoreFunctionVariant* compat_v = func->parseFindVariantNoDiagnostics(
                            compat_arg_types, class_ctx, receiver_type_info, nullptr,
                            has_explicit_type_args ? &explicit_type_args : nullptr, &compat_runtime_possible);
                        if (compat_v || compat_runtime_possible) {
                            used_narrowed_compat = true;
                        }
                    }
                }
            }
        }
        if (used_narrowed_compat) {
            ParseNarrowedTypeScope::note();
            variant = named_args
                ? func->parseFindVariantNamed(loc, compat_arg_types, arg_names, class_ctx, err, named_binding,
                    receiver_type_info, &type_param_instantiation,
                    has_explicit_type_args ? &explicit_type_args : nullptr, &args_with_value, &deferred_rt,
                    allow_runtime_arg_names, &argTypeInfo)
                : func->parseFindVariant(loc, compat_arg_types, class_ctx, err, receiver_type_info,
                    &type_param_instantiation, has_explicit_type_args ? &explicit_type_args : nullptr,
                    &args_with_value, &deferred_rt, false, &candidate);
            // For positional calls resolved via inferred types, defer to runtime if another accessible variant could
            // match a runtime value of the declared argument types (e.g. f(hash<HD>)/f(hash<HD2>))
            if (!named_args && variant) {
                const QoreTypeInfo* union_rt = qore_substitute_type_params_if_needed(
                    variant->parseGetReturnTypeInfo(), receiver_type_info, &type_param_instantiation);
                if (qore_type_contains_type_parameter(union_rt)) {
                    union_rt = nullptr;
                }
                if (func->parseOtherVariantMayMatch(variant, receiver_type_info, &type_param_instantiation,
                        argTypeInfo, class_ctx, parse_get_parse_options(), &args_with_value, nullptr, &union_rt)) {
                    deferred_rt = union_rt;
                    variant = nullptr;
                    type_param_instantiation.clear();
                }
            }
        } else {
            variant = named_args
                ? func->parseFindVariantNamed(loc, argTypeInfo, arg_names, class_ctx, err, named_binding,
                    receiver_type_info, &type_param_instantiation,
                    has_explicit_type_args ? &explicit_type_args : nullptr, &args_with_value, &deferred_rt,
                    allow_runtime_arg_names)
                : func->parseFindVariant(loc, argTypeInfo, class_ctx, err, receiver_type_info,
                    &type_param_instantiation, has_explicit_type_args ? &explicit_type_args : nullptr,
                    &args_with_value, &deferred_rt, false, &candidate);
        }

        if (named_args) {
            // a call whose variant is resolved at run time keeps the binding of its arguments (see
            // QoreFunction::parseFindVariantNamed())
            // qore#5990: a named call of a method that a child class can override or overload is resolved at run
            // time on the class of the object, as the call with positional arguments that it spells out
            // (AbstractMethodCallNode::execNamed()); the variant of the receiver's static type that the names select
            // gives the call its checks and its return type, which the variants of a child class that a call of it can
            // select must be accepted by (#5838); the checks of the variant below are made, and the call is made
            // resolved at run time after them (see virtual_named_names)
            if (!named_binding.runtime_names && virtual_named_dispatch && allow_runtime_arg_names
                    && (dispatch_on_receiver
                        || named_call_may_call_override(func, variant ? variant : named_binding.variant))) {
                named_bound_variant = variant ? variant : named_binding.variant;
                named_bound_deferred = !variant;
                virtual_named_names = std::move(arg_names);
            } else if (named_binding.runtime_names) {
                // the variant is resolved at run time by binding the arguments by name to each candidate variant
                // (see QoreFunction::runtimeFindVariant()): the arguments are kept in source order with their names;
                // the return type is that of the variants that the names can be bound to (deferred_rt)
                assert(allow_runtime_arg_names);
                assert(!variant);
                runtime_arg_names = qore_intern_call_arg_names(std::move(arg_names));
                type_param_instantiation.clear();
            } else if (!variant && !named_binding.variant) {
                if (!err) {
                    qore_program_private::makeParseException(parse_context.pgm, *loc, "NAMED-CALL-NOT-SUPPORTED",
                        new QoreStringNode(allow_runtime_arg_names
                            ? "this named call to an overloaded target is ambiguous: its arguments, whose types are "
                                "known, match more than one variant equally well; give the arguments types that only "
                                "one of the variants accepts, or use positional arguments"
                            : "named arguments require a parse-time-resolved signature in this version; "
                                "this call to an overloaded target is ambiguous or depends on runtime argument types, "
                                "so use positional arguments or give the arguments explicit types"));
                    err = -1;
                }
            } else if (args) {
                qore_list_private::setNeedsEval(*args);
                qore_list_private::get(args)->setCallArgEvalMap(std::move(named_binding.source_to_param),
                    named_binding.result_size);
            }
        }

        /*
        printd(5, "FunctionCallBase::parseArgsVariant() this: %p (%s::)%s ign: %d func: %p variant: %p rt: %s\n",
            this, func->className() ? func->className() : "", func->getName(),
            parse_context.pflag & PF_RETURN_VALUE_IGNORED, func, variant,
            QoreTypeInfo::getName(func->parseGetUniqueReturnTypeInfo()));
        */

        int64 call_flags = QCF_NO_FLAGS;
        if (variant) {
            printd(5, "FunctionCallBase::parseArgsVariant() this: %p (%s::)%s variant: %p f: %lld (%lld) (%lld) " \
                "rt: %s\n", this, func->className() ? func->className() : "", func->getName(), variant,
                variant->getFunctionality(), variant->getFlags(), variant->getFlags() & QCF_RET_VALUE_ONLY,
                QoreTypeInfo::getName(variant->parseGetReturnTypeInfo()));
            if (qc) {
                assert(dynamic_cast<const MethodVariantBase*>(variant));
                const MethodVariantBase* mv = reinterpret_cast<const MethodVariantBase*>(variant);
                if (mv->isAbstract()) {
                    //printd(5, "FunctionCallBase::parseArgsVariant() found abstract %s::%s\n", qc->getName(),
                    //    func->getName());
                    if (mv->getFlags() & QCF_DEPRECATED) {
                        // the message of the deprecated("...") modifier of the variant (qore#96)
                        const UserVariantBase* uvb = mv->getUserVariantBase();
                        warn_deprecated(loc, func, uvb ? uvb->getDeprecationMessage() : nullptr);
                    }
                    // issue #3387: set return type before clearing variant
                    parse_context.typeInfo = qore_substitute_type_params_if_needed(mv->parseGetReturnTypeInfo(),
                        receiver_type_info, &type_param_instantiation);
                    variant = nullptr;
                    func = nullptr;
                    parseCommitVirtualNamedCall();
                    return err;
                } else if (mv->isPrivate() && !qore_class_private::parseCheckPrivateClassAccess(*qc)) {
                    parse_error(*loc, "illegal call to private method variant %s::%s(%s)",
                        qore_class_private::get(*qc)->memberDiagnosticName(),
                        func->getName(), variant->getSignature()->getSignatureText());
                    if (!err) {
                        err = -1;
                    }
                }
            }
            if (variant) {
                int64 dflags = variant->getFunctionality();
                //printd(5, "FunctionCallBase::parseArgsVariant() this: %p (%s::)%s variant: %p dflags: " QLLD
                //    " fdflags: " QLLD "\n", this, func->className() ? func->className() : "", func->getName(),
                //    variant, dflags, func->parseGetUniqueFunctionality());
                if (dflags) {
                    if (QoreParseOptions denied = qore_program_private::parseDeniedDomains(parse_context.pgm, dflags,
                            variant->isUser() ? variant->getUserVariantBase()->getDeclaredDomain() : QDOM_DEFAULT,
                            qore_variant_uncontrolled_api_implied_domain(variant))) {
                        invalid_access(loc, func, denied, variant->isUser(), dflags);
                        if (!err) {
                            err = -1;
                        }
                    }
                }
                int64 flags = variant->getFlags();
                check_flags(loc, func, flags, parse_context.pflag, variant);
                call_flags = flags;
                // a local variable that cannot have been assigned gives NOTHING to its parameter (qore#5937): only
                // checked for a call of a function written in Qore that can resolve to this variant only, as another
                // variant (an overload with fewer parameters, varargs, a builtin's) or a method of a subclass can
                // take NOTHING at run time; named arguments are bound to parameters in another order
                if (args && !named_args && !qc && variant->isUser() && func->hasSingleCallVariant()
                        && qore_parse_check_unassigned_args(parse_context.pgm, loc, *args, *variant->getSignature())
                        && !err) {
                    err = -1;
                }
            }
        } else {
            //printd(5, "FunctionCallBase::parseArgsVariant() this: %p func: %p f: %lld (%lld) c: %lld (%lld)\n",
            //    this, func, func->parseGetUniqueFunctionality(),
            //    func->parseGetUniqueFunctionality() & parse_get_parse_options(), func->parseGetUniqueFlags(),
            //    func->parseGetUniqueFlags() & QCF_RET_VALUE_ONLY);

            int64 dflags = func->parseGetUniqueFunctionality();
            if (dflags) {
                if (QoreParseOptions denied = qore_program_private::parseDeniedDomains(parse_context.pgm, dflags,
                        func->parseGetUniqueDeclaredDomain(), func->parseGetUniqueImpliedDomain())) {
                    invalid_access(loc, func, denied, !func->hasBuiltin(), dflags);
                    if (!err) {
                        err = -1;
                    }
                }
            }
            call_flags = func->parseGetUniqueCallFlags(class_ctx);
            check_flags(loc, func, call_flags, parse_context.pflag, nullptr, class_ctx);
        }

        // a call resolved at run time has a type that does not name the callee's type parameters (qore#5896,
        // qore#6151)
        parse_context.typeInfo = qore_substitute_type_params_if_needed(
            variant ? variant->parseGetReturnTypeInfo()
                : (deferred_rt ? deferred_rt : func->parseRuntimeCallReturnType(class_ctx, receiver_type_info,
                    has_explicit_type_args ? &explicit_type_args : nullptr)),
            receiver_type_info, &type_param_instantiation);
        // a named call of a method that a class can override is resolved at run time, after the checks of its variant
        // and with its type (qore#5990)
        bool had_variant = variant != nullptr;
        if (parseCommitVirtualNamedCall() || dispatch_on_receiver) {
            variant = nullptr;
            if (dispatch_on_receiver) {
                call_flags = QCF_NO_FLAGS;
            } else if (had_variant) {
                call_flags = func->parseGetUniqueCallFlags(class_ctx);
            }
        }
        // A stronger proof of presence is only for binding. Apply it after the usual diagnostics and return
        // type inference, without changing named calls or calls dispatched on the receiver (qore#9765).
        if (candidate && !err && !dispatch_on_receiver && args && !has_explicit_type_args
                && !(parse_context.pflag & PF_CONST_METHOD)
                && parse_can_bind_string_call(candidate, parse_context.typeInfo, *args, call_args, *func,
                    class_ctx, receiver_type_info)) {
            variant = candidate;
        }
        variant_may_change = variant && (used_narrowed_compat
            || qore_call_args_may_change_variant(func, parse_args, args));
#ifdef DEBUG
        if (variant_may_change) {
            func->dbg_variant_may_change = true;
        }
#endif
        if (out_call_flags) {
            *out_call_flags = call_flags;
        }

        if (dispatch_on_receiver) {
            // The other method family can have a different result type or generic arguments.
            type_param_instantiation.clear();
            parse_context.typeInfo = nullptr;
        }

        //printd(5, "FunctionCallBase::parseArgsVariant() this: %p func: %s variant: %p pflag: %d pe: %d\n", this,
        //    func ? func->getName() : "n/a", variant, pflag, func ? func->empty() : -1);
    } else {
        parse_context.typeInfo = nullptr;
        // a call of a member's code binds its names at run time to the parameters of the code that the member holds
        // (qore#6361)
        if (named_args && runtime_named_member_call) {
            runtime_arg_names = qore_intern_call_arg_names(std::move(arg_names));
            type_param_instantiation.clear();
        } else if (named_args && !err) {
            // named arguments are bound to parameters with the signature resolved at parse time; without one, they
            // would be passed positionally
            qore_program_private::makeParseException(parse_context.pgm, *loc, "NAMED-CALL-NOT-SUPPORTED",
                new QoreStringNode("named arguments require a parse-time-resolved signature; the target of this "
                    "call is only resolved at runtime (for example, a method call through a receiver without a "
                    "declared class type), so use positional arguments or declare the type of the receiver"));
            err = -1;
        }
    }

    //printd(5, "FunctionCallBase::parseArgsVariant() this: %p func: %s variant: %p args: %p (%zd)\n", this,
    //    func ? func->getName() : "n/a", variant, args, args ? args->size() : 0);
    parse_context.analysis.clear();
    if (parse_context.typeInfo) {
        parse_context.analysis.setFlag(QoreParseAnalysis::KnownTypeInfo);
        parse_context.analysis.known_type = parse_context.typeInfo;
        if (arg_analysis.hasFlag(QoreParseAnalysis::NeverNothing)
            && QoreTypeInfo::parseReturns(parse_context.typeInfo, NT_NOTHING) == QTI_NOT_EQUAL) {
            parse_context.analysis.setFlag(QoreParseAnalysis::NeverNothing);
        }
    }
    if (arg_analysis.hasFlag(QoreParseAnalysis::DefinitelyAssigned)) {
        parse_context.analysis.setFlag(QoreParseAnalysis::DefinitelyAssigned);
    }
    return err;
}

template <bool Lexical>
QORE_INTERN_NOINLINE QoreValue AbstractMethodCallNode::execByName(LexicalSemanticPolicy policy, QoreObject* o,
        const char* c_str, const qore_class_private* ctx, RuntimeConfig& rc, ExceptionSink* xsink) const {
    // the location of this call is the location of the call stack frame of the called code
    QoreRcCallSiteHelper call_site(rc, loc);
    return execByNameImpl<Lexical>(policy, o, c_str, ctx, rc, xsink);
}

QoreValue SelfFunctionCallNode::evalImpl(bool& needs_deref, ExceptionSink* xsink) const {
    RuntimeConfig& rc = rc_get_current_ref();
    return evalImpl(rc, needs_deref, xsink);
}

template <bool Lexical>
QORE_INTERN_ALWAYS_INLINE QoreValue SelfFunctionCallNode::evalCommon(LexicalSemanticPolicy policy, RuntimeConfig& rc, bool& needs_deref, ExceptionSink* xsink) const {
    QoreObject* self = rc.getObject() ? rc.getObject() : runtime_get_stack_object();
    if (!self) [[unlikely]] {
        xsink->raiseException("OBJECT-ERROR", "cannot call method '%s()' when not in an object context", getName());
        return QoreValue();
    }

    const qore_class_private* runtime_cls = rc.getClass() ? rc.getClass() : runtime_get_class();

    if (is_copy) {
        // the location of this call is the location of the call stack frame of the called code
        QoreRcCallSiteHelper call_site(rc, loc);
        if constexpr (Lexical) return qore_class_private::get(*self->getClass())->execCopy(policy, self, xsink);
        else return self->getClass()->execCopy(self, xsink);
    }

    if (ns.size() == 1) {
        // An unqualified call is virtual, exactly like a call through self: the object's class resolves the
        // method by name, and the most-derived class with a variant accepting the arguments wins, so an override
        // with compatible but not identical parameter types (e.g. "reference" for "reference<string>") is
        // reached, while an inherited variant that no override accepts is still found through the inheritance
        // list.  Binding to the parse-time variant instead silently skipped such overrides.
        // must have a class context here
        assert(class_ctx || runtime_cls);
        // exec() sets the call site; a call of an abstract method has no parse-time class (see parseInitCall()), so
        // the method is looked up by name (issue #3070)
        return execImpl<Lexical>(policy, self, ns.ostr, class_ctx ? class_ctx : runtime_cls, xsink);
    }

    if (is_abstract) {
        // issue #5933: a qualified call of an abstract method is dispatched by the name of the method (not the
        // qualified name) on the class of the object, which implements it, also for an object of the class of the
        // call (issue #3070)
        return execByName<Lexical>(policy, self, ns.getIdentifier(), class_ctx ? class_ctx : runtime_cls, rc, xsink);
    }

    if (!method) {
        // issue #5933: a qualified call that the AOT runtime dispatches by name
        return evalUnresolvedQualified<Lexical>(policy, self, class_ctx ? class_ctx : runtime_cls, rc, xsink);
    }

    // the location of this call is the location of the call stack frame of the called code
    QoreRcCallSiteHelper call_site(rc, loc);

    // Defense-in-depth runtime check for class-qualified non-static calls (e.g. deferred AOT expressions):
    // self must be an instance of the target class (membership, ignoring private:internal edge visibility; qore#9344)
    const QoreClass* call_class = qc ? qc : method->getClass();
    if (self->getClass() != call_class && !qore_class_private::runtimeCheckSelfClassMembership(*call_class,
            qore_class_private::get(*self->getClass()))) {
        xsink->raiseException("METHOD-CALL-ERROR",
            "cannot call non-static method '%s::%s()' on object of class '%s': '%s' is not a base class of '%s'",
            call_class->getName(), method->getName(), self->getClassName(), call_class->getName(),
            self->getClassName());
        return QoreValue();
    }

    // an override's call of the version of its base class can select the variant that it overrides also if it is
    // private for a class that sandboxed code declared (qore#6843); out of line, as only such a call needs it
    if (sandbox_super_variant) {
        return evalSandboxSuperCall<Lexical>(policy, self, rc, xsink);
    }

    // the explicit type arguments of the call (qore#5818)
    const QoreTypeParamInstantiation* explicit_inst = getExplicitTypeParamInstantiation();

    // a named call resolved at run time by parameter name: an explicit call of the method of a class (Base::m())
    // binds its arguments by name to the variants of the method
    if (runtime_arg_names) {
        // an explicit call of the method of a class (Base::m()) is not dispatched on the class of the object
        return execNamed(policy, self, method, method->getName(), nullptr, rc, xsink);
    }
    if (tmp_args) {
        ReferenceHolder<QoreListNode> args_copy(xsink);
        return qore_method_private::evalTmpArgsWithPolicy<Lexical>(policy, *method, xsink, rc, self, getEvalTmpArgs(args_copy), nullptr,
            nullptr, nullptr, explicit_inst);
    }
    return qore_method_private::evalWithPolicy<Lexical>(policy, *method, xsink, rc, self, args, nullptr, nullptr, nullptr, explicit_inst);
}

template <bool Lexical>
QoreValue SelfFunctionCallNode::evalSandboxSuperCall(LexicalSemanticPolicy policy, QoreObject* self, RuntimeConfig& rc,
        ExceptionSink* xsink) const {
    // only the call of this variant on the object of the override, once (see QoreSandboxSuperCall)
    QoreSandboxSuperCall sc;
    sc.variant = sandbox_super_variant;
    sc.self = self;
    QoreSandboxSuperCallHelper super_call(sc);
    const QoreTypeParamInstantiation* explicit_inst = getExplicitTypeParamInstantiation();
    if (runtime_arg_names) {
        return execNamed(policy, self, method, method->getName(), nullptr, rc, xsink);
    }
    if (tmp_args) {
        ReferenceHolder<QoreListNode> args_copy(xsink);
        return qore_method_private::evalTmpArgsWithPolicy<Lexical>(policy, *method, xsink, rc, self,
            getEvalTmpArgs(args_copy), nullptr, nullptr, nullptr, explicit_inst);
    }
    return qore_method_private::evalWithPolicy<Lexical>(policy, *method, xsink, rc, self, args, nullptr, nullptr,
        nullptr, explicit_inst);
}

QoreValue SelfFunctionCallNode::evalImpl(RuntimeConfig& rc, bool& needs_deref, ExceptionSink* xsink) const {
    return evalCommon<false>({}, rc, needs_deref, xsink);
}

// documented in FunctionCallNode.h; the steps of AbstractQoreNode::eval(bool&), evalCommon<false>(),
// AbstractMethodCallNode::execImpl<false>() and execByNameImpl<false>() for a copy of this node with the arguments
// (tmp_args, not reusable_tmp_args): a change there must be made here too
bool SelfFunctionCallNode::tryEvalTmpArgs(QoreListNode* call_args, QoreValue& rv, ExceptionSink* xsink) const {
    // evalCommon(): only an unqualified call (ns.size() == 1), which goes to execImpl(); not copy() (issue #5917)
    // and not a named call resolved at run time by parameter name
    if (is_copy || ns.size() != 1 || runtime_arg_names || !strcmp(ns.ostr, "copy")) {
        return false;
    }
    // as AbstractQoreNode::eval()
    if (qore_eval_check_stack(*this, xsink)) {
        rv = QoreValue();
        return true;
    }
    RuntimeConfig& rc = rc_get_current_ref();
    QoreObject* self = rc.getObject() ? rc.getObject() : runtime_get_stack_object();
    if (!self) [[unlikely]] {
        // the copy of the node raises the error (evalCommon())
        return false;
    }
    const qore_class_private* ctx = class_ctx ? class_ctx : (rc.getClass() ? rc.getClass() : runtime_get_class());
    assert(ctx);
    // execImpl(): the location of this call is the location of the call stack frame of the called code
    QoreRcCallSiteHelper call_site(rc, loc);
    const QoreTypeParamInstantiation* explicit_inst = getExplicitTypeParamInstantiation();
    const QoreMethod* call_method = method;
    if (qc && method && (self->getClass() == qc || self->getClass() == method->getClass() || method->isStatic()
            || (call_method = get_same_class_copy_method(self, qc, method)))) {
        if (!self->isValid()) {
            raise_method_call_deleted_object(xsink, self, qc, method, variant);
            rv = QoreValue();
            return true;
        }
        rv = qore_eval_resolve_weakref(qore_method_private::evalTmpArgsWithPolicy<false>({}, *call_method, xsink, rc,
            self, call_args, ctx, variant, nullptr, explicit_inst), true, xsink);
        return true;
    }
    // execByNameImpl(): an object that has been deleted raises the error that names the class of the object before
    // the method is looked up (issue #6168)
    if (!self->isValid()) {
        qore_raise_deleted_method_call(xsink, self, ns.ostr, nullptr, nullptr, nullptr);
        rv = QoreValue();
        return true;
    }
    const qore_class_private* priv = qore_class_private::get(*self->getClass());
    // a call that needs a cross-Program dispatch entry, or of a method that is not found (whose error
    // evalMethodWithPolicy() raises), is made by the copy of the node
    if (priv->mayNeedCrossProgramDispatchEntry(self->getProgram())) {
        return false;
    }
    const QoreMethod* w = priv->getMethodForEval(ns.ostr, self->getProgram(), ctx, xsink);
    if (*xsink) {
        rv = QoreValue();
        return true;
    }
    if (!w) {
        return false;
    }
    rv = qore_eval_resolve_weakref(qore_method_private::evalTmpArgsWithPolicy<false>({}, *w, xsink, rc, self,
        call_args, ctx, nullptr, nullptr, explicit_inst), true, xsink);
    return true;
}

QoreValue SelfFunctionCallNode::evalImpl(LexicalSemanticPolicy policy, RuntimeConfig& rc, bool& needs_deref, ExceptionSink* xsink) const {
    return evalCommon<true>(policy, rc, needs_deref, xsink);
}

SelfFunctionCallNode::SelfFunctionCallNode(const QoreProgramLocation* loc, char* n, QoreParseListNode* n_args,
        const QoreMethod* m, const QoreClass* n_qc, const qore_class_private* class_ctx) :
        AbstractMethodCallNode(loc, NT_SELF_CALL, n_args, n_qc, m), ns(n), class_ctx(class_ctx), is_copy(false),
        is_abstract(m && qore_method_private::get(*m)->isAbstract()) {
    // an unqualified call of an abstract method has no parse-time class, as in parseInitCall() (issue #3070), so that
    // the method is looked up by name in the class of the object, with the class context of the call
    if (is_abstract && ns.size() == 1) {
        qc = nullptr;
    }
}

const QoreClass* SelfFunctionCallNode::getRecordedClass() const {
    if (qc) {
        return qc;
    }
    if (class_ctx) {
        return class_ctx->cls;
    }
    return method ? method->getClass() : nullptr;
}

template <bool Lexical>
QoreValue SelfFunctionCallNode::evalUnresolvedQualified(LexicalSemanticPolicy policy, QoreObject* self,
        const qore_class_private* ctx,
        RuntimeConfig& rc, ExceptionSink* xsink) const {
    // the call is non-virtual: it calls the method of the class that it names (qc; see the deferred self calls in
    // QoreAOTRuntime.cpp), or of a class that the named class inherits
    const char* name = ns.getIdentifier();
    // by identity: a class with the same name and signature as a class of the object's hierarchy is another class
    // (qore#7036); a private:internal parent class of the class context is one for the context's code (qore#6859)
    bool priv;
    if (!qc || !qore_class_private::getBoundMethodClass(*self->getClass(), *qc, priv, ctx)) {
        xsink->raiseException("METHOD-DOES-NOT-EXIST", "cannot call %s() on an object of class '%s', which does "
            "not inherit the class of the call", ns.ostr, self->getClassName());
        return QoreValue();
    }
    const qore_class_private* qcp = qore_class_private::get(*qc);
    std::optional<QoreMethodDispatchEntry> dispatch_entry;
    if (qcp->mayNeedCrossProgramDispatchEntry(self->getProgram())) {
        dispatch_entry.emplace(xsink);
    }
    const QoreMethod* m = qcp->getMethodForEval(name, self->getProgram(), ctx, xsink,
        dispatch_entry ? &*dispatch_entry : nullptr);
    if (*xsink) {
        return QoreValue();
    }
    // the explicit type arguments of the call (qore#5818)
    const QoreTypeParamInstantiation* explicit_inst = getExplicitTypeParamInstantiation();
    if (!m) {
        // raises the exception for a method that does not exist, or calls a pseudo-method
        return qcp->evalMethodWithPolicy<Lexical>(policy, self, name, args, ctx, rc, xsink, explicit_inst);
    }
    if (qore_method_private::get(*m)->isAbstract()) {
        // exec() sets the call site
        if (dispatch_entry) {
            dispatch_entry->release();
        }
        return execImpl<Lexical>(policy, self, name, ctx, xsink);
    }
    // the location of this call is the location of the call stack frame of the called code
    QoreRcCallSiteHelper call_site(rc, loc);
    // a named call resolved at run time by parameter name binds its arguments by name to the variants of the method
    if (runtime_arg_names) {
        return execNamed(policy, self, m, name, nullptr, rc, xsink);
    }
    if (tmp_args) {
        ReferenceHolder<QoreListNode> args_copy(xsink);
        return qore_method_private::evalTmpArgsWithPolicy<Lexical>(policy, *m, xsink, rc, self, getEvalTmpArgs(args_copy), nullptr, nullptr,
            nullptr, explicit_inst);
    }
    return qore_method_private::evalWithPolicy<Lexical>(policy, *m, xsink, rc, self, args, nullptr, nullptr, nullptr, explicit_inst);
}

bool SelfFunctionCallNode::backgroundCallIsStatic(const QoreObject* obj) const {
    if (method) {
        return method->isStatic();
    }
    if (is_copy) {
        return false;
    }
    // an unqualified call is resolved on the class of the object, a qualified one on the class that it names
    const QoreClass* c = (ns.size() == 1 && obj) ? obj->getClass() : qc;
    if (!c && obj) {
        c = obj->getClass();
    }
    if (!c) {
        return false;
    }
    ClassAccess access;
    const char* name = ns.getIdentifier();
    return !c->findMethod(name, access) && c->findStaticMethod(name, access);
}

QoreDeferredMethodBindContext::QoreDeferredMethodBindContext(const QoreParseContext& parse_context)
        : cls(parse_get_class_priv()), ns(parse_get_ns()), pgm(parse_context.pgm), oflag(parse_context.oflag),
        expected_type_info(parse_context.expected_type_info), pflag(parse_context.pflag),
        pwo(qore_program_private::getParseWarnOptions(parse_context.pgm)) {
}

QoreDeferredMethodBindScope::QoreDeferredMethodBindScope(const QoreDeferredMethodBindContext& ctx)
        : parse_context(ctx.pgm) {
    parse_context.oflag = ctx.oflag;
    parse_context.pflag = ctx.pflag;
    parse_context.expected_type_info = ctx.expected_type_info;
    thread_set_class_and_ns(ctx.cls, ctx.ns, old_cls, old_ns);
    // the warnings and parse options of the statement of the call (issue #6207); the class and namespace context are
    // restored if the helper cannot be made, as the destructor does not run then
    try {
        pwh.reset(new ParseWarnHelper(ctx.pwo));
    } catch (...) {
        thread_set_class_and_ns(old_cls, old_ns);
        throw;
    }
}

QoreDeferredMethodBindScope::~QoreDeferredMethodBindScope() {
    pwh.reset();
    thread_set_class_and_ns(old_cls, old_ns);
}

//! returns the class in which a call in the code of the class \a class_ctx finds its method: the class of the code
//! for an unqualified call, the class \a qc that it names otherwise
static const qore_class_private* self_call_lookup_class(const qore_class_private* class_ctx, const QoreClass* qc,
        bool single_name) {
    return single_name ? class_ctx : (qc ? qore_class_private::get(*qc) : nullptr);
}

int SelfFunctionCallNode::parseInitCall(QoreValue& val, QoreParseContext& parse_context) {
    assert(!parse_context.typeInfo);
    if (qore_parse_check_self_method_use(loc, parse_context, "call", getName())) {
        return -1;
    }
    // a call of a method of the object needs an object (qore#8987)
    QoreParseObjectUseRecorder::parseUse();
    // issue #5769: the receiver of an implicit call to a method of a generic base class
    if (!receiver_type_info) {
        receiver_type_info = implicit_self_call_receiver(method, class_ctx);
    }
    // the arguments are bound by name at run time when the variants that could be selected name their parameters
    // differently (see AbstractMethodCallNode::execNamed())
    allow_runtime_arg_names = true;
    // an unqualified call of a normal method of the object is resolved on the class of the object, as a call with
    // positional arguments; a call of a static method is resolved on the class of the call (qore#5990)
    if (ns.size() == 1 && !is_copy && method && !method->isStatic()) {
        virtual_named_dispatch = true;
    }
    // a method of a parent class found for a class whose abstract methods, once resolved, can give it a method of the
    // name: the call is bound once they are resolved, so that it calls the method that it calls at run time
    // (qore#7411); its type is not known before
    if (method && !is_copy && !method->isStatic()) {
        const qore_class_private* lookup_cls = self_call_lookup_class(class_ctx, qc, ns.size() == 1);
        if (lookup_cls && !qore_class_private::get(*method->getClass())->sameClass(*lookup_cls)
                && !qore_class_private::parseCalledAsOwnMethod(*method, class_ctx)
                && lookup_cls->parseAbstractMethodPending(ns.getIdentifier())) {
            QoreParseCallArgs call_args;
            int err = parseInitCallArgs(parse_context, call_args);
            // the type of the call until it is bound: that of the variants that its arguments can select, if they
            // have one
            parse_context.typeInfo = call_args.named_args ? nullptr
                : lookup_cls->parseAbstractMethodPendingReturnType(ns.getIdentifier(), call_args.arg_type_info,
                    class_ctx);
            QoreDeferredMethodBindContext ctx(parse_context);
            qore_root_ns_private::get(*getRootNS())->parseDeferMethodBind(this,
                [this, ctx, call_args = std::move(call_args)]() mutable -> int {
                    QoreDeferredMethodBindScope scope(ctx);
                    return parseDeferredMethodBind(scope.parse_context, call_args);
                });
            return err;
        }
    }
    // issue #3637: qc might be non-null while method is null in case of calls to implicit copy() methods, for example
    int err = parseArgs(parse_context, method ? qore_method_private::get(*method)->getFunction() : nullptr, nullptr);
    return parseInitCallResolved(parse_context, err);
}

int SelfFunctionCallNode::parseDeferredMethodBind(QoreParseContext& parse_context, QoreParseCallArgs& call_args) {
    const qore_class_private* lookup_cls = self_call_lookup_class(class_ctx, qc, ns.size() == 1);
    assert(lookup_cls);
    // the method that the call calls now that the abstract methods are resolved, found as when the call was parsed
    const QoreMethod* m;
    if (ns.size() == 1) {
        m = qore_class_private::parseFindSelfMethod(const_cast<QoreClass*>(lookup_cls->cls), ns.ostr);
    } else {
        const qore_class_private* access_ctx = class_ctx
            && qore_class_private::parseCheckPrivateClassAccess(*qc, class_ctx) ? class_ctx : nullptr;
        m = const_cast<qore_class_private*>(lookup_cls)->parseFindAnyMethodStaticFirst(ns.getIdentifier(),
            access_ctx);
    }
    // the call keeps the method found when it was parsed if the lookup finds no other normal method
    if (m && !m->isStatic()) {
        method = m;
    }
    int err = parseArgsFindVariant(parse_context, qore_method_private::get(*method)->getFunction(), nullptr,
        call_args);
    return parseInitCallResolved(parse_context, err);
}

int SelfFunctionCallNode::parseInitCallResolved(QoreParseContext& parse_context, int err) {
    if (parse_context.pflag & PF_CONST_METHOD) {
        if (is_copy) {
            parseException(*loc, "READONLY-RECEIVER-ERROR", "cannot call non-const copy() on read-only receiver");
            if (!err) {
                err = -1;
            }
        } else if ((getParseCheckVariant() || method)
            && parseCheckReadonlyReceiver(loc, getName(),
                method ? qore_method_private::get(*method)->getFunction() : nullptr)
            && !err) {
            err = -1;
        }
    }
    // issue #2380 make sure to set the method correctly if resolved from a hierarchy
    if (variant) {
        method = qore_method_private::resolveVariantMethod(*method, variant);
    }
    if (method) {
        printd(5, "SelfFunctionCallNode::parseInitCall() this: %p resolved '%s' to %p (abstract: %d)\n", this,
            method->getName(), method, qore_method_private::get(*method)->isAbstract());
        // issue #3070: make sure that abstract method calls are resolved at runtime; also a call of a method that has
        // concrete variants beside abstract variants that the class of the method does not implement, unless the call
        // was resolved to a concrete variant at parse time: another parent class of the class of the object can
        // implement the abstract variants (issue #6161)
        if (qore_method_private::get(*method)->isAbstract()
            || (!variant && qore_class_private::get(*method->getClass())->hasUnimplementedAbstractVariants(
                method->getName()))) {
            assert(!variant);
            is_abstract = true;
            // the class of the object implements the method, also when it inherits the implementation from another
            // parent class than the one that declares the method, so an unqualified call has no parse-time class:
            // AbstractMethodCallNode::exec() then looks the method up by name also for an object of the class of
            // the call, and the call costs nothing more at run time than other virtual self calls
            if (ns.size() == 1) {
                qc = nullptr;
            }
        }
    }
    return err;
}

// called at parse time
int SelfFunctionCallNode::parseInitImpl(QoreValue& val, QoreParseContext& parse_context) {
    assert(!parse_context.typeInfo);
    if (!parse_context.oflag) {
        parse_error(*loc, "cannot call method '%s' outside of class code", getName());
        return -1;
    }

    class_ctx = qore_class_private::get(*QoreTypeInfo::getUniqueReturnClass(parse_context.oflag->getTypeInfo()));

    int err = 0;

    if (!method) {
        printd(5, "SelfFunctionCallNode::parseInitImpl() this: %p resolving base class call '%s'\n", this, ns.ostr);

        // copy method calls will be recognized by name = 0
        if (ns.size() == 1) {
            if (!strcmp(ns.ostr, "copy")) {
                printd(5, "SelfFunctionCallNode::parseInitImpl() this: %p resolved to copy constructor\n", this);
                is_copy = true;
                size_t num_args = args ? args->size() : (parse_args ? parse_args->size() : 0);
                if (num_args) {
                    parse_error(*loc, "no arguments may be passed to copy methods (%lu argument%s given in " \
                        "call to %s::copy())", num_args, num_args == 1 ? "" : "s", class_ctx->name.c_str());
                    err = -1;
                }
            } else {
                assert(!qc || qore_class_private::get(*qc) == class_ctx);
                // raises a parse exception if it fails
                method = const_cast<qore_class_private*>(class_ctx)->parseResolveSelfMethod(loc, ns.ostr, class_ctx);
                if (!method) {
                    // parse exception raised already
                    return -1;
                }
            }
        } else {
            assert(!qc);
            // possible only if old-style is in effect
            qc = qore_root_ns_private::parseFindScopedClassWithMethod(loc, ns, true);
            // parse exception raised if !qc
            if (!qc) {
                // parse exception raised already
                return -1;
            }
            // target class must be the calling class or an accessible base class of it (qore#9344)
            if (!qore_class_private::parseCheckSelfClassAccess(*qc, class_ctx)) {
                parse_error(*loc, "'%s' is not a base class of '%s'", qc->getName(), class_ctx->name.c_str());
                return -1;
            }
            // raises a parse exception if it fails
            method = const_cast<qore_class_private*>(
                qore_class_private::get(*qc))->parseResolveSelfMethod(loc, ns.getIdentifier(), class_ctx
            );
            if (!method) {
                // parse exception raised already
                return -1;
            }
        }
    }

    // a class that sandboxed code declared cannot call the private methods of a class that trusted code declared,
    // except the version of a base class of a method that it overrides (qore#6843)
    if (method && qore_class_private::parseCheckSandboxMethodAccess(loc, method, class_ctx, true)) {
        return -1;
    }

    // by here, if there are no errors, the class has been initialized; an override's call of the version of a base
    // class can select the variant that it overrides also if it is private, in the variant search of this call only
    // (qore#6843)
    sandbox_super_variant = method ? qore_class_private::parseGetSandboxSuperVariant(method, class_ctx) : nullptr;
    QoreSandboxSuperCall sc;
    sc.variant = sandbox_super_variant;
    QoreSandboxSuperCallParseHelper super_call(static_cast<FunctionCallBase*>(this), sc);
    if (parseInitCall(val, parse_context) && !err) {
        err = -1;
    }
    return err;
}

int SelfFunctionCallNode::getAsString(QoreString& str, int foff, ExceptionSink* xsink) const {
    str.sprintf("in-object method call (%p) to %s::%s()", this, method->getClass()->getName(), method->getName());
    return 0;
}

// if del is true, then the returned QoreString*  should be deleted, if false, then it must not be
QoreString* SelfFunctionCallNode::getAsString(bool& del, int foff, ExceptionSink* xsink) const {
    del = true;
    QoreString* rv = new QoreString;
    getAsString(*rv, foff, xsink);
    return rv;
}

AbstractQoreNode* SelfFunctionCallNode::makeReferenceNodeAndDeref() {
    AbstractQoreNode* rv;
    if (ns.size() == 1)
        rv = new ParseSelfMethodReferenceNode(loc, ns.takeName());
    else
        rv = new ParseScopedSelfMethodReferenceNode(loc, ns.copy());
    deref();
    return rv;
}

SetSelfFunctionCallNode::SetSelfFunctionCallNode(const SelfFunctionCallNode& old, QoreListNode* args)
        : SelfFunctionCallNode(old, args) {
    runtime_get_object_and_class(self, cls);
    self = runtime_get_stack_object();
    assert(self);
    self->ref();
}

SetSelfFunctionCallNode::SetSelfFunctionCallNode(const SetSelfFunctionCallNode& old, QoreListNode* args)
        : SelfFunctionCallNode(old, args), self(old.self), cls(old.cls) {
    // a copy is made before the copied call is evaluated, while it holds its reference to the object: a nested
    // background operator copies its operand instead of evaluating it, and a copy evaluated more than once
    // (reusable_tmp_args) keeps the reference until it is released
    assert(old.deref_self);
    self->ref();
}

QoreValue SetSelfFunctionCallNode::evalImpl(bool& needs_deref, ExceptionSink* xsink) const {
    RuntimeConfig& rc = rc_get_current_ref();
    return evalImpl(rc, needs_deref, xsink);
}

QoreValue SetSelfFunctionCallNode::evalImpl(RuntimeConfig& rc, bool& needs_deref, ExceptionSink* xsink) const {
    RuntimeConfigObjectHelper rc_obj_helper(rc, self, cls);
    ObjectSubstitutionHelper osh(self, cls);
    QoreValue rv = SelfFunctionCallNode::evalImpl(rc, needs_deref, xsink);
    // a copy evaluated more than once keeps the object until it is released (derefImpl())
    if (!reusable_tmp_args) {
        self->deref(xsink);
        deref_self = false;
    }
    return rv;
}

QoreValue SetSelfFunctionCallNode::evalLexical(RuntimeConfig& rc, bool& needs_deref, ExceptionSink* xsink) const {
    RuntimeConfigObjectHelper rc_obj_helper(rc, self, cls);
    ObjectSubstitutionHelper osh(self, cls);
    QoreValue rv = SelfFunctionCallNode::evalLexical(rc, needs_deref, xsink);
    // a copy evaluated more than once keeps the object until it is released (derefImpl())
    if (!reusable_tmp_args) {
        self->deref(xsink);
        deref_self = false;
    }
    return rv;
}

bool SetSelfFunctionCallNode::derefImpl(ExceptionSink* xsink) {
    // a node that was not evaluated, such as the copy of a background call whose thread could not be created, still
    // holds the reference to the object; otherwise the object, and the Program that it belongs to, are never freed
    if (deref_self) {
        deref_self = false;
        self->deref(xsink);
    }
    return SelfFunctionCallNode::derefImpl(xsink);
}

/* get string representation (for %n and %N), foff is for multi-line formatting offset, -1 = no line breaks
   the ExceptionSink is only needed for QoreObject where a method may be executed
   use the QoreNodeAsStringHelper class (defined in QoreStringNode.h) instead of using these functions directly
   returns -1 for exception raised, 0 = OK
*/
int FunctionCallNode::getAsString(QoreString& str, int foff, ExceptionSink* xsink) const {
    str.sprintf("function call to '%s()' (%p)", getName(), this);
    return 0;
}

// if del is true, then the returned QoreString*  should be deleted, if false, then it must not be
QoreString* FunctionCallNode::getAsString(bool& del, int foff, ExceptionSink* xsink) const {
    del = true;
    QoreString* rv = new QoreString;
    getAsString(*rv, foff, xsink);
    return rv;
}

FunctionCallNode* FunctionCallNode::makeRuntimeNamed(FunctionCallNode* call) {
    assert(call->getRuntimeArgNames());
    // the new call is made before it takes over the arguments, so that a failed allocation (std::bad_alloc) leaves
    // the call as it was, owned by the caller (qore#8071)
    FunctionCallNode* rv = new RuntimeNamedFunctionCallNode(*call, nullptr, call->tmp_args);
    // the arguments as parsed (not temporary) are taken over by the new call; this cannot fail
    rv->args = call->takeArgs();
    rv->parse_args = call->takeParseArgs();
    call->deref();
    return rv;
}

QoreValue RuntimeNamedFunctionCallNode::evalImpl(bool& needs_deref, ExceptionSink* xsink) const {
    RuntimeConfig& rc = rc_get_current_ref();
    return evalImpl(rc, needs_deref, xsink);
}

QoreValue RuntimeNamedFunctionCallNode::evalImpl(RuntimeConfig& rc, bool& needs_deref, ExceptionSink* xsink) const {
    // see FunctionCallNode::evalImpl()
    QoreRcCallSiteHelper call_site(rc, loc);
    // see FunctionCallNode::evalImpl() for the call flags
    return evalNamed(fe->getFunction(), getCallProgram(rc), rc, pgm ? QCEF_DEFER_DOMAIN_PO : 0, xsink);
}

QoreListNode* AbstractFunctionCallNode::copyEvalTmpArgs(ReferenceHolder<QoreListNode>& holder) const {
    holder = args->copy();
    // the arguments of a named call bound at parse time keep their parameter positions
    qore_list_private::get(**holder)->copyCallArgEvalMap(*qore_list_private::get(*args));
    return *holder;
}

void qore_release_call_args(QoreListNode* args) {
    if (args) {
        ExceptionSink xsink;
        args->deref(&xsink);
    }
}

FunctionCallNode* FunctionCallNode::copyWithArgs(QoreListNode* n_args) const {
    // the copy is made without the arguments, which it takes over once it exists (this cannot fail): the node's
    // storage is allocated before its constructor runs, so a copy given the arguments that could not be allocated
    // lost them (qore#8071)
    FunctionCallNode* rv;
    try {
        rv = qore_make_function_call(getSemanticPolicy(), *this, static_cast<QoreListNode*>(nullptr));
    } catch (...) {
        qore_release_call_args(n_args);
        throw;
    }
    rv->args = n_args;
    return rv;
}

FunctionCallNode* RuntimeNamedFunctionCallNode::copyWithArgs(QoreListNode* n_args) const {
    // see FunctionCallNode::copyWithArgs()
    RuntimeNamedFunctionCallNode* rv;
    try {
        rv = new RuntimeNamedFunctionCallNode(*this, nullptr);
    } catch (...) {
        qore_release_call_args(n_args);
        throw;
    }
    rv->args = n_args;
    return rv;
}

// a named call resolved at run time by parameter name
QoreValue FunctionCallNode::evalNamed(QoreFunction* func, QoreProgram* call_pgm,
        RuntimeConfig& rc, unsigned call_flags, ExceptionSink* xsink) const {
    assert(!variant);
    if (tmp_args) {
        ReferenceHolder<QoreListNode> args_copy(xsink);
        return func->evalFunctionTmpArgsNamed(getEvalTmpArgs(args_copy), call_pgm, rc, xsink,
            getExplicitTypeParamInstantiation(), call_flags, *runtime_arg_names, getSemanticPolicy());
    }
    // a legacy AST call resolves and calls the variant with its own semantic policy (compiled code has the default)
    return func->evalFunctionNamed(args, call_pgm, rc, xsink, getExplicitTypeParamInstantiation(), call_flags,
        *runtime_arg_names, getSemanticPolicy());
}

// eval(): return value requires a deref(xsink)
QoreValue FunctionCallNode::evalImpl(bool& needs_deref, ExceptionSink* xsink) const {
    RuntimeConfig& rc = rc_get_current_ref();
    return evalImpl(rc, needs_deref, xsink);
}

// Keep the owned copy and its exception cleanup on the reusable background-call path only.
template <bool LexicalInvocation>
QORE_INTERN_NOINLINE QoreValue FunctionCallNode::evalReusableTmpArgs(QoreFunction* func, QoreProgram* call_pgm,
        unsigned call_flags, RuntimeConfig& rc, ExceptionSink* xsink) const {
    assert(tmp_args && reusable_tmp_args && args);
    // the copy keeps the parameter positions of the arguments of a named call bound at parse time
    ReferenceHolder<QoreListNode> args_copy(xsink);
    copyEvalTmpArgs(args_copy);
    if constexpr (LexicalInvocation) {
        return func->evalFunctionTmpArgs(variant, *args_copy, call_pgm, rc, xsink,
            getExplicitTypeParamInstantiation(), call_flags, getSemanticPolicy());
    } else {
        return func->evalFunctionTmpArgs(variant, *args_copy, call_pgm, rc, xsink,
            getExplicitTypeParamInstantiation(), call_flags);
    }
}

template <bool LexicalInvocation>
QORE_INTERN_ALWAYS_INLINE QoreValue FunctionCallNode::evalImplInternal(RuntimeConfig& rc, bool& needs_deref,
        ExceptionSink* xsink) const {
    // the location of this call is the location of the call stack frame of the called code
    QoreRcCallSiteHelper call_site(rc, loc);
    assert(!parse_args || args || tmp_args
        || !"FunctionCallNode::evalImpl(): parse_args set but args is null; "
           "call resolveParseArgs() after AOT deserialization");
    QoreFunction* func = fe->getFunction();
    // Resolve the Program to execute this call in.  When the node carries an
    // explicit program (a genuine cross-Program call, e.g. a runtime callFunction),
    // use it.  Otherwise resolve against the authoritative thread-current Program
    // (::getProgram()); the Program context helpers keep the thread's RuntimeConfig
    // in step with it, so rc.getProgram() names the same Program and is only used
    // when the thread has no current Program.  Note: getProgram() (unqualified) would bind to the
    // FunctionCallNode::getProgram() member accessor (the node's optional explicit
    // program), so the global scope qualifier is required here.
    QoreProgram* call_pgm = pgm ? pgm : ::getProgram();
    if (!call_pgm) {
        call_pgm = rc.getProgram();
    }
    // A deliberate cross-Program call - the node carries an explicit Program (e.g. a runtime
    // QoreProgram::callFunction()) - defers the parse-options switch so the called function's
    // functional-domain (dom=...) check is evaluated against the CALLER's parse options (the
    // cross-Program privilege model).  A normal call (no explicit Program) keeps the default, so the
    // dom check is evaluated against the function's own Program.
    const unsigned call_flags = pgm ? QCEF_DEFER_DOMAIN_PO : 0;
    // a named call resolved at run time by parameter name is a RuntimeNamedFunctionCallNode
    assert(!runtime_arg_names);
    if (tmp_args) {
        if (reusable_tmp_args && args) {
            return evalReusableTmpArgs<LexicalInvocation>(func, call_pgm, call_flags, rc, xsink);
        }
        if constexpr (LexicalInvocation) {
            return func->evalFunctionTmpArgs(variant, args, call_pgm, rc, xsink,
                getExplicitTypeParamInstantiation(), call_flags, getSemanticPolicy());
        } else {
            return func->evalFunctionTmpArgs(variant, args, call_pgm, rc, xsink,
                getExplicitTypeParamInstantiation(), call_flags);
        }
    }
    if constexpr (LexicalInvocation) {
        return func->evalFunction(variant, args, call_pgm, rc, xsink, getExplicitTypeParamInstantiation(),
            call_flags, getSemanticPolicy());
    } else {
        return func->evalFunction(variant, args, call_pgm, rc, xsink, getExplicitTypeParamInstantiation(),
            call_flags);
    }
}

QoreValue FunctionCallNode::evalImpl(RuntimeConfig& rc, bool& needs_deref, ExceptionSink* xsink) const {
    return evalImplInternal<false>(rc, needs_deref, xsink);
}

// documented in FunctionCallNode.h
QoreValue FunctionCallNode::evalWithTmpArgs(QoreListNode* call_args, RuntimeConfig& rc, ExceptionSink* xsink) const {
    // the evaluation of a copy of the node: AbstractQoreNode::eval() of the copy, which checks no stack (a copy's
    // eval_checks_stack is false), and evalImplInternal<false>() with a temporary argument list that is evaluated once
    assert(!runtime_arg_names);
    QoreRcCallSiteHelper call_site(rc, loc);
    QoreFunction* func = fe->getFunction();
    QoreProgram* call_pgm = pgm ? pgm : ::getProgram();
    if (!call_pgm) {
        call_pgm = rc.getProgram();
    }
    const unsigned call_flags = pgm ? QCEF_DEFER_DOMAIN_PO : 0;
    QoreValue rv = func->evalFunctionTmpArgs(variant, call_args, call_pgm, rc, xsink,
        getExplicitTypeParamInstantiation(), call_flags);
    bool needs_deref = true;
    rv = qore_abstract_node_ops::resolveEvalResult(rv, needs_deref, xsink);
    return needs_deref ? rv : rv.refSelf();
}

QoreValue FunctionCallNode::evalLexical(RuntimeConfig& rc, bool& needs_deref, ExceptionSink* xsink) const {
    return evalImplInternal<true>(rc, needs_deref, xsink);
}

QoreValue FunctionCallNode::evalLexical(bool& needs_deref, ExceptionSink* xsink) const {
    return evalImplInternal<true>(rc_get_current_ref(), needs_deref, xsink);
}

int FunctionCallNode::parseInitImpl(QoreValue& val, QoreParseContext& parse_context) {
    assert(!parse_context.typeInfo);
    if (fe) {
        return 0;
    }
    //assert(!func);
    assert(c_str);

    bool abr = parse_check_parse_option(PO_ALLOW_BARE_REFS);
    // in a class, a top-level local variable has global scope (it is in effect a global thread-local variable), so it
    // is only found after the class's own members, constants, static variables and methods, like a global variable
    const bool in_class = parse_context.oflag || parse_get_class_priv();

    // calls the code in a local variable with the function's name; returns false if there is no such variable
    auto call_lvar = [&](bool include_top_level, int& rc) -> bool {
        bool in_closure;
        LocalVar* id = find_local_var(c_str, in_closure, include_top_level);
        if (!id) {
            return false;
        }
        VarRefNode* vrn = new VarRefNode(loc, takeName(), id, in_closure);
        val = qore_make_reference_call(getSemanticPolicy(), loc, vrn, takeParseArgs());
        deref();
        rc = parse_init_value(val, parse_context);
        return true;
    };

    // try to resolve bare reference if allowed
    if (abr) {
        // check for a local variable with the same name
        int rc;
        if (call_lvar(!in_class, rc)) {
            return rc;
        }
    }

    // try to resolve a method call if we are parsing in an object context
    if (parse_context.oflag) {
        const QoreClass* qc = QoreTypeInfo::getUniqueReturnClass(parse_context.oflag->getTypeInfo());

        QoreValue n{};  // value-initialized to NOTHING (bits=0)
        if (abr && !qore_class_private::parseResolveInternalMemberAccess(qc, c_str, parse_context.typeInfo)) {
            n = new SelfVarrefNode(loc, takeName());
        } else {
            bool found;
            n = qore_class_private::parseFindConstantValue(const_cast<QoreClass*>(qc), c_str,
                parse_context.typeInfo, found, qore_class_private::get(*qc), loc);
            if (found) {
                n.ref();
                //printd(5, "FunctionCallNode::parseInitImpl() this: %p n: %p (%d -> %d)\n", this, n,
                //  n->reference_count(), n->reference_count() + 1);
            } else {
                // check for class static var reference
                const QoreClass* oqc = nullptr;
                ClassAccess access;
                QoreVarInfo *vi = qore_class_private::parseFindStaticVar(qc, c_str, oqc, access);
                if (vi) {
                    assert(qc);
                    parse_context.typeInfo = vi->getTypeInfo();
                    n = new StaticClassVarRefNode(loc, c_str, *oqc, *vi);
                }
            }
        }

        if (!n.isNothing()) {
            val = qore_make_reference_call(getSemanticPolicy(), loc, n, takeParseArgs());
            deref();
            return parse_init_value(val, parse_context);
        }

        if (abr) {
            SelfFunctionCallNode* sfcn = nullptr;
            if (!strcmp(c_str, "copy")) {
                size_t num_args = args ? args->size() : (parse_args ? parse_args->size() : 0);
                if (num_args) {
                    parse_error(*loc, "no arguments may be passed to copy methods (%lu argument%s given in "
                        "call to %s::copy())", num_args, num_args == 1 ? "" : "s", qc->getName());
                    return -1;
                }
                // parseInitCall() below does not run SelfFunctionCallNode's
                // parseInitImpl(), which normally recognizes implicit copy.
                // Preserve that identity here so IR/JIT calls with evaluated
                // arguments never dispatch the copy variant as a normal method.
                sfcn = qore_make_function_call<SelfFunctionCallNode>(getSemanticPolicy(), loc, takeName(), nullptr, qc, true);
            } else {
                const QoreMethod* m = qore_class_private::parseFindSelfMethod(const_cast<QoreClass*>(qc), c_str);
                // a class that sandboxed code declared cannot call the private methods of a class that trusted code
                // declared (qore#6843)
                if (m && qore_class_private::parseCheckSandboxMethodAccess(loc, m, qore_class_private::get(*qc),
                        true)) {
                    return -1;
                }
                if (m) {
                    if (!m->isStatic()) {
                        sfcn = qore_make_function_call<SelfFunctionCallNode>(getSemanticPolicy(), loc, takeName(), takeParseArgs(), m, qc,
                            qore_class_private::get(*qc));
                        // the explicit type arguments of the call go to the method call (qore#5818)
                        sfcn->moveExplicitTypeArgsFrom(*this);
                    } else {
                        StaticMethodCallNode* smcn = qore_make_function_call<StaticMethodCallNode>(getSemanticPolicy(), loc, m, takeParseArgs());
                        // the explicit type arguments of the call go to the method call (qore#5818)
                        smcn->moveExplicitTypeArgsFrom(*this);
                        // the receiver of an implicit call to a static method of a generic class is set by
                        // parseInitImpl() (issue #5769, qore#6186)
                        val = smcn;
                        deref();
                        return parse_init_value(val, parse_context);
                    }
                }
            }
            if (sfcn) {
                val = sfcn;
                deref();
                // parse-initialized here, not through ParseNode::parseInit(), so its analysis is recorded here
                // (qore#5977)
                int rc = sfcn->parseInitCall(val, parse_context);
                sfcn->setParseAnalysis(parse_context.analysis);
                return rc;
            }
        }
    } else {
        qore_class_private* class_ctx = parse_get_class_priv();
        // look for a static method
        if (class_ctx) {
            const QoreMethod* m = class_ctx->parseFindStaticMethod(c_str, class_ctx);
            if (m) {
                StaticMethodCallNode* smcn = qore_make_function_call<StaticMethodCallNode>(getSemanticPolicy(), loc, m, takeParseArgs());
                // the explicit type arguments of the call go to the method call (qore#5818)
                smcn->moveExplicitTypeArgsFrom(*this);
                // the receiver of an implicit call to a static method of a generic class is set by
                // parseInitImpl() (issue #5769, qore#6186)
                val = smcn;
                deref();
                return parse_init_value(val, parse_context);
            }
        }
    }

    // now check for a top-level local variable
    if (abr && in_class) {
        int rc;
        if (call_lvar(true, rc)) {
            return rc;
        }
    }

    return parseInitCall(val, parse_context);
}

int FunctionCallNode::parseInitCall(QoreValue& val, QoreParseContext& parse_context) {
    assert(!fe);
    assert(c_str);
    assert(!parse_context.typeInfo);

    bool abr = parse_check_parse_option(PO_ALLOW_BARE_REFS);

    QoreValue n{};  // value-initialized to NOTHING (bits=0)
    std::string deferred_source_function_path = qore_aot_get_deferred_source_symbol_path(loc, c_str,
        QoreAOTSourceSymbolKind::Function);
    const bool defer_source_function = !deferred_source_function_path.empty();

    // try to resolve a global var
    if (!defer_source_function && abr) {
        Var* v = qore_root_ns_private::parseFindGlobalVar(c_str);
        if (v) {
            n = new GlobalVarRefNode(loc, takeName(), v);
        }
    }

    bool found = !n.isNothing();

    // see if a constant can be resolved
    if (!found && !defer_source_function) {
        n = qore_root_ns_private::parseFindConstantValue(loc, c_str, parse_context.typeInfo, found, false);
        if (found) {
            n.ref();
        }
    }

    if (found) {
        val = qore_make_reference_call(getSemanticPolicy(), loc, n, takeParseArgs());
        deref();
        return parse_init_value(val, parse_context);
    }

    // resolves the function
    if (!defer_source_function) {
        fe = qore_root_ns_private::parseFindFunctionEntry(c_str);
        if (fe && parse_check_parse_option(PO_REQUIRE_TYPES)) {
            qore_root_ns_private::parseMaybeWarnAmbiguousFunctionCall(loc, c_str, fe);
        }
    }
    if (!fe && qore_aot_source_parse_active()) {
        if (has_explicit_type_args) {
            parse_error(*loc, "cannot defer unresolved function call '%s()' with explicit type arguments; load the "
                "module that declares it when the source is compiled, or call it without type arguments", c_str);
            return -1;
        }

        if (QoreProgram* pgm = parse_context.pgm ? parse_context.pgm : getProgram()) {
            qore_aot_record_source_parse_call_import(pgm, loc,
                defer_source_function ? deferred_source_function_path.c_str() : c_str, false);
        }

        const FunctionEntry* call_function_fe = qore_root_ns_private::parseResolveFunctionEntry(loc,
            "call_function");
        if (!call_function_fe) {
            return -1;
        }

        QoreParseListNode* dynamic_args = new QoreParseListNode(loc);
        const char* deferred_function_name = defer_source_function ? deferred_source_function_path.c_str() : c_str;
        dynamic_args->add(new QoreStringNode(deferred_function_name), loc);
        QoreParseListNode* old_args = takeParseArgs();
        if (old_args) {
            dynamic_args->appendFrom(old_args);
            old_args->deref();
        }

        FunctionCallNode* dynamic_call = qore_make_function_call(getSemanticPolicy(), loc, call_function_fe, dynamic_args);
        dynamic_call->setAOTDeferredSourceFunction(deferred_function_name);
        val = dynamic_call;
        free(c_str);
        c_str = nullptr;
        deref();
        return dynamic_call->parseInitReplacementCall(val, parse_context);
    }

    if (!fe && !defer_source_function) {
        // A bare call whose name resolves to a class is the unambiguous missing-`new` trap.  Detect
        // it before parseResolveFunctionEntry() emits the generic "function cannot be found" error
        // so both humans and tools receive an exact, mechanically applicable correction.
        if (QoreClass* qc = qore_root_ns_private::parseFindClass(loc, c_str, false)) {
            return raise_missing_new_constructor(parse_context.pgm, loc, *qc, c_str);
        }
        fe = qore_root_ns_private::parseResolveFunctionEntry(loc, c_str);
    }
    free(c_str);
    c_str = nullptr;

    if (!fe) {
        // parse exception raised
        return -1;
    }

    return parseInitFinalizedCall(val, parse_context);
}

int FunctionCallNode::parseInitFinalizedCall(QoreValue& val, QoreParseContext& parse_context) {
    assert(!parse_context.typeInfo);
    assert(fe);
    QoreFunction* func = fe->getFunction();
    if (loc && func) {
        qore_aot_trace_member_owner(func->getModuleName(), "function call", loc->getFile());
    }
    // a function call binds named arguments at run time when the variants that could be selected name their
    // parameters differently (see FunctionCallNode::evalImpl())
    allow_runtime_arg_names = true;
    int err = parseArgs(parse_context, func, fe->getNamespace());
    if (!err && func && variant && !variant->getUserVariantBase() && !strcmp(func->getName(), "call_async")) {
        if (parse_args && parse_args->size() >= 1) {
            qore_program_private::recordCallableThreadStart(parse_context.pgm, parse_args->get(0),
                parse_args->size() - 1, loc, "call_async");
        } else if (args && args->size() >= 1) {
            qore_program_private::recordCallableThreadStart(parse_context.pgm, args->retrieveEntry(0),
                args->size() - 1, loc, "call_async");
        }
    }
    if (runtime_arg_names) {
        // the call is replaced with one of the class of named calls resolved at run time; this node is released
        assert(val.getInternalNode() == this);
        FunctionCallNode* call = makeRuntimeNamed(this);
        val = call;
        // the replacement is parse-initialized with this call's analysis (its known type, for one), which
        // ParseNode::parseInit() records only on the node that it was called on: code generation reads it from the
        // node that it compiles, and the replacement is never parse-initialized again
        call->setParseAnalysis(parse_context.analysis);
    }
    return err;
}

AbstractQoreNode* FunctionCallNode::makeReferenceNodeAndDerefImpl() {
    UnresolvedCallReferenceNode* rv = new UnresolvedCallReferenceNode(loc, takeName());
    // the explicit type arguments of \f<T>() go to the reference
    if (has_explicit_type_args) {
        rv->explicit_parse_type_args = std::move(explicit_parse_type_args);
        explicit_parse_type_args.clear();
    }
    return rv;
}

AbstractQoreNode* ProgramFunctionCallNode::makeReferenceNodeAndDerefImpl() {
    return new UnresolvedProgramCallReferenceNode(loc, takeName());
}

//DLLEXPORT AbstractQoreNode(qore_type_t t, bool n_value, bool n_needs_eval, bool n_there_can_be_only_one = false, bool n_custom_reference_handlers = false);

NewObjectCallNode::NewObjectCallNode(const QoreClass* qc, QoreListNode* args,
        const QoreTypeInfo* object_type_info)
        : AbstractQoreNode(NT_NEW_OBJECT, false, true),
        FunctionCallBase(nullptr, args), qc(qc), object_type_info(object_type_info) {
    if (!qc) {
        return;
    }
    // Skip variant resolution when there is no program context (e.g. during AOT registration)
    QoreProgram* pgm = getProgram();
    if (!pgm) {
        return;
    }
    const QoreMethod* constructor = qc->getConstructor();
    if (!constructor) {
        if (args && !args->empty()) {
            parse_error(QoreProgramLocation(), "Cannot call class '%s' with no constructor with arguments", qc->getName());
        }
        return;
    }
    // Skip variant resolution when args contain unevaluated expressions (AOT deserialization).
    // runtimeFindVariant inspects arg types, but unevaluated AST nodes (e.g., cast expressions)
    // have node types, not result types. Variant resolution happens at eval time via CodeEvaluationHelper.
    if (args && args->needs_eval()) {
        return;
    }
    ExceptionSink xsink;
    // a variant resolved from the values of the arguments is bound only if the result depends on nothing else: when
    // the search can have depended on whether a variant with QCF_CONDITIONAL_ACCESS can be called now, the call is
    // left to the search made when it runs, as its module tells then whether the variant can be called (qore#8285)
    bool content_dependent = false;
    const QoreFunction* ctor_func = qore_method_private::get(*constructor)->getFunction();
    variant = ctor_func->runtimeFindVariant(&xsink, args, false, nullptr, object_type_info, nullptr, nullptr,
        &content_dependent);
    if (ctor_func->searchDependsOnCallableCheck(content_dependent)) {
        variant = nullptr;
    }

    ExceptionSink* pxs = qore_program_ops(pgm).getParseExceptionSink();
    if (pxs) {
        pxs->assimilate(xsink);
    } else {
        xsink.clear();
    }
}

QoreValue NewObjectCallNode::evalImpl(bool& needs_deref, ExceptionSink* xsink) const {
    RuntimeConfig& rc = rc_get_current_ref();
    return evalImpl(rc, needs_deref, xsink);
}

QoreValue NewObjectCallNode::evalImpl(RuntimeConfig& rc, bool& needs_deref, ExceptionSink* xsink) const {
    const QoreTypeInfo* oti = qore_substitute_type_params_if_needed(object_type_info);
    return qore_class_private::execConstructor(*qc, rc, variant, args, xsink, oti);
}

int ScopedObjectCallNode::parseInitImpl(QoreValue& val, QoreParseContext& parse_context) {
    assert(!parse_context.typeInfo);
    int err = 0;
    if (name) {
        assert(!oc);
        // find object class
        std::string deferred_source_class_path = qore_aot_get_deferred_source_symbol_path(loc, name->ostr,
            QoreAOTSourceSymbolKind::Class);
        bool defer_source_class = !deferred_source_class_path.empty();
        if (!defer_source_class && (oc = qore_root_ns_private::parseFindScopedClass(loc, *name, false))) {
            qore_aot_record_resolved_source_parse_class_import(
                parse_context.pgm ? parse_context.pgm : getProgram(), loc, oc);
            qore_class_private::get(*oc)->parseCheckDeprecated(loc);
            // check if parse options allow access to this class
            int64 cflags = oc->getDomain();
            QoreParseOptions denied = cflags ? qore_program_private::parseAddDomain(parse_context.pgm, cflags,
                    qore_class_private::get(*oc)->getUncontrolledApiImpliedDomain())
                : QoreParseOptions();
            if (denied) {
                // the domains that the parse options deny, and the options that deny them (qore#152), with the
                // restriction classes of an uncontrolled API whose runtime does not enforce them (qore#7832)
                parseException(*loc, "ILLEGAL-CLASS-INSTANTIATION", "parse options do not allow access to the '%s' "
                    "class; functional domain: %s%s", oc->getName(),
                    qore_describe_source_domains(denied.getLo()).c_str(),
                    qore_uncontrolled_api_denial_note(denied.getLo() & ~cflags).c_str());
                err = -1;
            }
        } else if (qore_aot_source_parse_active()) {
            const char* class_path = defer_source_class ? deferred_source_class_path.c_str() : name->ostr;
            if (QoreProgram* pgm = parse_context.pgm ? parse_context.pgm : getProgram()) {
                std::string type_path = "object<";
                type_path += class_path;
                type_path += '>';
                qore_program_private::recordSourceParseTypeImport(pgm, loc, class_path, type_path.c_str(), false,
                    false);
            }

            dynamic_class_name = class_path;
            aot_resolver_pgm = parse_context.pgm ? parse_context.pgm : getProgram();
            delete name;
            name = nullptr;
        } else {
            qore_root_ns_private::parseFindScopedClass(loc, *name, true);
            err = -1;
        }
        delete name;
        name = nullptr;
    }
#ifdef DEBUG
    else assert(oc);
#endif

    // the instantiation of a user class, which runs the code of the class (its member initializers and its
    // constructor), in an expression that may not use user code is recorded (qore#9207)
    if (oc && !oc->isSystem() && parse_context.user_code) {
        parse_context.recordUserCode("instantiates user class", oc->getName());
        // the value of a member of an enum is refused (qore_enum_decl_private::parseInitMember())
        if (parse_context.enum_ctx) {
            return -1;
        }
    }

    const QoreMethod* constructor = oc ? qore_class_private::get(*oc)->parseGetConstructor() : nullptr;
    setReceiverTypeInfo(object_type_info);
    if (parseArgs(parse_context,
        constructor
            ? qore_method_private::get(*constructor)->getFunction()
            : nullptr,
        nullptr) && !err) {
        err = -1;
    }

    if (oc) {
        if (!object_type_info && receiver_type_info) {
            const QoreParameterizedClassTypeInfo* pcti = QoreTypeInfo::getParameterizedClassType(receiver_type_info);
            if (pcti && pcti->getBaseClass() == oc) {
                object_type_info = receiver_type_info;
            }
        }

        // parse init the class and check if we're trying to instantiate an abstract class
        qore_class_private::get(*const_cast<QoreClass*>(oc))->parseCheckAbstractNew(loc);

        // initialize class immediately, in case the class will be instantiated immediately after during parsing
        // to be assigned to a constant
        //qore_class_private::parseInit(*const_cast<QoreClass*>(oc));

        parse_context.typeInfo = object_type_info ? object_type_info : oc->getTypeInfo();
        parse_context.analysis.setFlag(QoreParseAnalysis::KnownTypeInfo);
        parse_context.analysis.known_type = parse_context.typeInfo;
        desc.sprintf("new %s", oc->getName());
    } else if (!dynamic_class_name.empty()) {
        parse_context.typeInfo = objectTypeInfo;
        parse_context.analysis.clear();
        desc.sprintf("new %s", dynamic_class_name.c_str());
    } else {
        parse_context.typeInfo = nullptr;
        parse_context.analysis.clear();
    }

    //printd(5, "ScopedObjectCallNode::parseInitImpl() this: %p constructor: %p variant: %p\n", this, constructor,
    //  variant);

    if (((constructor && (qore_method_private::getAccess(*constructor) > Public))
        || (variant && CONMV_const(variant)->isPrivate()))
            && !qore_class_private::parseCheckPrivateClassAccess(*oc)) {
        if (variant) {
            parse_error(*loc, "illegal external access to private constructor %s::constructor(%s)",
                qore_class_private::get(*oc)->memberDiagnosticName(),
                variant->getSignature()->getSignatureText());
            if (!err) {
                err = -1;
            }
        } else {
            parse_error(*loc, "illegal external access to private constructor of class %s",
                qore_class_private::get(*oc)->memberDiagnosticName());
            if (!err) {
                err = -1;
            }
        }
    } else if (variant && CONMV_const(variant)->isPrivate()
            && qore_class_private::parseCheckSandboxPrivateAccess(loc, qore_class_private::get(*oc),
                parse_get_class_priv(), "constructor", "constructor") && !err) {
        // a class that sandboxed code declared cannot create an object with a private constructor of a class that
        // trusted code declared (qore#6843)
        err = -1;
    }

    //printd(5, "ScopedObjectCallNode::parseInitImpl() this: %p class: %s (%p) constructor: %p function: %p "
    //    "variant: %p\n", this, oc->getName(), oc, constructor,
    //    constructor ? qore_method_private::get(*constructor)->getFunction() : 0, variant);
    return err;
}

QoreValue ScopedObjectCallNode::evalLexical(bool& needs_deref, ExceptionSink* xsink) const {
    return evalImpl(getSemanticPolicy(), rc_get_current_ref(), needs_deref, xsink);
}

QoreValue ScopedObjectCallNode::evalImpl(bool& needs_deref, ExceptionSink* xsink) const {
    RuntimeConfig& rc = rc_get_current_ref();
    return evalImpl(rc, needs_deref, xsink);
}

template <bool Lexical>
QORE_INTERN_ALWAYS_INLINE QoreValue ScopedObjectCallNode::evalCommon(LexicalSemanticPolicy policy, RuntimeConfig& rc, bool& needs_deref, ExceptionSink* xsink) const {
    assert(!parse_args || args || tmp_args
        || !"ScopedObjectCallNode::evalImpl(): parse_args set but args is null; "
           "call resolveParseArgs() after AOT deserialization");
    if (!oc) {
        if (dynamic_class_name.empty()) {
            xsink->raiseException("CREATE-OBJECT-ERROR", "cannot resolve class for instantiation");
            return QoreValue();
        }
        QoreProgram* lookup_pgm = aot_resolver_pgm ? aot_resolver_pgm : getProgram();
        const QoreClass* qc = qore_aot_resolve_class_ref(lookup_pgm, dynamic_class_name.c_str(), false);
        if (!qc) {
            if (!*xsink) {
                xsink->raiseException("AOT-PENDING-CLASS",
                    "class '%s' is pending AOT source linking for instantiation", dynamic_class_name.c_str());
            }
            return QoreValue();
        }
        QoreProgram* sandbox_pgm = getProgram() ? getProgram() : lookup_pgm;
        if (qore_class_private::runtimeCheckInstantiateClassByName(*qc, sandbox_pgm, xsink)) {
            return QoreValue();
        }
        const QoreTypeInfo* oti = qore_substitute_type_params_if_needed(object_type_info);
        const AbstractQoreFunctionVariant* ctor_variant = variant;
        if (!aot_constructor_signature.empty()) {
            ctor_variant = qore_aot_find_constructor_variant(qc, aot_constructor_signature.c_str());
            if (!ctor_variant) {
                xsink->raiseException("AOT-CONSTRUCTOR-ERROR", "cannot resolve '%s::constructor%s'",
                    qc->getName(), aot_constructor_signature.c_str());
                return QoreValue();
            }
        }
        // the location of this call is the location of the call stack frame of the constructor; set after the class
        // is resolved, so that no code runs between the call site and the frame that takes it
        QoreRcCallSiteHelper call_site(rc, loc);
        return qore_class_private::execConstructorWithPolicy<Lexical>(policy, *qc, rc, ctor_variant, args, xsink, oti);
    }
    const QoreTypeInfo* oti = qore_substitute_type_params_if_needed(object_type_info);
    // the location of this call is the location of the call stack frame of the constructor
    QoreRcCallSiteHelper call_site(rc, loc);
    return qore_class_private::execConstructorWithPolicy<Lexical>(policy, *oc, rc, variant, args, xsink, oti);
}

QoreValue ScopedObjectCallNode::evalImpl(RuntimeConfig& rc, bool& needs_deref, ExceptionSink* xsink) const {
    return evalCommon<false>({}, rc, needs_deref, xsink);
}

QoreValue ScopedObjectCallNode::evalImpl(LexicalSemanticPolicy policy, RuntimeConfig& rc, bool& needs_deref, ExceptionSink* xsink) const {
    return evalCommon<true>(policy, rc, needs_deref, xsink);
}

template <bool Lexical>
QORE_INTERN_ALWAYS_INLINE QoreValue MethodCallNode::execImpl(LexicalSemanticPolicy policy, QoreObject* o, ExceptionSink* xsink) const {
    // issue #3596: do not use the context class if it's not compatible with "o"; checked against the committed
    // class hierarchy: the parse-time check resolves the hierarchy of the class context, which is parse state that
    // other threads read while the class runs
    const qore_class_private* class_ctx = runtime_get_class();
    if (class_ctx && !qore_class_private::runtimeCheckPrivateClassAccess(*o->getClass(), class_ctx)) {
        class_ctx = nullptr;
    }
    if constexpr (Lexical) {
        return AbstractMethodCallNode::exec(policy, o, c_str, class_ctx, xsink);
    } else {
        return AbstractMethodCallNode::exec(o, c_str, class_ctx, xsink);
    }
}

void qore_raise_deleted_method_call(ExceptionSink* xsink, const QoreObject* o, const char* name,
        const QoreClass* qc, const QoreMethod* method, const AbstractQoreFunctionVariant* variant) {
    // the exception that AbstractMethodCallNode::exec() raises: through the method saved at parse time, or through
    // the dynamic dispatch of qore_class_private::evalMethod()
    if (qc && method && (o->getClass() == qc || o->getClass() == method->getClass() || method->isStatic())) {
        if (variant) {
            qore_raise_deleted_object_for(xsink, o, "cannot call %s::%s(%s) on an object that has " \
                "already been deleted", qc->getName(), method->getName(),
                variant->getSignature()->getSignatureText());
        } else {
            qore_raise_deleted_object_for(xsink, o, "cannot call %s::%s() on an object that has " \
                "already been deleted", qc->getName(), method->getName());
        }
    } else {
        qore_raise_deleted_object_for(xsink, o, "cannot call %s::%s() on an object that has " \
            "already been deleted", o->getClassName(), name);
    }
}

int AbstractMethodCallNode::checkObject(QoreObject* o, const char* c_str, ExceptionSink* xsink) const {
    if (o->isValid()) {
        return 0;
    }
    qore_raise_deleted_method_call(xsink, o, c_str, qc, method, variant);
    return -1;
}

__attribute__((noinline, cold)) QoreValue MethodCallNode::execPseudoNamed(LexicalSemanticPolicy policy,
        const QoreValue n, ExceptionSink* xsink) const {
    assert(runtime_arg_names);
    RuntimeConfig& rc = rc_get_current_ref();
    QoreRcCallSiteHelper call_site(rc, loc);
    // the pseudo-method that a call with positional arguments would call (see pseudo_classes_eval()), with its
    // variants bound to the arguments by name
    ReferenceHolder<QoreListNode> args_copy(xsink);
    const QoreListNode* call_args = tmp_args ? getEvalTmpArgs(args_copy) : args;
    return pseudo_classes_eval_named(n, c_str, call_args, tmp_args, runtime_get_class(), *runtime_arg_names, policy, rc,
        xsink);
}

QoreValue MethodCallNode::exec(QoreObject* o, ExceptionSink* xsink) const {
    return execImpl<false>({}, o, xsink);
}

QoreValue MethodCallNode::exec(LexicalSemanticPolicy policy, QoreObject* o, ExceptionSink* xsink) const {
    return execImpl<true>(policy, o, xsink);
}

template <bool Lexical>
QORE_INTERN_ALWAYS_INLINE QoreValue MethodCallNode::execPseudoImpl(LexicalSemanticPolicy policy, const QoreValue n,
        qore_type_t t, ExceptionSink* xsink) const {
   //printd(5, "MethodCallNode::execPseudo() %s::%s() variant: %p\n", qc->getName(), method->getName(), variant);
   // if n is nothing make sure and use the "<nothing>" class with a dynamic method lookup
   RuntimeConfig& rc = rc_get_current_ref();
   QoreRcCallSiteHelper call_site(rc, loc);
   // the type is the caller's (QoreDotEvalOperatorNode::evalWithBase())
   if (t == NT_NOTHING && qc != QC_PSEUDONOTHING)
      return qore_class_private::get(*QC_PSEUDONOTHING)->evalPseudoMethodWithPolicy<Lexical>(policy, n, method->getName(), args, rc, xsink);
   else
      return qore_class_private::get(*qc)->evalPseudoMethodWithPolicy<Lexical>(policy, method, variant, n, args, rc, xsink);
}

bool MethodCallNode::pseudoAcceptsTypeSlow(qore_type_t t) const {
    if (!qore_pseudo_class_accepts_type(qc, t)) {
        return false;
    }
    pseudo_accepted_type.store(t, std::memory_order_relaxed);
    return true;
}

QoreValue MethodCallNode::execPseudo(const QoreValue n, qore_type_t t, ExceptionSink* xsink) const {
    return execPseudoImpl<false>({}, n, t, xsink);
}

QoreValue MethodCallNode::execPseudo(LexicalSemanticPolicy policy, const QoreValue n, qore_type_t t,
        ExceptionSink* xsink) const {
    return execPseudoImpl<true>(policy, n, t, xsink);
}

AbstractQoreNode* StaticMethodCallNode::makeReferenceNodeAndDeref() {
   if (args) {
      parse_error(*loc, "argument given to static method call reference");
      return this;
   }

   UnresolvedStaticMethodCallReferenceNode* rv = new UnresolvedStaticMethodCallReferenceNode(loc, takeScope());
   // the explicit type arguments of \NS::f<T>() go to the reference
   if (has_explicit_type_args) {
       rv->explicit_parse_type_args = std::move(explicit_parse_type_args);
       explicit_parse_type_args.clear();
   }
   deref();
   return rv;
}

std::string StaticMethodCallNode::getClassPath() const {
    if (method) {
        return method->getClass()->getNamespacePath();
    }
    return scope && scope->size() >= 2 ? get_static_scope_class_path(*scope) : std::string();
}

int StaticMethodCallNode::parseInitImpl(QoreValue& val, QoreParseContext& parse_context) {
    int err = 0;
    // the class that the call names (C::m()), if it has no type arguments
    const QoreClass* scope_cls = nullptr;
    if (!method) {
        assert(!parse_context.typeInfo);
        bool abr = parse_check_parse_option(PO_ALLOW_BARE_REFS);

        bool parameterized_receiver = static_scope_has_parameterized_receiver(*scope);
        bool defer_source_static_receiver = false;
        bool defer_source_function = false;
        std::string source_receiver_path;
        std::string deferred_source_receiver_path;
        std::string deferred_source_function_path;
        QoreClass* qc = nullptr;
        if (parameterized_receiver) {
            receiver_type_info = resolve_static_scope_receiver_type(loc, *scope, err);
            if (err) {
                return -1;
            }
            if (QoreTypeInfo::getComplexBufferType(receiver_type_info)) {
                AbstractQoreNode* original = val.getInternalNode();
                QoreParseListNode* factory_args = takeParseArgs();
                int factory_err = parse_init_complex_buffer_factory(loc, receiver_type_info, scope->getIdentifier(),
                    factory_args, val, parse_context);
                delete scope;
                scope = nullptr;
                if (val.hasNode() && val.getInternalNode() != original) {
                    deref();
                }
                return factory_err;
            }
            const QoreParameterizedClassTypeInfo* pcti = QoreTypeInfo::getParameterizedClassType(receiver_type_info);
            assert(pcti);
            qc = const_cast<QoreClass*>(pcti->getBaseClass());
        } else {
            source_receiver_path = get_static_scope_class_path(*scope);
            deferred_source_receiver_path = qore_aot_get_deferred_source_symbol_path(loc,
                source_receiver_path.c_str(),
                QoreAOTSourceSymbolKind::Class);
            defer_source_static_receiver = !deferred_source_receiver_path.empty();
            if (scope->size() >= 2) {
                deferred_source_function_path = qore_aot_get_deferred_source_symbol_path(loc, scope->ostr,
                    QoreAOTSourceSymbolKind::Function);
                defer_source_function = !deferred_source_function_path.empty();
                if (!defer_source_function && !defer_source_static_receiver) {
                    deferred_source_function_path = qore_aot_get_deferred_source_symbol_path(loc,
                        scope->getIdentifier(),
                        QoreAOTSourceSymbolKind::Function);
                    defer_source_function = !deferred_source_function_path.empty();
                }
            }
            if (!defer_source_static_receiver) {
                qc = qore_root_ns_private::parseFindScopedClassWithMethod(loc, *scope, false);
            }
        }

        const QoreClass* pc = parse_context.oflag
            && abr ? QoreTypeInfo::getUniqueReturnClass(parse_context.oflag->getTypeInfo()) : nullptr;

        qore_class_private* class_ctx = parse_context.oflag
            ? qore_class_private::get(
                *const_cast<QoreClass*>(pc
                    ? pc
                    : QoreTypeInfo::getUniqueReturnClass(parse_context.oflag->getTypeInfo()))
                )
            : parse_get_class_priv();
        // the class context before the private-access check of the first class, for the other classes with the name
        qore_class_private* scope_class_ctx = class_ctx;

        // see if this is a call to a base class method if bare refs are allowed
        // and we're parsing in a class context and the class found is in the
        // current class parse context
        if (qc) {
            if (class_ctx && !qore_class_private::parseCheckPrivateClassAccess(*qc, class_ctx))
                class_ctx = nullptr;
            if (parameterized_receiver) {
                method = qore_class_private::get(*qc)->parseFindStaticMethod(scope->getIdentifier(), class_ctx);
                if (!method) {
                    const QoreMethod* any = qore_class_private::get(*qc)->parseFindAnyMethodStaticFirst(
                        scope->getIdentifier(), class_ctx);
                    if (any && !any->isStatic()) {
                        parseException(*loc, "INVALID-METHOD", "cannot call instance method %s::%s() through "
                            "parameterized static target '%s'; call the method on an object instance instead",
                            qc->getName(), scope->getIdentifier(),
                            get_static_scope_receiver_type_path(*scope).c_str());
                        return -1;
                    }
                }
            } else if (pc && class_ctx && qore_class_private::parseCheckSelfClassAccess(*qc, class_ctx)) {
                // checks access already; non-static methods may only be called when self is an instance of qc (qore#9344)
                method = qore_class_private::get(*qc)->parseFindAnyMethodStaticFirst(scope->getIdentifier(),
                    class_ctx);
                if (method && !method->isStatic() && !strcmp(method->getName(), "copy")) {
                    parseException(*loc, "INVALID-METHOD", "cannot explicitly call base class %s::%s() copy method",
                        qc->getName(), scope->getIdentifier());
                    return -1;
                }
                //printd(5, "StaticMethodCallNode::parseInitImpl() '%s' pc: %s qc: %smethod: %p\n", scope->ostr,
                //  pc->getName(), qc->getName(), method);
            } else
                method = qore_class_private::get(*qc)->parseFindStaticMethod(scope->getIdentifier(), class_ctx);
        }

        if (!method && defer_source_static_receiver && qore_aot_source_parse_active()
                && !parameterized_receiver && scope->size() == 2
                && deferred_source_receiver_path != source_receiver_path) {
            // The manifest matched the unqualified receiver by its last segment alone, so a loaded class of
            // that name may be a different one -- a module's, say -- which the call really names, and which is
            // resolved here.  But when the loaded class IS the group member the manifest matched, it is that
            // source's preloaded shell, which is the previous generation of the source whenever the member is
            // being rebuilt in the same build: its variants must not decide the call.  The call is deferred to
            // link time exactly as the qualified spelling of the same call is.
            const QoreMethod* loaded_method = nullptr;
            QoreClass* loaded_qc = qore_root_ns_private::parseFindClassWithStaticMethod(scope->get(0),
                scope->getIdentifier(), class_ctx, &loaded_method, false);
            if (loaded_qc && loaded_method
                    && qore_aot_clean_source_symbol_path(loaded_qc->getNamespacePath().c_str())
                        != qore_aot_clean_source_symbol_path(deferred_source_receiver_path.c_str())) {
                qc = loaded_qc;
                method = loaded_method;
                defer_source_static_receiver = false;
            }
        }

        //printd(5, "StaticMethodCallNode::parseInitImpl() %s qc: %p '%s' method: %p '%s()'\n", scope->ostr, qc,
        //  qc ? qc->getName() : "n/a", method, scope->getIdentifier());

        // see if a constant can be resolved
        if (!method) {
            if (parameterized_receiver) {
                parse_error(*loc, "cannot resolve static method call '%s()'; class '%s' has no reachable static "
                    "method named '%s'", scope->ostr, qc ? qc->getName() : "(unknown)", scope->getIdentifier());
                return -1;
            }
            if (!defer_source_static_receiver) {
                // see if this is a function call to a function defined in a namespace
                const FunctionEntry* f = qore_root_ns_private::parseResolveFunctionEntry(*scope);
                if (f) {
                    FunctionCallNode* fcn = qore_make_function_call(getSemanticPolicy(), loc, f, takeParseArgs());
                    // the explicit type arguments of the call (NS::f<T>()) belong to the function call
                    fcn->moveExplicitTypeArgsFrom(*this);
                    val = fcn;
                    deref();
                    return fcn->parseInitReplacementCall(val, parse_context);
                }
            }

            /*
            ValueHolder n(nullptr);

            if (abr) {
                Var* v = qore_root_ns_private::parseFindGlobalVar(*scope);
                if (v)
                    n = new GlobalVarRefNode(loc, strdup(scope->getIdentifier()), v);
            }

            bool found = false;
            if (n->isNothing()) {
                n = qore_root_ns_private::parseFindReferencedConstantValue(loc, *scope, typeInfo, found, false);
            }
            */

            bool found = false;
            QoreValue n = defer_source_static_receiver
                ? QoreValue()
                : qore_root_ns_private::parseFindReferencedConstantValue(loc, *scope, parse_context.typeInfo,
                    found, false);

            if (found) {
                val = qore_make_reference_call(getSemanticPolicy(), loc, n, takeParseArgs());
                deref();
                return parse_init_value(val, parse_context);
            } else {
                assert(!n);
            }

            // no function or constant either: another class with the name that has the static method is used, as
            // for "Class::name" constants and static variables (issue #1527)
            // a function of another source of an AOT group is resolved at link time
            if (!defer_source_static_receiver && !defer_source_function && scope->size() == 2) {
                const QoreMethod* other_method = nullptr;
                QoreClass* other_qc = nullptr;
                // with bare references in a class, a method of a parent class with the name, as for the first class
                if (pc && scope_class_ctx) {
                    other_qc = qore_root_ns_private::parseFindParentClassWithMethod(scope->get(0),
                        scope->getIdentifier(), scope_class_ctx, other_method);
                }
                if (!other_qc) {
                    other_qc = qore_root_ns_private::parseFindClassWithStaticMethod(scope->get(0),
                        scope->getIdentifier(), scope_class_ctx, &other_method);
                }
                if (other_qc && other_method) {
                    qc = other_qc;
                    method = other_method;
                    class_ctx = scope_class_ctx
                            && qore_class_private::parseCheckPrivateClassAccess(*qc, scope_class_ctx)
                        ? scope_class_ctx : nullptr;
                }
            }
        }

        if (!method) {
            // A namespace-qualified class call (Ns::C()) reaches the static-call parser.  A real
            // function with that name was resolved above, so a class match here is just as precise
            // as the unqualified C() case.
            if (!defer_source_static_receiver) {
                if (QoreClass* called_class = qore_root_ns_private::parseFindScopedClass(loc, *scope, false)) {
                    return raise_missing_new_constructor(parse_context.pgm, loc, *called_class, scope->ostr);
                }
            }

            if (qore_aot_source_parse_active() && scope->size() >= 2) {
                if (defer_source_function) {
                    // the call is made by name when the program runs, without the explicit type arguments, as for an
                    // unqualified call (qore#10164)
                    if (has_explicit_type_args) {
                        parse_error(*loc, "cannot defer unresolved function call '%s()' with explicit type arguments; "
                            "load the module that declares it when the source is compiled, or call it without type "
                            "arguments", scope->ostr);
                        return -1;
                    }
                    const std::string function_name = qore_aot_get_deferred_source_function_name(scope->ostr,
                        deferred_source_function_path);
                    if (QoreProgram* pgm = parse_context.pgm ? parse_context.pgm : getProgram()) {
                        qore_aot_record_source_parse_call_import(pgm, loc, deferred_source_function_path.c_str(),
                            false);
                    }

                    const FunctionEntry* call_function_fe = qore_root_ns_private::parseResolveFunctionEntry(loc,
                        "call_function");
                    if (!call_function_fe) {
                        return -1;
                    }

                    QoreParseListNode* dynamic_args = new QoreParseListNode(loc);
                    dynamic_args->add(new QoreStringNode(function_name), loc);
                    QoreParseListNode* old_args = takeParseArgs();
                    if (old_args) {
                        dynamic_args->appendFrom(old_args);
                        old_args->deref();
                    }

                    FunctionCallNode* dynamic_call = qore_make_function_call(getSemanticPolicy(), loc, call_function_fe, dynamic_args);
                    dynamic_call->setAOTDeferredSourceFunction(function_name.c_str());
                    val = dynamic_call;
                    delete scope;
                    scope = nullptr;
                    deref();
                    return dynamic_call->parseInitReplacementCall(val, parse_context);
                }

                {
                    const QoreMethod* import_method = nullptr;
                    if (defer_source_static_receiver) {
                        QoreClass* import_qc = qore_root_ns_private::parseFindScopedClassWithMethod(
                            loc, *scope, false);
                        if (import_qc) {
                            qore_class_private* import_priv = qore_class_private::get(*import_qc);
                            import_method = pc && class_ctx
                                    && qore_class_private::parseCheckSelfClassAccess(*import_qc, class_ctx)
                                ? import_priv->parseFindAnyMethodStaticFirst(
                                    scope->getIdentifier(), class_ctx)
                                : import_priv->parseFindStaticMethod(
                                    scope->getIdentifier(), class_ctx);
                        }
                    }
                    // a call of a normal method of a class of the object that is declared in another source is a
                    // call with the object as when the class is not deferred; a method that is not found yet counts
                    // as one (qore#8987)
                    if (parse_context.oflag && defer_source_static_receiver
                            && (!import_method || !import_method->isStatic())) {
                        QoreParseObjectUseRecorder::parseUse();
                        if (import_method && qore_parse_check_self_method_use(loc, parse_context, "call",
                                scope->getIdentifier())) {
                            return -1;
                        }
                    }
                    if (defer_source_static_receiver && deferred_source_receiver_path != source_receiver_path) {
                        std::string method_path = deferred_source_receiver_path;
                        method_path += "::";
                        method_path += scope->getIdentifier();
                        delete scope;
                        scope = new NamedScope(strdup(method_path.c_str()));
                    }
                    if (QoreProgram* pgm = parse_context.pgm ? parse_context.pgm : getProgram()) {
                        qore_aot_record_source_parse_call_import(pgm, loc, scope->ostr,
                            true, import_method);
                    }

                    return parseArgs(parse_context, nullptr, nullptr);
                }
            }

            if (qc && pc && !qore_class_private::get(*pc)->parseHasUnresolvedBase()
                    && !qore_class_private::parseCheckSelfClassAccess(*qc, qore_class_private::get(*pc))) {
                const QoreMethod* nonstatic = qore_class_private::get(*qc)->parseFindAnyMethodStaticFirst(
                    scope->getIdentifier(), class_ctx);
                if (nonstatic && !nonstatic->isStatic()) {
                    parse_error(*loc, "cannot call non-static method '%s::%s()' from class '%s': '%s' is not a "
                        "base class of '%s'", qc->getName(), scope->getIdentifier(), pc->getName(), qc->getName(),
                        pc->getName());
                    return -1;
                }
            }

            {
                // suggest a near-match function name
                QoreSuggestionList sl(scope->ostr);
                qore_root_ns_private::addFunctionSuggestions(sl);
                std::string hint = sl.getHint();
                if (!hint.empty()) {
                    parse_error(*loc, "cannot resolve call '%s()' to any reachable and callable object; %s",
                        scope->ostr, hint.c_str());
                } else {
                    parse_error(*loc, "cannot resolve call '%s()' to any reachable and callable object",
                        scope->ostr);
                }
            }
            return -1;
        }

        // a call that names a deprecated class (qore#95)
        if (scope->size() > 1) {
            qore_class_private::get(*qc)->parseCheckDeprecated(loc);
        }

        // check class capabilities against parse options; the error names the domains that the parse options deny,
        // and the options that deny them (qore#152), with the restriction classes of an uncontrolled API whose runtime
        // does not enforce them (qore#7832)
        if (QoreParseOptions denied = qore_program_private::parseAddDomain(parse_context.pgm, qc->getDomain(),
                qore_class_private::get(*qc)->getUncontrolledApiImpliedDomain())) {
            parseException(*loc, "INVALID-METHOD", "class '%s' implements capabilities that are not allowed by "
                "current parse options; functional domain: %s%s", qc->getName(),
                qore_describe_source_domains(denied.getLo()).c_str(),
                qore_uncontrolled_api_denial_note(denied.getLo() & ~qc->getDomain()).c_str());
            return -1;
        }

        if (!method->isStatic()) {
            assert(!parameterized_receiver);
            SelfFunctionCallNode* sfcn = qore_make_function_call<SelfFunctionCallNode>(getSemanticPolicy(), loc, scope->takeName(), takeParseArgs(), method, qc,
                class_ctx);
            // the explicit type arguments of the call go to the method call (qore#5818)
            sfcn->moveExplicitTypeArgsFrom(*this);
            val = sfcn;
            deref();
            return parse_init_value(val, parse_context);
        }

        if (!parameterized_receiver) {
            scope_cls = qc;
        }
        delete scope;
        scope = nullptr;
    } else {
        assert(!scope);
        // check class capabilities against parse options, as above (qore#152, qore#7832)
        if (QoreParseOptions denied = qore_program_private::parseAddDomain(parse_context.pgm,
                method->getClass()->getDomain(),
                qore_class_private::get(*method->getClass())->getUncontrolledApiImpliedDomain())) {
            parseException(*loc, "INVALID-METHOD", "class '%s' implements capabilities that are not allowed by "
                "current parse options; functional domain: %s%s", method->getClass()->getName(),
                qore_describe_source_domains(denied.getLo()).c_str(),
                qore_uncontrolled_api_denial_note(denied.getLo() & ~method->getClass()->getDomain()).c_str());
            err = -1;
        }
    }

    assert(method->isStatic());

    // a class that sandboxed code declared cannot call the private static methods of a class that trusted code
    // declared (qore#6843)
    if (qore_class_private::parseCheckSandboxMethodAccess(loc, method, parse_get_class_priv(), false)) {
        return -1;
    }

    // the receiver of a call that names no type arguments of the method's generic class (qore#6186)
    bool current_receiver = false;
    if (!receiver_type_info) {
        receiver_type_info = qore_class_private::parseGetStaticCallReceiverTypeInfo(*method, scope_cls,
            parse_get_class_priv(), current_receiver);
    }

    std::string receiver_inference_call_desc = "static method call '";
    receiver_inference_call_desc += method->getClass()->getNamespacePath(false);
    receiver_inference_call_desc += "::";
    receiver_inference_call_desc += method->getName();
    receiver_inference_call_desc += "()'";
    record_source_parse_reflection_class_for_name_import(parse_context.pgm, loc, method, parse_args);
    // the arguments are bound by name at run time when the variants that could be selected name their parameters
    // differently (see StaticMethodCallNode::evalNamed())
    allow_runtime_arg_names = true;
    if (parseArgs(parse_context, qore_method_private::get(*method)->getFunction(), nullptr, !current_receiver,
            receiver_inference_call_desc.c_str()) && !err) {
        err = -1;
    }
    // issue #2380 make sure to set the method correctly if resolved from a hierarchy
    if (variant) {
        method = qore_method_private::resolveVariantMethod(*method, variant);
    }
    assert(err || method);
    return err;
}

QoreValue StaticMethodCallNode::evalImpl(bool& needs_deref, ExceptionSink* xsink) const {
    RuntimeConfig& rc = rc_get_current_ref();
    return evalImpl(rc, needs_deref, xsink);
}

template <bool Lexical>
QORE_INTERN_ALWAYS_INLINE QoreValue StaticMethodCallNode::evalCommon(LexicalSemanticPolicy policy, RuntimeConfig& rc, bool& needs_deref, ExceptionSink* xsink) const {
    // the location of this call is the location of the call stack frame of the called code
    QoreRcCallSiteHelper call_site(rc, loc);
    assert(!parse_args || args || tmp_args
        || !"StaticMethodCallNode::evalImpl(): parse_args set but args is null; "
           "call resolveParseArgs() after AOT deserialization");
    if (!method) {
        return evalUnresolved(xsink);
    }
    // the class context of the variant resolved at run time is that of the caller (see
    // CodeEvaluationHelper::findVariant()): a private variant is visible only in the class and the classes with private
    // access to it, not to a call from outside (issue #5717)
    const qore_class_private* cctx = nullptr;
    const QoreTypeParamInstantiation* explicit_inst = getExplicitTypeParamInstantiation();
    if (tmp_args) {
        // a named call resolved at run time by parameter name has no variant; a call with a variant pays nothing for
        // it
        if (!variant && runtime_arg_names) {
            return evalNamed(policy, rc, xsink);
        }
        ReferenceHolder<QoreListNode> args_copy(xsink);
        return qore_method_private::evalTmpArgsWithPolicy<Lexical>(policy, *method, xsink, rc, nullptr, getEvalTmpArgs(args_copy), cctx, variant,
            receiver_type_info, explicit_inst);
    }
    if (variant) {
        return qore_method_private::evalNormalVariantWithPolicy<Lexical>(policy, *method, xsink, rc, nullptr,
            reinterpret_cast<const QoreExternalMethodVariant*>(variant), args, explicit_inst, receiver_type_info);
    }
    return runtime_arg_names
        ? evalNamed(policy, rc, xsink)
        : qore_method_private::evalWithPolicy<Lexical>(policy, *method, xsink, rc, nullptr, args, cctx, nullptr,
            receiver_type_info, explicit_inst);
}

QoreValue StaticMethodCallNode::evalImpl(RuntimeConfig& rc, bool& needs_deref, ExceptionSink* xsink) const {
    return evalCommon<false>({}, rc, needs_deref, xsink);
}

QoreValue StaticMethodCallNode::evalImpl(LexicalSemanticPolicy policy, RuntimeConfig& rc, bool& needs_deref, ExceptionSink* xsink) const {
    return evalCommon<true>(policy, rc, needs_deref, xsink);
}

// Error formatting owns temporary class-path strings.  Keep their storage and exception cleanup off every
// resolved call, including reusable background calls whose argument holder must remain addressable.
__attribute__((noinline, cold)) QoreValue StaticMethodCallNode::evalUnresolved(ExceptionSink* xsink) const {
    assert(!method);
    if (qore_aot_source_parse_active() && scope && scope->size() >= 2) {
        xsink->raiseException("AOT-PENDING-FUNCTION",
            "static method call '%s::%s()' is pending AOT source linking",
            getClassPath().c_str(), getName());
        return QoreValue();
    }
    xsink->raiseException("METHOD-CALL-ERROR", "cannot evaluate unresolved static method call '%s::%s()'",
        getClassPath().c_str(), getName());
    return QoreValue();
}

// a named call resolved at run time by parameter name; outside of evalImpl(), whose calls with positional arguments
// are hot
__attribute__((noinline, cold)) QoreValue StaticMethodCallNode::evalNamed(LexicalSemanticPolicy policy,
        RuntimeConfig& rc, ExceptionSink* xsink) const {
    assert(runtime_arg_names);
    assert(method);
    assert(!variant);
    // the class context of the variant is that of the caller (see evalImpl())
    const QoreTypeParamInstantiation* explicit_inst = getExplicitTypeParamInstantiation();
    if (tmp_args) {
        ReferenceHolder<QoreListNode> args_copy(xsink);
        return qore_method_private::evalNamed(*method, xsink, rc, nullptr, getEvalTmpArgs(args_copy), true, nullptr,
            receiver_type_info, explicit_inst, *runtime_arg_names, policy);
    }
    return qore_method_private::evalNamed(*method, xsink, rc, nullptr, args, false, nullptr, receiver_type_info,
        explicit_inst, *runtime_arg_names, policy);
}

const QoreTypeInfo* StaticMethodCallNode::getTypeInfo() const {
    return getCallReturnTypeInfo(method ? qore_method_private::get(*method)->getFunction() : nullptr);
}

QoreValue SelfFunctionCallNode::evalLexical(bool& needs_deref, ExceptionSink* xsink) const {
        return evalImpl(getSemanticPolicy(), rc_get_current_ref(), needs_deref, xsink);
    }

QoreValue SetSelfFunctionCallNode::evalLexical(bool& needs_deref, ExceptionSink* xsink) const {
        return evalLexical(rc_get_current_ref(), needs_deref, xsink);
    }

QoreValue StaticMethodCallNode::evalLexical(bool& needs_deref, ExceptionSink* xsink) const {
        return evalImpl(getSemanticPolicy(), rc_get_current_ref(), needs_deref, xsink);
    }
