/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    BuiltinFunction.h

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

#ifndef _QORE_BUILTINFUNCTION_H

#define _QORE_BUILTINFUNCTION_H

#include <vector>
#include <string>

#include "qore/intern/QoreAllocFailure.h"

class BCList;
class BCEAList;

//! Calls the implementation of a builtin function or method and returns its result
/** Builtin code can raise an exception and still return a value: strtoint(), for example, returns the clamped value
    of an out-of-range number with its \c STRTOINT-ERROR exception.  A value returned with an exception is never
    used, and the execution engines treat a call that raised an exception as one that returned no value: the IR
    interpreter, for one, releases the result of a call only when the call raised no exception.  The value is
    therefore released here, where the builtin code returns, so that no caller receives a value with an exception
    raised by the call.

    An exception raised before the call is not the call's, so the result is returned unchanged in that case.

    @param xsink the exception sink of the call; must not be null
    @param call calls the builtin implementation and returns its result
*/
template <typename F>
DLLLOCAL QoreValue qore_eval_builtin_call(ExceptionSink* xsink, F&& call) {
    assert(xsink);
    bool prior_exception = static_cast<bool>(*xsink);
    QoreValue rv;
    try {
        rv = call();
    } catch (const std::bad_alloc&) {
        // the memory that the builtin code needed could not be allocated: the call fails with a Qore exception, which
        // the calling code can catch, and the process goes on (qore#7466)
        qore_raise_allocation_failure(xsink, "a call of builtin code");
        return QoreValue();
    }
    if (!prior_exception && *xsink) {
        rv.discard(xsink);
        return QoreValue();
    }
    return rv;
}

//! returns a copy of the arguments \a args of builtin code in which each list and hash that a weak reference
//! designates, and each container on the path to one, is a copy; nullptr if there is none or with an exception raised
/** Other threads change such a container in place, whatever holds it, while the builtin code reads it (qore#9670).
    It has the lock of these changes while it copies, so that the arguments are read at one time.
*/
DLLLOCAL QORE_INTERN_NOINLINE __attribute__((cold)) QoreListNode* qore_weak_read_args(const QoreListNode* args,
        ExceptionSink* xsink);

//! the arguments that builtin code is called with: see qore_weak_read_args()
/** Costs one test of the global count of designated containers for each call while there is none.  If an exception was
    raised in the sink, the builtin code must not be called.
*/
class QoreBuiltinArgs {
public:
    //! \a by_identity is read only once a container was pinned: true for code that gets the caller's containers, as it
    //! only tests which container an argument is (<hash>::isSame()), or marks the containers that the caller stores
    //! and reads them under the weak lock (the registration checks of SandboxManager)
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE QoreBuiltinArgs(const QoreListNode* args, ExceptionSink* xsink,
            const bool& by_identity = NotByIdentity)
            : args(args), xsink(xsink) {
        if (args && qore_weak_ever_pinned.load(std::memory_order_seq_cst) && !by_identity) [[unlikely]] {
            copy = qore_weak_read_args(args, xsink);
            if (copy) {
                this->args = copy;
            }
        }
    }

    DLLLOCAL QORE_INTERN_ALWAYS_INLINE ~QoreBuiltinArgs() {
        if (copy) [[unlikely]] {
            copy->deref(xsink);
        }
    }

    DLLLOCAL const QoreListNode* operator*() const {
        return args;
    }

    QoreBuiltinArgs(const QoreBuiltinArgs&) = delete;
    QoreBuiltinArgs& operator=(const QoreBuiltinArgs&) = delete;

private:
    static constexpr bool NotByIdentity = false;

    const QoreListNode* args;
    QoreListNode* copy = nullptr;
    ExceptionSink* const xsink;
};

