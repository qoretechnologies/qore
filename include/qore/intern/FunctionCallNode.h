/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    FunctionCallNode.h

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

#ifndef _QORE_FUNCTIONCALLNODE_H

#define _QORE_FUNCTIONCALLNODE_H

#include <qore/Qore.h>
#include "qore/intern/QoreParseListNode.h"
#include "qore/intern/FunctionList.h"
#include "qore/intern/QoreCallTargetCheckCache.h"
#include "qore/intern/ParseWarnOptions.h"

#include <memory>

#include <atomic>

//! returns the interned list of the names of the arguments of a named call resolved at run time by parameter name
/** each distinct list is kept once for the life of the library (it is part of the code that uses it, as the names
    of the parameters are); thread-safe
*/
DLLLOCAL const name_vec_t* qore_intern_call_arg_names(name_vec_t&& names);

//! releases the argument list of a call whose node could not be made (std::bad_alloc; qore#8071)
/** the list can hold the last reference of an object, whose destructor can raise an exception, which is dropped as
    the destructor of the call node drops it
*/
DLLLOCAL void qore_release_call_args(QoreListNode* args);

//! the arguments of a call initialized by FunctionCallBase::parseInitCallArgs() for
//! FunctionCallBase::parseFindCallVariant(), which can be called later: a call whose method is bound once the abstract
//! methods of the classes are resolved (qore#7411)
struct QoreParseCallArgs {
    //! the analysis of the arguments
    QoreParseAnalysis arg_analysis;
    //! the types of the arguments
    type_vec_t arg_type_info;
    //! for each argument, true if it always has a value of its type
    arg_value_vec_t args_with_value;
    //! the names of the arguments in source order of a named call ("" for a positional argument)
    name_vec_t arg_names;
    //! true if the call has named arguments
    bool named_args = false;
};

//! the parse context of a call whose method is bound once the abstract methods of the classes are resolved
//! (qore_root_ns_private::parseDeferMethodBind()), which QoreDeferredMethodBindScope sets for the bind (qore#7411)
class QoreDeferredMethodBindContext {
public:
    //! saves the parse context of the call
    DLLLOCAL explicit QoreDeferredMethodBindContext(const QoreParseContext& parse_context);

private:
    friend class QoreDeferredMethodBindScope;
    //! the class and namespace context of the call
    const qore_class_private* cls;
    qore_ns_private* ns;
    //! the parse context of the call
    QoreProgram* pgm;
    LocalVar* oflag;
    const QoreTypeInfo* expected_type_info;
    int pflag;
    //! the parse options and warnings in effect at the call
    ParseWarnOptions pwo;
};

class ParseWarnHelper;

//! sets the parse context of a call saved in a QoreDeferredMethodBindContext while it is in scope (qore#7411)
class QoreDeferredMethodBindScope {
public:
    DLLLOCAL explicit QoreDeferredMethodBindScope(const QoreDeferredMethodBindContext& ctx);
    DLLLOCAL ~QoreDeferredMethodBindScope();

    QoreDeferredMethodBindScope(const QoreDeferredMethodBindScope&) = delete;
    QoreDeferredMethodBindScope& operator=(const QoreDeferredMethodBindScope&) = delete;

    //! the parse context of the bind: that of the call
    QoreParseContext parse_context;

private:
    const qore_class_private* old_cls;
    qore_ns_private* old_ns;
    //! the parse options and warnings of the call while the bind is made
    std::unique_ptr<ParseWarnHelper> pwh;
};

class FunctionCallBase {
protected:
    QoreParseListNode* parse_args = nullptr;
    QoreListNode* args = nullptr;
    const AbstractQoreFunctionVariant* variant = nullptr;
    const QoreTypeInfo* receiver_type_info = nullptr;
    QoreTypeParamInstantiation type_param_instantiation;
    ptype_vec_t explicit_parse_type_args;
    type_vec_t explicit_type_args;
    type_vec_t parsed_arg_type_info;
    QoreTypeParamInstantiation explicit_runtime_type_param_instantiation;
    //! the names of the arguments in source order ("" for a positional argument) of a named call whose variant is
    //! resolved at run time by parameter name; the arguments are then kept in source order (see
    //! QoreFunction::runtimeFindVariant())
    /** interned (qore_intern_call_arg_names()): the list lives as long as the library, so a copy of the call (made for
        each call by the IR interpreter, or for a background thread) takes the pointer without owning it
    */
    const name_vec_t* runtime_arg_names = nullptr;
    bool has_explicit_type_args = false;
    //! see variantMayChange()
    bool variant_may_change = false;
    //! true if the call can bind named arguments at run time (set by the call node before parseArgsVariant())
    bool allow_runtime_arg_names = false;
    //! true for a call of a method that the class does not have, of the name of a member that can hold code: a
    //! named call keeps its names, which bind its arguments at run time to the parameters of the member's code
    //! (AbstractMethodCallNode::execNamed(); qore#6361)
    bool runtime_named_member_call = false;
    //! true for a call of a method resolved on the class of the object (a call through an object or an unqualified
    //! call of a normal method in the class): a named call is resolved at run time on the class of the object, as the
    //! positional call that it spells out (qore#5990)
    bool virtual_named_dispatch = false;
    //! the variant of the receiver's static type that the names of a named call select at parse time, whose checks
    //! are made at parse time, when a child class can have another variant that the call selects (the call is
    //! resolved at run time on the class of the object; see parseCommitVirtualNamedCall())
    const AbstractQoreFunctionVariant* named_bound_variant = nullptr;
    //! true if named_bound_variant is only the first of the variants that such a call can be resolved to at run time,
    //! as the types of its arguments do not select one at parse time
    bool named_bound_deferred = false;
    //! the names of the arguments of such a call until the call is made resolved at run time
    name_vec_t virtual_named_names;

    //! copies the explicit type arguments as parsed (\a src is not empty) into the empty explicit_parse_type_args
    /** a failed allocation (std::bad_alloc) deletes the copies made and leaves explicit_parse_type_args empty
        (qore#8071)
    */
    DLLLOCAL void copyExplicitParseTypeArgs(const ptype_vec_t& src);

#ifdef DEBUG
    //! the debug hook of a failed allocation of the setup of a call (dbg_fail_allocation(n, -4); debug builds only) in a
    //! copy of the call: fails the copy with std::bad_alloc as a failed allocation of the storage of a member that the
    //! copy copied would (qore#8071)
    DLLLOCAL void dbgFailCopy() const;
#endif

    //! makes a named call of a method for which a child class can have another variant resolved at run time by
    //! parameter name after the checks of its variant (qore#5990); returns 1 if it did
    DLLLOCAL int parseCommitVirtualNamedCall();

public:
    DLLLOCAL FunctionCallBase(QoreParseListNode* parse_args, QoreListNode* args = nullptr) : parse_args(parse_args),
            args(args) {
    }

    //! a copy of the call; the copy takes its references to the argument lists after every allocation of the copy,
    //! so that a failed allocation (std::bad_alloc) leaves no reference behind (qore#8071)
    DLLLOCAL FunctionCallBase(const FunctionCallBase& old) :
        variant(old.variant),
        receiver_type_info(old.receiver_type_info),
        type_param_instantiation(old.type_param_instantiation),
        explicit_type_args(old.explicit_type_args),
        parsed_arg_type_info(old.parsed_arg_type_info),
        explicit_runtime_type_param_instantiation(old.explicit_runtime_type_param_instantiation),
        runtime_arg_names(old.runtime_arg_names),
        has_explicit_type_args(old.has_explicit_type_args),
        variant_may_change(old.variant_may_change) {
#ifdef DEBUG
        dbgFailCopy();
#endif
        if (!old.explicit_parse_type_args.empty()) {
            copyExplicitParseTypeArgs(old.explicit_parse_type_args);
        }
        // cannot fail
        if (old.parse_args) {
            parse_args = old.parse_args->listRefSelf();
        }
        if (old.args) {
            args = old.args->listRefSelf();
        }
    }

    //! a copy of the call with the arguments \a n_args, which the copy takes over, also when the copy fails
    /** a failed allocation of the copy (std::bad_alloc) releases \a n_args before the exception leaves the
        constructor: the object is not constructed then, so its destructor does not run (qore#8071)
    */
    DLLLOCAL FunctionCallBase(const FunctionCallBase& old, QoreListNode* n_args) try : args(n_args),
            variant(old.variant), receiver_type_info(old.receiver_type_info),
            type_param_instantiation(old.type_param_instantiation),
            explicit_type_args(old.explicit_type_args),
            parsed_arg_type_info(old.parsed_arg_type_info),
            explicit_runtime_type_param_instantiation(old.explicit_runtime_type_param_instantiation),
            runtime_arg_names(old.runtime_arg_names),
            has_explicit_type_args(old.has_explicit_type_args),
            variant_may_change(old.variant_may_change) {
#ifdef DEBUG
        dbgFailCopy();
#endif
        if (!old.explicit_parse_type_args.empty()) {
            copyExplicitParseTypeArgs(old.explicit_parse_type_args);
        }
    } catch (...) {
        // the members are destroyed here; the argument list is released through the parameter
        qore_release_call_args(n_args);
        throw;
    }

    DLLLOCAL ~FunctionCallBase() {
        if (parse_args)
            parse_args->deref();
        if (args)
            args->deref(nullptr);
        for (QoreParseTypeInfo* pti : explicit_parse_type_args) {
            delete pti;
        }
    }

    DLLLOCAL const QoreParseListNode* getParseArgs() const { return parse_args; }

    DLLLOCAL const QoreListNode* getArgs() const { return args; }

    //! Transfers ownership of evaluated arguments to the caller for exception-aware cleanup
    DLLLOCAL QoreListNode* takeArgs() {
        QoreListNode* rv = args;
        args = nullptr;
        return rv;
    }

    //! the names of the arguments in source order of a named call resolved at run time by parameter name, if any
    DLLLOCAL const name_vec_t* getRuntimeArgNames() const { return runtime_arg_names; }

    //! allows the call to bind named arguments at run time; set before parseArgsVariant()
    DLLLOCAL void setAllowRuntimeArgNames() {
        allow_runtime_arg_names = true;
    }

    //! returns the variant of the call for the checks that a call node makes after parseArgsVariant(): the variant
    //! of the call, or the variant that the names of a named call resolved at run time select (qore#5990)
    DLLLOCAL const AbstractQoreFunctionVariant* getParseCheckVariant() const {
        return variant ? variant : named_bound_variant;
    }

    //! marks a call of a method that the class does not have, of the name of a member that can hold code; set before
    //! parseArgsVariant(): a named call binds its arguments at run time to the parameters of the member's code
    DLLLOCAL void setRuntimeNamedMemberCall() {
        runtime_named_member_call = true;
    }

    //! marks a call of a method dispatched on the class of the object; set before parseArgsVariant()
    DLLLOCAL void setVirtualNamedDispatch() {
        virtual_named_dispatch = true;
    }

    //! sets the names of the arguments in source order of a named call resolved at run time (AOT deserialization)
    /** a call resolved at run time by parameter name has no variant: a variant that the reader resolved from the types
        of the arguments is cleared (qore#5990)
    */
    DLLLOCAL void setRuntimeArgNames(name_vec_t&& names) {
        runtime_arg_names = qore_intern_call_arg_names(std::move(names));
        variant = nullptr;
        type_param_instantiation.clear();
    }

    //! sets the positions of the parameters of the arguments of a named call bound at parse time (AOT
    //! deserialization); the arguments must be set
    DLLLOCAL void setCallArgEvalMap(std::vector<size_t>&& source_to_param, size_t result_size);

    //! initializes the arguments of the call, which are then in the call's argument list, with their types in
    //! parseGetArgTypeInfo(); parseFindCallVariant() finds the variant of the call
    DLLLOCAL int parseInitCallArgs(QoreParseContext& parse_context, QoreParseCallArgs& call_args);

    //! finds the variant of the call of \a func for the arguments that parseInitCallArgs() initialized, and sets the
    //! type of the call in \a parse_context; ns can be nullptr if the function is a method
    DLLLOCAL int parseFindCallVariant(const QoreProgramLocation* loc, QoreParseContext& parse_context,
            QoreFunction* func, qore_ns_private* ns, QoreParseCallArgs& call_args,
            bool infer_class_receiver_from_args = false, const char* receiver_inference_call_desc = nullptr,
            bool dispatch_on_receiver = false, int64* out_call_flags = nullptr);

    // ns can be nullptr if the function is a method
    DLLLOCAL int parseArgsVariant(const QoreProgramLocation* loc, QoreParseContext& parse_context, QoreFunction* func,
            qore_ns_private* ns, bool infer_class_receiver_from_args = false,
            const char* receiver_inference_call_desc = nullptr, int64* out_call_flags = nullptr);

    DLLLOCAL const AbstractQoreFunctionVariant* getVariant() const {
        return variant;
    }

    DLLLOCAL const QoreTypeInfo* getReceiverTypeInfo() const {
        return receiver_type_info;
    }

    //! Returns true if a call can run another variant than getVariant(), as an argument's type is no fact
    /** The parser found the variant with the type of an argument that depends on a narrowed type (see
        ParseNode::hasNarrowedType()), and the function has more than one variant: the call takes the parser's variant
        first, and when that does not accept the value that the argument has then, it finds another one.  So nothing
        about the result of the call follows from the variant, such as its return type
    */
    DLLLOCAL bool variantMayChange() const {
        return variant_may_change;
    }

    //! Returns the types that the parser gave the arguments, by which it found the variant
    /** They are no facts about the values of the arguments: see qore_get_call_arg_value_type()
    */
    DLLLOCAL const type_vec_t& parseGetArgTypeInfo() const {
        return parsed_arg_type_info;
    }

    //! Returns parsed argument types for check_readonly_receiver_method_call(), or nullptr if the call uses a
    //! reordered positional CallArgEvalMap so all variants are checked conservatively (qore#10455)
    DLLLOCAL const type_vec_t* parseGetReadonlyCheckArgTypes() const;

    //! Populates \a out with parse_arg_always_has_value() for each argument of check_readonly_receiver_method_call()
    //! (qore#10455)
    DLLLOCAL void parseGetReadonlyCheckArgsWithValue(arg_value_vec_t& out) const;

    //! Raises a parse error if this method call, on a read-only receiver, can run a variant that is not const
    /** To be called after parseArgsVariant() (qore#10455)

        @param loc the location of the call
        @param name the name of the method for the error
        @param func the variants of the method

        @return 0 = OK, -1 = parse error raised
    */
    DLLLOCAL int parseCheckReadonlyReceiver(const QoreProgramLocation* loc, const char* name,
            const QoreFunction* func) const;

    //! Returns true if the type of the call is the declared return type of its variant, whatever its arguments are
    /** not the case for a return type that names type parameters, which the arguments can give, nor for a call that
        can run another variant (see variantMayChange())

        @param ti the type that parse initialization gave the call
    */
    DLLLOCAL bool parseTypeIsDeclaredReturnType(const QoreTypeInfo* ti) const;

    DLLLOCAL const QoreTypeParamInstantiation* getTypeParamInstantiation() const {
        return type_param_instantiation.empty() ? nullptr : &type_param_instantiation;
    }

    //! Returns the parse-time return type of a call of the given function (see parseArgsVariant())
    /** the type parameters of the callee are substituted with the instantiation of the call, or for a call resolved
        at run time, with its explicit type arguments, their bounds or auto (qore#5896, qore#6151); for a call resolved
        at run time, whose class context is not known here, the type is the union of the return types of all the
        variants, accessible to the call or not: the type that parseArgsVariant() gives the call, or a wider one (or
        nullptr); the type is not kept in the node, as each call made by the IR interpreter copies its node
    */
    DLLLOCAL const QoreTypeInfo* getCallReturnTypeInfo(QoreFunction* func) const;

    DLLLOCAL const QoreTypeParamInstantiation* getExplicitTypeParamInstantiation() const {
        if (!has_explicit_type_args) {
            return nullptr;
        }
        if (!explicit_runtime_type_param_instantiation.type_args.empty()) {
            return &explicit_runtime_type_param_instantiation;
        }
        if (!type_param_instantiation.type_args.empty()) {
            return &type_param_instantiation;
        }
        return nullptr;
    }

    DLLLOCAL bool hasExplicitTypeArgs() const {
        return has_explicit_type_args;
    }

    DLLLOCAL void setExplicitTypeArgs(ptype_vec_t&& type_args) {
        has_explicit_type_args = true;
        explicit_parse_type_args = std::move(type_args);
        explicit_type_args.clear();
        explicit_runtime_type_param_instantiation.clear();
    }

    DLLLOCAL void moveExplicitTypeArgsFrom(FunctionCallBase& old) {
        has_explicit_type_args = old.has_explicit_type_args;
        explicit_parse_type_args = std::move(old.explicit_parse_type_args);
        explicit_type_args = std::move(old.explicit_type_args);
        explicit_runtime_type_param_instantiation = std::move(old.explicit_runtime_type_param_instantiation);
        type_param_instantiation = std::move(old.type_param_instantiation);
        old.has_explicit_type_args = false;
        old.explicit_runtime_type_param_instantiation.clear();
        old.type_param_instantiation.clear();
    }

    DLLLOCAL void setVariant(const AbstractQoreFunctionVariant* v) {
        variant = v;
    }

    DLLLOCAL void setReceiverTypeInfo(const QoreTypeInfo* typeInfo) {
        receiver_type_info = typeInfo;
    }

    DLLLOCAL void setTypeParamInstantiation(QoreTypeParamInstantiation&& type_param_inst) {
        type_param_instantiation = std::move(type_param_inst);
    }