class BuiltinSignature : public AbstractFunctionSignature {
public:
    DLLLOCAL BuiltinSignature(bool extra_args, const QoreTypeInfo* n_returnTypeInfo, const type_vec_t& n_typeList,
            const arg_vec_t& n_defaultArgList, const name_vec_t& n_names)
            : AbstractFunctionSignature(n_returnTypeInfo, n_typeList, n_defaultArgList, n_names, extra_args) {
        // the code of the variant is always given an argument list (qore#9594)
        builtin_arg_list = !typeList.empty() || extra_args;
        for (unsigned i = 0; i < typeList.size(); ++i) {
            bool hasDefaultArg = i < defaultArgList.size() && defaultArgList[i];
            if (QoreTypeInfo::hasType(typeList[i])) {
                ++num_param_types;
                if (!hasDefaultArg) {
                    ++min_param_types;
                }
            }

            str.append(QoreTypeInfo::getPath(typeList[i]));
            if (names.size() > i && !names[i].empty()) {
                str.append(" ");
                str.append(names[i]);
            }

            if (hasDefaultArg) {
                addDefaultArgument(str, defaultArgList[i]);
            }

            // add a comma to the signature string if it's not the last parameter
            if (i != (typeList.size() - 1)) {
                str.append(", ");
            }
        }
        if (extra_args) {
            if (!typeList.empty()) {
                str.append(", ");
            }
            str.append("...");
        }
    }

    DLLLOCAL virtual ~BuiltinSignature() {
    }

    DLLLOCAL virtual const QoreTypeInfo* parseGetReturnTypeInfo(int& err) const {
        return returnTypeInfo;
    }

    DLLLOCAL virtual const QoreParseTypeInfo* getParseParamTypeInfo(unsigned num) const {
        return nullptr;
    }
};

// the following defines the virtual functions that are common to all builtin variants
#define COMMON_BUILTIN_VARIANT_FUNCTIONS DLLLOCAL virtual int64 getFunctionality() const override {\
        const QoreClass* cls = getClass(); return functionality | (cls ? cls->getDomain() : 0);\
    } \
    DLLLOCAL int64 getUncontrolledApiEnforcedDomains() const override { \
        return (own_enforced || !getClass()) ? enforced_dom : -1; \
    } \
    DLLLOCAL virtual AbstractFunctionSignature* getSignature() const override { return const_cast<BuiltinSignature*>(&signature); } \
    DLLLOCAL QoreCallMatch matchCallArguments(const QoreCallMatchInput& input) const override { \
        return qore_match_default_call(this, &signature, input); \
    } \
    DLLLOCAL virtual CodeEvaluationHelper::PreparedCall prepareCallArguments(CodeEvaluationHelper& ceh, \
            const QoreFunction* func, const AbstractQoreFunctionVariant*& variant, bool is_copy, \
            const qore_class_private* cctx, QoreObject* self, bool runtime_resolved) const override { \
        return ceh.prepareCallArguments(func, variant, const_cast<BuiltinSignature*>(&signature), is_copy, cctx, \
            self, runtime_resolved); \
    } \
    DLLLOCAL virtual const QoreTypeInfo* parseGetReturnTypeInfo(int& err) const override { return signature.getReturnTypeInfo(); }

class QoreTypeDeclRefs;

//! see qore_thread_intern.h (not inlined)
DLLLOCAL QORE_INTERN_NOINLINE int64 qore_module_take_ambient_enforced_domains();

class BuiltinFunctionVariantBase {
public:
    BuiltinSignature signature;
    // functionality bitmap for parse restrictions
    int64 functionality;
    //! the restriction classes that the runtime of the variant enforces: the declaration of the module whose
    //! initialization created it, else 0 (qore#7832); a method's class decides for it
    int64 enforced_dom = qore_module_take_ambient_enforced_domains();
    //! true for a method that another module than the class's added: enforced_dom decides for it, not the class
    bool own_enforced = false;

    DLLLOCAL BuiltinFunctionVariantBase(int64 flags = 0, int64 functionality = QDOM_DEFAULT,
            const QoreTypeInfo* returnTypeInfo = nullptr, const type_vec_t& typeList = type_vec_t(),
            const arg_vec_t& defaultArgList = arg_vec_t(), const name_vec_t& names = name_vec_t()) :
            signature(flags & QCF_USES_EXTRA_ARGS, returnTypeInfo, typeList, defaultArgList, names),
            functionality(functionality) {
        //printd(5, "BuiltinFunctionVariantBase::BuiltinFunctionVariantBase() this=%p flags=%lld (%lld) functionality=%lld\n", this, flags, n_flags, functionality);
    }