    DLLLOCAL void setExplicitTypeParamInstantiation(QoreTypeParamInstantiation&& type_param_inst) {
        has_explicit_type_args = true;
        explicit_runtime_type_param_instantiation = std::move(type_param_inst);
    }

    //! Resolves parse_args into evaluated args for AOT-deserialized nodes
    /** AOT EXPR_TREE deserialization creates nodes with parse_args that may contain
        unevaluated AST sub-expressions (e.g., StaticMethodCallNode). This method
        copies them into the evaluated args list, marking it as needing evaluation
        when any entry is an AST node. Must be called after deserialization.
    */
    DLLLOCAL void resolveParseArgs();

    DLLLOCAL int resolveExplicitTypeArgs(const QoreProgramLocation* loc);
};

//! Returns the parse-time type of an argument of a call as a fact about its value
/** This is the type that the parser gave the argument, unless it depends on a narrowed type (see
    ParseNode::hasNarrowedType()): then the value can have any type when the call is made, and the type is auto.  Code
    that makes a call without checking or converting its arguments must use this function

    @param arg_types the types that the parser gave the arguments (FunctionCallBase::parseGetArgTypeInfo())
    @param parse_args the arguments of the call before parse initialization, if any
    @param args the arguments of the call after parse initialization, if any
    @param i the index of the argument
*/
DLLLOCAL const QoreTypeInfo* qore_get_call_arg_value_type(const type_vec_t& arg_types,
        const QoreParseListNode* parse_args, const QoreListNode* args, size_t i);

//! Returns true if a call of the function with the given arguments can run another variant than the parser found
/** see FunctionCallBase::variantMayChange()

    @param func the function called; nullptr if it is not known
    @param parse_args the arguments of the call before parse initialization, if any
    @param args the arguments of the call after parse initialization, if any
*/
DLLLOCAL bool qore_call_args_may_change_variant(const QoreFunction* func, const QoreParseListNode* parse_args,
        const QoreListNode* args);

class AbstractFunctionCallNode : public ParseNode, public FunctionCallBase {
protected:
    // set to true if the arg list is a temporary list and can be destroyed when evaluating
    // such as when the node was created during background operation execution
    bool tmp_args = false;
    //! set to true for a background copy that is evaluated more than once
    /** A call in an operand that an operator of a background expression evaluates for each element (map, select,
        foldl, ...) is evaluated once per element; evaluating a temporary argument list consumes it, so each
        evaluation of such a copy uses a copy of the list (see getEvalTmpArgs())
    */
    bool reusable_tmp_args = false;

    DLLLOCAL virtual QoreValue evalImpl(bool& needs_deref, ExceptionSink* xsink) const = 0;

    //! returns the temporary argument list for one evaluation of the call
    /** @param holder holds the copy made for a reusable copy, if any, until the evaluation is complete

        @return the argument list to evaluate the call with
    */
    DLLLOCAL QoreListNode* getEvalTmpArgs(ReferenceHolder<QoreListNode>& holder) const {
        assert(tmp_args);
        if (!reusable_tmp_args || !args) {
            return args;
        }
        return copyEvalTmpArgs(holder);
    }

    //! returns a copy of the temporary arguments of a reusable copy of a call (see getEvalTmpArgs())
    DLLLOCAL QoreListNode* copyEvalTmpArgs(ReferenceHolder<QoreListNode>& holder) const;

    DLLLOCAL void doFlags(int64 flags) {
        if (flags & QCF_RET_VALUE_ONLY) {
            set_effect(false);
            set_effect_as_root(false);
        }
        if (flags & QCF_CONSTANT) {
            set_effect_as_root(false);
        }
    }

public:
    //! see FunctionCallBase::parseTypeIsDeclaredReturnType()
    DLLLOCAL virtual bool parseTypeDependsOnOperands(const QoreTypeInfo* ti) const {
        return !parseTypeIsDeclaredReturnType(ti);
    }

    DLLLOCAL AbstractFunctionCallNode(const QoreProgramLocation* loc, qore_type_t t, QoreParseListNode* n_args,
            bool needs_eval = true) : ParseNode(loc, t, needs_eval), FunctionCallBase(n_args) {
    }

    DLLLOCAL AbstractFunctionCallNode(const QoreProgramLocation* loc, qore_type_t t, QoreParseListNode* parse_args,
            QoreListNode* args, bool needs_eval = true) : ParseNode(loc, t, needs_eval), FunctionCallBase(parse_args,
            args) {
    }

    DLLLOCAL AbstractFunctionCallNode(const AbstractFunctionCallNode& old) : ParseNode(old), FunctionCallBase(old) {
    }

    DLLLOCAL AbstractFunctionCallNode(const AbstractFunctionCallNode& old, QoreListNode* n_args) : ParseNode(old),
            FunctionCallBase(old, n_args), tmp_args(true) {
    }

    //! marks the argument list as a temporary list of evaluated values that the call can take over (see tmp_args)
    DLLLOCAL void setTmpArgs() {
        tmp_args = true;
    }

    //! marks a background copy that is evaluated more than once; see reusable_tmp_args
    DLLLOCAL void setReusableTmpArgs() {
        assert(tmp_args);
        reusable_tmp_args = true;
    }

    DLLLOCAL virtual ~AbstractFunctionCallNode() {
        // there could be an object here in the case of a background expression
        if (args) {
            ExceptionSink xsink;
            args->deref(&xsink);
            args = nullptr;
        }
    }

    // ns can be nullptr if the function is a method
    DLLLOCAL int parseArgs(QoreParseContext& parse_context, QoreFunction* func, qore_ns_private* ns,
            bool infer_class_receiver_from_args = false, const char* receiver_inference_call_desc = nullptr) {
        int64 call_flags = QCF_NO_FLAGS;
        int err = parseArgsVariant(loc, parse_context, func, ns, infer_class_receiver_from_args,
            receiver_inference_call_desc, &call_flags);
        doFlags(call_flags);
        return err;
    }

    //! finds the variant of a call whose arguments parseInitCallArgs() initialized, as parseArgs() does (qore#7411)
    DLLLOCAL int parseArgsFindVariant(QoreParseContext& parse_context, QoreFunction* func, qore_ns_private* ns,
            QoreParseCallArgs& call_args) {
        int64 call_flags = QCF_NO_FLAGS;
        int err = parseFindCallVariant(loc, parse_context, func, ns, call_args, false, nullptr, false, &call_flags);
        doFlags(call_flags);
        return err;
    }

   DLLLOCAL virtual const char* getName() const = 0;
};

class NewObjectCallNode : public AbstractQoreNode, public FunctionCallBase {
public:
    DLLLOCAL NewObjectCallNode(const QoreClass* qc, QoreListNode* args = nullptr,
            const QoreTypeInfo* object_type_info = nullptr);

    //! Returns the class for the new object
    DLLLOCAL const QoreClass* getClass() const { return qc; }

    //! Returns the resolved instantiated object type, if one was explicit in the construction expression
    DLLLOCAL const QoreTypeInfo* getObjectTypeInfo() const { return object_type_info; }

protected:
    const QoreClass* qc;
    const QoreTypeInfo* object_type_info;

    using AbstractQoreNode::evalImpl;
    DLLLOCAL virtual QoreValue evalImpl(bool& needs_deref, ExceptionSink* xsink) const;
    DLLLOCAL virtual QoreValue evalImpl(RuntimeConfig& rc, bool& needs_deref, ExceptionSink* xsink) const;

    DLLLOCAL int getAsString(QoreString& str, int foff, ExceptionSink* xsink) const {
        str.sprintf("new object for class '%s'", qc->getName());
        return 0;
    }

    DLLEXPORT virtual QoreString* getAsString(bool& del, int foff, ExceptionSink* xsink) const {
        del = true;
        return new QoreStringMaker("new object for class '%s'", qc->getName());
    }

    DLLEXPORT virtual const char* getTypeName() const {
        return qc->getName();
    }

    DLLLOCAL virtual int parseInitImpl(QoreValue& val, QoreParseContext& parse_context) {
        assert(false);
        return 0;
    }

    DLLLOCAL virtual const QoreTypeInfo* getTypeInfo() const {
        return object_type_info ? object_type_info : qc->getTypeInfo();
    }

    DLLLOCAL virtual const char* getName() const {
        return "new-object";
    }

    DLLLOCAL virtual AbstractQoreNode* realCopy() const {
        return new NewObjectCallNode(qc, args ? args->listRefSelf() : nullptr, object_type_info);
    }

    DLLLOCAL virtual bool is_equal_soft(const AbstractQoreNode* v, ExceptionSink* xsink) const {
        return this == v;
    }

    DLLLOCAL virtual bool is_equal_hard(const AbstractQoreNode* v, ExceptionSink* xsink) const {
        return this == v;
    }
};

class FunctionCallNode : public AbstractFunctionCallNode {
public:
    DLLLOCAL FunctionCallNode(const FunctionCallNode& old, QoreListNode* args) : AbstractFunctionCallNode(old, args),
            fe(old.fe), pgm(old.pgm),
            aot_deferred_source_function(old.aot_deferred_source_function), finalized(old.finalized) {
    }

    DLLLOCAL FunctionCallNode(const QoreProgramLocation* loc, const FunctionEntry* f, QoreParseListNode* a)
            : AbstractFunctionCallNode(loc, NT_FUNCTION_CALL, a), fe(f) {
    }

    DLLLOCAL FunctionCallNode(const QoreProgramLocation* loc, const FunctionEntry* f, QoreListNode* a,
            QoreProgram* n_pgm) : AbstractFunctionCallNode(loc, NT_FUNCTION_CALL, nullptr, a), fe(f), pgm(n_pgm) {
    }

    // normal function call constructor
    DLLLOCAL FunctionCallNode(const QoreProgramLocation* loc, char* name, QoreParseListNode* a)
            : AbstractFunctionCallNode(loc, NT_FUNCTION_CALL, a), c_str(name) {
    }

    //! Evaluates the call with the evaluated arguments \a call_args, which it can take over, and returns an owned value
    /** The call that a copy of the node made with the arguments (FunctionCallNode(const FunctionCallNode&,
        QoreListNode*)) makes when it is evaluated, without the copy, which allocates: the IR interpreter's call of a
        function whose variant is matched at run time allocates nothing for the call (qore#8056).  \a call_args stays
        the caller's, which releases it when the call has returned.  Not for a call resolved at run time by parameter
        name (a RuntimeNamedFunctionCallNode).
    */
    DLLLOCAL QoreValue evalWithTmpArgs(QoreListNode* call_args, RuntimeConfig& rc, ExceptionSink* xsink) const;

    DLLLOCAL virtual ~FunctionCallNode() {
        printd(5, "FunctionCallNode::~FunctionCallNode(): fe: %p c_str: %p (%s) args: %p\n", fe, c_str,
            c_str ? c_str : "n/a", args);
        if (c_str)
            free(c_str);
    }

    DLLLOCAL virtual int getAsString(QoreString &str, int foff, ExceptionSink* xsink) const;
    DLLLOCAL virtual QoreString* getAsString(bool& del, int foff, ExceptionSink* xsink) const;

    // returns the type name as a c string
    DLLLOCAL virtual const char* getTypeName() const {
        return "function call";
    }

    DLLLOCAL QoreProgram* getProgram() const {
        return const_cast<QoreProgram*>(pgm);
    }

    //! returns a copy of the call with the given temporary arguments, of the class of this call and with its semantic
    //! policy (see qore_make_function_call())
    /** takes \a n_args over, also when the copy cannot be made (std::bad_alloc): it is released then (qore#8071)
    */
    DLLLOCAL virtual FunctionCallNode* copyWithArgs(QoreListNode* n_args) const;

    //! returns the call as a named call whose variant is resolved at run time by parameter name
    /** @param call a call whose runtime argument names are set; it is consumed (dereferenced), except when the new
        call cannot be allocated (std::bad_alloc): it is then left unchanged, still owned by the caller (qore#8071)

        @return a RuntimeNamedFunctionCallNode with the arguments, names and state of the call
    */
    DLLLOCAL static FunctionCallNode* makeRuntimeNamed(FunctionCallNode* call);

    DLLLOCAL int parseInitCall(QoreValue& val, QoreParseContext& parse_context);

    DLLLOCAL int parseInitFinalizedCall(QoreValue& val, QoreParseContext& parse_context);

    //! Parse-initializes this call as the replacement of another node and records its analysis on it
    /** A node that replaces itself with this call (a namespace-qualified call parsed as a static method call, a
        deferred AOT call) initializes it here instead of through ParseNode::parseInit(), which records the analysis
        - the known return type, for example - only on the node it was called on.  Without it, code generation sees
        no type for the call's value (qore#5977).
    */
    DLLLOCAL int parseInitReplacementCall(QoreValue& val, QoreParseContext& parse_context) {
        int rc = parseInitFinalizedCall(val, parse_context);
        // parseInitFinalizedCall() can replace this call in val and release it (a named call whose variant is
        // resolved at run time becomes a RuntimeNamedFunctionCallNode: makeRuntimeNamed()), so this call must not be
        // used after it: the analysis is recorded on the node that val holds, which is this call or its replacement
        ParseNode* call = dynamic_cast<ParseNode*>(val.getInternalNode());
        assert(call);
        if (call) {
            call->setParseAnalysis(parse_context.analysis);
        }
        return rc;
    }

    DLLLOCAL virtual const char* getName() const {
        return fe ? fe->getName() : c_str;
    }

    DLLLOCAL const QoreFunction* getFunction() const {
        return fe ? fe->getFunction() : nullptr;
    }

    //! Accessor for AOT serialization: lets the writer emit the
    //! namespace-qualified name of the resolved function so runtime
    //! deserialization finds the same target even when the caller's
    //! own scope declares a wrapper function of the same base name
    //! (e.g. `OMQ::substitute_env_vars` wrapping `Util::substitute_env_vars`
    //! — without the qualified emission, bare-name lookup at runtime
    //! resolved to the self-same wrapper and infinite-recursed).
    DLLLOCAL const FunctionEntry* getFunctionEntry() const {
        return fe;
    }

    DLLLOCAL void setAOTDeferredSourceFunction(const char* name) {
        aot_deferred_source_function = name ? name : "";
    }

    DLLLOCAL const char* getAOTDeferredSourceFunction() const {
        return aot_deferred_source_function.empty() ? nullptr : aot_deferred_source_function.c_str();
    }

    // FIXME: delete when unresolved function call node implemented properly
    DLLLOCAL char* takeName() {
        char* str = c_str;
        c_str = 0;
        return str;
    }

    // FIXME: delete when unresolved function call node implemented properly
    DLLLOCAL QoreParseListNode* takeParseArgs() {
        QoreParseListNode* rv = parse_args;
        parse_args = nullptr;
        return rv;
    }

    DLLLOCAL AbstractQoreNode* makeReferenceNodeAndDeref() {
        if (args) {
            parse_error(*loc, "argument given to call reference");
            return this;
        }

        assert(!fe);
        AbstractQoreNode* rv = makeReferenceNodeAndDerefImpl();
        deref();
        return rv;
    }

    DLLLOCAL virtual AbstractQoreNode* makeReferenceNodeAndDerefImpl();

    DLLLOCAL bool isFinalized() const {
        return finalized;
    }

    DLLLOCAL void setFinalized() {
        finalized = true;
    }

protected:
    const FunctionEntry* fe = nullptr;
    QoreProgram* pgm = nullptr;
    char* c_str = nullptr;
    std::string aot_deferred_source_function;
    // was this call enclosed in parentheses (in which case it will not be converted to a method call)
    bool finalized = false;

    using AbstractFunctionCallNode::evalImpl;
    DLLLOCAL virtual QoreValue evalImpl(bool& needs_deref, ExceptionSink* xsink) const;
    DLLLOCAL virtual QoreValue evalImpl(RuntimeConfig& rc, bool& needs_deref, ExceptionSink* xsink) const;

    template <bool LexicalInvocation>
    DLLLOCAL QoreValue evalImplInternal(RuntimeConfig& rc, bool& needs_deref, ExceptionSink* xsink) const;

    template <bool LexicalInvocation>
    DLLLOCAL QoreValue evalReusableTmpArgs(QoreFunction* func, QoreProgram* call_pgm, unsigned call_flags,
        RuntimeConfig& rc, ExceptionSink* xsink) const;

    DLLLOCAL QoreValue evalLexical(bool& needs_deref, ExceptionSink* xsink) const;
    DLLLOCAL QoreValue evalLexical(RuntimeConfig& rc, bool& needs_deref, ExceptionSink* xsink) const;
    //! evaluates a named call whose variant is resolved at run time by parameter name
    DLLLOCAL QoreValue evalNamed(QoreFunction* func, QoreProgram* call_pgm, RuntimeConfig& rc, unsigned call_flags,
            ExceptionSink* xsink) const;

    //! the Program to execute this call in (see evalImpl())
    DLLLOCAL QoreProgram* getCallProgram(RuntimeConfig& rc) const {
        QoreProgram* call_pgm = pgm ? pgm : ::getProgram();
        return call_pgm ? call_pgm : rc.getProgram();
    }

    DLLLOCAL FunctionCallNode(const QoreProgramLocation* loc, char* name, QoreParseListNode* a, qore_type_t n_type)
            : AbstractFunctionCallNode(loc, n_type, a), c_str(name), finalized(false) {
    }

    DLLLOCAL virtual int parseInitImpl(QoreValue& val, QoreParseContext& parse_context);

    DLLLOCAL virtual const QoreTypeInfo* getTypeInfo() const {
        return getCallReturnTypeInfo(fe ? fe->getFunction() : nullptr);
    }
};