    //! not copied: the signature is not copyable, and the references belong to the variant
    DLLLOCAL BuiltinFunctionVariantBase(const BuiltinFunctionVariantBase&) = delete;
    DLLLOCAL BuiltinFunctionVariantBase& operator=(const BuiltinFunctionVariantBase&) = delete;

    //! releases the references of refMortalDecls()
    DLLLOCAL ~BuiltinFunctionVariantBase();

    //! References the mortal declarations that the signature names, in addition to those already referenced
    //! (qore#7540)
    /** Called for the variants of the namespace functions that a Program owns (qore_root_ns_private::runtime_variants)
        when they become reachable from it and whenever a declaration of the Program becomes mortal, under its runtime
        namespace write lock: a mortal declaration (one that a binary module added to that Program at run time) is
        freed with its Program, but the variant can be copied into a child Program or imported into another Program,
        which hold no reference to it; the references keep the declarations that the variant's type checks read for as
        long as the variant lives.  The declarations of a static namespace or of a module are not referenced, and a
        variant that names no mortal declaration writes nothing.  Not called for methods, whose class holds the
        declarations that its signatures name.
    */
    DLLLOCAL void refMortalDecls();

    //! Returns true if the variant was added to a namespace that no Program owns (the static system namespace or the
    //! namespace of a module), whose Programs share it (qore#7540)
    DLLLOCAL bool isSharedOrigin() const {
        return shared_origin;
    }

    //! Records that the variant was added to a namespace that no Program owns
    DLLLOCAL void setSharedOrigin() {
        shared_origin = true;
    }

private:
    //! the mortal declarations that the signature names (refMortalDecls()), or nullptr
    QoreTypeDeclRefs* mortal_decl_refs = nullptr;
    //! true if the variant was added to a namespace that no Program owns (isSharedOrigin())
    bool shared_origin = false;
};

//! Returns a cold forwarding implementation for a core builtin, or nullptr. Used only at variant registration.
DLLLOCAL q_func_t qore_get_lexical_builtin(q_func_t func);

class BuiltinFunctionValueVariant : public AbstractQoreFunctionVariant, public BuiltinFunctionVariantBase {
protected:
    q_func_t func;

public:
    //! true for a function that must be given the caller's own lists and hashes: see QoreBuiltinArgs and
    //! qore_set_function_args_by_identity() (qore#9670)
    bool args_by_identity = false;

    DLLLOCAL BuiltinFunctionValueVariant(q_func_t m, int64 n_flags, int64 n_functionality,
            const QoreTypeInfo* n_returnTypeInfo = 0, const type_vec_t& n_typeList = type_vec_t(),
            const arg_vec_t& n_defaultArgList = arg_vec_t(), const name_vec_t& n_names = name_vec_t()) :
            AbstractQoreFunctionVariant(n_flags), BuiltinFunctionVariantBase(n_flags, n_functionality,
                    n_returnTypeInfo, n_typeList, n_defaultArgList, n_names), func(m) {
    }

    DLLLOCAL static BuiltinFunctionValueVariant* create(q_func_t func, int64 flags, int64 functionality,
            const QoreTypeInfo* return_type, const type_vec_t& types, const arg_vec_t& defaults,
            const name_vec_t& names);

    // the following defines the pure virtual functions that are common to all builtin variants
    COMMON_BUILTIN_VARIANT_FUNCTIONS

    DLLLOCAL virtual QoreValue evalFunction(ExceptionSink* xsink, CodeEvaluationHelper& ceh) const override {
        CodeContextHelper cch(xsink, CT_BUILTIN, ceh.getName());
        return qore_eval_builtin_call(xsink, [&]() -> QoreValue {
            QoreBuiltinArgs args(ceh.getArgs(), xsink, args_by_identity);
            if (*xsink) {
                return QoreValue();
            }
            return func(*args, ceh.getRuntimeConfig(), xsink);
        });
    }
};