//! a named function call whose variant is resolved at run time by parameter name
/** a class of its own, so that the evaluation of other function calls has no cost of it; the names of the arguments
    are in FunctionCallBase (getRuntimeArgNames()), which IR lowering, the JIT and AOT read
*/
class RuntimeNamedFunctionCallNode : public FunctionCallNode {
public:
    //! a copy of the call with the given arguments
    /** @param tmp true if the arguments are temporary (evaluated values), false for the arguments of the call as
        parsed
    */
    DLLLOCAL RuntimeNamedFunctionCallNode(const FunctionCallNode& old, QoreListNode* n_args, bool tmp = true)
            : FunctionCallNode(old, n_args) {
        assert(getRuntimeArgNames());
        tmp_args = tmp;
    }

    DLLLOCAL virtual FunctionCallNode* copyWithArgs(QoreListNode* n_args) const;

protected:
    using FunctionCallNode::evalImpl;
    DLLLOCAL virtual QoreValue evalImpl(bool& needs_deref, ExceptionSink* xsink) const;
    DLLLOCAL virtual QoreValue evalImpl(RuntimeConfig& rc, bool& needs_deref, ExceptionSink* xsink) const;
};

class ProgramFunctionCallNode : public FunctionCallNode {
public:
    DLLLOCAL ProgramFunctionCallNode(const QoreProgramLocation* loc, char* name, QoreParseListNode* a)
            : FunctionCallNode(loc, name, a, NT_PROGRAM_FUNC_CALL) {
    }

    DLLLOCAL virtual int parseInitImpl(QoreValue& val, QoreParseContext& parse_context) {
        return parseInitCall(val, parse_context);
    }

    DLLLOCAL virtual AbstractQoreNode* makeReferenceNodeAndDerefImpl();
};

//! Source-bound builtin invocation, selected at parse time; ordinary calls retain FunctionCallNode's entry.
template <typename Base>
class LexicalFunctionCallNode : public Base {
public:
    using Base::Base;

protected:
    QoreValue evalImpl(bool& needs_deref, ExceptionSink* xsink) const override {
        return this->evalLexical(needs_deref, xsink);
    }

    QoreValue evalImpl(RuntimeConfig& rc, bool& needs_deref, ExceptionSink* xsink) const override {
        return this->evalLexical(rc, needs_deref, xsink);
    }
};

template <typename Base = FunctionCallNode, typename... Args>
Base* qore_make_function_call(LexicalSemanticPolicy policy, Args&&... args) {
    return policy.isDefault() ? new Base(std::forward<Args>(args)...)
        : new LexicalFunctionCallNode<Base>(std::forward<Args>(args)...);
}

//! Raises the exception for a call of the method @a name on the object @a o that has been deleted, as the AST
//! interpreter raises it (issue #5784)
/** Through the method resolved at parse time (@a method of the class @a qc, with its variant if known) if @a o is an
    object of either class, or as the dynamic dispatch by name does otherwise; every execution mode uses it, so that
    they give the same message.
*/
DLLLOCAL void qore_raise_deleted_method_call(ExceptionSink* xsink, const QoreObject* o, const char* name,
        const QoreClass* qc, const QoreMethod* method, const AbstractQoreFunctionVariant* variant);

//! Raises the exception of a call of the method @a m on the object @a self that the call's arguments deleted, as the
//! AST interpreter raises it when it enters the method's code (issue #5824)
/** The variant is resolved with the arguments @a args (a list of the caller's, whose values the resolution can take
    over, as the call's would) as the call resolves it (NormalMethodFunction::evalMethodTmpArgs()), unless @a variant
    is given; the error of the resolution is raised if it fails, otherwise the error of the method's code, which names
    the class of the variant.  The compiled modes evaluate a call's arguments before the call: their check of the
    call's target after the arguments raises it instead of the call.  A static method called through the object
    (o.s()) is resolved as StaticMethodFunction::evalMethodTmpArgs() resolves it, with the object as the receiver of
    the call, and raises the error of qore_method_private::evalStaticOnObject() (issue #6056).
*/
DLLLOCAL void qore_raise_deleted_method_call_after_args(QoreObject* self, const QoreMethod& m,
        const AbstractQoreFunctionVariant* variant, QoreListNode* args, const qore_class_private* cctx,
        const QoreTypeParamInstantiation* explicit_type_param_instantiation, const name_vec_t* arg_names,
        ExceptionSink* xsink);

//! Raises the exception of a call by the name @a name on the object @a self that the call's arguments deleted, when
//! the class of the object has no method of that name (issue #6056)
/** The call is made to a member holding a call reference, to a pseudo-method of \<object\> or to methodGate(), as
    qore_eval_missing_method() chooses it before the arguments are evaluated.  The error is "cannot call
    <class>::<name>()", naming the class of the object, or "cannot call <class>::methodGate()", naming the class of
    methodGate(), for a class with methodGate() that has no pseudo-method of the name and no member of the name whose
    declared type can hold a call reference and that the call can read (an internal member only from a class context
    with access to it, as qore_eval_missing_method() reads it); it is raised before the variant of methodGate() is
    resolved.

    The members of a deleted object are gone in the compiled modes, which evaluate the arguments before the call: the
    error is chosen from the declaration of the member, and the AST interpreter raises the same error (also when it
    chose methodGate() because the member held no call reference), so that every mode raises the same error.
*/
DLLLOCAL void qore_raise_deleted_missing_method_call_after_args(QoreObject* self, const char* name,
        const qore_class_private* class_ctx, ExceptionSink* xsink);

//! Returns the node as a FunctionCallNode if it is one, otherwise nullptr
/** The same result as dynamic_cast<const FunctionCallNode*>(), from the node type: a FunctionCallNode has
    NT_FUNCTION_CALL and ProgramFunctionCallNode NT_PROGRAM_FUNC_CALL; its other subclasses keep the type of their
    base class (the lexical variants made by qore_make_function_call()) or of the call they copy
    (RuntimeNamedFunctionCallNode), and no other class has either type.  A dynamic_cast searches the class hierarchy
    with string comparisons of the type names, which is too slow for the interpreter's per-call paths.
*/
DLLLOCAL inline const FunctionCallNode* qore_get_function_call_node(const AbstractQoreNode* n) {
    if (!n) {
        return nullptr;
    }
    qore_type_t t = n->getType();
    // a plain function call is the common case: it is tested first
    const FunctionCallNode* rv = (__builtin_expect(t == NT_FUNCTION_CALL, 1) || t == NT_PROGRAM_FUNC_CALL)
        ? static_cast<const FunctionCallNode*>(n)
        : nullptr;
    assert(rv == dynamic_cast<const FunctionCallNode*>(n));
    return rv;
}

class AbstractMethodCallNode : public AbstractFunctionCallNode {
protected:
    // if a method pointer can be resolved at parse time, then the class
    // is used to compare the runtime class; if they are equal, then no search
    // is needed
    const QoreClass* qc;
    const QoreMethod* method;

    DLLLOCAL virtual int parseInitImpl(QoreValue& val, QoreParseContext& parse_context) = 0;

    DLLLOCAL virtual const QoreTypeInfo* getTypeInfo() const;

    //! Keeps the owned argument copy of a reusable background call out of the ordinary method-call frame.
    //! evaluates the arguments of a named call to a member holding code or to a pseudo-method of the object @a o,
    //! then checks the object again: arguments that deleted it raise the error of
    //! qore_raise_deleted_missing_method_call_after_args() (issue #6056)
    /** @return -1 if an exception was raised, 0 if not
    */
    DLLLOCAL int evalArgsCheckObject(QoreObject* o, const char* c_str, const qore_class_private* ctx,
            QoreListNodeEvalOptionalRefHolder& call_args, ExceptionSink* xsink) const;

    template <bool Lexical>
    DLLLOCAL QoreValue execReusableTmpArgs(LexicalSemanticPolicy policy, const QoreMethod& target,
            RuntimeConfig& rc, QoreObject* o, const qore_class_private* ctx,
            const AbstractQoreFunctionVariant* call_variant, ExceptionSink* xsink) const;

    //! the dynamic dispatch of execByNameImpl() with pre-evaluated arguments for a lookup that may hand a Program
    //! entry over to the call (qore_class_private::mayNeedCrossProgramDispatchEntry(), qore#8207)
    /** Out of line, so that the dispatch entry, which lives until the call returns, does not enlarge the frame of
        exec(), which is on the per-call path of interpreted code (tools/stack-usage-budgets.txt)
    */
    template <bool Lexical>
    DLLLOCAL QoreValue execByNameTmpArgsDispatchEntry(LexicalSemanticPolicy policy, QoreObject* o, const char* c_str,
            const qore_class_private* ctx, RuntimeConfig& rc, ExceptionSink* xsink) const;

public:
    DLLLOCAL AbstractMethodCallNode(const QoreProgramLocation* loc, qore_type_t t, QoreParseListNode* n_args,
            const QoreClass* n_qc = nullptr, const QoreMethod* m = nullptr)
            : AbstractFunctionCallNode(loc, t, n_args), qc(n_qc), method(m) {
    }

    DLLLOCAL AbstractMethodCallNode(const AbstractMethodCallNode& old) : AbstractFunctionCallNode(old), qc(old.qc),
            method(old.method) {
    }

    DLLLOCAL AbstractMethodCallNode(const AbstractMethodCallNode& old, QoreListNode* n_args)
            : AbstractFunctionCallNode(old, n_args), qc(old.qc), method(old.method) {
    }

    DLLLOCAL QoreValue exec(QoreObject* o, const char* cstr, const qore_class_private* ctx, ExceptionSink* xsink)
            const;

    DLLLOCAL QoreValue exec(LexicalSemanticPolicy policy, QoreObject* o, const char* cstr, const qore_class_private* ctx, ExceptionSink* xsink)
            const;

    template <bool Lexical>
    DLLLOCAL QoreValue execImpl(LexicalSemanticPolicy policy, QoreObject* o, const char* cstr, const qore_class_private* ctx, ExceptionSink* xsink)
            const;
    //! calls the method looked up by name in the class of the object, as execImpl() does when the method resolved at
    //! parse time does not apply (the location of the call must be set)
    template <bool Lexical>
    DLLLOCAL QoreValue execByNameImpl(LexicalSemanticPolicy policy, QoreObject* o, const char* cstr,
            const qore_class_private* ctx, RuntimeConfig& rc, ExceptionSink* xsink) const;
    //! sets the location of the call and calls execByNameImpl() out of line, so that the callers on the hot path of
    //! calls inline it only once (through execImpl())
    template <bool Lexical>
    DLLLOCAL QoreValue execByName(LexicalSemanticPolicy policy, QoreObject* o, const char* cstr,
            const qore_class_private* ctx, RuntimeConfig& rc, ExceptionSink* xsink) const;
    //! Raises the exception that exec() raises for an object that has been deleted before it evaluates the
    //! arguments (issue #5784)
    /** @return -1 if the exception was raised, 0 if the object is valid
    */
    DLLLOCAL int checkObject(QoreObject* o, const char* cstr, ExceptionSink* xsink) const;
    //! evaluates a named call of a method of an object resolved at run time by parameter name (qore#5990)
    /** the call is resolved as the call with positional arguments that it spells out: on the method of the class of
        the object (or \a m), whose classes are searched from the first, and the first class with a variant that
        accepts the names and the arguments is used

        @param policy the semantic policy of a legacy AST call (default for any other call)
        @param o the object
        @param m the method called (a call that names the class of the method, as Base::m() does, or the method of
        the class of the object), or nullptr to look it up by name in the class of the object
        @param cstr the name of the method
        @param ctx the class context of the call
    */
    DLLLOCAL QoreValue execNamed(LexicalSemanticPolicy policy, QoreObject* o, const QoreMethod* m, const char* cstr,
            const qore_class_private* ctx, RuntimeConfig& rc, ExceptionSink* xsink) const;

    DLLLOCAL const QoreClass* getClass() const {
        return qc;
    }

    DLLLOCAL const QoreMethod* getMethod() const {
        return method;
    }

    //! clears the class and the method set by parseSetClassAndMethod(), so that the call is resolved at run time by
    //! name on the class of the object
    DLLLOCAL void parseClearClassAndMethod() {
        qc = nullptr;
        method = nullptr;
    }

    //! the cache of the check of the call's target before its arguments (issue #5824)
    QoreCallTargetCheckCache check_cache;
};

class MethodCallNode : public AbstractMethodCallNode {
public:
    DLLLOCAL MethodCallNode(const QoreProgramLocation* loc, char* name, QoreParseListNode* n_args)
            : AbstractMethodCallNode(loc, NT_METHOD_CALL, n_args), c_str(name) {
        //printd(5, "MethodCallNode::MethodCallNode() this: %p name: '%s' args: %p (len: %d)\n", this, c_str, args,
        //    args ? args->size() : -1);
    }

    DLLLOCAL MethodCallNode(const QoreProgramLocation* loc, char* name, QoreListNode* n_args)
            : AbstractMethodCallNode(loc, NT_METHOD_CALL, nullptr), c_str(name) {
        args = n_args;
        tmp_args = true;
    }

    DLLLOCAL MethodCallNode(const MethodCallNode& old, QoreListNode* n_args)
            : AbstractMethodCallNode(old, n_args), c_str(old.c_str ? strdup(old.c_str) : nullptr),
            pseudo(old.pseudo), sourceTypeInfo(old.sourceTypeInfo) {
    }

    DLLLOCAL virtual ~MethodCallNode() {
        if (c_str)
            free(c_str);
    }

    template <bool Lexical, typename... Args>
    DLLLOCAL QoreValue execWithPolicy(LexicalSemanticPolicy policy, Args&&... args) const {
        if constexpr (Lexical) return exec(policy, std::forward<Args>(args)...);
        else return exec(std::forward<Args>(args)...);
    }

    template <bool Lexical, typename... Args>
    DLLLOCAL QoreValue execPseudoWithPolicy(LexicalSemanticPolicy policy, Args&&... args) const {
        if constexpr (Lexical) return execPseudo(policy, std::forward<Args>(args)...);
        else return execPseudo(std::forward<Args>(args)...);
    }

    using AbstractMethodCallNode::exec;
    DLLLOCAL QoreValue exec(QoreObject* o, ExceptionSink* xsink) const;

    DLLLOCAL QoreValue exec(LexicalSemanticPolicy policy, QoreObject* o, ExceptionSink* xsink) const;

    template <bool Lexical>
    DLLLOCAL QoreValue execImpl(LexicalSemanticPolicy policy, QoreObject* o, ExceptionSink* xsink) const;

    //! \a t is the type of \a n
    DLLLOCAL QoreValue execPseudo(const QoreValue n, qore_type_t t, ExceptionSink* xsink) const;

    DLLLOCAL QoreValue execPseudo(LexicalSemanticPolicy policy, const QoreValue n, qore_type_t t,
            ExceptionSink* xsink) const;

    template <bool Lexical>
    DLLLOCAL QoreValue execPseudoImpl(LexicalSemanticPolicy policy, const QoreValue n, qore_type_t t,
            ExceptionSink* xsink) const;
    //! evaluates a named call resolved at run time by parameter name on a value that is not an object: the call of
    //! a method of an object whose receiver has no value or another value at run time (see
    //! QoreDotEvalOperatorNode::evalWithBase())
    DLLLOCAL QoreValue execPseudoNamed(LexicalSemanticPolicy policy, const QoreValue n, ExceptionSink* xsink) const;

    DLLLOCAL virtual const char* getName() const {
        return c_str ? c_str : "copy";
    }

    //! gives the arguments of a call that is not initialized to the node that replaces the call
    DLLLOCAL QoreParseListNode* takeParseArgs() {
        QoreParseListNode* rv = parse_args;
        parse_args = nullptr;
        return rv;
    }

    DLLLOCAL const char* getRawName() const {
        return c_str;
    }

    DLLLOCAL virtual int getAsString(QoreString &str, int foff, ExceptionSink* xsink) const {
        str.sprintf("'%s' %smethod call (%p)", getName(), pseudo ? "pseudo " : "", this);
        return 0;
    }

    DLLLOCAL virtual QoreString* getAsString(bool& del, int foff, ExceptionSink* xsink) const {
        del = true;
        QoreString* rv = new QoreString();
        getAsString(*rv, foff, xsink);
        return rv;
    }

    DLLLOCAL char* takeName() {
        char* rv = c_str;
        c_str = 0;
        return rv;
    }

    // returns the type name as a c string
    DLLLOCAL virtual const char* getTypeName() const {
        return getStaticTypeName();
    }

    DLLLOCAL static const char* getStaticTypeName() {
        return "method call";
    }

    DLLLOCAL void parseSetClassAndMethod(const QoreClass* n_qc, const QoreMethod* n_method) {
        assert(!qc);
        assert(!method);
        qc = n_qc;
        method = n_method;
        assert(qc);
        assert(method);
    }

    DLLLOCAL void setPseudo(const QoreTypeInfo* pti) {
        assert(!pseudo && !pseudoTypeInfo);
        pseudo = true;
        pseudoTypeInfo = pti;
    }

    DLLLOCAL bool isPseudo() const {
        return pseudo;
    }

    DLLLOCAL const QoreTypeInfo* getPseudoTypeInfo() const {
        return pseudoTypeInfo;
    }

    //! Returns true if the pseudo-method that the parse-time resolution bound can be called on a value of type \a t
    /** It can if the pseudo-class of the type is its class or inherits it; the value of a builtin whose declared type
        is wrong can be of another type, whose pseudo-class then finds the method by name (qore#6813).  The last type
        that was accepted is kept, so the check of a value of that type is a comparison
    */
    DLLLOCAL bool pseudoAcceptsType(qore_type_t t) const {
        return t == pseudo_accepted_type.load(std::memory_order_relaxed) || pseudoAcceptsTypeSlow(t);
    }