//! Only forwarding builtins need a distinct body: their ordinary entry remains the inherited original body.
class LexicalForwardingFunctionVariant : public BuiltinFunctionValueVariant {
public:
    DLLLOCAL LexicalForwardingFunctionVariant(q_func_t func, q_func_t lexical_func, int64 flags,
            int64 functionality, const QoreTypeInfo* return_type, const type_vec_t& types,
            const arg_vec_t& defaults, const name_vec_t& names)
            : BuiltinFunctionValueVariant(func, flags, functionality, return_type, types, defaults, names),
              lexical_func(lexical_func) {
    }

    DLLLOCAL QoreValue evalLexicalFunction(ExceptionSink* xsink, CodeEvaluationHelper& ceh) const override {
        CodeContextHelper cch(xsink, CT_BUILTIN, ceh.getName());
        return qore_eval_builtin_call(xsink, [&]() -> QoreValue {
            QoreBuiltinArgs args(ceh.getArgs(), xsink, args_by_identity);
            if (*xsink) {
                return QoreValue();
            }
            return lexical_func(*args, ceh.getRuntimeConfig(), xsink);
        });
    }

private:
    const q_func_t lexical_func;
};

inline BuiltinFunctionValueVariant* BuiltinFunctionValueVariant::create(q_func_t func, int64 flags,
        int64 functionality, const QoreTypeInfo* return_type, const type_vec_t& types,
        const arg_vec_t& defaults, const name_vec_t& names) {
    if (q_func_t lexical_func = qore_get_lexical_builtin(func)) {
        return new LexicalForwardingFunctionVariant(func, lexical_func, flags, functionality, return_type,
            types, defaults, names);
    }
    return new BuiltinFunctionValueVariant(func, flags, functionality, return_type, types, defaults, names);
}

//! External function variable
/** @since %Qore 0.9.5
*/
class BuiltinFunctionExternalVariant : public AbstractQoreFunctionVariant, public BuiltinFunctionVariantBase {
protected:
    q_external_func_t func;
    void* ptr;

public:
    DLLLOCAL BuiltinFunctionExternalVariant(void* ptr, q_external_func_t m, int64 n_flags, int64 n_functionality,
        const QoreTypeInfo* n_returnTypeInfo = nullptr, const type_vec_t& n_typeList = type_vec_t(),
        const arg_vec_t& n_defaultArgList = arg_vec_t(), const name_vec_t& n_names = name_vec_t()) :
        AbstractQoreFunctionVariant(n_flags), BuiltinFunctionVariantBase(n_flags, n_functionality, n_returnTypeInfo,
            n_typeList, n_defaultArgList, n_names), func(m), ptr(ptr) {
    }

    // the following defines the pure virtual functions that are common to all builtin variants
    COMMON_BUILTIN_VARIANT_FUNCTIONS

    DLLLOCAL virtual QoreValue evalFunction(ExceptionSink* xsink, CodeEvaluationHelper& ceh) const override {
        CodeContextHelper cch(xsink, CT_BUILTIN, ceh.getName());
        return qore_eval_builtin_call(xsink, [&]() -> QoreValue {
            QoreBuiltinArgs args(ceh.getArgs(), xsink);
            if (*xsink) {
                return QoreValue();
            }
            return func(ptr, *args, ceh.getRuntimeConfig(), xsink);
        });
    }
};

//! Has the only variant of the builtin function \a name of \a ns given the caller's own lists and hashes, not copies of
//! those that weak references designate (see QoreBuiltinArgs); called once when the function is made (qore#9670)
/** Only for a function that does not read their contents, or that reads them as QoreWeakReadGuard describes
*/
DLLLOCAL void qore_set_function_args_by_identity(QoreNamespace& ns, const char* name);

#endif // _QORE_BUILTIN_FUNCTION