    //! Sets the source type info (type of object the method is called on)
    /** Used for iterator element type inference in map operators
    */
    DLLLOCAL void setSourceType(const QoreTypeInfo* ti) {
        sourceTypeInfo = ti;
        setReceiverTypeInfo(ti);
    }

    //! Returns the source type info (type of object the method is called on)
    DLLLOCAL const QoreTypeInfo* getSourceType() const {
        return sourceTypeInfo;
    }

protected:
    char* c_str;
    const QoreTypeInfo* pseudoTypeInfo = nullptr;
    const QoreTypeInfo* sourceTypeInfo = nullptr;  //!< type of object the method is called on
    //! the last type of a value that the pseudo-method was accepted for (see pseudoAcceptsType()); -1 if none
    mutable std::atomic<qore_type_t> pseudo_accepted_type{-1};
    bool pseudo = false;

    //! the part of pseudoAcceptsType() for a type that was not the last one accepted
    DLLLOCAL QORE_INTERN_NOINLINE bool pseudoAcceptsTypeSlow(qore_type_t t) const;

    using AbstractFunctionCallNode::evalImpl;
    DLLLOCAL virtual QoreValue evalImpl(bool& needs_deref, ExceptionSink* xsink) const {
        assert(false);
        return QoreValue();
    }

    // note that the class and method are set in QoreDotEvalOperatorNode::parseInitImpl()
    DLLLOCAL virtual int parseInitImpl(QoreValue& val, QoreParseContext& parse_context) {
        parse_context.typeInfo = nullptr;
        return parseArgs(parse_context, nullptr, nullptr);
    }
};

class SelfFunctionCallNode : public AbstractMethodCallNode {
public:
    DLLLOCAL SelfFunctionCallNode(const QoreProgramLocation* loc, char* n, QoreParseListNode* n_args)
            : AbstractMethodCallNode(loc, NT_SELF_CALL, n_args, parse_get_class()), ns(n), is_copy(false) {
    }

    //! creates a call of a resolved method, as the AOT runtime does for the calls of compiled code
    /** issue #5933: the call of an abstract method is dispatched by name on the class of the object, as when it is
        parsed (see parseInitImpl())
    */
    DLLLOCAL SelfFunctionCallNode(const QoreProgramLocation* loc, char* n, QoreParseListNode* n_args,
            const QoreMethod* m, const QoreClass* n_qc, const qore_class_private* class_ctx);

    DLLLOCAL SelfFunctionCallNode(const QoreProgramLocation* loc, char* n, QoreParseListNode* n_args,
            const QoreClass* n_qc, bool n_is_copy = false)
            : AbstractMethodCallNode(loc, NT_SELF_CALL, n_args, n_qc), ns(n), is_copy(n_is_copy) {
    }

    DLLLOCAL SelfFunctionCallNode(const QoreProgramLocation* loc, char* n, QoreParseListNode* n_args,
            const QoreClass* n_qc, const qore_class_private* n_class_ctx, bool n_is_copy = false)
            : AbstractMethodCallNode(loc, NT_SELF_CALL, n_args, n_qc), ns(n),
              class_ctx(n_class_ctx), is_copy(n_is_copy) {
    }

    DLLLOCAL SelfFunctionCallNode(const QoreProgramLocation* loc, NamedScope* n_ns, QoreParseListNode* n_args)
            : AbstractMethodCallNode(loc, NT_SELF_CALL, n_args, parse_get_class()), ns(n_ns), is_copy(false) {
    }

    DLLLOCAL SelfFunctionCallNode(const SelfFunctionCallNode& old, QoreListNode* n_args)
            : AbstractMethodCallNode(old, n_args), ns(old.ns), class_ctx(old.class_ctx),
              is_copy(old.is_copy), is_abstract(old.is_abstract), sandbox_super_variant(old.sandbox_super_variant) {
    }

    //! Evaluates the call with the evaluated arguments @a call_args, as a copy of this node with them does
    /** For the calls that the IR interpreter makes with arguments it evaluated: an unqualified call of a method
        found from the class of the object, with positional arguments; the arguments are not taken (the caller
        releases them).  No copy of the node is made: its copy is several hundred bytes, which a recursion of such
        calls had on the stack at every level.

        @return true if the call was made (with \a rv its result or an exception in \a xsink), false if it is one
        that only a copy of the node makes (a copy() call, a qualified or named call, one of a method not found, or
        one that needs a cross-Program dispatch entry); the steps follow evalCommon(), execImpl() and
        execByNameImpl(), which a change of those must follow (#5578)
    */
    DLLLOCAL bool tryEvalTmpArgs(QoreListNode* call_args, QoreValue& rv, ExceptionSink* xsink) const;

    DLLLOCAL int parseInitCall(QoreValue& val, QoreParseContext& parse_context);

    DLLLOCAL virtual ~SelfFunctionCallNode() {
    }

private:
    //! the checks and the resolution of the method made once the variant of the call is found
    DLLLOCAL int parseInitCallResolved(QoreParseContext& parse_context, int err);

    //! binds the method of a call deferred by parseInitCall() once the abstract methods are resolved (qore#7411)
    DLLLOCAL int parseDeferredMethodBind(QoreParseContext& parse_context, QoreParseCallArgs& call_args);

public:

    DLLLOCAL virtual const char* getTypeName() const {
        return "in-object method call";
    }

    DLLLOCAL virtual const char* getName() const {
        return ns.ostr;
    }


    DLLLOCAL QoreValue evalLexical(bool& needs_deref, ExceptionSink* xsink) const;
    DLLLOCAL QoreValue evalLexical(RuntimeConfig& rc, bool& needs_deref, ExceptionSink* xsink) const {
        return evalImpl(getSemanticPolicy(), rc, needs_deref, xsink);
    }
    using AbstractFunctionCallNode::evalImpl;
    DLLLOCAL virtual QoreValue evalImpl(bool& needs_deref, ExceptionSink* xsink) const;
    DLLLOCAL virtual QoreValue evalImpl(RuntimeConfig& rc, bool& needs_deref, ExceptionSink* xsink) const;

    DLLLOCAL QoreValue evalImpl(LexicalSemanticPolicy policy, RuntimeConfig& rc, bool& needs_deref, ExceptionSink* xsink) const;

    template <bool Lexical>
    DLLLOCAL QoreValue evalCommon(LexicalSemanticPolicy policy, RuntimeConfig& rc, bool& needs_deref, ExceptionSink* xsink) const;

    //! evaluates an override's call of the version of its base class in a class that sandboxed code declared (qore#6843)
    template <bool Lexical>
    DLLLOCAL QORE_INTERN_NOINLINE QoreValue evalSandboxSuperCall(LexicalSemanticPolicy policy, QoreObject* self,
            RuntimeConfig& rc, ExceptionSink* xsink) const;

    DLLLOCAL virtual int getAsString(QoreString &str, int foff, ExceptionSink* xsink) const;
    DLLLOCAL virtual QoreString* getAsString(bool& del, int foff, ExceptionSink* xsink) const;

    DLLLOCAL AbstractQoreNode* makeReferenceNodeAndDeref();

    DLLLOCAL bool hasSingleName() const {
        return ns.size() == 1;
    }

    DLLLOCAL const qore_class_private* getClassContext() const {
        return class_ctx;
    }

    DLLLOCAL bool isCopyCall() const {
        return is_copy;
    }

    DLLLOCAL bool isAbstractCall() const {
        return is_abstract;
    }

    //! returns the class that an AOT image records for the call, from which it restores the class of the call and its
    //! class context: the parse-time class, or, for an unqualified call of an abstract method, which has none (issue
    //! #3070), the class of the call
    DLLLOCAL const QoreClass* getRecordedClass() const;

    //! returns the name of the method without a class qualifier
    DLLLOCAL const char* getMethodName() const {
        return ns.getIdentifier();
    }

    //! returns true if the call of a normal (non-static) method needs the object of the starting code in a
    //! background thread
    /** @param obj the object of the starting code, if any

        A call without a method, which is an implicit copy() call or a call that the AOT runtime dispatches by name
        (issue #5917), is a call of a normal method unless its name resolves only to a static method: of the class
        that a qualified call names, or of the class of \a obj (or the class of the call if there is no object)
    */
    DLLLOCAL bool backgroundCallIsStatic(const QoreObject* obj) const;

    //! Marks a call to an abstract method, resolved at run time, as parseInitCall() marks it; for a call node rebuilt
    //! from an AOT image
    DLLLOCAL void setAbstractCall() {
        is_abstract = true;
        // an unqualified call has no parse-time class, so that the method is looked up by name in the class of the
        // object, with the class context of the call (issue #3070)
        if (ns.size() == 1) {
            qc = nullptr;
        }
    }

protected:
    NamedScope ns;
    const qore_class_private* class_ctx = nullptr;
    bool is_copy;
    bool is_abstract = false;
    //! an override's call of the version of its base class in a class that sandboxed code declared: the variant that
    //! the override overrides, which the call can select also if it is private (qore#6843)
    const AbstractQoreFunctionVariant* sandbox_super_variant = nullptr;

    DLLLOCAL virtual int parseInitImpl(QoreValue& val, QoreParseContext& parse_context);

    //! evaluates a qualified call without a method (one that the AOT runtime dispatches by name)
    template <bool Lexical>
    DLLLOCAL QoreValue evalUnresolvedQualified(LexicalSemanticPolicy policy, QoreObject* self,
            const qore_class_private* ctx, RuntimeConfig& rc,
            ExceptionSink* xsink) const;
};

//! Used in arguments background expressions to ensure that the object context is set for the call
/** issue #4344: https://github.com/qorelanguage/qore/issues/4344
*/
class SetSelfFunctionCallNode : public SelfFunctionCallNode {
public:
    DLLLOCAL SetSelfFunctionCallNode(const SelfFunctionCallNode& old, QoreListNode* n_args);

    //! copies a background copy of a self call, with the object and the class of the copied call
    /** A background expression nested in a background expression copies the copies that the outer one made, in the
        thread of the outer one, which has no object of its own: the object of the starting code is the one that the
        copied call holds (qore#5971)
    */
    DLLLOCAL SetSelfFunctionCallNode(const SetSelfFunctionCallNode& old, QoreListNode* n_args);

    //! returns the object of the starting code that the copy holds
    DLLLOCAL QoreObject* getSelf() const {
        return self;
    }

    using AbstractFunctionCallNode::evalImpl;
    DLLLOCAL virtual QoreValue evalImpl(bool& needs_deref, ExceptionSink* xsink) const;
    DLLLOCAL virtual QoreValue evalImpl(RuntimeConfig& rc, bool& needs_deref, ExceptionSink* xsink) const;

    DLLLOCAL QoreValue evalLexical(bool& needs_deref, ExceptionSink* xsink) const;
    DLLLOCAL QoreValue evalLexical(RuntimeConfig& rc, bool& needs_deref, ExceptionSink* xsink) const;

protected:
    QoreObject* self;
    const qore_class_private* cls;
    //! true until the reference to \a self is released: by evalImpl() after the call (unless the copy is evaluated
    //! more than once; see reusable_tmp_args), or by derefImpl()
    mutable bool deref_self = true;

    //! releases the reference to \a self if the call was not made
    /** A background copy whose thread cannot be created, or that is released for any other reason without being
        evaluated, still holds the reference that the constructor took; this is called when the last reference to the
        node is released, however the node is released
    */
    DLLLOCAL virtual bool derefImpl(ExceptionSink* xsink);
};

class StaticMethodCallNode : public AbstractFunctionCallNode {
protected:
    NamedScope* scope = nullptr;
    const QoreMethod* method = nullptr;

    using AbstractFunctionCallNode::evalImpl;
    DLLLOCAL virtual QoreValue evalImpl(bool& needs_deref, ExceptionSink* xsink) const;
    DLLLOCAL virtual QoreValue evalImpl(RuntimeConfig& rc, bool& needs_deref, ExceptionSink* xsink) const;

    DLLLOCAL QoreValue evalImpl(LexicalSemanticPolicy policy, RuntimeConfig& rc, bool& needs_deref, ExceptionSink* xsink) const;

    template <bool Lexical>
    DLLLOCAL QoreValue evalCommon(LexicalSemanticPolicy policy, RuntimeConfig& rc, bool& needs_deref, ExceptionSink* xsink) const;

    DLLLOCAL virtual int parseInitImpl(QoreValue& val, QoreParseContext& parse_context);

    DLLLOCAL virtual const QoreTypeInfo* getTypeInfo() const;

    DLLLOCAL QoreValue evalLexical(bool& needs_deref, ExceptionSink* xsink) const;
    DLLLOCAL QoreValue evalLexical(RuntimeConfig& rc, bool& needs_deref, ExceptionSink* xsink) const {
        return evalImpl(getSemanticPolicy(), rc, needs_deref, xsink);
    }
    //! evaluates a named call resolved at run time by parameter name
    DLLLOCAL QoreValue evalNamed(LexicalSemanticPolicy policy, RuntimeConfig& rc, ExceptionSink* xsink) const;

    //! reports an unresolved target without keeping diagnostic string storage in ordinary call frames
    DLLLOCAL QoreValue evalUnresolved(ExceptionSink* xsink) const;

public:
    DLLLOCAL StaticMethodCallNode(const QoreProgramLocation* loc, NamedScope* n_scope, QoreParseListNode* args)
            : AbstractFunctionCallNode(loc, NT_STATIC_METHOD_CALL, args), scope(n_scope) {
    }

    // used when copying (for background expressions with processed arguments)
    DLLLOCAL StaticMethodCallNode(const StaticMethodCallNode& old, QoreListNode* args)
            : AbstractFunctionCallNode(old, args), scope(old.scope ? old.scope->copy() : nullptr),
            method(old.method) {
    }

    DLLLOCAL StaticMethodCallNode(const QoreProgramLocation* loc, const QoreMethod* m, QoreParseListNode* args)
            : AbstractFunctionCallNode(loc, NT_STATIC_METHOD_CALL, args), method(m) {
    }

    //! Sets the receiver of an implicit call in a method to a static method of a generic base class (issue #5769)
    DLLLOCAL void setReceiverTypeInfo(const QoreTypeInfo* ti) {
        receiver_type_info = ti;
    }

    DLLLOCAL virtual ~StaticMethodCallNode() {
        delete scope;
    }

    DLLLOCAL const QoreMethod* getMethod() const {
        return method;
    }

    DLLLOCAL std::string getClassPath() const;

    DLLLOCAL virtual int getAsString(QoreString &str, int foff, ExceptionSink* xsink) const {
        std::string class_path = getClassPath();
        str.sprintf("static method call %s::%s() (%p)", class_path.c_str(), getName(), this);
        return 0;
    }

    DLLLOCAL virtual QoreString* getAsString(bool& del, int foff, ExceptionSink* xsink) const {
        del = true;
        QoreString* rv = new QoreString();
        getAsString(*rv, foff, xsink);
        return rv;
    }

    DLLLOCAL virtual const char* getName() const {
        return method ? method->getName() : (scope ? scope->getIdentifier() : "");
    }

    // returns the type name as a c string
    DLLLOCAL virtual const char* getTypeName() const {
        return getStaticTypeName();
    }

    DLLLOCAL AbstractQoreNode* makeReferenceNodeAndDeref();

    DLLLOCAL static const char* getStaticTypeName() {
        return "static method call";
    }

    DLLLOCAL NamedScope* takeScope() {
        NamedScope* rv = scope;
        scope = 0;
        return rv;
    }

    DLLLOCAL QoreParseListNode* takeParseArgs() {
        QoreParseListNode* rv = parse_args;
        parse_args = nullptr;
        return rv;
    }
};

//! Returns the node as a SelfFunctionCallNode if it is one, otherwise nullptr
/** The same result as dynamic_cast<const SelfFunctionCallNode*>(), from the node type: only SelfFunctionCallNode's
    constructors give NT_SELF_CALL, and its subclasses keep it (SetSelfFunctionCallNode copies a self call; the
    lexical variants made by qore_make_function_call() keep the type of their base class).  A dynamic_cast searches
    the class hierarchy with string comparisons of the type names, which is too slow for the per-call paths.
*/
DLLLOCAL inline const SelfFunctionCallNode* qore_get_self_function_call_node(const AbstractQoreNode* n) {
    const SelfFunctionCallNode* rv = (n && n->getType() == NT_SELF_CALL)
        ? static_cast<const SelfFunctionCallNode*>(n)
        : nullptr;
    assert(rv == dynamic_cast<const SelfFunctionCallNode*>(n));
    return rv;
}

//! Returns the node as a StaticMethodCallNode if it is one, otherwise nullptr
/** The same result as dynamic_cast<const StaticMethodCallNode*>(), from the node type: only StaticMethodCallNode's
    constructors give NT_STATIC_METHOD_CALL, and its lexical variants made by qore_make_function_call() keep it.  A
    dynamic_cast searches the class hierarchy with string comparisons of the type names, which is too slow for the
    per-call paths.
*/
DLLLOCAL inline const StaticMethodCallNode* qore_get_static_method_call_node(const AbstractQoreNode* n) {
    const StaticMethodCallNode* rv = (n && n->getType() == NT_STATIC_METHOD_CALL)
        ? static_cast<const StaticMethodCallNode*>(n)
        : nullptr;
    assert(rv == dynamic_cast<const StaticMethodCallNode*>(n));
    return rv;
}

#endif
