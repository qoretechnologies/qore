/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    Function.h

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

#ifndef _QORE_FUNCTION_H

#define _QORE_FUNCTION_H

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "qore/intern/ParseWarnOptions.h"

#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "qore/intern/QoreJITException.h"
#include <qore/QoreSandboxManager.h>
#include "qore/intern/QoreListNodeEvalOptionalRefHolder.h"
#include "qore/intern/QoreParseTypeInfo.h"
#include "qore/intern/LexicalSemanticPolicy.h"
#include "qore/intern/QoreRetryableOnce.h"
#include "qore/intern/QoreDebugLiveCount.h"

class qore_class_private;
class QoreIRFunction;
struct QoreAOTContext;
struct QoreBackgroundHelperCode;
struct QoreAOTCallRefEntry;
struct QoreAOTLazyClosureIR;
struct QoreAOTLazyFunctionIR;
using JitFunctionPtr = uint64_t (*)(ExceptionSink*);
using AotFunctionPtr = uint64_t (*)(QoreAOTContext*, ExceptionSink*);
//! Enter a standard native body with its private root declarations visible to frame inspection.
DLLLOCAL uint64_t qore_aot_call_body(AotFunctionPtr fn, QoreAOTContext* ctx, ExceptionSink* xsink);

//! Bind the native entry once when the variant's context is published.
DLLLOCAL AotFunctionPtr qore_aot_bind_body(AotFunctionPtr fn, QoreAOTContext* ctx);

// these data structures are all private to the library

//! Ordinary calls carry no completion state; the empty policy adds no runtime check or argument storage.
struct QoreCallCompletion {
    static constexpr bool constructor = false;
    DLLLOCAL void capture(ExceptionSink*) const {}
};

//! Constructor-only observation after body/local cleanup and before implicit argument cleanup (#6086).
struct QoreConstructorCompletion {
    static constexpr bool constructor = true;
    bool& completed;
    DLLLOCAL void capture(ExceptionSink* xsink) const;
};

class MethodVariantBase;
class LocalVar;
class VarRefNode;
class BCAList;
class QoreOperatorNode;
class BarewordNode;
class QoreFunction;
class QoreTypeDeclRefs;

//! Returns true if a variant with the given number of parameters can take a call with the given number of arguments
//! at run time under strict arguments: it has no more arguments than parameters, or takes extra arguments (qore#6152)
DLLLOCAL bool qore_variant_takes_call_arity(unsigned num_args, unsigned nparams, bool uses_extra_args);

//! Returns true if a call that gives the first \a nargs parameters of the signature gives some but not all of its
//! parameters without a default value (see QCF_NO_PARTIAL_ARGS); called only for variants with that flag
DLLLOCAL bool qore_partial_call_args(const AbstractFunctionSignature* sig, size_t nargs);

//! Returns true if a named call that fills the given parameter positions gives some but not all of the parameters of
//! the signature without a default value (see QCF_NO_PARTIAL_ARGS); called only for variants with that flag
DLLLOCAL bool qore_partial_named_call_args(const AbstractFunctionSignature* sig, const std::vector<bool>& supplied);

//! Raises RUNTIME-OVERLOAD-ERROR and returns -1 if the variant, which the caller chose without a variant search (an
//! explicit variant of the C++ API or of reflection), has QCF_NO_PARTIAL_ARGS and the arguments give some but not all
//! of its parameters without a default value (qore#7990); returns 0 otherwise, also for no variant
/** The calls of variants chosen by the parse-time or run-time searches are not checked: the searches skip a variant
    with the flag for such a call, so a call that a variant was chosen for always gives it the arguments it was chosen
    with (no check runs on that path)
*/
DLLLOCAL int qore_check_chosen_variant_args(const AbstractQoreFunctionVariant* variant, const QoreListNode* args,
        const char* class_name, const char* name, ExceptionSink* xsink);
class qore_class_private;
class qore_ns_private;
class QoreClosureBase;
class UserSignature;

typedef std::vector<QoreParseTypeInfo*> ptype_vec_t;
typedef std::vector<LocalVar*> lvar_vec_t;
//! for each argument of a call, true if its expression always has a value of its type (see
//! parse_arg_always_has_value())
typedef std::vector<bool> arg_value_vec_t;

//! Returns true if the parse-initialized argument expression always has a value of its type at run time
/** Such an argument cannot have no value at run time when its type excludes it: a value, a list or hash expression, a
    constant, a call (whose return type is enforced), a new object, a closure or call reference, a local variable that
    is definitely assigned at the call (see VarRefNode::parseIsDefinitelyAssignedLocal()), and a conditional
    expression whose branches are such expressions.  A member, a global variable, a dereference and the other
    operators can have no value, as an unassigned member or a removed hash key has none.

    Two cases are not strict: a local variable assigned before a loop and removed later in its body is taken as
    assigned at a read earlier in the body, as the parse analyzes the body once, and a method call can call an
    overriding method whose return type accepts no value (a \c *int method overriding an \c int one).  At run time,
    a committed variant that its argument does not match because it has no value is resolved again
    (CodeEvaluationHelper::init()), so the call has the result of the AST interpreter's run-time resolution in these
    cases too.
*/
DLLLOCAL bool parse_arg_always_has_value(QoreValue arg);

class AbstractFunctionSignature {
public:
    DLLLOCAL AbstractFunctionSignature(const QoreTypeInfo* n_returnTypeInfo = nullptr)
            : returnTypeInfo(n_returnTypeInfo) {
    }

    DLLLOCAL AbstractFunctionSignature(const QoreTypeInfo* n_returnTypeInfo, const type_vec_t& n_typeList,
            const arg_vec_t& n_defaultArgList, const name_vec_t& n_names, bool varargs)
            : returnTypeInfo(n_returnTypeInfo), typeList(n_typeList), defaultArgList(n_defaultArgList),
                names(n_names), varargs(varargs) {
    }

    DLLLOCAL virtual ~AbstractFunctionSignature();

    // called at parse time to include optional type resolution
    DLLLOCAL const QoreTypeInfo* parseGetReturnTypeInfo() const {
        int err = 0;
        return parseGetReturnTypeInfo(err);
    }

    // called at parse time to include optional type resolution
    DLLLOCAL virtual const QoreTypeInfo* parseGetReturnTypeInfo(int& err) const = 0;

    DLLLOCAL virtual const QoreParseTypeInfo* getParseParamTypeInfo(unsigned num) const = 0;

    DLLLOCAL const QoreTypeInfo* getReturnTypeInfo() const {
        return returnTypeInfo;
    }

    //! returns true if the return type was not declared but implied by the parse options
    /** A user function or method without a declared return type returns \c nothing under PO_REQUIRE_TYPES or
        PO_REQUIRE_PROTOTYPES (UserSignature); the class signature leaves such a return type out, so that the same
        declaration parsed with and without these options is the same class (qore#7457)
    */
    DLLLOCAL bool returnTypeIsImplied() const {
        return implied_return_type;
    }

    DLLLOCAL const arg_vec_t& getDefaultArgList() const {
        return defaultArgList;
    }

    DLLLOCAL const type_vec_t& getTypeList() const {
        return typeList;
    }

    DLLLOCAL const name_vec_t& getParamNames() const {
        return names;
    }

    DLLLOCAL QoreValue evalDefaultArg(unsigned i, ExceptionSink* xsink) const {
        assert(i < defaultArgList.size());
        return defaultArgList[i].eval(xsink);
    }

    DLLLOCAL const char* getSignatureText() const {
        // made by resolve(), which the parse of a source and the loader of an AOT binary call for each signature (the
        // reader of an AOT closure makes it when it reads the closure); made here for a signature that is not
        // resolved yet
        if (str.empty() && (!typeList.empty() || varargs)) {
            addAbstractParameterSignature(str);
        }
        return str.c_str();
    }

    //! appends the key of the signature as an abstract variant (MethodVariantBase::getAbstractSignature())
    /** The parameter types (including their paths), const qualifiers, presence of default arguments by position,
        and declared ellipsis distinguish inherited method contracts. Parameter names and the values of defaults
        are not part of the key. Parsed and AOT-loaded declarations use the same representation (qore#7331, #7404).

        @return true if the key is made from the resolved types, false if from the parse types of a signature that
        is not resolved yet, in which case it is made again when the signature has been resolved
        (AbstractMethodMap::parseResolveSignatures())
    */
    DLLLOCAL virtual bool addAbstractSignatureKey(std::string& str) const {
        for (unsigned i = 0; i < typeList.size(); ++i) {
            if (i) {
                str.append(",");
            }
            if (isParamReadOnly(i)) {
                str.append("const ");
            }
            str.append(QoreTypeInfo::getPath(typeList[i]));
            if (hasDefaultArg(i)) {
                str.append("=");
            }
        }
        if (varargs) {
            str.append("...");
        }
        return true;
    }

    //! returns the text that identifies the signature in AOT references (qore#9119)
    /** It is the signature text, except that a date or time default spelled without a zone gives its civil fields as
        spelled, without the zone that each process resolves it in: the text is then the same when the provider is
        compiled (qcc, an AOT image) or parsed from source, in any zone and also where the zone normalizes the time
        (a DST gap).  The signature text keeps the zone for diagnostics.
    */
    DLLLOCAL std::string getAOTSignatureText() const {
        if (hasZonelessDateDefault()) {
            std::string rv;
            addParameterSignatureText(rv, true);
            return rv;
        }
        return getSignatureText();
    }

    //! returns true if the AOT reference text of the signature is the given text (see getAOTSignatureText())
    DLLLOCAL bool matchesAOTSignatureText(const char* sig_text) const {
        return hasZonelessDateDefault() ? getAOTSignatureText() == sig_text : !strcmp(getSignatureText(), sig_text);
    }

    //! returns true if a default argument is a date or time literal spelled without a zone (qore#9119)
    DLLLOCAL bool hasZonelessDateDefault() const {
        for (const QoreValue& arg : defaultArgList) {
            if (arg.getType() == NT_DATE && isZonelessDateDefault(arg)) {
                return true;
            }
        }
        return false;
    }

    //! returns true if the date default argument is a date or time literal spelled without a zone (qore#9119)
    DLLLOCAL static bool isZonelessDateDefault(QoreValue arg);

    DLLLOCAL virtual void addAbstractParameterSignature(std::string& str) const {
        addParameterSignatureText(str, false);
    }

    DLLLOCAL void addParameterSignatureText(std::string& str, bool aot_key) const {
        for (unsigned i = 0; i < typeList.size(); ++i) {
            if (isParamReadOnly(i)) {
                str.append("const ");
            }
            str.append(QoreTypeInfo::getPath(typeList[i]));
            const char* vname = getName(i);
            if (vname) {
                str.append(" ");
                str.append(vname);
            }
            if (hasDefaultArg(i)) {
                addDefaultArgument(str, defaultArgList[i], aot_key);
            }
            if (i != typeList.size() - 1) {
                str.append(", ");
            }
        }
        if (varargs) {
            if (!typeList.empty()) {
                str.append(", ");
            }
            str.append("...");
        }
    }

    DLLLOCAL unsigned numParams() const {
        return (unsigned)typeList.size();
    }

    //! Returns true for the signature of a builtin variant that declares parameters or reads extra arguments
    //! (QCF_USES_EXTRA_ARGS), whose code is always given an argument list (qore#9594)
    /** Set once by BuiltinSignature, so that a call tests one flag (CodeEvaluationHelper::setBuiltinNoArgs())
    */
    DLLLOCAL bool needsBuiltinArgList() const {
        return builtin_arg_list;
    }

    // number of params with type information
    DLLLOCAL unsigned getParamTypes() const {
        return num_param_types;
    }

    DLLLOCAL unsigned getMinParamTypes() const {
        return min_param_types;
    }

    DLLLOCAL const QoreTypeInfo* getParamTypeInfo(unsigned num) const {
        return num >= typeList.size() ? 0 : typeList[num];
    }

    //! The signature's cached answer is on every call path; scan types only on a cache miss.
    DLLLOCAL bool needsTypeParameterSubstitution() const {
        signed char cached = type_param_substitution_cache.load(std::memory_order_relaxed);
        return cached == -1 ? computeTypeParameterSubstitution() : cached != 0;
    }

    //! Set while parsing or loading a generic declaration, including parameters used only in its body.
    DLLLOCAL bool declaresTypeParameters() const {
        return declares_type_parameters;
    }

    DLLLOCAL void clearTypeParameterSubstitutionCache() const {
        type_param_substitution_cache.store(-1, std::memory_order_relaxed);
    }

    DLLLOCAL bool hasDefaultArg(unsigned i) const {
        return i >= defaultArgList.size() || !defaultArgList[i] ? false : true;
    }

    // adds a description of the given default argument to the signature string
    DLLEXPORT static void addDefaultArgument(std::string& str, QoreValue arg);
    //! adds a description of the given default argument; for an AOT reference if aot_key is true (qore#9119)
    DLLLOCAL static void addDefaultArgument(std::string& str, QoreValue arg, bool aot_key);

    DLLLOCAL const char* getName(unsigned i) const {
        return i < names.size() ? names[i].c_str() : 0;
    }

    //! Compares this signature with \a sig (an abstract method's signature)
    /** @param receiver if not nullptr, the class whose parameterized bases give the type arguments of the type
        parameters in \a sig: they are substituted before the types are compared (an abstract method of a generic class
        implemented in a subclass of a specialization; issue #5773)
    */
    DLLLOCAL bool compare(const AbstractFunctionSignature& sig, bool relaxed_match,
            const QoreTypeInfo* receiver, bool implements_abstract) const;

    DLLLOCAL bool hasVarargs() const {
        return varargs;
    }

    DLLLOCAL bool isParamReadOnly(unsigned i) const {
        return i < paramReadOnlyList.size() && paramReadOnlyList[i];
    }

    //! Returns the typed callable type of the signature (code<ReturnType(ParamTypes...)>), made once (qore#6660)
    /** Called at run time only, when the types of the signature are resolved: the type of a closure or call
        reference, and the fast check of a callable for the typed callable type it has.  The first call reads the types
        of the signature, whose declarations the caller keeps: see QoreSignatureTypeAccess
    */
    DLLLOCAL const QoreTypeInfo* getRuntimeCodeTypeInfo() const;

    //! Returns the type that getRuntimeCodeTypeInfo() returns if it has been made, otherwise nullptr
    /** The signature holds a reference to the type, which stays valid when the declarations that it names are freed
    */
    DLLLOCAL const QoreTypeInfo* getCachedRuntimeCodeTypeInfo() const {
        return reinterpret_cast<const QoreTypeInfo*>(runtime_code_type_cache.load(std::memory_order_acquire)
            & ~static_cast<uintptr_t>(1));
    }

    //! Returns true if a type of the signature is built on a declaration that can be freed before the signature is
    /** Only for the signatures of user code; decided when the types are set, as they cannot be read later without
        keeping the declarations
    */
    DLLLOCAL bool namesMortalDecls() const {
        return names_mortal_decls;
    }

protected:
    unsigned short num_param_types = 0,    // number of parameters that have type information
        min_param_types = 0;                // minimum number of parameters with type info (without default args)

    const QoreTypeInfo* returnTypeInfo;
    type_vec_t typeList;
    arg_vec_t defaultArgList;
    name_vec_t names;
    std::vector<uint8_t> paramReadOnlyList;

    // parameter signature string (lazy — see getSignatureText)
    mutable std::string str;

    // varargs flag
    bool varargs = false;

    //! the return type was not declared but implied by the parse options (see returnTypeIsImplied())
    bool implied_return_type = false;

    bool declares_type_parameters = false;
    //! a builtin signature with parameters or extra arguments (see needsBuiltinArgList())
    bool builtin_arg_list = false;
    //! see namesMortalDecls()
    bool names_mortal_decls = false;
    mutable std::atomic<signed char> type_param_substitution_cache {-1};
    //! the typed callable type of the signature; see getRuntimeCodeTypeInfo(); the low bit is set if the slot holds
    //! a reference to it, a mortal derived type (issue #6419); set once, released with the signature
    mutable std::atomic<uintptr_t> runtime_code_type_cache {0};
    //! the references to the mortal derived types of the signature: it lives with its variant, which can outlive its
    //! Program (a closure, an imported function), and its types are read then (issue #6419)
    QoreTypeRefSet type_refs;

    //! Takes references to the mortal derived types of the return and parameter types, once they are set
    DLLLOCAL void refSignatureTypes() {
        type_refs.add(returnTypeInfo);
        type_refs.add(typeList);
        checkMortalDecls(returnTypeInfo);
        checkMortalDecls(typeList);
    }

    //! Sets \a names_mortal_decls if \a ti is built on a declaration that can be freed before the signature
    DLLLOCAL void checkMortalDecls(const QoreTypeInfo* ti) {
        names_mortal_decls = names_mortal_decls || QoreTypeDeclRefs::namesMortal(ti);
    }

    DLLLOCAL void checkMortalDecls(const type_vec_t& types) {
        for (const QoreTypeInfo* ti : types) {
            checkMortalDecls(ti);
        }
    }

    DLLLOCAL QORE_INTERN_NOINLINE bool computeTypeParameterSubstitution() const;
};

struct QoreNamedArgBinding {
    std::vector<size_t> source_to_param;
    size_t result_size = 0;
    //! the variant whose parameter names the arguments are bound to; set if the binding is valid, also when the
    //! variant of the call is resolved at run time (see QoreFunction::parseFindVariantNamed())
    const AbstractQoreFunctionVariant* variant = nullptr;
    //! set if the variant of the call is resolved at run time by binding the arguments by name to each candidate
    //! variant, as the variants that could be selected name their parameters differently
    bool runtime_names = false;
};

//! marks the resolution of the signatures and hashdecls of an AOT binary by its loader in the current thread
/** The Programs that import a module share the variants of its functions and methods and its hashdecls, so the loader
    resolves their signatures (QoreFunction::resolveLoadedSignatures(), QoreFunction::resolvePendingSignatures()) and
    initializes the hashdecls (typed_hash_decl_private::parseInit()) while it loads the module; a debug build asserts
    that no other code does
*/
class QoreAOTLoadSignatureResolveHelper {
public:
#ifdef DEBUG
    DLLLOCAL QoreAOTLoadSignatureResolveHelper();
    DLLLOCAL ~QoreAOTLoadSignatureResolveHelper();

    //! returns true if the loader of an AOT binary resolves signatures in the current thread
    DLLLOCAL static bool active();
#endif
};

class UserSignatureTypeParamContextHelper {
public:
    DLLLOCAL UserSignatureTypeParamContextHelper(const UserSignature* sig);
    DLLLOCAL ~UserSignatureTypeParamContextHelper();

private:
    const UserSignature* old_sig;
    const UserSignature* old_declaration_sig;
};

DLLLOCAL const UserSignature* parse_get_declaration_signature();
DLLLOCAL const UserSignature* parse_get_signature_type_param_context();
DLLLOCAL const QoreTypeParamInstantiation* runtime_get_type_param_instantiation();
DLLLOCAL const QoreTypeParamInstantiation* runtime_set_type_param_instantiation(
    const QoreTypeParamInstantiation* inst);
//! The process-lifetime identity of a concrete generic specialization: the key of a variant's specialized IR
/** Each type is identified by its address with qore_get_type_identity_serial(): a type that is freed with its
    class, hashdecl or enum has that owner's serial, which no later type at the same address has, and every other type
    is never freed while the library is initialized.  Types of different Programs with the same path are therefore
    different keys, and a type freed with its Program never matches a later type allocated at its address.
*/
struct QoreGenericSpecializationKey {
    //! the concrete parameterized receiver type, if any
    const QoreTypeInfo* receiver = nullptr;
    //! qore_get_type_identity_serial() of \a receiver
    uint64_t receiver_serial = 0;
    //! the signature whose type parameters \a type_args instantiate, or nullptr if there are none
    const UserSignature* owner = nullptr;
    //! the function or method type arguments, each with its qore_get_type_identity_serial()
    std::vector<std::pair<const QoreTypeInfo*, uint64_t>> type_args;

    //! Makes the key of a specialization; the types must be live
    DLLLOCAL QoreGenericSpecializationKey(const QoreTypeInfo* receiver_type_info,
            const QoreTypeParamInstantiation* type_param_instantiation);
};

//! A specialization's identity as a call gives it, to look up its key without making one
struct QoreGenericSpecializationView {
    //! the concrete parameterized receiver type, if any; must be live
    const QoreTypeInfo* receiver;
    //! the function or method type arguments, or nullptr if there are none; the types must be live
    const QoreTypeParamInstantiation* inst;

    DLLLOCAL QoreGenericSpecializationView(const QoreTypeInfo* receiver_type_info,
            const QoreTypeParamInstantiation* type_param_instantiation)
            : receiver(receiver_type_info),
            inst(type_param_instantiation && !type_param_instantiation->empty() ? type_param_instantiation : nullptr) {
    }
};

//! Hashes specialization keys and views alike: the type addresses and the owner, not the serials
/** A key whose type was freed and a view of a later type at the same address hash alike; the serials tell them apart
    in QoreGenericSpecializationKeyEqual.
*/
struct QoreGenericSpecializationKeyHash {
    typedef void is_transparent;

    DLLLOCAL static size_t mix(size_t h, const void* p) {
        return (h ^ reinterpret_cast<uintptr_t>(p)) * 0x9e3779b97f4a7c15ULL;
    }

    DLLLOCAL size_t operator()(const QoreGenericSpecializationKey& k) const {
        size_t h = mix(mix(0, k.receiver), k.owner);
        for (const auto& i : k.type_args) {
            h = mix(h, i.first);
        }
        return h ^ (h >> 32);
    }

    DLLLOCAL size_t operator()(const QoreGenericSpecializationView& v) const {
        size_t h = mix(0, v.receiver);
        if (v.inst) {
            h = mix(h, v.inst->owner);
            for (const QoreTypeInfo* ti : v.inst->type_args) {
                h = mix(h, ti);
            }
        } else {
            h = mix(h, nullptr);
        }
        return h ^ (h >> 32);
    }
};

//! Compares specialization keys and views: the same types (addresses and identity serials) and owner
struct QoreGenericSpecializationKeyEqual {
    typedef void is_transparent;

    DLLLOCAL bool operator()(const QoreGenericSpecializationKey& a, const QoreGenericSpecializationKey& b) const {
        return a.receiver == b.receiver && a.receiver_serial == b.receiver_serial && a.owner == b.owner
            && a.type_args == b.type_args;
    }

    DLLLOCAL bool operator()(const QoreGenericSpecializationKey& a, const QoreGenericSpecializationView& b) const {
        if (a.receiver != b.receiver || a.receiver_serial != qore_get_type_identity_serial(b.receiver)) {
            return false;
        }
        if (!b.inst) {
            return !a.owner;
        }
        if (a.owner != b.inst->owner || a.type_args.size() != b.inst->type_args.size()) {
            return false;
        }
        const std::pair<const QoreTypeInfo*, uint64_t>* ai = a.type_args.data();
        for (const QoreTypeInfo* ti : b.inst->type_args) {
            if (ai->first != ti || ai->second != qore_get_type_identity_serial(ti)) {
                return false;
            }
            ++ai;
        }
        return true;
    }

    DLLLOCAL bool operator()(const QoreGenericSpecializationView& a, const QoreGenericSpecializationKey& b) const {
        return (*this)(b, a);
    }
};
//! A specialization's IR shared by its cache entry and the calls that run it (issue #5765)
struct QoreSpecializedIR {
    //! the references: the cache entry's and one per running call
    std::atomic<uint32_t> refs{1};
    //! the specialized IR, owned
    const QoreIRFunction* ir;

    DLLLOCAL QoreSpecializedIR(const QoreIRFunction* ir) : ir(ir) {
    }
};

//! Frees a specialization's IR when its last reference is released
DLLLOCAL void qore_free_specialized_ir(QoreSpecializedIR* s);

//! A reference to a specialization's IR (issue #5765)
/** The cache entry holds one, and a call holds one while it runs, so an entry can be removed while the specialization
    is running; the IR is freed with the last reference.
*/
class QoreSpecializedIRRef {
public:
    DLLLOCAL QoreSpecializedIRRef() = default;

    //! Takes the reference that \a s was made with
    DLLLOCAL explicit QoreSpecializedIRRef(QoreSpecializedIR* s) : s(s) {
    }

    DLLLOCAL QoreSpecializedIRRef(const QoreSpecializedIRRef& old) : s(old.s) {
        if (s) {
            s->refs.fetch_add(1, std::memory_order_relaxed);
        }
    }

    DLLLOCAL QoreSpecializedIRRef(QoreSpecializedIRRef&& old) : s(old.s) {
        old.s = nullptr;
    }

    DLLLOCAL ~QoreSpecializedIRRef() {
        reset();
    }

    DLLLOCAL QoreSpecializedIRRef& operator=(QoreSpecializedIRRef&& old) {
        if (this != &old) {
            reset();
            s = old.s;
            old.s = nullptr;
        }
        return *this;
    }

    QoreSpecializedIRRef& operator=(const QoreSpecializedIRRef&) = delete;

    DLLLOCAL const QoreIRFunction* get() const {
        return s ? s->ir : nullptr;
    }

    DLLLOCAL explicit operator bool() const {
        return s;
    }

    //! Returns the specialization without a reference
    DLLLOCAL QoreSpecializedIR* getEntry() const {
        return s;
    }

    //! Returns the reference to the caller, which must release it with qore_release_specialized_ir()
    DLLLOCAL QoreSpecializedIR* release() {
        QoreSpecializedIR* rv = s;
        s = nullptr;
        return rv;
    }

    DLLLOCAL void reset() {
        if (s) {
            if (s->refs.fetch_sub(1, std::memory_order_acq_rel) == 1) {
                qore_free_specialized_ir(s);
            }
            s = nullptr;
        }
    }

private:
    QoreSpecializedIR* s = nullptr;
};

//! Releases a reference returned by QoreSpecializedIRRef::release()
DLLLOCAL inline void qore_release_specialized_ir(QoreSpecializedIR* s) {
    QoreSpecializedIRRef ref(s);
}

//! Records the variant whose code \a func is in the helpers of the background expressions in \a func
/** Called for every function that can be run, when its IR is final and before it is published: a thread is not started
    with a helper whose variant was not recorded (see QoreIRFunction::helper_variant)
    @param func the function, whose handlers and helpers are included
    @param variant the variant, or nullptr for the top-level code of a Program
*/
DLLLOCAL void qore_ir_set_helper_variant(const QoreIRFunction& func, const AbstractQoreFunctionVariant* variant);

//! The code that a background thread runs for a background expression, which is not deleted while the thread runs
/** References the variant whose code starts the thread, which owns the IR, the native code's metadata and the nodes that
    the expression's helper refers to, the generic specialization of it, if any, and the context of code compiled ahead of
    time.  The initializers of compiled code have no variant: their context is released when they have run.  Top-level
    code has no variant either: its Program owns it.

    The references are taken by the starting thread, which runs the code.  Releasing them can delete the variant, which
    can run destructors: no lock is held, and the thread's Program is still current (see op_background_thread()).
*/
class QoreBackgroundCodeRef {
public:
    DLLLOCAL QoreBackgroundCodeRef() = default;

    //! takes the references for the helper \a code
    DLLLOCAL explicit QoreBackgroundCodeRef(const QoreBackgroundHelperCode& code);

    DLLLOCAL QoreBackgroundCodeRef(QoreBackgroundCodeRef&& old) noexcept : variant(old.variant),
            aot_ctx(old.aot_ctx), specialization(std::move(old.specialization)) {
        old.variant = nullptr;
        old.aot_ctx = nullptr;
    }

    DLLLOCAL QoreBackgroundCodeRef& operator=(QoreBackgroundCodeRef&& old) noexcept {
        if (this != &old) {
            reset();
            std::swap(variant, old.variant);
            std::swap(aot_ctx, old.aot_ctx);
            specialization = std::move(old.specialization);
        }
        return *this;
    }

    QoreBackgroundCodeRef(const QoreBackgroundCodeRef&) = delete;
    QoreBackgroundCodeRef& operator=(const QoreBackgroundCodeRef&) = delete;

    DLLLOCAL ~QoreBackgroundCodeRef() {
        reset();
    }

    //! releases the references
    DLLLOCAL void reset();

    //! returns true if the object holds no reference
    DLLLOCAL bool empty() const {
        return !variant && !aot_ctx && !specialization;
    }

private:
    AbstractQoreFunctionVariant* variant = nullptr;
    QoreAOTContext* aot_ctx = nullptr;
    QoreSpecializedIRRef specialization;
};

//! Returns a reference to the generic specialization that \a helper_ir belongs to, if any (issue #5765)
/** \a helper_ir is the IR of a background expression's helper; the thread that runs it holds the reference
*/
DLLLOCAL QoreSpecializedIRRef qore_ref_helper_specialization(const QoreIRFunction* helper_ir);

//! Returns the portable dispatch key for a concrete generic specialization.
//! Unlike the process-local cache key, this key contains no pointer identity;
//! callers must compare it only after resolving the exact function variant.
DLLLOCAL std::string qore_make_generic_specialization_dispatch_key(
    const QoreTypeInfo* receiver_type_info,
    const QoreTypeParamInstantiation* type_param_instantiation);

// used to store return type info during parsing for user code
class RetTypeInfo {
    QoreParseTypeInfo* parseTypeInfo;
    const QoreTypeInfo* typeInfo;

public:
    DLLLOCAL RetTypeInfo(QoreParseTypeInfo* n_parseTypeInfo, const QoreTypeInfo* n_typeInfo)
            : parseTypeInfo(n_parseTypeInfo), typeInfo(n_typeInfo) {
    }
    DLLLOCAL ~RetTypeInfo() {
        delete parseTypeInfo;
    }
    DLLLOCAL const QoreTypeInfo* getTypeInfo() const {
        return typeInfo;
    }
    DLLLOCAL QoreParseTypeInfo* takeParseTypeInfo() {
        QoreParseTypeInfo* rv = parseTypeInfo;
        parseTypeInfo = 0;
        return rv;
    }
};

class UserSignature : public AbstractFunctionSignature {
protected:
    ptype_vec_t parseTypeList;
    QoreParseTypeInfo* parseReturnTypeInfo;
    std::vector<QoreGenericTypeParam> type_params;
    type_vec_t type_param_default_types;
    type_vec_t type_param_bound_types;

#ifdef DEBUG
    //! set for the signature of a function or method read from an AOT binary: its loader resolves it (see
    //! QoreAOTLoadSignatureResolveHelper)
    bool aot_load_resolve = false;
#endif

    const QoreProgramLocation* loc;

    DLLLOCAL int pushParam(BarewordNode* b, bool needs_types, bool bare_refs);
    DLLLOCAL int pushParam(QoreOperatorNode* t, bool needs_types);
    DLLLOCAL int pushParam(VarRefNode* v, QoreValue defArg, bool needs_types);

    DLLLOCAL void param_error() {
        parse_error(*loc, "parameter list contains non-variable reference expressions");
    }

public:
    //! Inspects parameter source nodes before the signature takes ownership of them.
    DLLLOCAL static bool needsLexicalFilters(QoreValue params);

    DLLLOCAL void setDeclarationPolicy(LexicalSemanticPolicy policy) {
        declaration_policy = policy;
    }

    DLLLOCAL LexicalSemanticPolicy getDeclarationPolicy() const {
        return declaration_policy;
    }

    DLLLOCAL LexicalSemanticPolicy getParameterPolicy(unsigned index) const {
        return index < parameter_policies.size() ? parameter_policies[index] : LexicalSemanticPolicy{};
    }

    lvar_vec_t lv;
    LocalVar* argvid;
    LocalVar* selfid;
    bool resolved;
    //! the types have been resolved (resolveTypes()), with the result in types_err
    bool types_resolved = false;
    //! For f<A, B, ...>(A, B, ...), each positional argument binds its own unbounded type parameter.
    bool positional_type_params = false;
    int types_err = 0;
    //! true for the signature of a closure, which names the type parameters of the code that it is in (qore#5733)
    bool closure = false;
    //! for the signature of a closure: the signature whose type parameters the closure names, if any (qore#5733)
    /** Set when the closure's signature is resolved in its code at parse time, and when a qcc-compiled closure is
        loaded in the function that creates it
    */
    const UserSignature* enclosing_signature = nullptr;

    //! returns the signature whose type parameters this signature names: its own, or for a closure the enclosing one
    DLLLOCAL const UserSignature* getTypeParamOwner() const {
        const UserSignature* rv = this;
        while (rv->closure && rv->type_params.empty() && rv->enclosing_signature) {
            rv = rv->enclosing_signature;
        }
        return rv;
    }
    int err = 0;
    //! parse flags of the default values: PF_CONST_METHOD for a closure in a const method, as for its code
    int default_value_pflag = 0;

private:
    //! the parse options and warnings of the declaration, if a parameter has a default value (see resolve())
    std::unique_ptr<ParseWarnOptions> default_value_pwo;
    LexicalSemanticPolicy declaration_policy;
    std::vector<LexicalSemanticPolicy> parameter_policies;

public:

    DLLLOCAL UserSignature(int n_first_line, int n_last_line, QoreValue params, RetTypeInfo* retTypeInfo, const QoreParseOptions& po);

    DLLLOCAL const QoreParseOptions* getDefaultExpressionOptions() const {
        return default_value_pwo ? &default_value_pwo->parse_options : nullptr;
    }

    //! Set up a fully-resolved signature from AOT binary metadata (no parsing required)
    /** Used during AOT binary deserialization to construct a variant with known parameter types
        without going through the parse-time path.

        @param pgm the QoreProgram that owns the LocalVar objects
        @param retType the resolved return type info
        @param paramNames parameter names
        @param paramTypes resolved parameter type info pointers
        @param defaults default argument values (ref'd for storage)
        @param hasVarargs true if the function has varargs
        @param classTypeInfo optional owning-class type info for methods
        @param parseLocFile optional path of the source file that declared
            this variant — plumbed through so `getParseLocation()->getFile()`
            is non-null on AOT-deserialised signatures (used by
            `xsink->overrideLocation()` in the block-missing-return path).
            Pre-fix AOT signatures inherited `loc = getLocation(0, 0)` from
            the default constructor, which has a null file; errors from
            type-checked AOT returns then reported `:0 (Qore)` with no
            filename — empty, unuseful.
    */
    DLLLOCAL void setupFromAOTMetadata(
        QoreProgram* pgm,
        const QoreTypeInfo* retType,
        std::vector<std::string>&& paramNames,
        std::vector<const QoreTypeInfo*>&& paramTypes,
        std::vector<QoreValue>&& defaults,
        bool hasVarargs,
        const QoreClass* classTypeInfo = nullptr,
        const char* parseLocFile = nullptr,
        int parseLocFirstLine = 0,
        int parseLocLastLine = 0,
        std::vector<uint8_t>&& paramFlags = std::vector<uint8_t>(),
        QoreProgram* localOwnerPgm = nullptr);

    // exported and defined in the library: it calls functions that are hidden there, so code built with the internal
    // headers must not emit it
    DLLEXPORT virtual ~UserSignature();

    DLLLOCAL void setFirstParamType(const QoreTypeInfo* typeInfo) {
        assert(!typeList.empty());
        typeList[0] = typeInfo;
        positional_type_params = false;
        clearTypeParameterSubstitutionCache();
    }

    DLLLOCAL void setSelfId(LocalVar* n_selfid) {
        assert(!selfid);
        selfid = n_selfid;
    }

    DLLLOCAL LocalVar* getSelfId() const {
        return selfid;
    }

    DLLLOCAL virtual const QoreParseTypeInfo* getParseParamTypeInfo(unsigned num) const {
        return num < parseTypeList.size() ? parseTypeList[num] : nullptr;
    }

    DLLLOCAL void setTypeParameters(std::vector<QoreGenericTypeParam>&& n_type_params) {
        positional_type_params = false;
        type_params = std::move(n_type_params);
        declares_type_parameters = !type_params.empty();
        type_param_default_types.clear();
        type_param_bound_types.clear();
    }

    DLLLOCAL bool hasTypeParameters() const {
        return !type_params.empty();
    }

    DLLLOCAL size_t getTypeParameterCount() const {
        return type_params.size();
    }

    DLLLOCAL const char* getTypeParameterName(size_t index) const {
        return index < type_params.size() ? type_params[index].name.c_str() : nullptr;
    }

    DLLLOCAL const char* getTypeParameterDefaultType(size_t index) const {
        return index < type_params.size() ? type_params[index].getDefaultType() : nullptr;
    }

    DLLLOCAL const char* getTypeParameterBoundType(size_t index) const {
        return index < type_params.size() ? type_params[index].getBoundType() : nullptr;
    }

    DLLLOCAL const QoreTypeInfo* getTypeParameterDefaultTypeInfo(size_t index) const {
        return index < type_param_default_types.size() ? type_param_default_types[index] : nullptr;
    }

    DLLLOCAL const QoreTypeInfo* getTypeParameterBoundTypeInfo(size_t index) const {
        return index < type_param_bound_types.size() ? type_param_bound_types[index] : nullptr;
    }

    DLLLOCAL const QoreTypeInfo* getTypeParameterType(size_t index, bool or_nothing = false) const {
        const char* name = getTypeParameterName(index);
        return name ? qore_get_signature_type_parameter_type(this, index, name, or_nothing) : nullptr;
    }

    // resolves all parse types to the final types
    DLLLOCAL virtual int resolve();

    //! resolves the parameter and return types (and type parameters) but not the default values
    /** Called by resolve(); a closure of a constant expression, whose parse initialization is deferred because its
        code and default values can refer to constants (#4903), resolves its types when it is parsed, so that it has
        the code type of its signature in the expression (qore#6046)

        @return 0 for OK, -1 if an exception was raised; the result is the same on later calls
    */
    DLLLOCAL int resolveTypes();

#ifdef DEBUG
    //! marks the signature of a function or method read from an AOT binary, which its loader resolves
    DLLLOCAL void setAOTLoadResolve() {
        aot_load_resolve = true;
    }
#endif

    // documented in AbstractFunctionSignature
    DLLLOCAL virtual bool addAbstractSignatureKey(std::string& str) const {
        // a signature read from an AOT image has its parameter types and no parse types
        if (types_resolved || parseTypeList.size() < typeList.size()) {
            return AbstractFunctionSignature::addAbstractSignatureKey(str);
        }
        for (unsigned i = 0; i < parseTypeList.size(); ++i) {
            if (i) {
                str.append(",");
            }
            if (isParamReadOnly(i)) {
                str.append("const ");
            }
            if (!parseTypeList[i] && typeList.size() > i && typeList[i]) {
                str.append(QoreTypeInfo::getPath(typeList[i]));
            } else {
                str.append(QoreParseTypeInfo::getName(parseTypeList[i]));
            }
            if (hasDefaultArg(i)) {
                str.append("=");
            }
        }
        if (varargs) {
            str.append("...");
        }
        return false;
    }

    DLLLOCAL virtual void addAbstractParameterSignature(std::string& str) const {
        // a signature read from an AOT image has its parameter types and no parse types before it is resolved: its
        // abstract signature is made from its types, so that the variants of a method are told apart when they are
        // added to their class (issue #6161)
        if (resolved || parseTypeList.size() < typeList.size()) {
            AbstractFunctionSignature::addAbstractParameterSignature(str);
            return;
        }

        for (unsigned i = 0; i < parseTypeList.size(); ++i) {
            if (isParamReadOnly(i)) {
                str.append("const ");
            }
            if (!parseTypeList[i] && typeList.size() > i && typeList[i])
                str.append(QoreTypeInfo::getPath(typeList[i]));
            else
                str.append(QoreParseTypeInfo::getName(parseTypeList[i]));
            if (i != parseTypeList.size() - 1)
                str.append(",");
        }
    }

    // called at parse time to ensure types are resolved; exported and defined in the library, as it calls the hidden
    // resolve(), so code built with the internal headers must not emit it
    DLLEXPORT virtual const QoreTypeInfo* parseGetReturnTypeInfo(int& err) const;

    DLLLOCAL const QoreProgramLocation* getParseLocation() const {
        return loc;
    }

    DLLLOCAL bool hasReturnTypeInfo() const {
        return parseReturnTypeInfo || returnTypeInfo;
    }

    DLLLOCAL void parseInitPushLocalVars(const QoreTypeInfo* classTypeInfo);

    // returns the $argv reference count
    DLLLOCAL void parseInitPopLocalVars();
};

class AbstractQoreFunctionVariant;
class RuntimeConfig;

#ifdef DEBUG
//! Set for the next call of a variant that the caller chose at runtime (the reflection API), which the parser did not
/** CodeEvaluationHelper::init() checks the invariant of the parse-time variant commitment for the other calls: only a
    variant committed at parse time is known to match the types of its arguments.  It reads and clears the flag, so
    that the calls that the variant makes are checked.
*/
DLLLOCAL extern thread_local constinit bool qore_dbg_runtime_chosen_variant;

//! set on a thread whose calls of builtin pseudo-methods without arguments take the ordinary path
//! (dbg_pseudo_no_args_handoffs(); read by NormalMethodFunction::evalPseudoMethod(), qore#7936)
DLLLOCAL extern thread_local constinit bool qore_dbg_pseudo_no_args_ordinary;

class QoreDbgRuntimeChosenVariantHelper {
public:
    DLLLOCAL QoreDbgRuntimeChosenVariantHelper() {
        qore_dbg_runtime_chosen_variant = true;
    }

    DLLLOCAL ~QoreDbgRuntimeChosenVariantHelper() {
        qore_dbg_runtime_chosen_variant = false;
    }
};
#define QORE_DBG_RUNTIME_CHOSEN_VARIANT() QoreDbgRuntimeChosenVariantHelper qore_dbg_runtime_chosen_variant_helper
#else
#define QORE_DBG_RUNTIME_CHOSEN_VARIANT()
#endif

#define ARG_DEF   (1 << 0)
#define ARG_OTHER (1 << 1)
//! with ARG_OTHER: the supplied values were converted for the same variant before (see QoreCallArgumentRecord)
#define ARG_CONVERTED (1 << 2)

class RuntimeParseOptionsOverrideHelper;

//! The name of the call stack frame of a call, built when it is first read
/** Only call stacks and error messages read it, so a call does not build (and, for a name longer than the short
    string buffer, allocate) "Class::method" (issue #5852).  The frame can be read by another thread walking the
    thread's call stack (QoreThreadList::walkCallStack()) while the thread reads it itself, so the name is installed
    atomically; the destructor runs after the frame has been removed from the stack.
*/
class CodeEvaluationCallName {
public:
    DLLLOCAL CodeEvaluationCallName() = default;

    DLLLOCAL ~CodeEvaluationCallName() {
        delete name.load(std::memory_order_acquire);
    }

    CodeEvaluationCallName(const CodeEvaluationCallName&) = delete;
    CodeEvaluationCallName& operator=(const CodeEvaluationCallName&) = delete;

    //! returns the name of the call of \a func: "[Class::]function", empty if \a func is nullptr
    DLLLOCAL const std::string& get(const qore_class_private* qc, const QoreFunction* func) const {
        std::string* n = name.load(std::memory_order_acquire);
        return n ? *n : build(qc, func);
    }

private:
    mutable std::atomic<std::string*> name{nullptr};

    DLLLOCAL QORE_INTERN_NOINLINE const std::string& build(const qore_class_private* qc, const QoreFunction* func)
        const;
};

//! The immutable inputs to one overload candidate's declaration-bound parameter check.
struct QoreCallMatchInput {
    const QoreListNode* args;
    unsigned nargs;
    int best_score;
    const QoreTypeInfo* receiver_type_info;
    const QoreTypeParamInstantiation* explicit_inst;
    QoreTypeParamInstantiation& candidate_inst;
    bool& elements_checked;
    //! for a named call resolved by parameter name: the parameter position of each argument; a parameter that no
    //! argument is bound to is given no value, and its match is not counted (nullptr for a positional call)
    const std::vector<size_t>* named_positions = nullptr;
};

//! Negative score rejects a candidate; a parameterless, argumentless match is perfect.
struct QoreCallMatch {
    int score = -1;
    int quality = 0;
    unsigned num_params = 0;
    // Keep the returned aggregate in whole register words; a bool leaves padding to assemble in each match.
    unsigned perfect = 0;
};

DLLLOCAL QoreCallMatch qore_match_default_call(const AbstractQoreFunctionVariant* variant,
    const AbstractFunctionSignature* signature, const QoreCallMatchInput& input);
DLLLOCAL QoreCallMatch qore_match_lexical_user_call(const AbstractQoreFunctionVariant* variant,
    const UserSignature* signature, const QoreCallMatchInput& input);

//! call flag that CodeEvaluationHelper::initImplTd() sets, never a caller (qore#9565): the call of a builtin is made
//! through a call reference that recorded its creator (QoreCallRefCreatorOptions::creator_pgm); outside QRFV_MASK, and
//! not QCEF_DEFER_DOMAIN_PO (see there)
#define QCEF_REFERENCE_CREATOR (1u << 9)

//! The arguments of a call of a sandbox capability, converted before the elevated policy applies (qore#9731)
/** The conversion of an argument to the type of its parameter can run code (the member initializers of a hashdecl),
    which must run under the policy of the caller that gave the value.  The capability therefore makes two calls with
    the same evaluated argument list, both with a step in the semantic policy (LexicalSemanticPolicy::CallStep):
    - CS_CONVERT_ARGS, without the elevation, enters the Program of the code as any call does, selects the variant,
      converts the arguments and leaves both here; the call ends before anything of the variant runs
    - CS_CALL_CONVERTED, with the elevation, takes the record and calls that variant with those arguments; default
      values, which are code of the callee, are evaluated in this step

    Only a call with a step in its own policy looks for the record, and the policy is passed on by value to the one
    CodeEvaluationHelper of the invocation: a call that code makes in between (a thread entry handler, a default
    value, a destructor) has no step and never sees the record.  A capability that such code calls has a record of its
    own, which is pending until it returns.  The record is taken once, and only for the function, object and closure
    that it was made for; otherwise the call raises an exception.

    The converted values are checked again by the ordinary conversion when the variant is called, which leaves a
    converted value as it is, so that no value reaches a parameter unchecked.

    On the stack only, in the frame of the capability's call, outside of the elevation: values that are left are
    released under the policy of the caller, also when an exception ends the call.
*/
class QoreCallArgumentRecord {
public:
    //! makes the record the thread's pending one
    DLLLOCAL explicit QoreCallArgumentRecord(ExceptionSink* xsink);

    //! releases the arguments and the variant if they are still here, and restores the record that was pending before
    DLLLOCAL ~QoreCallArgumentRecord();

    //! Returns the policy of the call that runs the code, after the call that converted the arguments
    /** @return 0 and \a policy is set, or -1 with an exception raised if the arguments were not converted
    */
    DLLLOCAL int getCallPolicy(LexicalSemanticPolicy& policy, ExceptionSink* xsink) const;

    //! Records that the code called is not Qore code: it takes the values as they are, and there is nothing to convert
    DLLLOCAL static void noteUntyped();

    //! Returns false if no conversion of the values of the list to any parameter type can run Qore code
    /** false only if every value is of one of the simple types that are proven to have no such conversion.  Every other
        value makes the call take the conversion step, whatever the parameter type is: the members of a list or hash can
        become hashdecls, an iterator object can become a list, the value that a reference refers to is converted when
        the reference is bound, and a type of value that is not known there may have any conversion
    */
    DLLLOCAL static bool needed(const QoreListNode* args);

    QoreCallArgumentRecord(const QoreCallArgumentRecord&) = delete;
    QoreCallArgumentRecord& operator=(const QoreCallArgumentRecord&) = delete;
    void* operator new(size_t) = delete;

private:
    friend class CodeEvaluationHelper;

    enum class State : unsigned char {
        //! waits for the call that converts the arguments
        Empty,
        //! the code called takes its arguments unconverted
        Untyped,
        //! holds the arguments
        Converted,
        //! the call has taken the arguments
        Taken,
    };

    //! releases what the record holds
    DLLLOCAL void clear();

    ExceptionSink* xsink;
    //! the record that was pending before
    QoreCallArgumentRecord* previous;
    const QoreFunction* func = nullptr;
    //! compared only
    const QoreObject* self = nullptr;
    //! compared only
    const QoreClosureBase* closure = nullptr;
    //! referenced, as its Program can be deleted between the two calls
    const AbstractQoreFunctionVariant* variant = nullptr;
    //! referenced
    QoreListNode* args = nullptr;
    //! the type arguments that the variant was selected with
    QoreTypeParamInstantiation type_args;
    //! keeps the declarations that the type arguments name
    QoreTypeDeclRefs type_arg_decls;
    //! true if the type arguments are current while the variant runs
    bool type_args_current = false;
    //! true if the variant was found when the call was made, not when the code was parsed
    bool runtime_resolved = false;
    State state = State::Empty;
};

//! Evaluates a call
/** The provenance of the receiver (QoreSandboxProvenanceHelper) is applied before the Program of the call is entered
    (ProgramThreadCountContextHelper), so it is a base listed before that one: bases are destroyed in the reverse order,
    so the entry, and the thread exit handler that it runs, are left before the provenance, and the budget frames of the
    thread are left in the reverse order of their entry, also when a constructor exits with a C++ exception
*/
class CodeEvaluationHelper : public QoreInternalStackLocation, private QoreSandboxProvenanceHelper,
        public ProgramThreadCountContextHelper {
public:
    using ProgramThreadCountContextHelper::set;

    //! Result of the variant's argument-binding entry; the signature is already available in that entry.
    struct PreparedCall {
        const QoreTypeInfo* return_type = nullptr;
        bool ok = false;
    };

    DLLLOCAL PreparedCall prepareCallArguments(const QoreFunction* func,
            const AbstractQoreFunctionVariant*& variant, AbstractFunctionSignature* sig, bool is_copy,
            const qore_class_private* cctx, QoreObject* self, bool runtime_resolved);

    DLLLOCAL PreparedCall prepareLexicalCallArguments(const QoreFunction* func,
            const AbstractQoreFunctionVariant*& variant, UserSignature* sig, bool is_copy,
            const qore_class_private* cctx, QoreObject* self, bool runtime_resolved);

    template <bool LexicalInvocation = false, typename FilterPolicy>
    DLLLOCAL PreparedCall prepareCallArgumentsImpl(const QoreFunction* func,
            const AbstractQoreFunctionVariant*& variant, AbstractFunctionSignature* sig, bool is_copy,
            const qore_class_private* cctx, QoreObject* self, bool runtime_resolved, FilterPolicy policy,
            LexicalSemanticPolicy invocation_policy = {});

    //! Evaluates defaults (ARG_DEF) and checks supplied values (ARG_OTHER) using a compile-time pass selection.
    /** The saved list receives original values before conversion, for retrying another overload; it is allocated
        only when a value needs conversion. Separate passes keep default evaluation out of the supplied-value check.
        A default value is evaluated in the context of the code that declared it, never in the caller's: @p variant
        gives the class of a method (qore#7066).
    */
    template <int ArgType, typename FilterPolicy>
    DLLLOCAL int prepareDefaultArgsImpl(ExceptionSink* xsink, AbstractFunctionSignature* sig,
            const AbstractQoreFunctionVariant* variant, bool is_copy, QoreObject* self,
            std::unique_ptr<std::vector<std::pair<unsigned, QoreValue>>>* saved, FilterPolicy policy);

    //! Creates the object for evaluating the given code (function, method, closure) with the given arguments
    /**
        @param n_rc the current thread config returned by rc_get_current_ref(), never a detached snapshot
        @param func the code being called
        @param variant the variant to be called, if known, may be nullptr, in which case it will be resolved in the
        call

        @param is_copy set to true if this is a call to a copy method
        @param self the object of the call target; not (necessarily) the current contextual object where the call is
        made.  "self" is needed to handle executing default argument expressions for normal (non-static) methods in
        case they reference class members or methods

        saves current program location in case there's an exception
    */
    //! the tag of the constructor for a method call on an object that its arguments deleted
    struct DeletedByArgs {};

    //! resolves the variant of a method call whose arguments, evaluated before the call, deleted its object
    /** As the constructor with pre-evaluated arguments, but without the test of the object: the variant is resolved as
        the call resolves it (raising the error of the resolution, as the AST interpreter does before it enters the
        method's code); the caller then raises the error of the method's code (issue #5824).  Only for the cold path
        of the compiled modes' check of a call's target after its arguments: the call itself is not made.
    */
    /** @param n_arg_names the names of the arguments of a named call resolved at run time by parameter name
        (AbstractMethodCallNode::execNamed()), whose arguments are in source order, or nullptr
    */
    DLLLOCAL CodeEvaluationHelper(DeletedByArgs, ExceptionSink* n_xsink, RuntimeConfig& n_rc,
            const QoreFunction* func, const AbstractQoreFunctionVariant*& variant, const char* n_name,
            QoreListNode* args, QoreObject* self, const qore_class_private* n_qc, const qore_class_private* cctx,
            QoreProgram* pgm_ctx, const QoreTypeParamInstantiation* explicit_type_param_instantiation,
            const name_vec_t* n_arg_names);

    /** @param n_td the current thread's data (qore_get_thread_data()) if the caller has it, so that the call makes
        no thread-local lookup of its own for it (qore#5725), otherwise nullptr
    */
    DLLLOCAL CodeEvaluationHelper(ExceptionSink* n_xsink, RuntimeConfig& n_rc, const QoreFunction* func,
            const AbstractQoreFunctionVariant*& variant, const char* n_name, const QoreListNode* args = nullptr,
            QoreObject* self = nullptr, const qore_class_private* n_qc = nullptr, qore_call_t n_ct = CT_UNUSED,
            bool is_copy = false, const qore_class_private* cctx = nullptr, QoreProgram* pgm_ctx = nullptr,
            const QoreTypeInfo* explicit_receiver_type_info = nullptr,
            const QoreTypeParamInstantiation* explicit_type_param_instantiation = nullptr,
            unsigned n_call_flags = 0, ThreadData* n_td = nullptr);

    //! Closure entry: captured variables are available to default arguments (issue #5923).
    /** Kept separate so ordinary calls do not pass an unused closure pointer on every recursion level. */
    DLLLOCAL CodeEvaluationHelper(ExceptionSink* n_xsink, RuntimeConfig& n_rc, const QoreFunction* func,
            const AbstractQoreFunctionVariant*& variant, const char* n_name, const QoreListNode* args,
            QoreObject* self, const qore_class_private* n_qc, qore_call_t n_ct,
            bool is_copy, const qore_class_private* cctx, QoreProgram* pgm_ctx,
            const QoreTypeInfo* explicit_receiver_type_info,
            const QoreTypeParamInstantiation* explicit_type_param_instantiation,
            unsigned n_call_flags, const QoreClosureBase* n_closure);

    DLLLOCAL CodeEvaluationHelper(LexicalSemanticPolicy invocation_policy, ExceptionSink* n_xsink, RuntimeConfig& n_rc, const QoreFunction* func,
            const AbstractQoreFunctionVariant*& variant, const char* n_name, const QoreListNode* args = nullptr,
            QoreObject* self = nullptr, const qore_class_private* n_qc = nullptr, qore_call_t n_ct = CT_UNUSED,
            bool is_copy = false, const qore_class_private* cctx = nullptr, QoreProgram* pgm_ctx = nullptr,
            const QoreTypeInfo* explicit_receiver_type_info = nullptr,
            const QoreTypeParamInstantiation* explicit_type_param_instantiation = nullptr,
            unsigned n_call_flags = 0, const QoreClosureBase* n_closure = nullptr);
    //! Creates the object for evaluating a named call whose variant is resolved at run time by parameter name; the
    //! arguments are in source order with the names in "n_arg_names" (see QoreFunction::runtimeFindVariant())
    /** @param self the object of a call of a normal method, otherwise nullptr
        @param n_qc the class of the method of a method call, otherwise nullptr
        @param cctx the class context of the variant resolved for a method call, if any
        @param explicit_receiver_type_info the receiver of a call of a static method, if any
        @param invocation_policy the semantic policy of a legacy AST call (default for any other call)
        @param n_closure the closure of a named call of a closure, whose single variant the names are bound to after
        the closure's Program has been entered (UserClosureFunction::evalClosureNamed()), otherwise nullptr
    */
    DLLLOCAL CodeEvaluationHelper(ExceptionSink* n_xsink, RuntimeConfig& n_rc, const QoreFunction* func,
            const AbstractQoreFunctionVariant*& variant, const char* n_name, const QoreListNode* args,
            QoreObject* self, const qore_class_private* n_qc, const qore_class_private* cctx,
            QoreProgram* pgm_ctx, const QoreTypeInfo* explicit_receiver_type_info,
            const QoreTypeParamInstantiation* explicit_type_param_instantiation, unsigned n_call_flags,
            const name_vec_t& n_arg_names, LexicalSemanticPolicy invocation_policy = {},
            const QoreClosureBase* n_closure = nullptr);

    //! Creates the object for evaluating a named call with temporary arguments (see above)
    DLLLOCAL CodeEvaluationHelper(ExceptionSink* n_xsink, RuntimeConfig& n_rc, const QoreFunction* func,
            const AbstractQoreFunctionVariant*& variant, const char* n_name, QoreListNode* args,
            QoreObject* self, const qore_class_private* n_qc, const qore_class_private* cctx,
            QoreProgram* pgm_ctx, const QoreTypeInfo* explicit_receiver_type_info,
            const QoreTypeParamInstantiation* explicit_type_param_instantiation, unsigned n_call_flags,
            const name_vec_t& n_arg_names, LexicalSemanticPolicy invocation_policy = {});

    //! Creates the object for evaluating the given code (function, method, closure) with the given arguments
    /**
        @param n_rc the current thread config returned by rc_get_current_ref(), never a detached snapshot
        @param func the code being called
        @param variant the variant to be called, if known, may be nullptr, in which case it will be resolved in the
        call

        @param is_copy set to true if this is a call to a copy method
        @param self the object of the call target; not (necessarily) the current contextual object where the call is
        made.  "self" is needed to handle executing default argument expressions for normal (non-static) methods in
        case they reference class members or methods

        saves current program location in case there's an exception;
        performs destructive evaluation of "args"

        @param n_hide_call_site true for code that no call expression calls, such as a destructor: its frame is
        located at the runtime location, and a pending call site (see QoreRcCallSiteHelper) is hidden while it runs
        and restored afterwards, as the code can run between a call site and the frame that takes it, such as when
        a temporary value is released
        @param n_closure the closure called with a temporary argument list (issue #5882), whose default values are
        evaluated with its captured variables, as for a call with an argument list that the caller keeps
    */
    DLLLOCAL CodeEvaluationHelper(ExceptionSink* n_xsink, RuntimeConfig& n_rc, const QoreFunction* func,
            const AbstractQoreFunctionVariant*& variant, const char* n_name, QoreListNode* args,
            QoreObject* self = nullptr, const qore_class_private* n_qc = nullptr, qore_call_t n_ct = CT_UNUSED,
            bool is_copy = false, const qore_class_private* cctx = nullptr, QoreProgram* pgm_ctx = nullptr,
            const QoreTypeInfo* explicit_receiver_type_info = nullptr,
            const QoreTypeParamInstantiation* explicit_type_param_instantiation = nullptr,
            unsigned n_call_flags = 0, bool n_hide_call_site = false, const QoreClosureBase* n_closure = nullptr,
            ThreadData* n_td = nullptr);

    DLLLOCAL CodeEvaluationHelper(LexicalSemanticPolicy invocation_policy, ExceptionSink* n_xsink, RuntimeConfig& n_rc, const QoreFunction* func,
            const AbstractQoreFunctionVariant*& variant, const char* n_name, QoreListNode* args,
            QoreObject* self = nullptr, const qore_class_private* n_qc = nullptr, qore_call_t n_ct = CT_UNUSED,
            bool is_copy = false, const qore_class_private* cctx = nullptr, QoreProgram* pgm_ctx = nullptr,
            const QoreTypeInfo* explicit_receiver_type_info = nullptr,
            const QoreTypeParamInstantiation* explicit_type_param_instantiation = nullptr,
            unsigned n_call_flags = 0, bool n_hide_call_site = false);

    // Compile-time selection keeps canonical calls on the existing constructor entry.
    template <typename... Args>
    DLLLOCAL CodeEvaluationHelper(std::false_type, LexicalSemanticPolicy, Args&&... args)
            : CodeEvaluationHelper(std::forward<Args>(args)...) {
    }

    template <typename... Args>
    DLLLOCAL CodeEvaluationHelper(std::true_type, LexicalSemanticPolicy policy, Args&&... args)
            : CodeEvaluationHelper(policy, std::forward<Args>(args)...) {
    }

    DLLLOCAL ~CodeEvaluationHelper();

    DLLLOCAL void setReturnTypeInfo(const QoreTypeInfo* n_returnTypeInfo) {
        returnTypeInfo = saveReturnTypeInfo(n_returnTypeInfo);
    }

    //! setReturnTypeInfo() with the current thread's data (qore#5725)
    DLLLOCAL void setReturnTypeInfo(ThreadData* td, const QoreTypeInfo* n_returnTypeInfo) {
        returnTypeInfo = saveReturnTypeInfo(td, n_returnTypeInfo);
    }

    // once this is set, exception information will be raised in the destructor if an exception has been raised
    DLLLOCAL void setCallType(qore_call_t n_ct) {
        ct = n_ct;
    }

    //! The arguments that prepareDefaultArgsImpl() converted for a variant, by index, as the caller gave them
    typedef std::vector<std::pair<unsigned, QoreValue>> arg_restore_vec_t;

    //! process default arguments for a function, method, or closure call
    /** @param xsink the exception sink to use
        @param func the code being called
        @param variant the variant to be called, if known, may be nullptr, in which case it will be resolved in the
        call
        @param is_copy set to true if this is a call to a copy method
        @param self the object of the call target; not (necessarily) the current contextual object where the call is
        made.  "self" is needed to handle executing default argument expressions for normal (non-static) methods in
        case they reference class members or methods

        @return 0 = OK, -1 Qore-language exception raised
    */
    DLLLOCAL int processDefaultArgs(ExceptionSink* xsink, const QoreFunction* func,
            const AbstractQoreFunctionVariant* variant, AbstractFunctionSignature* sig, bool is_copy,
            QoreObject* self);

    DLLLOCAL void setArgs(QoreListNode* n_args) {
        assert(!*tmp);
        tmp.assign(true, n_args);
    }

    //! gives a builtin variant that reads its argument list the shared empty list for a call with no argument
    /** Called when the arguments of a call are ready.  A call with no argument has no argument list unless a default
        argument or the check of a typed parameter created one, but builtin code reads the list without checking that
        there is one: the hard-typed parameter accessors of qore/params.h that qpp generates for typed parameters
        (a first parameter without a type and others that accept NOTHING:
        static binary Serializable::serialize(auto value, *int flags)), and a variant that reads extra arguments
        ("(...)": SQLStatement::bind(), which binds *args).  Such a variant gets the shared empty list (qore#9594): it
        sees no argument, as it would without a list (no NOTHING argument is added, issue #3184), and no list is
        allocated.  The holder does not own it (needs_deref is false), so a later edit of the arguments copies it
        (QoreListNodeEvalOptionalRefHolder::editIntern()), and code that keeps the list takes a reference of its own.
        Builtin code must therefore never edit its argument list in place; the shared empty list has a second
        permanent reference, so that it is never unique (QoreListNode::is_unique(), see init_qore_types()).
    */
    DLLLOCAL void setBuiltinNoArgs(const AbstractFunctionSignature* sig);

    DLLLOCAL QoreListNodeEvalOptionalRefHolder& getArgHolder() {
        return tmp;
    }

    DLLLOCAL const QoreListNode* getArgs() const {
        return *tmp;
    }

    // returns the QoreProgram object where the call originated
    DLLLOCAL QoreProgram* getSourceProgram() const {
        return pgm;
    }

    //! returns true if the variant was selected at runtime by checking the elements of an argument
    /** A variant selected so must not be reused for another call with arguments of the same types, as other elements
        can select another variant
    */
    DLLLOCAL bool isVariantContentDependent() const {
        return variant_content_dependent;
    }

    DLLLOCAL q_rt_flags_t getRuntimeFlags() const {
        return rc.getRuntimeFlags();
    }

    DLLLOCAL RuntimeConfig& getRuntimeConfig() const {
        return rc;
    }

    DLLLOCAL const qore_class_private* getClass() const {
        return qc;
    }

    //! returns the source location of the element
    DLLLOCAL virtual const QoreProgramLocation& getLocation() const override {
        // loc can be null during IR/JIT execution when swap_runtime_statement_location
        // sets runtime_loc to nullptr; fall back to loc_builtin to avoid null dereference
        return loc ? *loc : loc_builtin;
    }

    //! returns the name of the function or method call (ex: "[Class::]method")
    DLLLOCAL virtual const std::string& getCallName() const override {
        return call_name.get(qc, call_func);
    }

    DLLLOCAL virtual qore_call_t getCallType() const override {
        return ct;
    }

    //! returns the QoreProgram container
    DLLLOCAL virtual QoreProgram* getProgram() const override {
        return pgm;
    }

    DLLLOCAL QoreProgram* getExecutionProgram() const {
        return exec_pgm;
    }

    //! returns the effective runtime parse options of the caller, before the call switched Programs
    DLLLOCAL const QoreParseOptions& getCallerRuntimeParseOptions() const {
        return caller_runtime_po;
    }

    //! returns true if the call entered a module's Program from another Program and set its runtime parse options
    //! override (see qore_get_module_call_runtime_po_override()), which is computed once for the crossing
    /** The helper of that override is borrowed by UserVariantBase::eval() and UserClosureVariant::evalClosure() for
        the override of the variant's code if the call did not set one (borrowPoOverride()); this must be asked before,
        as the borrowed helper is set too
    */
    DLLLOCAL bool hasModuleCallOverride() const {
        assert(!po_override_borrowed);
        return module_po_override.isSet() && !po_override_borrowed;
    }

    //! borrows the runtime parse options override helper of the call for the override of the variant's code
    /** @return the helper, or nullptr if the call entered a module's Program and set its override already
        (hasModuleCallOverride())

        The helper is not set otherwise, so the variant's evaluation sets the override of its code in it instead of a
        helper of its own, which would make its frame, on the stack at every level of a recursion, 120 bytes larger
        (issue #5852); it is returned (restored and cleared) with returnPoOverride(), see CodeEvaluationPoOverrideBorrow
    */
    DLLLOCAL RuntimeParseOptionsOverrideHelper* borrowPoOverride() {
        assert(!po_override_borrowed);
        if (module_po_override.isSet()) {
            return nullptr;
        }
        po_override_borrowed = true;
        return &module_po_override;
    }

    //! restores the override that the borrowed helper set, if it set one, and returns the helper
    DLLLOCAL void returnPoOverride() {
        assert(po_override_borrowed);
        module_po_override.reset();
        po_override_borrowed = false;
    }

    DLLLOCAL virtual const AbstractStatement* getStatement() const override {
        return stmt;
    }

    //! returns the creator of the call reference that a call of a builtin method is made through, or nullptr if it is
    //! not made through one (qore#9565)
    /** The creator belongs to the reference, which its caller keeps for the call; see QoreReceiverCallerCreationScope
    */
    DLLLOCAL const QoreCallRefCreatorOptions* getReferenceCreator() const {
        return call_flags & QCEF_REFERENCE_CREATOR ? reference_creator : nullptr;
    }

    //! Returns the Program that compiled/executes the called code (the entered Program for cross-Program calls,
    //! or the caller's Program for same-Program / builtin calls; qore#9219).
    DLLLOCAL const QoreProgram* getCodeProgram() const override {
        return exec_pgm ? exec_pgm : pgm;
    }

    //! Returns the method / function name only without any class
    DLLLOCAL const char* getName() const {
        return name;
    }

protected:
    qore_call_t ct;
    // Keep the flags together to avoid padding in every call frame.
    bool variant_needs_type_param_substitution = false;
    //! true if the variant was selected at runtime by checking the elements of an argument, so that another call
    //! with arguments of the same types could select another variant
    bool variant_content_dependent = false;
    bool restore_stack = false;
    bool restore_runtime_ctx = false;
    bool restore_receiver_type_info = false;
    //! the generic state of the frame (GF_*), which only generic calls set: the destructor tests it once
    uint8_t generic_frame = 0;
    bool restore_rtflags = false;
    //! true while the variant's evaluation has borrowed module_po_override; see borrowPoOverride()
    bool po_override_borrowed = false;
    bool restore_call_program_context = false;
    //! the builtin origin of the receiver of a builtin method (qore#7039): one byte, which a frame is allocated for
    //! only when it is needed; destroyed before the receiver's frame (a base class), also when a constructor exits
    //! with a C++ exception
    QoreBuiltinOriginFrame builtin_origin_frame;
    //! true if the call entered a Program that is not a module's from module code and suspended the replacement of
    //! the options that module code takes from its own Program (see runtime_suspend_module_own_access_override())
    bool resume_module_own_access = false;
    //! true if library code makes the call for a call reference that other code created (qore#9172); once the frame
    //! is pushed (restore_stack), the frame, of Qore code or of a builtin (qore#9135), is the thread's innermost
    //! foreign call reference call frame, whose predecessor old_foreign_call_ref_frame then holds
    bool call_ref_foreign = false;
    //! QCEF_DEFER_DOMAIN_PO and the QRFV_* filter of the variants that the call can select (see
    //! QoreFunction::runtimeFindVariant()); with QCEF_DEFER_DOMAIN_PO, the switch of the runtime parse options to
    //! the called Program is deferred until *after* argument evaluation, variant resolution and the
    //! functional-domain (dom=...) check, so that a deliberate cross-Program QoreProgram::callFunction() evaluates
    //! the dom check against the CALLER's parse options (the cross-Program privilege model); for everything else
    //! (direct calls, method calls, call references, closures) the switch happens before the dom check, so the
    //! check runs against the target/creation Program's options; QCEF_WRITTEN_CALL is set with loc and call_ref_po;
    //! before loc, whose initialization can set a flag
    unsigned call_flags;
    const char* name;
    ExceptionSink* xsink;
    RuntimeConfig& rc;
    // method class
    const qore_class_private* qc;
    //! the slot and the value of a call site hidden while the code runs (n_hide_call_site); before loc, which sets them
    const QoreProgramLocation** hidden_call_site_slot = nullptr;
    const QoreProgramLocation* hidden_call_site = nullptr;
    const QoreProgramLocation* loc;
    //! the names of the arguments in source order of a named call whose variant is resolved by parameter name
    /** set only by the constructors for named calls and read only by initImpl<..., true>() / findVariantNamed(); the
        constructors for other calls leave it unset, as initializing it would cost every call (see M4 phase 1 perf)
    */
    // The names are read only by the variant search, before the frame is pushed; the creator is set when the frame of
    // a builtin is pushed (qore#9565).  Share the storage rather than enlarge every frame.
    union {
        const name_vec_t* arg_names;
        //! see getReferenceCreator(); set, and read, only with QCEF_REFERENCE_CREATOR
        const QoreCallRefCreatorOptions* reference_creator;
    };
    QoreListNodeEvalOptionalRefHolder tmp;
    const QoreTypeInfo* returnTypeInfo; // saved return type info
    //! The explicit receiver type, or the object's type after init(); no separate copy is needed.
    const QoreTypeInfo* receiver_type_info = nullptr;
    QoreProgram* pgm = nullptr; // program used when evaluated (to find stacks for references)
    const AbstractStatement* stmt = nullptr; // the current statement for the call stack entry
    //! the function or method called, which names the call stack frame; nullptr if the call did not start
    const QoreFunction* call_func = nullptr;
    //! the name of the call stack frame, built when it is first read; see getCallName()
    CodeEvaluationCallName call_name;
    const QoreStackLocation* stack_loc = nullptr;
    const QoreProgramLocation* old_runtime_loc = nullptr;
    const AbstractStatement* old_runtime_stmt = nullptr;
    const QoreProgramLocation* old_runtime_ctx_loc = nullptr;
    QoreParseOptions old_runtime_po;
    QoreParseOptions old_rc_po;
    //! the effective runtime parse options of the caller
    QoreParseOptions caller_runtime_po;
    //! the code making the call: the domains that its module declared when the decision was taken are allowed in the
    //! check of the functional domains declared on the called user variant (see
    //! qore_relieve_module_declared_domains()); no Program for code that is not the module's own running in the
    //! Program of a module that declares domains (qore#8634); its domains are set only with its Program, by the capture
    QoreCallerCode caller_code{QoreCallerCode::NoDomInit()};
    // The creator's options of a call reference are read only by the variant search, before the frame is pushed;
    // the previous foreign call reference call frame is saved only when it is pushed (qore#9172).  Share the storage
    // for these disjoint phases of the call rather than enlarge every frame.
    union {
        //! the creator's parse options if the call is made through a call reference (see
        //! QoreCallReferenceCallHelper); only until the frame is pushed
        const QoreCallRefCreatorOptions* call_ref_po = nullptr;
        //! the frame that was the thread's innermost frame of a foreign call reference call before this one, once
        //! this frame is pushed as one (call_ref_foreign and restore_stack; qore#9172)
        const QoreStackLocation* old_foreign_call_ref_frame;
    };
    //! the runtime parse options override of code entered in a module Program from another Program; see init()
    RuntimeParseOptionsOverrideHelper module_po_override;
    QoreProgram* exec_pgm = nullptr;
    QoreProgram* old_call_program_context = nullptr;
    const QoreTypeInfo* old_receiver_type_info = nullptr;
    const QoreTypeParamInstantiation* explicit_type_param_instantiation = nullptr;
    QoreTypeParamInstantiation type_param_instantiation;
    const QoreTypeParamInstantiation* old_type_param_instantiation = nullptr;
    // Argument preparation uses the closure's captured variables (issue #5923).  Only after preparation has
    // finished does init() save the runtime flags and set restore_rtflags; no default value is evaluated after
    // that transition.  Share the storage for these disjoint phases of the call rather than enlarge every frame.
    union {
        const QoreClosureBase* closure = nullptr;
        q_rt_flags_t old_rtflags;
    };

#ifdef DEBUG
    //! the resolved variant, recorded once init() has committed to actually running the call
    /** Used only to verify a QCF_NO_DOMAIN_THROW claim in the destructor; nullptr means init()
        returned early, so no body ran and nothing can be attributed to the variant.
     */
    const AbstractQoreFunctionVariant* dbg_variant = nullptr;

    //! true when no exception was pending at the point where init() committed to the call
    bool dbg_no_exception_on_entry = false;
    bool dbg_runtime_chosen_variant = false;
#endif

    //! returns the code making the call for a check of the called variant's functional domains
    /** The code is marked as making a written call here (see QoreCallerCode::setWritten()), not when it is captured, so
        that a call without such a check does no work for it; only after the capture; used in Function.cpp only
    */
    DLLLOCAL inline const QoreCallerCode* getCallerCode();

    //! @param td the current thread's data, or nullptr if the caller does not have it
    DLLLOCAL void init(const QoreFunction* func, const AbstractQoreFunctionVariant*& variant, bool is_copy,
        const qore_class_private* cctx, QoreObject* self, QoreProgram* pgm_ctx, ThreadData* td = nullptr);

    //! substitutes the type parameters of the code making the call in the call's explicit receiver
    /** The receiver of a static method call in generic code can have the type parameters of the code making the call
        (B<U>::m() in sub f<U>(), G<T>::m() or m() in a method of G<T>), which are those of the running instantiation of
        that code, current when the call starts (qore#6308); code running without an instantiation binds the type
        parameters of the method's class to the types of the arguments (qore#6186); out of line, so that the calls
        without an explicit receiver keep their code

        @return 0, or -1 if they cannot be inferred, as a type could not be made, with TYPE-LIMIT-ERROR raised
    */
    DLLLOCAL QORE_INTERN_NOINLINE int substituteCallerReceiverTypeParams(const QoreFunction* func);

    //! the frame restores the caller's type parameter instantiation
    static constexpr uint8_t GF_RESTORE_TYPE_PARAM_INSTANTIATION = 1;
    //! the call runs generic code with a parameterized receiver whose type arguments name user declarations, or with
    //! such inferred type arguments: it holds types read through derived types (the type arguments, the substituted
    //! types), so the waits of the thread are not quiescent while it runs (issue #6419; see qore_type_unsafe_frame_add())
    static constexpr uint8_t GF_TYPE_UNSAFE = 2;

    //! Marks the frame as holding types read through derived types (GF_TYPE_UNSAFE), once; out of line, as only
    //! generic calls get there
    DLLLOCAL __attribute__((noinline, cold)) void markTypeUnsafe();

    //! Sets the receiver of a call with an object and no receiver type: the type that the object was instantiated
    //! with (a parameterized class type, which marks the frame if its type arguments name user declarations), or the
    //! type of its class, as qore_get_object_receiver_type_info(), which the compiler inlined here; the test of the
    //! receiver is in the branch of the instantiated type only (issue #6419)
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE void setObjectReceiverTypeInfo(const QoreObject* self);

    //! the call entry; LexicalInvocation: a legacy AST call with a non-default semantic policy; NAMED: a named call
    //! whose variant is resolved at run time by parameter name (arg_names is set)
    /** Looks up the thread's data itself (initImplTd()).  It has no parameter for it: GCC calls the instantiation of
        this function that the constructors with no thread's data use (initImpl<true, false>()) out of line, and a
        ninth argument is passed on the stack, which takes 16 more bytes in the frames of its callers, such as
        NormalMethodFunction::evalMethodTmpArgs(), which are on the stack at every level of a recursion of Qore code
        (tools/stack-usage-budgets.txt; qore#5725)
    */
    template <bool LexicalInvocation, bool NAMED = false>
    DLLLOCAL void initImpl(const QoreFunction* func, const AbstractQoreFunctionVariant*& variant, bool is_copy,
            const qore_class_private* cctx, QoreObject* self, QoreProgram* pgm_ctx,
            LexicalSemanticPolicy invocation_policy);

    //! initImpl() with the current thread's data
    /** @param td the current thread's data, or nullptr if the caller does not have it, which is then looked up once
        for the thread-local state that the call reads and writes (qore#5725)
    */
    template <bool LexicalInvocation, bool NAMED = false>
    DLLLOCAL void initImplTd(const QoreFunction* func, const AbstractQoreFunctionVariant*& variant, bool is_copy,
            const qore_class_private* cctx, QoreObject* self, QoreProgram* pgm_ctx,
            LexicalSemanticPolicy invocation_policy, ThreadData* td);

    //! \a self is the object of the call, if any (see qore_class_private::runtimeTakeSandboxSuperCall())
    template <bool LexicalInvocation, bool NAMED = false>
    DLLLOCAL int findVariantImpl(const QoreFunction* func, const AbstractQoreFunctionVariant*& variant,
            const qore_class_private* cctx, LexicalSemanticPolicy invocation_policy, const QoreObject* self);

    DLLLOCAL int findVariantNamed(const QoreFunction* func, const AbstractQoreFunctionVariant*& variant,
            const qore_class_private* class_ctx, LexicalSemanticPolicy invocation_policy, const QoreObject* self);
    //! the variant search of a call whose variant committed at parse time rejected its arguments, made after the
    //! callee's receiver is current: the caller's receiver is made current again for the search of a call with
    //! explicit type arguments (qore#5892); out of line, as it is not on a call's common path
    template <bool LexicalInvocation>
    DLLLOCAL QORE_INTERN_NOINLINE int findVariantRetry(const QoreFunction* func,
            const AbstractQoreFunctionVariant*& variant, const qore_class_private* cctx,
            LexicalSemanticPolicy invocation_policy, bool explicit_type_args, const QoreObject* self);
    DLLLOCAL int findVariant(const QoreFunction* func, const AbstractQoreFunctionVariant*& variant,
        const qore_class_private* cctx);

    //! the variant search of findVariant() with the QRFV_* filter of the call flags (not 0); out of line, as it is
    //! not on a call's common path
    DLLLOCAL QORE_INTERN_NOINLINE const AbstractQoreFunctionVariant* findFilteredVariant(const QoreFunction* func,
        const qore_class_private* class_ctx, const QoreObject* self);

    DLLLOCAL int setTypeParamInstantiation(const AbstractQoreFunctionVariant* variant,
        const AbstractFunctionSignature* sig);

    //! leaves the variant and the converted arguments in the pending record: the call ends here (qore#9731)
    DLLLOCAL QORE_INTERN_NOINLINE void recordConvertedArguments(const QoreFunction* func,
            const AbstractQoreFunctionVariant* variant, const QoreObject* self, bool runtime_resolved);

    //! takes the variant and the converted arguments from the pending record (qore#9731)
    /** @param runtime_resolved set as for the call that converted the arguments

        @return 0 for OK, -1 if an exception was raised
    */
    DLLLOCAL QORE_INTERN_NOINLINE int takeConvertedArguments(const QoreFunction* func,
            const AbstractQoreFunctionVariant*& variant, const QoreObject* self, bool& runtime_resolved);

    //! prepareCallArgumentsImpl() for a call with converted arguments (qore#9731)
    template <typename FilterPolicy>
    DLLLOCAL QORE_INTERN_NOINLINE PreparedCall prepareConvertedCall(const QoreFunction* func,
            const AbstractQoreFunctionVariant* variant, AbstractFunctionSignature* sig, bool is_copy,
            QoreObject* self, bool runtime_resolved, FilterPolicy policy);

    //! sets the function that names the call stack frame of the call; see getCallName()
    DLLLOCAL void setCallName(const QoreFunction* func) {
        call_func = func;
    }
};

//! Borrows the runtime parse options override helper of a call for the override of a user variant's code
/** See CodeEvaluationHelper::borrowPoOverride(); the override is restored where the variant's own helper was
    destroyed before, as this object is
*/
class CodeEvaluationPoOverrideBorrow {
public:
    //! borrows the helper of \a ceh, unless the call set the override of a crossing into a module's Program
    DLLLOCAL CodeEvaluationPoOverrideBorrow(CodeEvaluationHelper& ceh)
            : ceh(ceh.hasModuleCallOverride() ? nullptr : &ceh) {
        if (this->ceh) {
            helper = this->ceh->borrowPoOverride();
            assert(helper);
        }
    }

    DLLLOCAL ~CodeEvaluationPoOverrideBorrow() {
        if (ceh) {
            ceh->returnPoOverride();
        }
    }

    CodeEvaluationPoOverrideBorrow(const CodeEvaluationPoOverrideBorrow&) = delete;
    CodeEvaluationPoOverrideBorrow& operator=(const CodeEvaluationPoOverrideBorrow&) = delete;

    //! returns the borrowed helper, or nullptr if the call set the override of a crossing into a module's Program
    DLLLOCAL RuntimeParseOptionsOverrideHelper* get() const {
        return helper;
    }

private:
    CodeEvaluationHelper* ceh;
    RuntimeParseOptionsOverrideHelper* helper = nullptr;
};

class UserVariantBase;
class AbstractQoreFunctionVariant;

// describes the details of the function variant
//! Returns the thread-local source location currently pushed by
//! QoreBuiltinSrcLocHelper, or nullptr if none is active.  Used by
//! builtin variant constructors to pick up the declaring `.qpp` source
//! coordinates so reflection can report them instead of `loc_builtin`.
DLLLOCAL const QoreProgramLocation* get_current_builtin_src_loc();

class AbstractQoreFunctionVariant : protected QoreReferenceCounter {
public:
#ifdef DEBUG
    //! returns the number of references to the variant (see dbg_namespace_merge_fault(), qore#9292)
    DLLLOCAL int debugReferenceCount() const {
        return reference_count();
    }
#endif

    DLLLOCAL AbstractQoreFunctionVariant(int64 n_flags, bool n_is_user = false)
            : flags(n_flags), is_user(n_is_user) {
        // Pick up the thread-local builtin source location if one has
        // been pushed by a QoreBuiltinSrcLocHelper (qpp-emitted around
        // every builtin registration).  User variants normally have no
        // helper in scope, so this stays null and reflection falls back
        // to getUserSignature()->getParseLocation() for them.
        if (const QoreProgramLocation* tlsloc = get_current_builtin_src_loc()) {
            builtin_src_loc = tlsloc;
        }
    }

    //! Returns the location pushed by QoreBuiltinSrcLocHelper at ctor
    //! time, or nullptr if none was active.  Reflection prefers this
    //! over `&loc_builtin` so `FunctionVariant::getSourceLocation()`
    //! points at the declaring .qpp file + line.
    DLLLOCAL const QoreProgramLocation* getBuiltinSourceLocation() const {
        return builtin_src_loc;
    }

    DLLLOCAL const QoreTypeInfo* parseGetReturnTypeInfo() const {
        int err = 0;
        return parseGetReturnTypeInfo(err);
    }

    DLLLOCAL virtual AbstractFunctionSignature* getSignature() const = 0;

    //! Uses the same dispatch as signature access, with a cold-selected declaration filter.
    DLLLOCAL virtual QoreCallMatch matchCallArguments(const QoreCallMatchInput& input) const = 0;

    //! Explicit legacy invocation: user candidates retain declaration policy; builtin candidates use call-site policy.
    DLLLOCAL QoreCallMatch matchLexicalInvocationArguments(const QoreCallMatchInput& input,
            LexicalSemanticPolicy policy) const;

    DLLLOCAL CodeEvaluationHelper::PreparedCall prepareLexicalInvocationArguments(CodeEvaluationHelper& ceh,
            const QoreFunction* func, const AbstractQoreFunctionVariant*& variant, bool is_copy,
            const qore_class_private* cctx, QoreObject* self, bool runtime_resolved,
            LexicalSemanticPolicy invocation_policy) const;

    //! Binds arguments with the signature's declaration policy; replaces signature-only dispatch at call entry.
    DLLLOCAL virtual CodeEvaluationHelper::PreparedCall prepareCallArguments(CodeEvaluationHelper& ceh,
            const QoreFunction* func, const AbstractQoreFunctionVariant*& variant, bool is_copy,
            const qore_class_private* cctx, QoreObject* self, bool runtime_resolved) const = 0;
    DLLLOCAL virtual const QoreTypeInfo* parseGetReturnTypeInfo(int& err) const = 0;

    DLLLOCAL const QoreTypeInfo* getReturnTypeInfo() const {
        return getSignature()->getReturnTypeInfo();
    }

    DLLLOCAL unsigned numParams() const {
        AbstractFunctionSignature* sig = getSignature();
        return sig ? sig->numParams() : 0;
    }

    DLLLOCAL qore_call_t getCallType() const {
        return is_user ? CT_USER : CT_BUILTIN;
    }

    DLLLOCAL QoreParseOptions getParseOptions(const QoreParseOptions& po) const;

    DLLLOCAL int64 getFlags() const {
        return flags;
    }

    //! Returns true if the variant can be called now (see QCF_CONDITIONAL_ACCESS)
    /** Called by the run-time variant search only for a variant with QCF_CONDITIONAL_ACCESS; the external builtin
        variants of a class call the check that the class's module registered with
        QoreClass::setVariantCallableObjectCheck() or QoreClass::setVariantCallableCheck(); any other variant, and one
        of a class without a check, can always be called (qore#8285)

        @param self the object that the call is made for; nullptr for a static method (qore#8566)
    */
    DLLLOCAL virtual bool isCallableNow(const QoreObject* self) const {
        return true;
    }

    DLLLOCAL virtual int64 getFunctionality() const = 0;

    //! returns the restriction classes that the runtime of a builtin variant of the uncontrolled-API domain enforces
    //! (qore#7832), or -1 for a method whose class decides (see qore_variant_uncontrolled_api_implied_domain())
    /** 0 (fail closed) for a variant that does not record them; user variants are never checked
    */
    DLLLOCAL virtual int64 getUncontrolledApiEnforcedDomains() const {
        return 0;
    }

    // set flag to recheck params against committed variants in stage 2 parsing after type resolution (only for user
    // variants); should never be called with builtin variants
    DLLLOCAL virtual void setRecheck() {
        assert(false);
    }

    DLLLOCAL void parseResolveUserSignature();

    DLLLOCAL virtual UserVariantBase* getUserVariantBase() {
        return nullptr;
    }

    //! Returns the method variant (MethodVariantBase) of a method, nullptr for any other variant
    /** A virtual call instead of a dynamic_cast, for the fast call paths
    */
    DLLLOCAL virtual const MethodVariantBase* getMethodVariantBase() const {
        return nullptr;
    }

    DLLLOCAL const UserVariantBase* getUserVariantBase() const {
        // avoid the virtual function call if possible
        return is_user ? const_cast<AbstractQoreFunctionVariant*>(this)->getUserVariantBase() : nullptr;
    }

    DLLLOCAL const UserSignature* getGenericSignature() const;

    DLLLOCAL virtual QoreValue evalFunction(ExceptionSink* xsink, CodeEvaluationHelper& ceh) const {
        assert(false);
        return QoreValue();
    }

    //! Cold execution entry for a source-bound legacy invocation. User code retains its declaration policy.
    DLLLOCAL virtual QoreValue evalLexicalFunction(ExceptionSink* xsink, CodeEvaluationHelper& ceh) const {
        return evalFunction(xsink, ceh);
    }

    DLLLOCAL virtual const QoreClass* getClass() const {
        return nullptr;
    }

    DLLLOCAL const char* className() const {
        const QoreClass* qc = getClass();
        return qc ? qc->getName() : nullptr;
    }

    DLLLOCAL std::string classPath() const {
        const QoreClass* qc = getClass();
        if (!qc) {
            return std::string();
        }
        return qc->getNamespacePath(true);
    }

    //! @param receiver see AbstractFunctionSignature::compare()
    DLLLOCAL bool isSignatureIdentical(const AbstractFunctionSignature& sig, bool relaxed_match = false,
            const QoreTypeInfo* receiver = nullptr, bool implements_abstract = false) const {
        //printd(5, "AbstractQoreFunctionVariant::isSignatureIdentical() this: %p '%s' == '%s': %d\n", this,
        //  getSignature()->getSignatureText(), sig.getSignatureText(), *(getSignature()) == sig);
        return getSignature()->compare(sig, relaxed_match, receiver, implements_abstract);
    }

    // only returns a non-nullptr value for normal user method variants
    DLLLOCAL LocalVar* getSelfId() const;

    DLLLOCAL AbstractQoreFunctionVariant* ref() {
        ROreference();
        return this;
    }

    DLLLOCAL void deref() {
        if (ROdereference()) {
            delete this;
        }
    }

    DLLLOCAL bool isUser() const {
        return is_user;
    }

    DLLLOCAL bool isNamedCallable() const {
        return is_user || (flags & QCF_NAMED_ARGS);
    }

    DLLLOCAL bool hasBody() const;

    DLLLOCAL virtual bool isModulePublic() const {
        return false;
    }

    // the default implementation of this function does nothing
    DLLLOCAL virtual int parseInit(QoreFunction* f) {
        return 0;
    }

    // the default implementation of this function does nothing
    DLLLOCAL virtual void parseCommit() {
    }

    DLLLOCAL virtual bool hasVarargs() const {
        return flags & QCF_USES_EXTRA_ARGS;
    }

    //! Set a code flag on this variant (used during AOT deserialization)
    DLLLOCAL void setFlag(int64 flag) {
        flags |= flag;
    }

protected:
    // code flags
    int64 flags;
    bool is_user;

    //! Declaring .qpp source location for builtin variants; nullptr when
    //! no location is known (non-qpp-registered builtins).  Never owned
    //! by the variant — always points at a static QoreProgramLocation
    //! emitted by qpp at TU scope.
    const QoreProgramLocation* builtin_src_loc = nullptr;

    mutable std::atomic<const UserSignature*> generic_signature_cache {genericSignatureCacheUnknown()};

    DLLLOCAL virtual ~AbstractQoreFunctionVariant() {}

private:
    DLLLOCAL static const UserSignature* genericSignatureCacheUnknown() {
        return reinterpret_cast<const UserSignature*>(static_cast<uintptr_t>(1));
    }

    // not implemented
    DLLLOCAL AbstractQoreFunctionVariant(const AbstractQoreFunctionVariant& old) = delete;
    DLLLOCAL AbstractQoreFunctionVariant& operator=(AbstractQoreFunctionVariant& orig) = delete;
};

//! the functional domains of a builtin variant that are decided when the call is made, whatever the parse options
/** check_sandbox_uncontrolled_api() in Function.cpp: the uncontrolled API domain (by the sandbox that governs the
    calling code), and the external-information and debugger domains of the code of a Program called for a borrower
    (qore#7678, qore#8782).  A call made without a CodeEvaluationHelper, which makes that check, is never made for a
    variant of any of them (BuiltinConstructorValueVariant::getDirectBuiltinConstructor()), except for a destructor,
    which the check exempts (the direct call of a builtin destructor leaves only the uncontrolled API domain to it)
*/
static constexpr int64 QORE_CALL_DECIDED_DOMAINS = QDOM_UNCONTROLLED_API | QDOM_EXTERNAL_INFO | QDOM_DEBUGGER;

//! returns the restriction classes that code restricted from them is refused \a variant for, in addition to its
//! functional domain (qore#7832)
/** 0 for a user variant and for a variant without the uncontrolled-API domain; else the classes of
    QORE_UNCONTROLLED_API_RESTRICTION_DOMAINS that its runtime does not enforce: for a method, those of its class
    (qore_class_private::getUncontrolledApiMethodImpliedDomain()), for a function, those of the variant
*/
DLLLOCAL int64 qore_variant_uncontrolled_api_implied_domain(const AbstractQoreFunctionVariant* variant);

//! returns the restriction classes that the options \a po refuse \a variant for, an uncontrolled API whose runtime
//! does not enforce them (qore#7832); for the code of a library module that declares uncontrolled APIs
//! (qore_program_trusts_uncontrolled_apis()), not the classes that its own Program has
DLLLOCAL int64 qore_uncontrolled_api_implied_denied(const AbstractQoreFunctionVariant* variant,
        const QoreParseOptions& po, const QoreProgram* code_pgm);

//! see qore_get_variant_denied_domains(); \a vflags is the variant's functionality, which is not QDOM_DEFAULT
/** @param caller_code the code making the call, whose runtime parse options \a ppo are, if known: the domains that
    its module declared when it was decided are allowed to a builtin variant if the call runs in its Program
    (\a run_pgm, qore#8523); the same as \a user_dom_code, except for a call through a call reference, whose
    \a user_dom_code is nullptr, as the domains declared on a user variant are checked against the restrictions of
    the creator of the reference (\a user_dom_po)
    @param call_ref_creator for a call through a call reference, the context that created the reference, otherwise
    nullptr; then \a user_dom_po is its options (QoreCallRefCreatorOptions::po) and \a user_dom_code is nullptr.  The
    domains that the module of \a run_pgm declared when the code that created the reference was decided
    (QoreCallRefCreatorOptions::code) are allowed to a builtin variant if that decision found the creator to be the
    own code of \a run_pgm (qore#8553, qore#9013).  Only the run-time variant search of a call through a call
    reference passes a creator; any other check passes nullptr and gets no relief for a creator
*/
DLLLOCAL int64 qore_get_variant_denied_domains_intern(const AbstractQoreFunctionVariant* variant, int64 vflags,
        const QoreParseOptions& ppo, const QoreParseOptions* user_dom_po, const QoreCallerCode* user_dom_code,
        const QoreCallerCode* caller_code, const QoreProgram* run_pgm,
        const QoreCallRefCreatorOptions* call_ref_creator);

//! Returns the functional domain bits of \a variant that are not allowed (QDOM_DEFAULT if the call is allowed)
/** @param ppo the runtime parse options of the call
    @param user_dom_po the options that the domains declared on a user variant are checked against; if nullptr,
    \a ppo is used
    @param code the code making the call, if known: the domains that its module declared in its module header when
    it was decided are allowed (see qore_relieve_module_declared_domains())
    @param run_pgm the Program that the call runs in, whose runtime parse options \a ppo are, if known: the domains
    of \a code are also allowed to a builtin variant if the call runs in its Program
    (qore#8523)

    Not for a call through a call reference (see qore_get_variant_denied_domains_intern()): it passes no creator, so
    the call gets no relief for one.  Code without functional domains (nearly all) costs one virtual call and a test
*/
DLLLOCAL inline int64 qore_get_variant_denied_domains(const AbstractQoreFunctionVariant* variant,
        const QoreParseOptions& ppo, const QoreParseOptions* user_dom_po = nullptr,
        const QoreCallerCode* code = nullptr, const QoreProgram* run_pgm = nullptr) {
    int64 vflags = variant->getFunctionality();
    return vflags
        ? qore_get_variant_denied_domains_intern(variant, vflags, ppo, user_dom_po, code, code, run_pgm, nullptr)
        : QDOM_DEFAULT;
}

//! Checks the functional domains of a variant that a call fixes before it is made, as for one selected at run time
/** Raises \c INVALID-FUNCTION-ACCESS for the domains that a run-time variant search of a call from \a caller_pgm that
    runs in \a pgm would not allow (see QoreFunction::runtimeFindVariant()): the domains not allowed by \a ppo, the
    runtime parse options that the call runs with, and those of a builtin method that \a caller_po does not allow if
    the call enters another Program.

    @param func the function or method of the variant
    @param variant the variant
    @param ppo the runtime parse options of the call
    @param caller_po the runtime parse options of the code making the call
    @param caller_pgm the Program of the code making the call
    @param pgm the Program that the call runs in (\a caller_pgm for a call that enters no other Program)
    @param xsink for the exception

    @return 0 if the call is allowed, -1 if not (exception raised)
*/
DLLLOCAL int qore_check_fixed_call_variant_domains(const QoreFunction* func, const AbstractQoreFunctionVariant* variant,
        const QoreParseOptions& ppo, const QoreParseOptions& caller_po, const QoreProgram* caller_pgm,
        const QoreProgram* pgm, ExceptionSink* xsink);

class VRMutex;
//! returns the runtime parse options that code from another Program is restricted with in the Program it runs in
/** A user variant that runs in a Program other than the one that defined it (a module function called from a
    restricted Program, for example) runs with these options of the executing Program forced into its runtime parse
    options (see RuntimeParseOptionsOverrideHelper and UserVariantBase::eval()); every path that calls a user variant
    must apply them in the same way, so that the call behaves as it does with the AST interpreter
*/
DLLLOCAL QoreParseOptions get_user_variant_runtime_po_override_mask();

//! returns the parse options module code runs with when it is entered with the effective options \a caller_po
/** Module code keeps its own Program, and so its own name resolution, but runs with the restrictions of the code that
    calls it as well as its own: the restricting options of both, and only the explicitly-allowed options (such as
    \c PO_ALLOW_INJECTION) that both have.  Only the options in get_user_variant_runtime_po_override_mask() are
    combined.
*/
DLLLOCAL QoreParseOptions qore_compose_module_call_parse_options(const QoreParseOptions& own_po,
        const QoreParseOptions& caller_po);

//! returns the parse options that module code takes from its own Program, never from the code that calls it
/** Network and filesystem access (\c PO_NO_NETWORK, \c PO_NO_FILESYSTEM) of module code are governed by the
    SandboxManager of the Program that the code runs for, which every network and filesystem operation checks, also
    on I/O threads: a module that a host loaded into a Program is a capability that it granted the Program.  The
    caller's options were applied only to calls whose variant is selected at run time, so whether module I/O was
    refused depended on overload resolution.
*/
DLLLOCAL QoreParseOptions get_module_own_access_parse_options();

//! returns true if the Program holds the code of a user module
DLLLOCAL bool qore_program_is_module(const QoreProgram* pgm);

//! returns \a po without the restrictions of the functional domains that the module of the Program of \a code
//! declared when \a code was decided, if that Program is the Program of a library module (one that the declaration
//! applies to)
/** Module code that declares a domain may use the functionality of that domain for any caller: at parse time, its
    Program does not have the restriction, and at run time, the restrictions of a sandboxed caller that its code runs
    with do not apply to the domains declared on the user code that it calls (directly, through a call resolved at
    run time, or through a call reference that it creates).  \a code must be the module's own code: callers pass
    the code that runtime_take_call_caller_parse_options(), runtime_get_call_caller_parse_options() or
    runtime_caller_code_program() return, which has no Program for code that is not the module's own, as decided
    before the call changes the thread's state (qore#8634).  Only the domains that the decision read
    (QoreCallerCode::dom) are lifted, not the domains of the Program when the relief is made: domains applied to the
    Program after the decision relieve nothing for it (qore#8778).  A null \a code gives no relief
*/
DLLLOCAL QoreParseOptions qore_relieve_module_declared_domains(const QoreParseOptions& po, const QoreCallerCode* code);

//! returns the Program of \a code, or nullptr for no code
DLLLOCAL inline const QoreProgram* qore_caller_code_pgm(const QoreCallerCode* code) {
    return code ? code->pgm : nullptr;
}

//! returns \a po, the effective runtime parse options of the code running in \a pgm, without the restrictions of the
//! functional domains that the module of \a pgm declares, if that code is the module's own code
/** Module code that a sandboxed caller calls runs with the caller's restrictions, from which the domains that its
    module declares are lifted for the module's own code (qore#8523): only module code runs with the module's override
    (runtime_get_module_call_program()), so code of the caller that runs while the module's code is called (a closure
    or a call reference of the caller's) is not relieved, as it clears the module's override.  The decision of a
    check that the running code makes itself at run time: the creator's options of a call reference that it creates
    (qore#8553), and the class of an object that it creates with a class resolved by name (create_object(),
    create_object_args(), a \c new expression whose class is resolved at run time; qore#8643).  The code running is
    decided when the relief is made (runtime_caller_code_program()), and only the domains that the decision read are
    lifted (qore_relieve_module_declared_domains(), qore#9013)

    @param po the effective runtime parse options of the code running in \a pgm
    @param td the data of the current thread
    @param pgm the Program that the code runs in
*/
DLLLOCAL QoreParseOptions qore_relieve_running_module_code_declared_domains(const QoreParseOptions& po,
        const ThreadData* td, const QoreProgram* pgm);

//! the functional domains of a builtin variant, fixed when the code that calls it was parsed, that are checked against
//! the restrictions of the code making the call as for a variant found at run time
/** The variant was checked against the options of the Program of the code when it was parsed; module code that a
    sandboxed caller calls runs with the caller's restrictions too, which only a check of the call can see (qore#9153).
    The other domains of such a variant are checked where their use is (a policy of the governing sandbox, a check of
    the calling code's restrictions in the builtin code), or are listed with the reason that they are not, in
    examples/test/runner/test_fixed_variant_domain_inventory.py, which checks this list
*/
#define QORE_FIXED_VARIANT_CALLER_CHECKED_DOMAINS (QDOM_EXTERNAL_INFO)

//! returns \a denied without the external-information domain if a host grant lends it to the running code
/** A host grant (SandboxManager::callWithSystemPolicy(), a capability of SandboxManager::createSystemPolicyCall())
    lends the external-information restriction of the calling code to the trusted code that it runs; the code that the
    grant does not cover (a callback or an object of restricted code, code that a sandbox governs) is still restricted
    (see qore_caller_restricts_domain())
*/
DLLLOCAL int64 qore_relieve_lent_caller_domains(int64 denied);

//! returns true if the running code may not read external information, as for a call of a builtin variant of the
//! external-information domain (the process information variables, qore#9153)
/** The runtime parse options of the running code, with the restrictions of a sandboxed caller that module code runs
    with and without the domains that a library module declares for its own code, deny it and no host grant lends it
    (qore_relieve_lent_caller_domains()), or the code is the code of a host Program that runs for a borrower restricted
    from external information
*/
DLLLOCAL bool qore_runtime_withholds_external_info();

//! returns QDOM_EXTERNAL_INFO if \a vflags has it and the code of \a pgm, a module's, runs for an object or a call
//! reference of code restricted from it (see qore_provenance_restricts_external_info()), unless the library module
//! declares the domain for its own code; else QDOM_DEFAULT
/** For the checks of a call of a builtin variant that runs in \a pgm whose runtime parse options do not have the
    restriction: a closure or object created for restricted code that runs on a thread that the restricted code did
    not start (qore#9153).  The relief is decided on the code as the variant check decides it
    (qore_get_variant_denied_domains_intern()): the domains that the decision on the calling code read, if it is the
    own code of \a pgm, else, for a call through a call reference, those that the decision on the code that created it
    read, if that is the own code of \a pgm (qore#9013)

    @param vflags the functional domains of the variant
    @param pgm the Program that the call runs in
    @param caller_code the code making the call, as decided for the call
    @param call_ref_creator the context that created the call reference that the call is made through, else nullptr
*/
DLLLOCAL int64 qore_get_provenance_denied_domains(int64 vflags, const QoreProgram* pgm,
        const QoreCallerCode* caller_code, const QoreCallRefCreatorOptions* call_ref_creator);

//! sets the runtime parse options override for a call of a user variant; see qore_set_user_call_runtime_po_override()
/** The part of qore_set_user_call_runtime_po_override() for module code and for code that runs in a Program other
    than the one that defined it
*/
DLLLOCAL QORE_INTERN_NOINLINE void qore_set_user_call_runtime_po_override_slow(
        RuntimeParseOptionsOverrideHelper& helper, const QoreProgram* exec_pgm, const UserVariantBase* uvb,
        const QoreParseOptions* caller_po, const QoreProgram* caller_pgm);

//! returns the override for module code entered in its own Program \a module_pgm from \a caller_pgm
/** Module code runs with its module's options; for a sandboxed caller (see
    runtime_module_call_inherits_caller_restrictions()) also with the caller's restrictions, which the override then
    records (QoreCallParseOptionsOverride::caller_restrictions)

    @param module_pgm the module's Program
    @param caller_po the effective options of the code making the call
    @param caller_pgm the Program making the call, or nullptr
*/
DLLLOCAL QoreCallParseOptionsOverride qore_get_module_call_runtime_po_override(const QoreProgram* module_pgm,
        const QoreParseOptions& caller_po, const QoreProgram* caller_pgm);

//! returns the override for module code entered in its own Program \a module_pgm from \a caller_pgm
/** @param module_pgm the module's Program
    @param caller_po the effective options of the code making the call, or nullptr if they are those of
    \a caller_pgm, which are then determined only if they are needed (for a sandboxed caller)
    @param caller_pgm the Program making the call, or nullptr
    @param td the data of the current thread, which the override carries (QoreCallParseOptionsOverride::td)
*/
DLLLOCAL QoreCallParseOptionsOverride qore_get_module_call_runtime_po_override(const QoreProgram* module_pgm,
        const QoreParseOptions* caller_po, const QoreProgram* caller_pgm, ThreadData* td);

//! the code flags of builtin variants that module code running in its own Program calls without the restrictions
//! inherited from its caller (see runtime_get_own_program_state_parse_options())
#define QCF_CALLER_RESTRICTION_RELIEF (QCF_OWN_PROGRAM_STATE | QCF_CURRENT_THREAD_ONLY | QCF_MODULE_OWNED)

class UserVariantExecHelper;
class QoreJIT;

//! The highest number of parameters of a variant with a JIT call-reference entry (QoreJITCallRefEntry)
constexpr unsigned QORE_JIT_CALLREF_MAX_PARAMS = 15;

//! The native entry of a JIT-compiled variant that a call through a reference to it takes (qore#5725)
/** The JIT counterpart of an AOT function's call-reference entry (QoreAOTCallRefEntry): an adapter that the batch
    module that defines the variant's native fast entry emits next to it, which takes the arguments in an array of raw
    slots, one for each parameter, in the kind of the parameter (BatchCalleeParamKind: the bits of an int, a float or a
    bool, 0 or 1, or a borrowed NaN-boxed value), calls the fast entry and returns its value in the same raw form, in
    the kind of its return (BatchCalleeReturnKind); see QoreJIT::compileFunctionBatchInternal().  It is published on
    the variant with the standard entry that was installed with it (UserVariantBase::publishJITCallRefEntry()) and
    serves only while that is the variant's native code (UserVariantBase::getJITCallRefEntry()).
*/
struct QoreJITCallRefEntry {
    //! the adapter: the raw arguments and the exception sink; returns the raw value
    using fn_t = uint64_t (*)(const uint64_t* raw_args, ExceptionSink* xsink);

    //! the standard native entry of the variant that the entry was published with
    JitFunctionPtr fn = nullptr;
    //! the adapter
    fn_t cref_fn = nullptr;
    //! the entry published before this one, which a thread may still read: freed with the variant
    const QoreJITCallRefEntry* prev = nullptr;
    //! the number of parameters, at most QORE_JIT_CALLREF_MAX_PARAMS
    uint8_t nparams = 0;
    //! the kind of the value that the adapter returns (BatchCalleeReturnKind)
    uint8_t ret_kind = 0;
    //! true if the body of the fast entry does not observe the object and class context it runs in
    //! (BatchCalleeInfo::context_free_body), so that a call need not switch to the callee's
    bool context_free_body = false;
    //! true if the fast entry cannot take the temporary arguments that a call gives (a parameter takes its argument
    //! over: qore_ir_fast_entry_refuses_given_args())
    bool refuses_given_args = false;
    //! the parameters (a bit for each, the first in bit 0) whose object argument a call marks with a real reference
    //! of its own while it runs, as the binding of the parameter in a call of the standard entry does
    //! (qore_rt_try_call_jit_callref_entry_t()): the boxed parameters that can hold an object and are not of the type
    //! object, whose fast entry marks its object itself
    uint16_t real_ref_params = 0;
    //! the kind of each parameter (BatchCalleeParamKind)
    uint8_t kinds[QORE_JIT_CALLREF_MAX_PARAMS] = {};
};
static_assert(QORE_JIT_CALLREF_MAX_PARAMS <= 16, "QoreJITCallRefEntry::real_ref_params has a bit for each parameter");

// base implementation shared between all user variants
class UserVariantBase {
    friend class UserVariantExecHelper;
    friend class QoreJIT;

public:
    //! Tiered compilation execution tier
    enum ExecutionTier : uint8_t { TIER_AST = 0, TIER_IR = 1, TIER_JIT = 2 };

protected:
    UserSignature signature;
    StatementBlock* statements;
    //! Source-stripped AOT has no executable AST body, but ProgramControl and
    //! debugger APIs still need a stable function-entry statement identity.
    StatementBlock* aot_entry_statement = nullptr;
    //! Source function owning this variant. Used by IR lowering to identify
    //! self-recursive direct calls by pointer identity even when JIT symbol names
    //! are uniquified.
    const QoreFunction* source_qf = nullptr;
    // for "synchronized" functions
    VRMutex* gate;
    //! the name of the call stack frame of a call of the variant; see getCallName()
    mutable std::string call_name;
    //! set (release) once call_name is built; native code pushes frames with it on every call, so the check is a
    //! single load
    mutable std::atomic<bool> call_name_ready{false};

    //! Builds call_name; see getCallName()
    DLLLOCAL void buildCallName() const;

public:
    QoreProgram* pgm;
    //! the ID of \a pgm, which identifies it after it has been deleted; see setProgram()
    qore_program_id_t pgm_id;
    //! the identity of the variant, which is never reused, unlike its address
    /** The caches of calls that outlive variants are keyed by it: a variant is freed with the code that parsed it,
        also while its Program lives (the code of an Expression), and the allocator can give its memory, and that of its
        IR, to a variant parsed after it; see design/program-teardown-lifetime.md, "Caches that outlive their objects"
    */
    const uint64_t serial;

    //! returns a new serial for a variant or a closure function; serials start at 1 and are never reused
    DLLLOCAL static uint64_t getNextSerial();

    //! true once a call has found that \a pgm stays allocated while any code can run (a module's Program; see
    //! qore_program_has_module_lifetime()), so a call from another Program needs no reference to it
    /** Set by QoreSourceProgramHolder::setVariant() while it holds a reference to the Program, and by the
        call-reference entries of closures (qore_rt_closure_program_has_module_lifetime() in JITRuntime.cpp), which
        read the Program through the variant's dependency reference (setProgram()), which keeps its memory; never
        cleared, as setProgram() is called only before the variant can be called
    */
    mutable std::atomic<bool> pgm_module_lifetime{false};
    //! the reasons why the fast paths of native code take the call path for the variant: a bitmask of
    //! FAST_CALL_BLOCK_* values, tested with one load by the fast paths (fastCallBlocked())
    mutable std::atomic<uint8_t> fast_call_blocks{0};
    //! fast_call_blocks: the deletion of \a pgm has started: a fast path that evaluates the variant's code without
    //! entering the Program takes the call path then, which refuses the call (qore#5822)
    static constexpr uint8_t FAST_CALL_BLOCK_PGM_DELETED = 1;
    //! fast_call_blocks: a closure of the variant was created that runs in another Program than \a pgm: the call path
    //! holds \a pgm before anything of the variant (its parameter types) is read (qore#7202); never cleared
    static constexpr uint8_t FAST_CALL_BLOCK_RUNS_FOREIGN = 2;
    //! fast_call_blocks: the variant is synchronized (\a gate != nullptr): the call path acquires \a gate
    //! (UserVariantBase::evalTiered() / evalIntern()), so fast paths that bypass it (such as execClosureDirect())
    //! fall through with no extra check for non-synchronized variants (qore#8235); never cleared
    static constexpr uint8_t FAST_CALL_BLOCK_SYNCHRONIZED = 4;

    //! returns true once the deletion of \a pgm has started (see FAST_CALL_BLOCK_PGM_DELETED)
    DLLLOCAL bool pgmDeleted() const {
        return fast_call_blocks.load(std::memory_order_acquire) & FAST_CALL_BLOCK_PGM_DELETED;
    }

    //! returns true if the fast paths of native code take the call path for the variant (see fast_call_blocks)
    DLLLOCAL bool fastCallBlocked() const {
        return fast_call_blocks.load(std::memory_order_acquire);
    }
    //! the previous variant in its Program's list of variants; protected by the Program's user_variant_lock (see
    //! qore_program_private::registerUserVariant())
    mutable const UserVariantBase* uv_prev = nullptr;
    //! the next variant in its Program's list of variants; protected by the Program's user_variant_lock
    mutable const UserVariantBase* uv_next = nullptr;

    //! sets the Program of the variant, which stays allocated while the variant lives
    /** A variant can outlive its Program: another Program calls it through an imported function, a call reference,
        a closure or an object, and the call is refused once the Program is deleted (PROGRAM-ERROR).  The checks made
        before the call is refused read the Program (whether a debugger is attached to it, for example), so the
        variant holds a dependency reference to it, which keeps its memory but not its data (qore#5822)
    */
    DLLLOCAL void setProgram(QoreProgram* p);

protected:
    // flag to recheck params against committed after type resolution
    bool recheck;
    // flag to tell if variant has been initialized or not (still in pending list)
    bool init;

    // Tiered compilation state
    mutable std::atomic<uint64_t> exec_count{0};
    mutable std::atomic<ExecutionTier> current_tier{TIER_AST};
    //! Published IR body for this variant; see getCachedIR() for the publication contract.
    mutable std::atomic<QoreIRFunction*> cached_ir{nullptr};
    //! Private IR lowerings used for batch JIT compilation.  JIT-compiled code
    //! embeds raw pointers into these instructions (LValuePath step vectors and
    //! friends), so the IR has to outlive the machine code that reads it.  Every
    //! generation is kept: code compiled from an earlier lowering can still be
    //! executing on another thread when a newer one is installed.  Appended by
    //! the background compile thread under QoreJIT::compile_mutex.
    mutable std::vector<std::shared_ptr<QoreIRFunction>> jit_owned_ir;
    mutable std::atomic<JitFunctionPtr> cached_jit_fn{nullptr};
    mutable AotFunctionPtr cached_aot_fn = nullptr;
    //! the location of the body of the AOT-compiled function, which its image holds (QoreAOTFunc::body_loc)
    const QoreProgramLocation* aot_body_loc = nullptr;
    mutable std::atomic<QoreAOTContext*> cached_aot_ctx{nullptr};
    //! the lowering of the variant to IR, once, unless it did not complete: a lowering stopped by a request pending
    //! for its thread (qore#8321) or for lack of stack (qore#8033) is made again by a later call (see lowerIR())
    mutable QoreRetryableOnce ir_lower_once;
    //! the stack that a lowering stopped for lack of stack needs before it is made again; 0 if none stopped
    /** Set by the thread that ran the lowering, from the stack that it could use (q_thread_ir_lowering_stack_budget())
        with qore_ir_lowering_retry_budget(); see lowerIR()
    */
    mutable std::atomic<size_t> ir_lower_retry_budget{0};
    //! true once a lowering of the variant was not made to its end (irLoweringStopped()), or the search for the callees
    //! of its JIT batch (attemptJITCompilation()): a later call makes it again (see irLoweringDeferred(), qore#9787)
    mutable std::atomic<bool> ir_lower_stopped{false};
    //! JIT compilation state: 0=not started, 1=submitted, 2=done (success or failure)
    /** A compile whose lowered code is over QORE_JIT_MAX_LLVM_INSTRUCTIONS goes back from 1 to 0 once, with
        jit_split_next set, instead of to 2 (see retryJITCompilationSplit(), qore#7994); a claim whose split copy's
        lowering stopped for lack of stack, or that a thread with less stack than jit_split_retry_budget took, goes
        back from 1 to 0 as well (releaseJITClaim(), qore#8033), and so does one whose batch was not prepared to its
        end (qore#9787)
    */
    mutable std::atomic<int> jit_compile_state{0};
    //! the next promotion attempt splits the function (attemptJITCompilation()): its whole native compilation was over
    //! QORE_JIT_MAX_LLVM_INSTRUCTIONS (qore#7994); set by the thread that held the claim before it released it
    mutable std::atomic<bool> jit_split_next{false};
    //! the stack that a lowering of the split of the function that stopped for lack of stack needs before it is made
    //! again (attemptJITCompilation(), qore#8033); 0 if none stopped
    mutable std::atomic<size_t> jit_split_retry_budget{0};
    mutable std::atomic_bool ir_lower_failed{false};
    //! True when native JIT compilation is permanently unavailable for this variant
    mutable std::atomic<bool> jit_compile_failed{false};

    //! Releases the claim of a compile whose lowered code was over QORE_JIT_MAX_LLVM_INSTRUCTIONS for a split at the
    //! next promotion attempt (qore#7994)
    /** Called by the thread that holds the claim (jit_compile_state 1), after the compile of the whole function, or
        of the batch of which it is the root, failed on that budget only.  Returns false, changing nothing, when the
        function cannot be split (the split is disabled, or the function is over QORE_JIT_MAX_SPLIT_IR_INSTRUCTIONS),
        or when the compile no longer holds the claim (another function's batch promoted it); the caller then fails
        the variant as before.  Otherwise it sets jit_split_next and only then releases the claim (state 0, with a
        compare-exchange), so the thread that claims it next sees the flag.  A variant is released at most once
        (asserted): the compile of a variant released for a split is the split's, which reports no such failure.
        @param instructions the size of the IR that was compiled
    */
    DLLLOCAL bool retryJITCompilationSplit(size_t instructions) const;
    //! Releases the claim of a JIT compilation (state 1 to 0) if this thread still holds it (qore#8033)
    DLLLOCAL void releaseJITClaim() const;
    bool is_closure = false;  //!< true for closure variants
    //! true for a closure parsed in a member default of a generic hashdecl, which names the type parameters of the
    //! hashdecl and runs with an instantiation of it as the receiver; a call of it with such a receiver runs the IR
    //! specialized for the receiver, as a call of a method of a generic class does (qore#6269)
    bool generic_hashdecl_code = false;
    //! the functional domains declared in Qore source with \c [dom=...] (QDOM_* bits; QDOM_DEFAULT = none)
    int64 declared_domain = QDOM_DEFAULT;
    //! the message of the \c deprecated("...") modifier of a deprecated variant; set only when one was given in Qore
    //! source, and only read when a call to the variant gives the DEPRECATED warning or by reflection (qore#96)
    QoreStringNodeHolder deprecation_message;
    //! Deopt counter: incremented on JIT guard failure, triggers recompilation
    mutable std::atomic<uint32_t> deopt_count{0};
    //! JIT recompilation state: 0=not started, 1=submitted, 2=done
    mutable std::atomic<int> jit_recompile_state{0};
    // The following flags describe the published body (the cached IR or the registered AOT function); they are
    // read without a lock by threads running the variant, so they are written only when a body is published
    // (publishIRContextFlags(), AOT registration) and never while lowering a body that may not be published, such
    // as a specialized body or one lowered again for native compilation.  The defaults are conservative: a reader
    // that sees them instead of the values of a body published at the same time only instantiates more.
    //! True if all body locals are IR-only (enables skipping instantiation in fast call path)
    mutable std::atomic<bool> all_body_locals_ir_only{false};
    //! True if the body reads the implicit arguments ($1, $$) of its own call outside any operator that sets them
    /** such a variant is not called through the fast, inlined or native entries, which set no implicit arguments for
        it (qore#5805); set by the parse of the body
    */
    bool reads_implicit_args = false;
    //! True if argv is actually referenced in the function body
    mutable std::atomic<bool> uses_argv{true};
    //! True if self is actually referenced in the function body
    mutable std::atomic<bool> uses_self{true};
    //! Specialized IR functions keyed by concrete receiver and method type arguments
    /** The lock of the cache is a stripe of a lock array that the fork handlers acquire before fork() (qore#7554; see
        qore_cache_stripe_lock()): it is held only around a read or a change of the cache itself
    */
    DLLLOCAL std::mutex& specializedIRMutex() const;
    /** Looked up by a QoreGenericSpecializationView of the call, so a call of a cached specialization makes no key
    */
    /** The IR is shared with the calls that run it: a call holds it while it runs, so an entry can be removed while
        the specialization is running (issue #5765)
    */
    mutable std::unordered_map<QoreGenericSpecializationKey, QoreSpecializedIRRef,
        QoreGenericSpecializationKeyHash, QoreGenericSpecializationKeyEqual> specialized_ir_cache;
    //! The registration of specialized_ir_cache by the types of its keys (issue #5765)
    class SpecializedIRCache : public QoreGenericTypeCache {
    public:
        DLLLOCAL SpecializedIRCache(const UserVariantBase& v) : v(v) {
        }

        DLLLOCAL virtual bool evictDeadTypes(const std::set<const QoreTypeInfo*>& dead,
                qore_generic_cache_release_list_t& release);

    private:
        const UserVariantBase& v;
    };
    //! created with the first specialization, under specializedIRMutex(); unregistered by the destructor
    mutable std::unique_ptr<SpecializedIRCache> specialized_ir_registration;
    //! Protects lazy source-stripped AOT debug IR materialization.
    mutable QoreForkSafeMutex aot_debug_ir_mutex;
    //! Serialized fallback IR installed before AOT publication and protected during materialization.
    mutable std::shared_ptr<const QoreAOTLazyClosureIR> aot_lazy_closure_ir;
    mutable QoreForkSafeMutex aot_lazy_closure_ir_mutex;
    //! Lock-free closure-call guard; publishes aot_lazy_closure_ir before first invocation.
    mutable std::atomic<bool> has_aot_lazy_closure_ir{false};
    //! The serialized IR of a closure with a native body, compiled with debugging (qcc -g), which runs in the IR
    //! interpreter while a debugger is attached (materializeAOTClosureDebugIR(); qore#7752); protected by
    //! aot_lazy_closure_ir_mutex
    mutable std::shared_ptr<const QoreAOTLazyClosureIR> aot_closure_debug_ir;
    //! Serialized source-stripped function IR installed for qcc parse-time execution.
    mutable std::shared_ptr<const QoreAOTLazyFunctionIR> aot_lazy_function_ir;
    //! Entry in the shared lazy-function descriptor table.
    mutable uint32_t aot_lazy_function_ir_index = 0;
    mutable QoreForkSafeMutex aot_lazy_function_ir_mutex;
    //! Lock-free call guard; publishes aot_lazy_function_ir before first invocation.
    mutable std::atomic<bool> has_aot_lazy_function_ir{false};
    //! Initialized before cached_aot_ctx is published. cached_aot_fn remains the native symbol for lookup.
    mutable AotFunctionPtr aot_body_entry = nullptr;
    //! The call-reference entry of the AOT function (qore#5578; see getAOTCallRefEntry()): published once, with a
    //! release store, and never changed after
    mutable std::atomic<const QoreAOTCallRefEntry*> aot_callref_entry{nullptr};
    //! The generation of the registrations of call-reference entries (qore_aot_callref_registration_generation()) for
    //! which the last lookup found no entry, or 0 if none was made
    mutable std::atomic<uint32_t> aot_callref_miss_generation{0};
public:
    //! The positions of the captured variables of a closure in the order of the slots of its call-reference entry
    /** (qore#5578 A2; see qore_rt_call_ref_closure_t() in JITRuntime.cpp): 0 until computed, then
        QORE_AOT_CALLREF_CAPTURE_MAP_VALID with 4 bits for each slot giving the position of its variable among the
        closure's captured variables (the order of the closure's cvec), or QORE_AOT_CALLREF_CAPTURE_MAP_INVALID if the
        variables do not match the entry's names or the variant needs the generic call path
        (isStaticallyFastCallEligible()); computed from the published entry, which never changes, the closure's
        variables, which are those of the variant's code, and the variant's code, so every thread computes the same
        value
    */
    mutable std::atomic<uint32_t> aot_callref_capture_map{0};
protected:
    //! The JIT call-reference entry of the variant (qore#5725; see getJITCallRefEntry()): replaced with a release
    //! store when native code is installed with another one; the entries replaced stay until the variant is destroyed
    mutable std::atomic<const QoreJITCallRefEntry*> jit_callref_entry{nullptr};

    //! looks up the call-reference entry in the registry; see getAOTCallRefEntry()
    DLLLOCAL const QoreAOTCallRefEntry* lookupAOTCallRefEntry() const;

    template <typename Completion = QoreCallCompletion>
    DLLLOCAL QoreValue evalIntern(const char* name, ReferenceHolder<QoreListNode>& argv, QoreObject* self,
            ExceptionSink* xsink, Completion completion = {}) const;
    DLLLOCAL QoreValue eval(const char* name, CodeEvaluationHelper* ceh, QoreObject* self, ExceptionSink* xsink,
            const qore_class_private* qc = nullptr, bool ref_obj = true) const;
    //! eval() for a call without a CodeEvaluationHelper (destructors), which has a helper of its own for the override
    DLLLOCAL QORE_INTERN_NOINLINE QoreValue evalWithoutHelper(const char* name, QoreObject* self,
            ExceptionSink* xsink, const qore_class_private* qc, bool ref_obj) const;
    DLLLOCAL int setupCall(CodeEvaluationHelper* ceh, ReferenceHolder<QoreListNode>& argv, ExceptionSink* xsink)
            const;

    //! Tiered compilation dispatch path
    template <typename Completion = QoreCallCompletion>
    DLLLOCAL QoreValue evalTiered(const char* name, ReferenceHolder<QoreListNode>& argv, QoreObject* self,
            ExceptionSink* xsink, bool caller_has_frame_boundary = false, Completion completion = {}) const;
    //! Attempt to lower to IR; called through \a ir_lower_once (see lowerIR())
    /** If @p raise_on_failure is true and lowering fails, a parseException
        is raised describing the gap.  Used for parse-time eager compilation
        under --exec-mode=ir/jit/tiered so IR gaps surface as parse errors
        rather than silently falling back to AST.

        @return true if the outcome is final (the variant was lowered, or it can never be lowered), false if the
        lowering stopped without failing: for lack of stack, which a later call with more stack makes again (see
        lowerIR(), qore#8033), or because a request pending for the thread (a Program interrupt, a sandbox limit, a
        thread cancellation) stopped it, which a later call tries again; with @p raise_on_failure, a request that is
        still pending is raised as a parse exception (qore#8321)
    */
    DLLLOCAL bool attemptIRLowering(const char* name, bool raise_on_failure = false,
            bool promote_to_ir = true) const;
    //! Promotes the variant to the IR tier from evalTiered(): publishes a cached body, or lowers it once (qore#5719, qore#10292)
    /** Out of line, so that the once-flag machinery (QoreRetryableOnce) and the first-call lowering hooks of module
        code and closures do not enlarge the frame of evalTiered(), which is on the per-call path of interpreted code
    */
    DLLLOCAL void promoteToIRTier(const char* name, bool first_call_ir) const;
    //! Lowers the variant to IR
    /** @param native_throw_terminates see the JIT split (qore#7994)
        @param enable_licm false for the private copy of a function that the JIT splits (qore#6379): hoisted values make
        regions of the outliner fail
        @param stack_limited if not nullptr, set to true when lowering stopped for lack of stack (see
        QoreIRLowering::stackLimitReached()); such a failure is not recorded with \a mark_failure (qore#8033)
        @param stopped if not null, set to true when the lowering failed because a request pending for the thread
        stopped it (see qore_cancel_stopped()): the failure is then neither recorded as an IR fallback nor marked
        (\a ir_lower_failed), and with @p raise_on_failure a request that is still pending is raised as a parse
        exception instead of IR-COMPILATION-ERROR (qore#8321); also set to true, and nothing is raised, when the
        lowering was made to its end but not all of the passes after it (qore#9787)
    */
    DLLLOCAL QoreIRFunction* lowerIRFunction(const char* name, const std::string& unique_name,
            const QoreTypeInfo* specialization_receiver_type_info,
            const QoreTypeParamInstantiation* specialization_type_param_instantiation,
            bool mark_failure, bool raise_on_failure, bool native_throw_terminates = false,
            bool enable_licm = true, bool* stack_limited = nullptr, bool* stopped = nullptr) const;
    //! Returns true if a lowering of the variant stopped for lack of stack and this thread has no more stack for it
    DLLLOCAL bool irLoweringStackBlocked(size_t retry_budget) const;
    //! Records a lowering of the variant that stopped for lack of stack with the given stack; returns false
    /** @param name the name of the variant
        @param budget the stack that the lowering could use (q_thread_ir_lowering_stack_budget())
        @param at_start true if the lowering stopped before it started: the IR fallback that a stopped lowering
        records (see lowerIRFunction()) is recorded
    */
    DLLLOCAL bool irLoweringStackStop(const char* name, size_t budget, bool at_start) const;
    //! Returns true if a lowering that failed was stopped by a request pending for the thread (qore#8321)
    /** @param found_count qore_get_cancel_found_count() when the lowering started
        @param raise_on_failure true if a request that is still pending is raised as a parse exception
        @param stopped set to true if the lowering was stopped; may be null
    */
    DLLLOCAL bool irLoweringStopped(unsigned found_count, bool raise_on_failure, bool* stopped) const;
    //! Returns true if a lowering of the variant would not be made to its end in this thread now
    /** True only after a lowering of the variant was not made to its end (\a ir_lower_stopped): a call for which it
        is true does not lower the variant, in constant time, and a later call lowers it (qore#9787)
    */
    DLLLOCAL bool irLoweringDeferred() const;
    //! Returns the specialization of the code for the receiver and type arguments, lowered on first use
    /** @param stopped set to true if the lowering was stopped by a request pending for the thread, which is no
        failure of the lowering (qore#8321); may be null
    */
    DLLLOCAL QoreSpecializedIRRef getOrCreateSpecializedIR(const char* name,
            const QoreTypeInfo* receiver_type_info,
            const QoreTypeParamInstantiation* type_param_instantiation,
            bool raise_on_failure, bool* stopped = nullptr) const;
    template <typename Completion = QoreCallCompletion>
    DLLLOCAL QORE_INTERN_NOINLINE QoreValue evalSpecializedIR(const char* name, const QoreIRFunction* ir,
            ReferenceHolder<QoreListNode>& argv, QoreObject* self, ExceptionSink* xsink,
            bool caller_has_frame_boundary, Completion completion = {}) const;
    //! Materialize source-stripped AOT debug IR on demand when a debugger is attached.
    DLLLOCAL bool materializeAOTDebugIR(const char* name, ExceptionSink* xsink) const;

    //! Materialize source-stripped closure fallback IR if one is installed.
    DLLLOCAL bool materializeLazyAOTClosureIR(const char* name, ExceptionSink* xsink) const;

    //! Materializes the debug IR of a closure with a native body when a debugger is attached (qore#7752)
    /** @return true if the closure has its IR now, false if it has no debug IR (it was not compiled with debugging,
        or has no native body) or the IR could not be materialized (with an exception raised)
    */
    DLLLOCAL bool materializeAOTClosureDebugIR(const char* name, ExceptionSink* xsink) const;

    //! Materialize source-stripped function fallback IR if one is installed.
    DLLLOCAL bool materializeLazyAOTFunctionIR(const char* name, ExceptionSink* xsink) const;

    //! Attempt JIT compilation; called via std::call_once
    DLLLOCAL void attemptJITCompilation() const;
    //! Attempt JIT recompilation with updated type profiles after deopt
    DLLLOCAL void attemptJITRecompilation() const;

public:
    DLLLOCAL UserVariantBase(StatementBlock* b, int n_sig_first_line, int n_sig_last_line, QoreValue params,
            RetTypeInfo* rv, bool synced);
    DLLLOCAL virtual ~UserVariantBase();

    DLLLOCAL virtual const AbstractQoreFunctionVariant* getAbstractFunctionVariant() const = 0;

    //! raises INVALID-FUNCTION-ACCESS and returns -1 if the calling code is restricted from the declared domain
    /** For a variant of a module's code that declares a functional domain: the code of the module that calls it can
        call it for code that is restricted from the domain (qore#6337)
    */
    DLLLOCAL QORE_INTERN_NOINLINE int checkCallerDomain(const char* name, ExceptionSink* xsink) const;

    //! Returns the functional domains declared on this variant in Qore source (QDOM_* bits)
    DLLLOCAL int64 getDeclaredDomain() const {
        return declared_domain;
    }

    //! Sets the functional domains declared on this variant; must be called before the variant is added to its function
    DLLLOCAL void setDeclaredDomain(int64 dom) {
        declared_domain = dom;
    }

    //! Returns true if the variant reads the implicit arguments of its own call (see reads_implicit_args)
    DLLLOCAL bool readsImplicitArgs() const {
        return reads_implicit_args;
    }

    //! Marks a variant read from an AOT image as one that reads the implicit arguments of its own call, as the parse of
    //! its source does (qore#8601); must be called before the variant is first called, as the call paths that it
    //! keeps the variant off are chosen at its first call
    DLLLOCAL void setReadsImplicitArgs() {
        reads_implicit_args = true;
    }

    //! Returns the message of the \c deprecated("...") modifier of this variant, or nullptr if none was given
    /** the message is only set on a variant flagged QCF_DEPRECATED (qore#96)
    */
    DLLLOCAL const QoreStringNode* getDeprecationMessage() const {
        return *deprecation_message;
    }

    //! Sets the message of the \c deprecated("...") modifier of this variant; takes ownership of \a msg
    /** must be called at parse time, before the variant is added to its function; the variant must be flagged
        QCF_DEPRECATED (qore#96)
    */
    DLLLOCAL void setDeprecationMessage(QoreStringNode* msg) {
        assert(msg);
        assert(getAbstractFunctionVariant()->getFlags() & QCF_DEPRECATED);
        assert(!deprecation_message);
        deprecation_message = msg;
    }

    //! Marks a closure parsed in a member default of a generic hashdecl (see \a generic_hashdecl_code)
    /** must be called at parse time, before the closure can be called
    */
    DLLLOCAL void setGenericHashDeclCode() {
        generic_hashdecl_code = true;
    }

    /** Install serialized closure IR during single-threaded AOT registration, before publication.
        @param lazy_ir immutable metadata required to reconstruct the fallback IR
    */
    DLLLOCAL void setLazyAOTClosureIR(std::shared_ptr<const QoreAOTLazyClosureIR> lazy_ir) const {
        aot_lazy_closure_ir = std::move(lazy_ir);
        has_aot_lazy_closure_ir.store(true, std::memory_order_release);
    }

    //! Installs the serialized IR of a closure with a native body compiled with debugging (qore#7752)
    /** During single-threaded AOT registration, before publication; the IR runs only while a debugger is attached
    */
    DLLLOCAL void setAOTClosureDebugIR(std::shared_ptr<const QoreAOTLazyClosureIR> debug_ir) const {
        aot_closure_debug_ir = std::move(debug_ir);
    }

    //! @return true when this closure has deferred fallback IR to materialize
    DLLLOCAL bool hasLazyAOTClosureIR() const {
        return has_aot_lazy_closure_ir.load(std::memory_order_acquire);
    }

    /** Install serialized function IR for source-stripped qcc parse-time execution.
        The descriptor is immutable and published before the combined program can execute.
    */
    DLLLOCAL void setLazyAOTFunctionIR(std::shared_ptr<const QoreAOTLazyFunctionIR> lazy_ir,
            uint32_t entry_index = 0) const {
        aot_lazy_function_ir = std::move(lazy_ir);
        aot_lazy_function_ir_index = entry_index;
        has_aot_lazy_function_ir.store(true, std::memory_order_release);
    }

    //! @return true when this source-stripped function has deferred executable IR
    DLLLOCAL bool hasLazyAOTFunctionIR() const {
        return has_aot_lazy_function_ir.load(std::memory_order_acquire);
    }

    /** Returns cached IR specialized for the concrete generic call context, creating it when needed.
        @param name call name used to label newly lowered IR
        @param receiver_type_info concrete parameterized receiver type
        @param type_param_instantiation optional concrete method or function type arguments
        @return the cached specialized IR, or nullptr when specialization is unavailable
    */
    DLLLOCAL QoreSpecializedIRRef getOrCreateSpecializedIRForFastCall(const char* name,
            const QoreTypeInfo* receiver_type_info,
            const QoreTypeParamInstantiation* type_param_instantiation = nullptr) const {
        return getOrCreateSpecializedIR(name, receiver_type_info, type_param_instantiation, false);
    }
    //! Returns the function that owns the variant, if known
    DLLLOCAL const QoreFunction* getSourceFunction() const {
        return source_qf;
    }

    //! Recompiles the variant as UserVariantBase::attemptJITRecompilation() does after its profiled guards have
    //! deoptimized, without the deoptimizations
    /** The function is compiled alone, not in a batch, so its recursive calls are made with the native self-recursive
        call helper.  For tests only (dbg_jit_recompile_native_code(), qore#6317).

        @return true if native code is installed after the recompilation
    */
    DLLLOCAL bool dbgRecompileNativeCode() const {
        if (!cached_ir.load(std::memory_order_acquire)) {
            return false;
        }
        int expected = jit_recompile_state.load(std::memory_order_acquire);
        if (expected == 1 || !jit_recompile_state.compare_exchange_strong(expected, 1)) {
            return false;
        }
        attemptJITRecompilation();
        return hasCachedFunction();
    }

    //! Removes the installed native code of the variant without recompiling it
    /** As UserVariantBase::attemptJITRecompilation() removes it while it recompiles the variant; the variant runs on
        the IR tier until it is compiled again.  For tests only (dbg_jit_drop_native_code(), qore#6317).

        @return true if native code was installed
    */
    DLLLOCAL bool dbgDropNativeCode() const {
        bool had = hasCachedFunction();
        cached_jit_fn.store(nullptr, std::memory_order_release);
        if (current_tier.load(std::memory_order_acquire) == TIER_JIT) {
            current_tier.store(TIER_IR, std::memory_order_release);
        }
        return had;
    }

    DLLLOCAL UserSignature* getUserSignature() const {
        return const_cast<UserSignature*>(&signature);
    }

    //! Records the function owning the variant, if it has not been recorded (UserFunctionVariant::parseInit())
    DLLLOCAL void setSourceFunction(const QoreFunction* f) {
        if (!source_qf) {
            source_qf = f;
        }
    }

    //! Returns the name of the call stack frame of a call of the variant, as an AST call names it
    /** The name of the function, qualified with its class for a method (see CodeEvaluationHelper::setCallName());
        built once, it is valid as long as the variant exists, so native code can push frames with it.

        Always inlined (one load and a branch; buildCallName() stays out of line): it is read on the fast paths of
        compiled calls (qore_rt_call_fast_with_target()), which must not call it out of line (qore#5725)
    */
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE const std::string& getCallName() const {
        if (!call_name_ready.load(std::memory_order_acquire)) {
            buildCallName();
        }
        return call_name;
    }

    DLLLOCAL void setTypeParameters(std::vector<QoreGenericTypeParam>&& type_params) {
        signature.setTypeParameters(std::move(type_params));
    }

    DLLLOCAL bool hasTypeParameters() const {
        return signature.hasTypeParameters();
    }

    DLLLOCAL bool isSynchronized() const {
        return (bool)gate;
    }

    //! Returns the recursion count of the gate of a synchronized variant (0 if no thread holds it), or -1 if the
    //! variant is not synchronized; for tests only (dbg_synchronized_gate_count(), qore#8470)
    DLLLOCAL int dbgGateCount() const;

    DLLLOCAL void setInit() {
        init = true;
    }

    DLLLOCAL bool getInit() const {
        return init;
    }

    //! Public wrapper for evalTiered() - allows IR interpreter cross-function dispatch
    //! without building AST fallback nodes.
    DLLLOCAL QoreValue callTieredPublic(const char* name, ReferenceHolder<QoreListNode>& argv,
            QoreObject* self, ExceptionSink* xsink) const {
        return evalTiered(name, argv, self, xsink);
    }

    //! Account for one execution reached via the fast-call runtime path
    //! (qore_rt_call_fast), which bypasses evalTiered().  Increments the
    //! execution counter and triggers background JIT promotion when the function
    //! becomes hot, so tiered-mode functions called only as callees (from IR or
    //! native code) still get promoted to native.  No-op once native, after a
    //! failed compile, or when there is no cached IR.
    DLLLOCAL void recordFastCallExecution() const;

    //! returns true if the next call counted by recordFastCallExecution() would compile the variant to native code
    //! before its body runs, which the generic call path does only once the call returned (evalTiered()), so that the
    //! generic call path runs that call on the IR tier
    /** For the calls through references that only the generic call path made before qore#5725, which keep its tier:
        a debugger that attaches while such a call runs finds an IR frame, whose events it can dismiss, as before.
        Reads the state without changing it; the caller tests hasCachedFunction() first (false then).  True only for
        the call that would start the compilation (not while it is queued or running, nor once it was refused); a
        concurrent call can still count the call that reaches the threshold between this test and its own count.
    */
    DLLLOCAL bool fastCallPromotesBeforeRun() const;

    DLLLOCAL bool hasBody() const {
        return (bool)statements;
    }
    DLLLOCAL StatementBlock* getStatementBlock() const {
        return statements;
    }
    DLLLOCAL StatementBlock* getEntryStatementBlock() const {
        if (statements) {
            return statements;
        }
        return aot_entry_statement;
    }
    //! Returns the block that the debugger's events of the variant's code are given with
    /** As getEntryStatementBlock(), but code without a parse tree or an entry block, as an AOT closure, gets a block
        at the location of its signature while a debugger is attached to its Program, so that its debug IR makes the
        debugger's events as the debug IR of an AOT function does with its entry block (#5795).  The block gives the
        variant no parse options, unlike the entry block of a function (setAOTEntryStatementBlock()); its Program
        owns it and keeps it by location (qore_program_private::getAOTClosureDebugBlock()), so that the variant has
        no state for it.  Without a debugger, the code runs without a block, as before.
    */
    DLLLOCAL StatementBlock* getDebugEntryStatementBlock() const {
        if (statements) {
            return statements;
        }
        return aot_entry_statement ? aot_entry_statement : getAOTClosureDebugBlock();
    }
    DLLLOCAL void setAOTEntryStatementBlock(StatementBlock* b);

    //! Returns the parse options that all of the variant's code runs with, or nullptr if they are not known
    /** Those of the body's block, also as recorded in an AOT image: never those of the Program, which each parse can
        change after the code was parsed.  They are not known for a body without a block, except a closure from an AOT
        image, which has them from its record (UserClosureVariant::setAOTParseOptions()), and for one whose options
        change inside (StatementBlock::parse_options_vary).

        A direct native call does not set the options of the called code: it can be made only if this gives the
        options that the calling code runs with; see qore_ir_call_keeps_parse_options()
    */
    DLLLOCAL const QoreParseOptions* getUniformParseOptions() const;

protected:
    //! Returns the parse options of a closure without a block: those of its AOT record, otherwise the given ones
    /** Not inlined, as it is rare: see inlineParseOptions()
    */
    DLLLOCAL QORE_INTERN_NOINLINE const QoreParseOptions& getAOTClosureParseOptions(const QoreParseOptions& po) const;

    //! getParseOptions() as a part of its caller, for evalTiered()
    /** A call returns the options in memory of the caller's frame: evalTiered() is on the per-call path of interpreted
        code, where its frame is limited (see tools/stack-usage-budgets*.txt)
    */
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE QoreParseOptions inlineParseOptions(const QoreParseOptions& po) const;

    //! the block of getDebugEntryStatementBlock() for code without a parse tree or an entry block: an AOT closure
    DLLLOCAL StatementBlock* getAOTClosureDebugBlock() const;

public:

    DLLLOCAL QoreParseOptions getParseOptions(const QoreParseOptions& po) const;

    DLLLOCAL void parseInitPushLocalVars(const QoreTypeInfo* classTypeInfo);

    DLLLOCAL void parseInitPopLocalVars();

    DLLLOCAL void setSelfId(LocalVar* selfid) {
        signature.setSelfId(selfid);
    }

    DLLLOCAL void parseCommit();

    //! Register a pre-compiled AOT function pointer, promoting directly to JIT tier
    DLLLOCAL void registerPrecompiledFunction(JitFunctionPtr fn) {
        cached_jit_fn.store(fn, std::memory_order_release);
        jit_compile_state.store(2, std::memory_order_relaxed);
        current_tier.store(TIER_JIT, std::memory_order_release);
    }

    //! Register a pre-compiled AOT function pointer with context, promoting directly to JIT tier
    /** @param body_loc the location of the function's body, which its image holds (QoreAOTFunc::body_loc)
    */
    DLLLOCAL void registerPrecompiledAOTFunction(AotFunctionPtr fn, QoreAOTContext* ctx,
            const QoreProgramLocation* body_loc);

    /** Register a pre-compiled AOT function whose context is built on first execution.
        @param fn native function pointer
        @param body_loc the location of the function's body, which its image holds (QoreAOTFunc::body_loc)
        @param lazy_ir immutable metadata needed to reconstruct the context
        @param entry_index descriptor-table entry for this function
        @param context_uses_argv true when the native body needs the implicit argv context
        @param context_uses_self true when the native body needs the implicit self context
    */
    DLLLOCAL void registerLazyPrecompiledAOTFunction(AotFunctionPtr fn, const QoreProgramLocation* body_loc,
            std::shared_ptr<const QoreAOTLazyFunctionIR> lazy_ir,
            uint32_t entry_index, bool uses_argv, bool uses_self);

    /** Ensure that a lazily registered native AOT function has a complete context.
        @param name function name for diagnostics
        @param xsink exception sink; may be null for speculative direct-call lookup
        @return true when the context is ready
    */
    DLLLOCAL bool ensureAOTContext(const char* name, ExceptionSink* xsink) const {
        // the context, once materialized, stays until the function is registered again: the check of each call is
        // inline, without the frame of the materialization (qore#7936)
        return cached_aot_ctx.load(std::memory_order_acquire) || materializeAOTContext(name, xsink);
    }

    //! Materializes the context of a lazily registered native AOT function; see ensureAOTContext()
    DLLLOCAL bool materializeAOTContext(const char* name, ExceptionSink* xsink) const;

    //! Materializes the context of a lazily registered native AOT function for execCachedFunction() and returns it
    /** @return the context, or nullptr if it cannot be materialized (with an exception in \a xsink)

        Out of line and cold: execCachedFunction() is inlined into the method dispatchers, whose inline budget a call
        with its arguments there exceeded, which made them call execCachedFunction() out of line (qore#7936)
    */
    DLLLOCAL QORE_INTERN_NOINLINE QORE_INTERN_COLD QoreAOTContext* materializeAOTContextForCall(ExceptionSink* xsink)
            const;

    //! Returns true if the variant has a cached JIT or AOT function ready for fast dispatch
    //! always inlined: it is called on the fast path of every compiled method call
    DLLLOCAL __attribute__((always_inline)) bool hasCachedFunction() const {
        return current_tier.load(std::memory_order_acquire) == TIER_JIT
            && (cached_jit_fn.load(std::memory_order_acquire) || cached_aot_fn);
    }

    //! Execute the cached JIT/AOT function directly (caller must set up locals)
    //! @param xsink exception sink
    //! @param invalidated set to true if cached_jit_fn was nulled by recompilation;
    //!        caller should fall back to AST via deopt
    //! @return NaN-boxed result bits, or 0 if invalidated
    DLLLOCAL uint64_t execCachedFunction(ExceptionSink* xsink, bool& invalidated) const {
        invalidated = false;
        if (cached_aot_fn) {
            // the context, once materialized, stays until the function is registered again: only its load is inline
            QoreAOTContext* ctx = cached_aot_ctx.load(std::memory_order_acquire);
            if (__builtin_expect(!ctx, 0)) {
                ctx = materializeAOTContextForCall(xsink);
                if (!ctx) {
                    return 0;
                }
            }
            // C++ EH prototype: the AOT code body is now emitted with
            // invoke/landingpad EH under QORE_AOT_EH=1. Per-function landing
            // pads resume the in-flight exception so it propagates up through
            // nested AOT frames. This call is the AOT↔C++ boundary — we catch
            // here so the exception doesn't escape into libqore's non-EH C++.
            // xsink is already populated at the raise site, so the caller
            // just sees 0 (NOTHING bits) + xsink set, matching the behavior
            // of the check-based path.
            try {
                return aot_body_entry(ctx, xsink);
            } catch (const QoreJITException&) {
                return 0;
            }
        }
        JitFunctionPtr fn = cached_jit_fn.load(std::memory_order_acquire);
        if (!fn) {
            // Function pointer was invalidated by recompilation; signal caller to deopt
            invalidated = true;
            return 0;
        }
        try {
            return fn(xsink);
        } catch (const QoreJITException&) {
            return 0;
        }
    }

    //! Returns the body locals vector for fast call setup
    DLLLOCAL const std::vector<LocalVar*>& getBodyLocals() const;

    //! Returns true if all body locals are IR-only (can skip instantiation in fast call path)
    DLLLOCAL bool areAllBodyLocalsIROnly() const;

    //! Returns true if this variant has a cached AOT function
    DLLLOCAL bool hasCachedAOT() const {
        return cached_aot_fn != nullptr;
    }

    //! Returns the standard native entry of the AOT-compiled function, or nullptr; it identifies the function's
    //! native fast entry in the registry of a module's fast entries (qore_aot_find_cross_module_fast_entry())
    DLLLOCAL AotFunctionPtr getCachedAOTFunction() const {
        return cached_aot_fn;
    }

    //! Returns the call-reference entry of the AOT-compiled function, or nullptr if its image registered none
    /** The entry that its image registered for the standard native entry of the function (getCachedAOTFunction();
        qore_aot_register_callref_entries_v2()), with which a call through a reference to the function calls its native
        code with native arguments (qore#5578).  It serves every reference to the function, also the ones that AST or IR
        code or another image made.  It is published on the variant by the first lookup that finds it, with a release
        store, and read with an acquire load; a lookup that finds none is made again only once more entries have been
        registered (a module's image loaded later, for example).
    */
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE const QoreAOTCallRefEntry* getAOTCallRefEntry() const {
        const QoreAOTCallRefEntry* entry = aot_callref_entry.load(std::memory_order_acquire);
        return entry ? entry : lookupAOTCallRefEntry();
    }

    //! Returns the JIT call-reference entry of the variant's installed native code, or nullptr (qore#5725)
    /** The entry that was published with the JIT code that the variant runs now (publishJITCallRefEntry()); none if
        the variant runs on another tier, has AOT code, or its native code was installed without one (a batch that did
        not define its fast entry, a recompilation)
    */
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE const QoreJITCallRefEntry* getJITCallRefEntry() const {
        const QoreJITCallRefEntry* entry = jit_callref_entry.load(std::memory_order_acquire);
        if (!entry || cached_aot_fn || current_tier.load(std::memory_order_acquire) != TIER_JIT
                || entry->fn != cached_jit_fn.load(std::memory_order_acquire)) {
            return nullptr;
        }
        return entry;
    }

    //! Returns true if a JIT call-reference entry was published for the variant (getJITCallRefEntry() makes the
    //! other checks): one load, for the callers that keep the call of the entry out of line (qore#5725)
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE bool mayHaveJITCallRefEntry() const {
        return jit_callref_entry.load(std::memory_order_relaxed) != nullptr;
    }

    //! Publishes the JIT call-reference entry of the native code \a entry.fn, which has just been installed as the
    //! variant's (qore#5725); takes ownership of \a entry
    /** Nothing is published if the entry published last serves the same native code already
    */
    DLLLOCAL void publishJITCallRefEntry(std::unique_ptr<QoreJITCallRefEntry> entry) const;

    //! Returns the location of the body of the AOT-compiled function, or nullptr if unknown
    /** Where AOT code that a summary of the body takes the place of a call of the function runs
        (qore_rt_push_native_inline_call_frame_aot()).
    */
    DLLLOCAL const QoreProgramLocation* getAOTBodyLocation() const {
        return aot_body_loc;
    }

    //! Returns the cached AOT context for direct AOT fast-entry dispatch.
    DLLLOCAL QoreAOTContext* getCachedAOTContext() const {
        return cached_aot_ctx.load(std::memory_order_acquire);
    }

    //! Returns true if argv is actually used in the function body
    DLLLOCAL bool usesArgv() const {
        return uses_argv.load(std::memory_order_acquire);
    }

    //! Returns true if self is actually used in the function body
    DLLLOCAL bool usesSelf() const {
        return uses_self.load(std::memory_order_acquire);
    }

    //! returns true if the variant cannot be lowered to IR
    DLLLOCAL bool irLoweringFailed() const {
        return ir_lower_failed.load(std::memory_order_relaxed);
    }

    //! Returns the cached IR function (if at IR tier or higher), or nullptr
    /** The IR body is published exactly once with a release store (claim-then-publish: the
        first writer to win the CAS owns the slot, every later writer discards its own
        lowering), so the acquire load here is what orders the pointee's initialization
        against this reader.  Callers that dereference the result more than once must hoist
        it into a local rather than calling this repeatedly.
    */
    DLLLOCAL const QoreIRFunction* getCachedIR() const {
        return cached_ir.load(std::memory_order_acquire);
    }

    //! Returns true if the next promotion attempt splits the function (see jit_split_next, qore#7994)
    DLLLOCAL bool isJITSplitNext() const {
        return jit_split_next.load(std::memory_order_acquire);
    }

    //! Set cached IR for a variant reconstructed from AOT binary.
    //! Promotes directly to TIER_IR by default for variants without an AOT function.
    DLLLOCAL void setCachedIR(QoreIRFunction* ir, bool promote_to_ir = true) const;

    //! The context flags of an IR body: whether all its body locals are IR-only and whether it uses argv and self
    struct IRContextFlags {
        bool all_body_locals_ir_only = false;
        bool uses_argv = true;
        bool uses_self = true;
    };

    //! Returns the context flags of the given IR body, which must be fully prepared but need not be published
    DLLLOCAL IRContextFlags getIRContextFlags(const QoreIRFunction* ir) const;

    //! Stores the context flags of the body just published by this thread
    /** Must be called only by the thread whose publication of the body succeeded, and before the tier that runs the
        body is promoted, so that the release store of the tier also publishes the flags.
    */
    DLLLOCAL void publishIRContextFlags(const IRContextFlags& flags) const;

    //! Publishes in a child process of fork() what belongs to the IR body of the variant again
    /** The body can be that of a thread of the parent process, which does not exist here and may not have published the
        flags or the tier after it; they are the same ones if it did.  Without the tier, a variant without statements
        would not run its IR.  Does nothing in a process that was not created by fork().

        @param ir the published body
        @param promote_to_ir true if the variant runs on the IR tier once it has the body
    */
    DLLLOCAL void completeIRPublication(const QoreIRFunction* ir, bool promote_to_ir) const;

    //! Returns a pointer to the deopt counter for JIT guard failure tracking
    DLLLOCAL void* getDeoptCounterPtr() const {
        return const_cast<void*>(static_cast<const void*>(&deopt_count));
    }

    //! Lowers the variant to IR unless a lowering is final or one stopped for lack of stack that this call cannot make
    /** One thread at a time lowers the variant (see \a ir_lower_once), until a lowering is final.  A lowering that
        stopped for lack of stack (QoreIRLowering::stackLimitReached()) is not: it is made again by a call that has at
        least ir_lower_retry_budget of stack for it (qore#8033), which is one and a half times the stack that the
        stopped lowering had (see qore_ir_lowering_retry_budget()), so that a function called at every level of a recursion is not lowered again at every level; a call
        with less returns at once
    */
    DLLLOCAL void lowerIR(const char* name, bool raise_on_failure = false, bool promote_to_ir = true) const {
        if (ir_lower_once.isDone()) {
            return;
        }
        size_t retry_budget = ir_lower_retry_budget.load(std::memory_order_relaxed);
        if ((retry_budget && irLoweringStackBlocked(retry_budget)) || irLoweringDeferred()) {
            return;
        }
        ir_lower_once.call([this, name, raise_on_failure, promote_to_ir]() -> bool {
            // another thread's lowering can have stopped for lack of stack while this thread waited for it
            size_t budget = ir_lower_retry_budget.load(std::memory_order_relaxed);
            if ((budget && irLoweringStackBlocked(budget)) || irLoweringDeferred()) {
                return false;
            }
            return attemptIRLowering(name, raise_on_failure, promote_to_ir);
        });
    }

    //! Lowers the variant to a new IR function that is not cached or published, with the passes of the variant's own
    //! lowering; for the debug hooks that observe a lowering (qore#8353)
    /** @param name the name of the function
        @param unique_name the name of the new IR function

        @return the new IR function, owned by the caller, or nullptr if the variant cannot be lowered
    */
    DLLLOCAL QoreIRFunction* dbgLowerUncachedIR(const char* name, const std::string& unique_name) const {
        return lowerIRFunction(name, unique_name, nullptr, nullptr, false, false);
    }

    //! Force IR lowering (see lowerIR()).  Used by batch compilation
    //! to ensure callees have IR before the root function is JIT-compiled.  Set
    //! promote_to_ir=false when the IR is only an internal batch body.
    DLLLOCAL void forceIRLowering(const char* name, bool raise_on_failure = false,
            bool promote_to_ir = true) const {
        lowerIR(name, raise_on_failure, promote_to_ir);
    }

    //! Eagerly compile to IR and optionally JIT when --exec-mode is specified
    //! This respects the user's explicit request to execute in a specific mode
    DLLLOCAL void eagerlyCompileForExecMode(const char* name, qore_exec_mode_t exec_mode) const;

    //! Returns true if this variant is statically eligible for the fast call path
    //! (no default args, not synchronized). Runtime readiness (has cached function)
    //! is checked separately by qore_rt_call_fast() which falls back if not ready.
    //! @param allow_type_parameters allow a separately validated concrete specialization
    // inlined explicitly: on a hot path whose inlining depended on the size of the libqore unit (qore#6494; tools/hot-inlining.txt)
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE bool isStaticallyFastCallEligible(bool allow_type_parameters = false) const {
        if (isSynchronized() || reads_implicit_args) {
            return false;
        }
        // a module's variant that declares a functional domain checks the restrictions of the calling code when it
        // is entered (checkCallerDomain()), which the fast-call, inline and summary paths would skip (qore#6337); any
        // variant that declares one is excluded, so that this predicate, which the JIT runtime evaluates for each fast
        // method call, stays small enough to be inlined there
        if (declared_domain) {
            return false;
        }
        if (!allow_type_parameters && signature.hasTypeParameters()) {
            return false;
        }
        // Check for default args
        const arg_vec_t& defaults = signature.getDefaultArgList();
        for (size_t i = 0; i < defaults.size(); ++i) {
            if (defaults[i]) {
                return false;
            }
        }
        // hash<auto!>/list<auto!> (no-narrow) parameters take their runtime
        // container-type strip in setupCall(); fast-call entries pass raw
        // caller values directly and would skip it
        for (unsigned i = 0; i < signature.numParams(); ++i) {
            if (QoreTypeInfo::isNoNarrowContainer(signature.getParamTypeInfo(i))) {
                return false;
            }
        }
        return true;
    }
};

// qore_set_user_call_runtime_po_override() is defined in qore_program_private.h, where it can read the parse options
// of the called variant's Program inline (qore_program_is_module_inline())

// the following defines the pure virtual functions that are common to all user variants
#define COMMON_USER_VARIANT_FUNCTIONS DLLLOCAL virtual int64 getFunctionality() const override {\
        const QoreClass* cls = getClass(); return declared_domain | (cls ? cls->getDomain() : 0);\
    }\
    using AbstractQoreFunctionVariant::getUserVariantBase; \
    DLLLOCAL virtual UserVariantBase* getUserVariantBase() override { return static_cast<UserVariantBase*>(this); } \
    DLLLOCAL virtual const AbstractQoreFunctionVariant* getAbstractFunctionVariant() const override { return this; } \
    DLLLOCAL virtual AbstractFunctionSignature* getSignature() const override { return const_cast<UserSignature*>(&signature); } \
    DLLLOCAL QoreCallMatch matchCallArguments(const QoreCallMatchInput& input) const override { \
        return qore_match_default_call(this, &signature, input); \
    } \
    DLLLOCAL virtual CodeEvaluationHelper::PreparedCall prepareCallArguments(CodeEvaluationHelper& ceh, \
            const QoreFunction* func, const AbstractQoreFunctionVariant*& variant, bool is_copy, \
            const qore_class_private* cctx, QoreObject* self, bool runtime_resolved) const override { \
        return ceh.prepareCallArguments(func, variant, const_cast<UserSignature*>(&signature), is_copy, cctx, \
            self, runtime_resolved); \
    } \
    DLLLOCAL virtual const QoreTypeInfo* parseGetReturnTypeInfo(int& err) const override { return signature.parseGetReturnTypeInfo(err); } \
    DLLLOCAL virtual void setRecheck() override { recheck = true; } \
    DLLLOCAL virtual void parseCommit() override { UserVariantBase::parseCommit(); } \
    DLLLOCAL virtual bool hasVarargs() const override { if (signature.hasVarargs()) return true; return AbstractQoreFunctionVariant::hasVarargs(); }

// this class ensures that instantiated variables in user code are uninstantiated, even if an exception occurs
class UserVariantExecHelper : ProgramThreadCountContextHelper, ThreadFrameBoundaryHelper {
protected:
    const UserVariantBase* uvb;
    ReferenceHolder<QoreListNode> argv;
    ExceptionSink* xsink;
    QoreProgram* exec_pgm;

public:
    DLLLOCAL static QoreProgram* getExecutionProgram(const UserVariantBase* uvb, CodeEvaluationHelper* ceh);

    //! returns the Program that the call runs in, or nullptr if the call is refused (qore#7087)
    /** A call that the expression of the background operator makes itself, of code of a Program that may not control
        threads, is refused (qore_check_background_direct_entry(): the call's frame, which the CodeEvaluationHelper
        pushed, is the current frame) and does not enter the Program; a call without a CodeEvaluationHelper (a
        destructor) is not checked: it runs where the last reference of its object is released
    */
    DLLLOCAL static QoreProgram* getCheckedExecutionProgram(const UserVariantBase* uvb, CodeEvaluationHelper* ceh,
            ExceptionSink* xsink) {
        return ceh && qore_check_background_direct_entry(uvb->pgm, true, xsink) ? nullptr
            : getExecutionProgram(uvb, ceh);
    }

    DLLLOCAL UserVariantExecHelper(const UserVariantBase* n_uvb, CodeEvaluationHelper* ceh, ExceptionSink* n_xsink) :
            ProgramThreadCountContextHelper(n_xsink, getCheckedExecutionProgram(n_uvb, ceh, n_xsink), true),
            ThreadFrameBoundaryHelper(!*n_xsink),
            uvb(n_uvb), argv(n_xsink), xsink(n_xsink), exec_pgm(getExecutionProgram(n_uvb, ceh)) {
        assert(xsink);
        // (code compiled in another Program than the one it runs in holds the Program that compiled it while the
        // call runs, qore#7202; the context releases it when it is left, see holdForeignCodeProgram())
        if (*xsink || (exec_pgm != uvb->pgm && holdForeignCodeProgram(uvb->pgm, xsink))
                || uvb->setupCall(ceh, argv, xsink)) {
            uvb = nullptr;
        }
    }

    DLLLOCAL ~UserVariantExecHelper();

    DLLLOCAL operator bool() const {
        return uvb;
    }

    DLLLOCAL ReferenceHolder<QoreListNode>& getArgv() {
        return argv;
    }

    DLLLOCAL QoreProgram* getProgram() const {
        return exec_pgm;
    }
};

class UserFunctionVariant : public AbstractQoreFunctionVariant, public UserVariantBase {
protected:
    bool mod_pub; // is public in module

    DLLLOCAL virtual ~UserFunctionVariant() {
    }

public:
    DLLLOCAL UserFunctionVariant(StatementBlock* b, int n_sig_first_line, int n_sig_last_line, QoreValue params,
            RetTypeInfo* rv, bool synced, int64 n_flags = QCF_NO_FLAGS) :
            AbstractQoreFunctionVariant(n_flags, true),
            UserVariantBase(b, n_sig_first_line, n_sig_last_line, params, rv, synced), mod_pub(false) {
        if (signature.hasVarargs()) {
            flags |= QCF_USES_EXTRA_ARGS;
        }
    }

    // the following defines the virtual functions that are common to all user variants
    COMMON_USER_VARIANT_FUNCTIONS

    DLLLOCAL virtual QoreValue evalFunction(ExceptionSink* xsink, CodeEvaluationHelper& ceh) const override {
        return eval(ceh.getName(), &ceh, nullptr, xsink);
    }

    DLLLOCAL virtual int parseInit(QoreFunction* f) override;

    DLLLOCAL virtual bool isModulePublic() const override {
        return mod_pub;
    }

    DLLLOCAL void setModulePublic() {
        assert(!mod_pub);
        mod_pub = true;
    }
};

#define UFV(f) (reinterpret_cast<UserFunctionVariant*>(f))
#define UFV_const(f) (reinterpret_cast<const UserFunctionVariant*>(f))

//! Cold-selected entry for a source declaration whose parameter/return filters need compatibility semantics.
template <typename Variant>
class LexicalUserVariant : public Variant {
public:
    template <typename... Args>
    explicit LexicalUserVariant(Args&&... args) : Variant(std::forward<Args>(args)...) {
    }

    DLLLOCAL QoreCallMatch matchCallArguments(const QoreCallMatchInput& input) const override {
        return qore_match_lexical_user_call(this, &this->signature, input);
    }

    DLLLOCAL CodeEvaluationHelper::PreparedCall prepareCallArguments(CodeEvaluationHelper& ceh,
            const QoreFunction* func, const AbstractQoreFunctionVariant*& variant, bool is_copy,
            const qore_class_private* cctx, QoreObject* self, bool runtime_resolved) const override {
        return ceh.prepareLexicalCallArguments(func, variant, const_cast<UserSignature*>(&this->signature),
            is_copy, cctx, self, runtime_resolved);
    }
};

class UserCopyVariant;

//! Called only while constructing source declarations (or canonical AOT reconstruction), never on invocation.
template <typename Variant, typename... Args>
Variant* qore_make_user_variant(QoreValue params, Args&&... args) {
    LexicalSemanticPolicy policy;
    LexicalParsePolicyHelper::capture(policy);
    bool lexical = policy.needsFilter() || UserSignature::needsLexicalFilters(params);
    if constexpr (std::is_same_v<Variant, UserCopyVariant>) {
        lexical |= !policy.isDefault();
    }
    Variant* variant = lexical
        ? new LexicalUserVariant<Variant>(std::forward<Args>(args)...)
        : new Variant(std::forward<Args>(args)...);
    variant->getUserSignature()->setDeclarationPolicy(policy);
    return variant;
}

// type for lists of function variants
// this type will be read at runtime and could be appended to simultaneously at parse time (under a lock)
typedef safe_dslist<AbstractQoreFunctionVariant*> vlist_t;

class VList : public vlist_t {
public:
    DLLLOCAL ~VList() {
        del();
    }
    DLLLOCAL void del() {
        // dereference all variants
        for (vlist_t::iterator i = begin(), e = end(); i != e; ++i)
            (*i)->deref();
        clear();
    }
};

//! returns the copy of a class made when its Program's classes were copied (the class's \c new_copy)
DLLLOCAL const qore_class_private* qore_class_private_get_new_copy(const qore_class_private* qc);

#ifdef DEBUG
//! A numbered fault point of the copy of an imported class, for the fault-injection test of its exception safety
//! (qore#7708); debug builds only
/** Throws std::bad_alloc when the current thread armed the fault for this point (see qore_dbg_class_copy_fault()),
    and does nothing otherwise
*/
DLLLOCAL void qore_class_copy_fault_point();
#define QORE_CLASS_COPY_FAULT_POINT() qore_class_copy_fault_point()

//! Calls \a f with \a arg with the fault point \a step of the copy chains armed in the current thread (qore#9051);
//! debug builds only
/** The fault points are numbered from 1 in the order in which the call reaches them; the fault point \a step throws
    std::bad_alloc, which this function catches.

    @param step the fault point at which the call fails; 0 for none (the fault points are counted)
    @param f the function to call
    @param arg the argument of \a f
    @param fault set to true if \a f failed at the fault point, false if it returned

    @return the number of fault points that the call reached
*/
DLLLOCAL int qore_class_copy_fault_run(int step, void (*f)(void*), void* arg, bool& fault);

//! Returns the reference counts of a class and of its copies as a string, to compare (qore#7841, qore#9292); debug
//! builds only
DLLLOCAL std::string qore_dbg_class_ref_state(const qore_class_private& qc);
#else
#define QORE_CLASS_COPY_FAULT_POINT()
#endif

//! The classes of the private:internal edges of the paths in a class hierarchy, indexed for the sets of them
//! (InternalOwnerSet) computed for the hierarchy of a class (qore#7410)
/** A class has the index of its class ID, so that a class and its copies (which keep the ID) have the same one, as
    qore_class_private::sameClass() compares them
*/
struct InternalOwnerIndex {
    //! the classes by index: the first one of each class ID
    std::vector<const qore_class_private*> classes;
    //! the index of each class ID
    std::unordered_map<qore_classid_t, size_t> ids;
    //! the indexes of the classes for which another class is injected
    std::vector<size_t> injected;

    //! returns the index of the class, which it is given if it has none
    DLLLOCAL size_t get(const qore_class_private* qc);
};

#ifdef DEBUG
//! Number of live owner sets for the memory regression test (qore#7439).
DLLLOCAL extern std::atomic<int64> qore_live_internal_owner_sets;
#endif

//! The classes whose private:internal inheritance makes an ancestor of a method accessible to their code (qore#7410)
/** The child classes of the private:internal edges of the paths from the list's class to the ancestor's class (a path
    with two such edges gives the ancestor Inaccessible access), as bits of an index shared by the sets of one
    hierarchy: a union of two sets takes one operation for each 64 classes of the index
*/
struct InternalOwnerSet {
    //! the index of the classes
    std::shared_ptr<InternalOwnerIndex> index;
    //! the bits of the indexes of the classes of the set
    std::vector<uint64_t> bits;

    DLLLOCAL InternalOwnerSet(std::shared_ptr<InternalOwnerIndex> i) : index(std::move(i)) {
#ifdef DEBUG
        qore_live_internal_owner_sets.fetch_add(1, std::memory_order_relaxed);
#endif
    }

#ifdef DEBUG
    DLLLOCAL ~InternalOwnerSet() {
        qore_live_internal_owner_sets.fetch_sub(1, std::memory_order_relaxed);
    }
#endif

    //! adds a reference
    DLLLOCAL void ref() const {
        refs.fetch_add(1, std::memory_order_relaxed);
    }

    //! removes a reference; deletes the set with the last one
    DLLLOCAL void deref() const {
        if (refs.fetch_sub(1, std::memory_order_acq_rel) == 1) {
            delete this;
        }
    }

    //! returns true if the set has the class, by identity (qore#7036): as qore_class_private::sameClass()
    /** Constant time apart from injected classes, as it is checked by the run-time search of a call's variant for
        each entry of the list that it passes
    */
    DLLLOCAL bool contains(const qore_class_private& qc) const;

    //! returns true if the set has the class of the given index
    DLLLOCAL bool test(size_t i) const {
        size_t w = i / 64;
        return w < bits.size() && (bits[w] & (uint64_t(1) << (i % 64)));
    }

    //! adds the class of the given index
    DLLLOCAL void add(size_t i) {
        size_t w = i / 64;
        if (w >= bits.size()) {
            bits.resize(w + 1);
        }
        bits[w] |= uint64_t(1) << (i % 64);
    }

    //! adds the classes of another set of the same index
    DLLLOCAL void add(const InternalOwnerSet& o) {
        assert(o.index == index);
        if (o.bits.size() > bits.size()) {
            bits.resize(o.bits.size());
        }
        for (size_t w = 0, e = o.bits.size(); w < e; ++w) {
            bits[w] |= o.bits[w];
        }
    }

private:
    //! the references: of the entries of the lists and of the sets being computed
    mutable std::atomic<unsigned> refs{0};
};

//! A reference to an InternalOwnerSet
class owner_set_t {
public:
    DLLLOCAL owner_set_t() = default;

    DLLLOCAL explicit owner_set_t(InternalOwnerSet* s) : p(s) {
        if (p) {
            p->ref();
        }
    }

    DLLLOCAL owner_set_t(const owner_set_t& o) : p(o.p) {
        if (p) {
            p->ref();
        }
    }

    DLLLOCAL owner_set_t(owner_set_t&& o) noexcept : p(o.p) {
        o.p = nullptr;
    }

    DLLLOCAL ~owner_set_t() {
        if (p) {
            p->deref();
        }
    }

    DLLLOCAL owner_set_t& operator=(owner_set_t o) noexcept {
        std::swap(p, o.p);
        return *this;
    }

    DLLLOCAL InternalOwnerSet* get() const {
        return p;
    }

    DLLLOCAL InternalOwnerSet* operator->() const {
        assert(p);
        return p;
    }

    DLLLOCAL InternalOwnerSet& operator*() const {
        assert(p);
        return *p;
    }

    DLLLOCAL explicit operator bool() const {
        return p != nullptr;
    }

    DLLLOCAL bool operator==(const owner_set_t& o) const {
        return p == o.p;
    }

    DLLLOCAL bool operator!=(const owner_set_t& o) const {
        return p != o.p;
    }

private:
    InternalOwnerSet* p = nullptr;
};

//! returns a new set of the classes of private:internal edges of the given index
DLLLOCAL inline owner_set_t make_owner_set(std::shared_ptr<InternalOwnerIndex> index) {
    return owner_set_t(new InternalOwnerSet(std::move(index)));
}

//! An entry of the inheritance list of a method: an ancestor and its access, as small as a pointer and its access
//! (qore#7410)
struct INode {
    //! the ancestor
    QoreFunction* func;

    DLLLOCAL INode(QoreFunction* f, ClassAccess a, const owner_set_t& o = owner_set_t()) : func(f) {
        assert((a == Internal) == (bool)o);
        set(a, o.get());
    }

    DLLLOCAL INode(const INode& o) : func(o.func), tag(o.tag) {
        if (owners()) {
            owners()->ref();
        }
    }

    DLLLOCAL INode(INode&& o) noexcept : func(o.func), tag(o.tag) {
        o.tag = Public;
    }

    DLLLOCAL ~INode() {
        if (owners()) {
            owners()->deref();
        }
    }

    DLLLOCAL INode& operator=(const INode& o) {
        if (this != &o) {
            INode t(o);
            swap(t);
        }
        return *this;
    }

    DLLLOCAL INode& operator=(INode&& o) noexcept {
        swap(o);
        return *this;
    }

    //! the access of the ancestor in the list
    DLLLOCAL ClassAccess access() const {
        return (ClassAccess)(tag & TagMask);
    }

    //! the classes whose code can call the ancestor's variants through the list, set only if its access is Internal
    DLLLOCAL InternalOwnerSet* owners() const {
        return reinterpret_cast<InternalOwnerSet*>(tag & ~TagMask);
    }

    //! replaces the classes; the access is unchanged
    DLLLOCAL void setOwners(const owner_set_t& o) {
        assert(access() == Internal && o);
        INode t(func, Internal, o);
        swap(t);
    }

private:
    static constexpr uintptr_t TagMask = 3;
    static_assert(alignof(InternalOwnerSet) > TagMask, "the access is kept in the low bits of the set's address");
    static_assert(Inaccessible <= TagMask, "the access is kept in the low bits of the set's address");

    //! the set of the classes (with a reference) and the access in its low bits
    uintptr_t tag;

    DLLLOCAL void set(ClassAccess a, InternalOwnerSet* o) {
        if (o) {
            o->ref();
        }
        tag = reinterpret_cast<uintptr_t>(o) | (uintptr_t)a;
    }

    DLLLOCAL void swap(INode& o) noexcept {
        std::swap(func, o.func);
        std::swap(tag, o.tag);
    }
};

// inheritance list type
typedef std::vector<INode> ilist_t;

struct IList : public ilist_t {
    //! returns the function of the first ancestor from \a aqfi on that the class context can access
    /** @param class_ctx the class context of the call
        @param last_class the class of the function returned last, updated with that of the function returned
        @param aqfi the position to search from, updated with the position of the function returned, or \a aqfe
        @param aqfe the end of the list
        @param internal_access set if the class of the function returned is the class context; then its
        private:internal variants are accessible

        @return the function found, or nullptr if no ancestor after \a aqfi is accessible (\a aqfi is then \a aqfe)

        An inaccessible ancestor does not end the search: the ancestors after it are searched (qore#7381).  An ancestor
        reached through private:internal inheritance is accessible only to the code of the classes whose
        private:internal inheritance it is reached through (INode::owners), not to the code of the other classes of
        the hierarchy (qore#7410)

        Defined inline in Function.cpp, its only translation unit (used by the parse-time and run-time variant
        walks there): the run-time variant search calls it for every call whose variant was not resolved at parse
        time, so an entry that the context can access without the search is taken without a call, and the search
        past inaccessible ancestors is getNextFunction()
    */
    DLLLOCAL inline QoreFunction* getFunction(const qore_class_private* class_ctx,
        const qore_class_private*& last_class, const_iterator& aqfi, const_iterator aqfe, bool& internal_access) const;

private:
    //! returns the function at \a aqfi, which the class context can access; updates \a last_class and
    //! \a internal_access
    DLLLOCAL QoreFunction* getFunctionAt(const qore_class_private* class_ctx, const qore_class_private*& last_class,
        const_iterator aqfi, bool& internal_access) const;

    //! getFunction() for an ancestor at \a aqfi that the class context cannot access without the search
    DLLLOCAL QoreFunction* getNextFunction(const qore_class_private* class_ctx, const qore_class_private*& last_class,
        const_iterator& aqfi, const_iterator aqfe, bool& internal_access) const;
};

//! variant filter of QoreFunction::runtimeFindVariant(): only user variants
#define QRFV_ONLY_USER     (1 << 0)
//! variant filter of QoreFunction::runtimeFindVariant(): no user variant that a user module does not export
/** For a caller that the export boundary of the module applies to (see QoreReflectionCaller::appliesModuleExports()):
    it can call only the variants that an importer of the module sees.
*/
#define QRFV_EXPORTED_ONLY (1 << 1)
//! call flag of CodeEvaluationHelper and QoreFunction::evalFunction(): defer the switch of the runtime parse options
/** to the called Program until the functional-domain check has been made with the caller's (a deliberate
    cross-Program QoreProgram::callFunction()); the default values of the parameters are code of the called function
    and are evaluated with the called Program's options, as its body runs; the bits in QRFV_MASK of the call flags are
    QRFV_* variant filters, so that one argument carries both
*/
#define QCEF_DEFER_DOMAIN_PO (1u << 8)
//! the bits of the call flags of CodeEvaluationHelper that hold the QRFV_* variant filter
/** The filter has a byte of its own, and QCEF_DEFER_DOMAIN_PO is outside it, so that each is read with a single
    byte access on a call's path
*/
#define QRFV_MASK 0xffu

class QoreFunction : protected QoreReferenceCounter {
friend class QoreFunctionIterator;
friend class qore_external_function_iterator_private;
public:
    DLLLOCAL QoreFunction(const char* n_name) : name(n_name),
        same_return_type(true),
        nn_same_return_type(true),
        parse_rt_done(true),
        parse_init_done(true),
        parse_init_in_progress(false),
        has_user(false),
        has_builtin(false),
        has_pub(false),
        has_user_pub(false),
        inject(false),
        check_parse(false),
        has_priv(false),
        all_priv(true) {
        ilist.push_back(INode(this, Public));
        //printd(5, "QoreFunction::QoreFunction() this: %p %s\n", this, name.c_str());
        // the methods of a class that a binary module creates have the owner of their class (qore#7858)
        const char* mod_name = qore_get_new_member_owner_module();
        if (mod_name) {
            from_module = mod_name;
        }
    }

    // copy constructor (used by method functions when copied)
    DLLLOCAL QoreFunction(const QoreFunction& old, const QoreParseOptions& po = QoreParseOptions(), bool copy_all = false, bool n_inject = false, bool preserve_pub = false)
        : name(old.name),
            imported_decl_refs(old.imported_decl_refs),
            nn_count(old.nn_count),
            same_return_type(old.same_return_type),
            nn_same_return_type(old.nn_same_return_type),
            parse_rt_done(true),
            parse_init_done(true),
            parse_init_in_progress(false),
            has_user(old.has_user),
            has_builtin(old.has_builtin),
            has_pub(preserve_pub ? old.has_pub : false),
            has_user_pub(preserve_pub ? old.has_user_pub : false),
            inject(n_inject),
            check_parse(false),
            has_priv(old.has_priv),
            all_priv(old.all_priv),
            nn_uniqueReturnType(old.nn_uniqueReturnType),
            from_module(old.from_module) {
        bool no_user = static_cast<bool>(po & PO_NO_INHERIT_USER_FUNC_VARIANTS);
        bool no_builtin = static_cast<bool>(po & PO_NO_SYSTEM_FUNC_VARIANTS);
        assert(!preserve_pub || (copy_all && !no_user && !no_builtin));

        // copy variants by reference
        for (vlist_t::const_iterator i = old.vlist.begin(), e = old.vlist.end(); i != e; ++i) {
            if (!copy_all) {
                if ((*i)->isUser()) {
                    if (no_user || !(*i)->isModulePublic()) {
                        continue;
                    }
                } else {
                    if (no_builtin) {
                        continue;
                    }
                }
            }

            // the list releases the variants if the constructor throws, so the reference is taken once the variant is in
            // it (qore#9292)
            QORE_CLASS_COPY_FAULT_POINT();
            vlist.push_back(*i);
            (*i)->ref();
        }

        if (no_user && has_user) {
            has_user = false;
        }
        if (no_builtin && has_builtin) {
            has_builtin = false;
        }

        // make sure the new variant list is not empty if the parent also wasn't
        assert(old.vlist.empty() || !vlist.empty());

        assert(!old.ilist.empty());
        assert(old.ilist.front().func == &old);

        // resolve initial ilist entry to this function
        QORE_CLASS_COPY_FAULT_POINT();
        ilist.push_back(INode(this, Public));

        // the rest of ilist is copied in method base class
        // do not copy pending variants
        //printd(5, "QoreFunction::QoreFunction() this: %p %s\n", this, name.c_str());
    }

#if 0
    // copy constructor when importing public user variants from user modules into Program objects
    DLLLOCAL QoreFunction(bool ignore, const QoreFunction& old, qore_ns_private* nns)
        : name(old.name), ns(nns), same_return_type(old.same_return_type),
            nn_same_return_type(old.nn_same_return_type),
            nn_count(old.nn_count),
            parse_rt_done(true), parse_init_done(true),
            has_user(true), has_builtin(false), has_mod_pub(false /*old.has_mod_pub*/), inject(false),
            nn_uniqueReturnType(old.nn_uniqueReturnType) {
        assert(!ignore);
        assert(old.has_mod_pub);

        // copy variants by reference
        for (vlist_t::const_iterator i = old.vlist.begin(), e = old.vlist.end(); i != e; ++i) {
            if (!(*i)->isModulePublic())
                continue;
            vlist.push_back((*i)->ref());
        }

        // make sure the new variant list is not empty if the parent also wasn't
        assert(old.vlist.empty() || !vlist.empty());

        assert(!old.ilist.empty());
        assert(old.ilist.front().func == &old);

        // resolve initial ilist entry to this function
        ilist.push_back(INode(this, Public));

        // the rest of ilist is copied in method base class
        // do not copy pending variants
        //printd(5, "QoreFunction::QoreFunction() this: %p %s\n", this, name.c_str());
    }
#endif

    // convenience function for returning the first variant in the list
    DLLLOCAL const AbstractQoreFunctionVariant* first() const {
        assert(!vlist.empty());
        return *(vlist.begin());
    }

    // convenience function for returning the first variant in the list
    DLLLOCAL AbstractQoreFunctionVariant* first() {
        assert(!vlist.empty());
        return *(vlist.begin());
    }

    DLLLOCAL unsigned numVariants() const {
        return vlist.size();
    }

    //! returns true if  v belongs to this function's variant list
    DLLLOCAL bool hasVariant(const AbstractQoreFunctionVariant* v) const {
        for (vlist_t::const_iterator i = vlist.begin(), e = vlist.end(); i != e; ++i) {
            if (*i == v) {
                return true;
            }
        }
        return false;
    }

    //! Returns true if a call of this method can resolve to a variant inherited from a base class
    /** numVariants() counts only the variants declared in this function; a method that a derived class overrides
        with a single variant still has every non-abstract variant of its base classes' methods of the same name
        available to runtime variant matching.  A caller must not assume that the single variant is the one a call
        resolves to unless this returns false.
    */
    DLLLOCAL bool hasInheritedVariants() const;

    //! Returns the variant of this method that a call without arguments makes, or nullptr if it is not known
    /** The variants of the class and then those that it inherits are searched, without a call.  nullptr is returned if
        there is no variant without parameters, or if another one can be the one of the call, in the same class or in
        one before it: a variant whose parameters can all be missing, or one that only code of the class can call

        @param use_abstract true to find an abstract variant too, if the class can have no objects of its own or if it
        is being parsed: the variants that implement it have a compatible return type.  A variant that is not abstract
        is preferred, as in a call, unless the class of an abstract one inherits it and so overrides it
    */
    DLLLOCAL const AbstractQoreFunctionVariant* findVariantWithoutParams(bool use_abstract) const;

    //! Returns true if a call can select a variant whose signature the typed callable type \a target accepts
    /** The variants are those of the search of a call at run time (runtimeFindVariantImpl()), the nearest class first,
        up to a class with a variant that takes every call through \a target (qore#10210)

        @param target the typed callable type
        @param cctx the class context given for the calls, as for the search: qore_no_class_ctx() for none, nullptr for
        that of the code making the call
        @param receiver the type of the object, or of the class of a static method, with its type arguments, or nullptr
        @param explicit_inst the explicit type arguments of the reference (\f<T>()), or nullptr

        @return also true if there is no variant that a call can select: the call raises the exception
    */
    DLLLOCAL bool callAcceptsCodeType(const QoreComplexCodeTypeInfo* target, const qore_class_private* cctx,
        const QoreTypeInfo* receiver, const QoreTypeParamInstantiation* explicit_inst) const;

    //! Returns true if the caller's class can affect which method variants are visible
    DLLLOCAL bool hasNonPublicMethodVariants() const;

    //! Returns the single own variant if an inherited overload cannot be selected for this positional call.
    DLLLOCAL const AbstractQoreFunctionVariant* getSinglePositionalMethodVariant(unsigned nargs) const;

    //! Returns true if the inheritance list of the method has a method of a generic class
    /** The method of a class without type parameters that declares a method of the same name as one of a generic
        parent class has the variants of the generic class's method too (qore#6448)
    */
    DLLLOCAL bool hasGenericClassAncestor() const {
        return has_generic_class_ancestor;
    }

    //! Returns true if a call of the function can resolve to its single variant only (no overloads, no inherited
    //! variants); inline for the fast call paths, as functions and most methods have only themselves in the
    //! inheritance list
    DLLLOCAL bool hasSingleCallVariant() const {
        return vlist.size() == 1 && (ilist.size() <= 1 || !hasInheritedVariants());
    }

    //! Returns true if a call of the function can resolve only to one of its own variants (no inherited variants)
    DLLLOCAL bool hasOnlyOwnVariants() const {
        return ilist.size() <= 1 || !hasInheritedVariants();
    }

    DLLLOCAL QoreListNode* runtimeGetCallVariants() const;

    // returns 0 for OK, -1 for error
    DLLLOCAL int parseCheckDuplicateSignatureCommitted(UserSignature* sig);

    DLLLOCAL const char* getName() const {
        return name.c_str();
    }

    DLLLOCAL virtual const QoreClass* getClass() const {
        return nullptr;
    }

    DLLLOCAL void ref() {
        ROreference();
    }

    DLLLOCAL void deref() {
        if (ROdereference())
            delete this;
    }

    DLLLOCAL const char* className() const {
        const QoreClass* qc = getClass();
        return qc ? qc->getName() : nullptr;
    }

    DLLLOCAL std::string classPath() const {
        const QoreClass* qc = getClass();
        if (!qc) {
            return std::string();
        }
        return qc->getNamespacePath(true);
    }

    //! adds an ancestor to the inheritance list; returns its position in the list
    /** @param owners the classes whose code can call the ancestor's variants if \a access is Internal
    */
    DLLLOCAL size_t addAncestor(QoreFunction* ancestor, ClassAccess access, owner_set_t owners = owner_set_t()) {
        ilist.push_back(INode(ancestor, access, std::move(owners)));
        noteAncestor(*ancestor);
        return ilist.size() - 1;
    }

    //! adds an ancestor to the inheritance list if it is not in it yet; returns its position in the list
    DLLLOCAL size_t addNewAncestor(QoreFunction* ancestor, ClassAccess access, owner_set_t owners = owner_set_t()) {
        for (size_t i = 0, e = ilist.size(); i < e; ++i) {
            if (ilist[i].func == ancestor) {
                return i;
            }
        }
        return addAncestor(ancestor, access, std::move(owners));
    }

    //! returns true if \a f is in the inheritance list (the function itself is its first entry, with Public access),
    //! with the access of its entry in \a access; the list is only read (qore#7702)
    DLLLOCAL bool findAncestor(const QoreFunction* f, ClassAccess& access) const {
        for (size_t i = 0, e = ilist.size(); i < e; ++i) {
            if (ilist[i].func == f) {
                access = ilist[i].access();
                return true;
            }
        }
        return false;
    }

    //! returns the number of the entries of the inheritance list, the function itself included (for tests; qore#7702)
    DLLLOCAL size_t ancestorCount() const {
        return ilist.size();
    }

    //! removes the ancestors from the inheritance list, so that it can be built again
    /** The list is built again when a parent class has created a method by resolving an abstract method after the
        list was built (qore#7307)
    */
    DLLLOCAL void clearAncestors() {
        assert(!ilist.empty());
        assert(ilist.front().func == this);
        ilist.erase(ilist.begin() + 1, ilist.end());
    }

    // resolves all types in signatures and return types in pending variants; called during the "parseInit" phase
    //! resolves the signatures of the pending variants
    /** A plain function's signatures (their default argument values) are resolved with no class context, a new local
        variable frame and \a ns (or the current namespace if \a ns is nullptr) as the namespace context, as its body
        is (see parseInit(); issue #5749)
    */
    DLLLOCAL void resolvePendingSignatures(qore_ns_private* ns = nullptr);

    //! resolves the types of the signatures of all variants of a plain function loaded from an AOT binary
    /** Called by the AOT loader for each plain function that it creates, once the functions of all of its binaries
        are read and indexed and before anything reads their types (a default value, a member default, a source
        parsed with the binaries), with the function's namespace as the context: the defaults and bounds of the type
        parameters name the declarations of the function's own namespace

        @return 0 for OK, -1 if a type cannot be resolved
    */
    DLLLOCAL int resolveLoadedTypes(qore_ns_private* ns);

    //! resolves the signatures of all variants of a plain function loaded from an AOT binary
    /** Called by the AOT loader for each plain function that it creates in the last phase of the load, after
        resolveLoadedTypes(), with the function's namespace as the context, as resolvePendingSignatures() is: the
        importers of the module share the variants, and so no importer completes a signature

        @return 0 for OK, -1 if a signature cannot be resolved
    */
    DLLLOCAL int resolveLoadedSignatures(qore_ns_private* ns);

    DLLLOCAL AbstractFunctionSignature* getUniqueSignature() const {
        return vlist.singular() ? first()->getSignature() : 0;
    }

    DLLLOCAL const AbstractQoreFunctionVariant* findVariantBySignatureText(const char* sig_text) const {
        if (!sig_text) {
            return nullptr;
        }
        for (auto* v : vlist) {
            AbstractFunctionSignature* sig = v->getSignature();
            if (sig && sig->matchesAOTSignatureText(sig_text)) {
                return v;
            }
        }
        return nullptr;
    }

    //! returns the functional domains that all variants have (the variants without QCF_RUNTIME_NOOP with
    //! PO_REQUIRE_TYPES)
    /** computed from the variants: user variants added while parsing (addPendingVariant()) do not update the values
        cached by addVariant(), and a user variant can declare functional domains (\c [dom=...])
    */
    //! returns the functional domains that all variants declare in Qore source (\c [dom=...]); builtin variants declare
    //! none
    DLLLOCAL int64 parseGetUniqueDeclaredDomain() const {
        bool nn = static_cast<bool>(parse_get_parse_options() & PO_REQUIRE_TYPES);
        bool first = true;
        int64 rv = QDOM_DEFAULT;
        for (const AbstractQoreFunctionVariant* v : vlist) {
            if (nn && (v->getFlags() & QCF_RUNTIME_NOOP)) {
                continue;
            }
            int64 vd = v->isUser() ? v->getUserVariantBase()->getDeclaredDomain() : QDOM_DEFAULT;
            rv = first ? vd : (rv & vd);
            first = false;
        }
        return rv;
    }

    DLLLOCAL int64 getUniqueFunctionality(QoreParseOptions po) const {
        bool nn = static_cast<bool>(po & PO_REQUIRE_TYPES);
        bool first = true;
        int64 rv = QDOM_DEFAULT;
        for (const AbstractQoreFunctionVariant* v : vlist) {
            if (nn && (v->getFlags() & QCF_RUNTIME_NOOP)) {
                continue;
            }
            int64 vf = v->getFunctionality();
            rv = first ? vf : (rv & vf);
            first = false;
        }
        return rv;
    }

    DLLLOCAL int64 parseGetUniqueFunctionality() const {
        return getUniqueFunctionality(parse_get_parse_options());
    }

    //! Returns the code flags shared by candidate variants of the function or method (qore#8201)
    /** Parse-time and reflection only: out of line so run-time inlining in Function.cpp is unchanged
    */
    DLLLOCAL __attribute__((noinline, cold)) int64 getUniqueFlags(QoreParseOptions po,
            unsigned variant_filter = 0, const qore_class_private* class_ctx = nullptr,
            bool include_inherited = false) const;

    //! Returns the code flags shared by all accessible candidate variants of an unresolved call (qore#8201)
    DLLLOCAL int64 parseGetUniqueCallFlags(const qore_class_private* class_ctx = nullptr) const {
        return getUniqueFlags(parse_get_parse_options(), 0, class_ctx, true);
    }

    //! returns the restriction classes that all variants are refused for as uncontrolled APIs whose runtimes do not
    //! enforce them (qore_variant_uncontrolled_api_implied_domain(); qore#7832), with the variants of
    //! parseGetUniqueFunctionality()
    DLLLOCAL int64 parseGetUniqueImpliedDomain() const {
        bool nn = static_cast<bool>(parse_get_parse_options() & PO_REQUIRE_TYPES);
        bool first = true;
        int64 rv = QDOM_DEFAULT;
        for (const AbstractQoreFunctionVariant* v : vlist) {
            if (nn && (v->getFlags() & QCF_RUNTIME_NOOP)) {
                continue;
            }
            int64 vi = qore_variant_uncontrolled_api_implied_domain(v);
            rv = first ? vi : (rv & vi);
            first = false;
        }
        return rv;
    }

    //! returns the message of the deprecated("...") modifier that all variants a call can resolve to share
    /** the variants are the candidates whose flags parseGetUniqueCallFlags() combines for \a class_ctx (qore#8201);
        returns nullptr if any of them has no message or if their messages differ; only called for the DEPRECATED
        warning of a call that is not resolved to one variant at parse time (qore#96)
    */
    DLLLOCAL const QoreStringNode* parseGetUniqueDeprecationMessage(const qore_class_private* class_ctx = nullptr)
            const;

    // object takes ownership of variant or deletes it if it can't be added
    DLLLOCAL int addPendingVariant(AbstractQoreFunctionVariant* variant);

    DLLLOCAL void addBuiltinVariant(AbstractQoreFunctionVariant* variant);

    //! parse-initializes the pending variants of a function or a method
    /** A method's body is parse-initialized in the class context that the caller sets.  A plain function's body is
        always parse-initialized with no class context, a new local variable frame and with \a ns (or the current
        namespace if \a ns is nullptr) as the namespace context, whatever triggers it: a call to it may be the first
        reference to it, in the body of a method, and its body must not get the class's access to its private
        members (issue #5749).  Closures, which keep the class context of the code they are in, use
        UserClosureFunction::parseInitClosure() instead.
    */
    DLLLOCAL int parseInit(qore_ns_private* ns);

    //! Returns true if parseInit() has nothing to do
    DLLLOCAL bool parseInitDone() const {
        return parse_init_done;
    }

    DLLLOCAL void parseCommit();

    //! commits the variants that the AOT loader added to a plain function, without resolving their signatures
    /** The loader resolves them later in the function's namespace (resolveLoadedTypes(), resolveLoadedSignatures());
        whether the variants have the same return type is decided from the return types read from the binary
    */
    DLLLOCAL void parseCommitLoaded();

    DLLLOCAL void parseRollback();

    DLLLOCAL const QoreTypeInfo* getUniqueReturnTypeInfo() const {
        if (runtime_get_parse_options() & PO_REQUIRE_TYPES)
            return nn_uniqueReturnType;

        return same_return_type && !vlist.empty() ? first()->getReturnTypeInfo() : 0;
    }

    DLLLOCAL const QoreTypeInfo* parseGetUniqueReturnTypeInfo() {
        parseCheckReturnType();

        //printd(5, "QoreFunction::parseGetUniqueReturnTypeInfo() this: %p '%s' rt: %d srt: %d vs: %d\n", this, name.c_str(), parse_get_parse_options() & PO_REQUIRE_TYPES, same_return_type, vlist.size());

        if (!same_return_type)
            return nullptr;

        if (parse_get_parse_options() & PO_REQUIRE_TYPES) {
            if (!nn_same_return_type)
                return nullptr;

            return nn_count ? nn_uniqueReturnType : (!vlist.empty() ? first()->getReturnTypeInfo() : nullptr);
        }

        if (!vlist.empty())
            return first()->getReturnTypeInfo();

        return nullptr;
    }

    // if the variant was identified at parse time, then variant will not be NULL, otherwise if NULL then it is identified at run time
    //! \a call_flags: QCEF_DEFER_DOMAIN_PO and a QRFV_* variant filter (see QRFV_EXPORTED_ONLY), which applies when
    //! the variant is selected for the arguments, also when the given variant does not accept them
    DLLLOCAL virtual QoreValue evalFunction(const AbstractQoreFunctionVariant* variant, const QoreListNode* args,
            QoreProgram* pgm, RuntimeConfig& rc, ExceptionSink* xsink,
            const QoreTypeParamInstantiation* explicit_type_param_instantiation = nullptr,
            unsigned call_flags = 0) const;

    // if the variant was identified at parse time, then variant will not be NULL, otherwise if NULL then it is identified at run time
    // this function will use destructive evaluation of "args"
    //! \a call_flags: see evalFunction()
    DLLLOCAL virtual QoreValue evalFunctionTmpArgs(const AbstractQoreFunctionVariant* variant, QoreListNode* args,
            QoreProgram* pgm, RuntimeConfig& rc, ExceptionSink* xsink,
            const QoreTypeParamInstantiation* explicit_type_param_instantiation = nullptr,
            unsigned call_flags = 0) const;

    //! evaluates a named call whose variant is resolved at run time by parameter name; the arguments are in source
    //! order, with the names in "arg_names" (see runtimeFindVariant())
    DLLLOCAL QoreValue evalFunctionNamed(const QoreListNode* args, QoreProgram* pgm, RuntimeConfig& rc,
            ExceptionSink* xsink, const QoreTypeParamInstantiation* explicit_type_param_instantiation,
            unsigned call_flags, const name_vec_t& arg_names, LexicalSemanticPolicy invocation_policy = {}) const;

    //! evalFunctionNamed() with temporary arguments
    DLLLOCAL QoreValue evalFunctionTmpArgsNamed(QoreListNode* args, QoreProgram* pgm, RuntimeConfig& rc,
            ExceptionSink* xsink, const QoreTypeParamInstantiation* explicit_type_param_instantiation,
            unsigned call_flags, const name_vec_t& arg_names, LexicalSemanticPolicy invocation_policy = {}) const;

    // finds a variant and checks variant capabilities against current program parse options and executes the variant
    DLLLOCAL QoreValue evalDynamic(const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) const;

    // finds a variant using destructive evaluation of temporary arguments and executes the variant
    DLLLOCAL QoreValue evalDynamicTmpArgs(QoreListNode* args, QoreProgram* pgm, RuntimeConfig& rc,
            ExceptionSink* xsink, const QoreTypeParamInstantiation* explicit_type_param_instantiation = nullptr) const;

    DLLLOCAL QoreValue evalFunction(const AbstractQoreFunctionVariant* variant, const QoreListNode* args,
        QoreProgram *pgm, RuntimeConfig& rc, ExceptionSink* xsink,
        const QoreTypeParamInstantiation* explicit_type_param_instantiation, unsigned call_flags,
            LexicalSemanticPolicy invocation_policy) const;

    //! evalFunction(); NAMED: evalFunctionNamed()
    template <bool LexicalInvocation, bool NAMED = false>
    DLLLOCAL QoreValue evalFunctionImpl(const AbstractQoreFunctionVariant* variant, const QoreListNode* args,
        QoreProgram *pgm, RuntimeConfig& rc, ExceptionSink* xsink,
        const QoreTypeParamInstantiation* explicit_type_param_instantiation, unsigned call_flags,
            LexicalSemanticPolicy invocation_policy, const name_vec_t* arg_names = nullptr) const;

    DLLLOCAL QoreValue evalFunctionTmpArgs(const AbstractQoreFunctionVariant* variant, QoreListNode* args,
        QoreProgram *pgm, RuntimeConfig& rc, ExceptionSink* xsink,
        const QoreTypeParamInstantiation* explicit_type_param_instantiation, unsigned call_flags,
            LexicalSemanticPolicy invocation_policy) const;

    //! evalFunctionTmpArgs(); NAMED: evalFunctionTmpArgsNamed()
    template <bool LexicalInvocation, bool NAMED = false>
    DLLLOCAL QoreValue evalFunctionTmpArgsImpl(const AbstractQoreFunctionVariant* variant, QoreListNode* args,
        QoreProgram *pgm, RuntimeConfig& rc, ExceptionSink* xsink,
        const QoreTypeParamInstantiation* explicit_type_param_instantiation, unsigned call_flags,
            LexicalSemanticPolicy invocation_policy, const name_vec_t* arg_names = nullptr) const;

    DLLLOCAL QoreValue evalDynamic(const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink,
            LexicalSemanticPolicy invocation_policy) const;

    template <bool LexicalInvocation>
    DLLLOCAL QoreValue evalDynamicImpl(const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink,
            LexicalSemanticPolicy invocation_policy) const;

    DLLLOCAL QoreValue evalDynamicTmpArgs(QoreListNode* args, QoreProgram* pgm, RuntimeConfig& rc,
        ExceptionSink* xsink, const QoreTypeParamInstantiation* explicit_type_param_instantiation,
            LexicalSemanticPolicy invocation_policy) const;

    template <bool LexicalInvocation>
    DLLLOCAL QoreValue evalDynamicTmpArgsImpl(QoreListNode* args, QoreProgram* pgm, RuntimeConfig& rc,
        ExceptionSink* xsink, const QoreTypeParamInstantiation* explicit_type_param_instantiation,
            LexicalSemanticPolicy invocation_policy) const;

    //! Returns true if an accessible generic variant takes the given explicit type arguments (issue #6152)
    /** Then the variants without type parameters are candidates of the call as well, as at run time.  Parse-time
        only: out of line, so that the inlining of the run-time code of this unit does not change.
    */
    DLLLOCAL __attribute__((noinline, cold)) bool parseHasExplicitTypeArgsVariant(const qore_class_private* class_ctx,
            const type_vec_t* explicit_type_args, const QoreTypeInfo* receiver_type_info) const;

    // find variant at parse time, throw parse exception if no variant can be matched
    // class_ctx is only for use in a class hierarchy and is only set if there is a current class context and it's
    // reachable
    //! Returns true if a variant other than the given one could be resolved at run time for the argument types
    /** An argument can have no value at run time whatever its type (a member or variable of the type that is not
        assigned), so a variant whose every parameter accepts the type of its argument or no value is a possible match
        at run time; then the given variant is not committed at parse time (see parseFindVariant())

        @param receiver_type_info the receiver type that the chosen variant's parameter types are substituted with
        @param chosen_type_param_inst the type arguments of the chosen variant (explicit or inferred), with which the
        types of its parameters of type parameters are substituted; a deleted object or no value is not accepted by a
        parameter whose type argument is a class, as for a parameter declared with that class
        @param args_with_value if given, true for each argument whose expression always has a value of its type (see
        parse_arg_always_has_value()); such an argument cannot select another variant by having no value
        @param union_rt if given, it gives the return type of the given variant (nullptr if it has none that the call
        can have), and is set to the return type that covers it and every other variant that could be resolved at run
        time (qore_union_return_type()), or nullptr if there is no such type; all of the variants are then checked
    */
    DLLLOCAL bool parseOtherVariantMayMatch(const AbstractQoreFunctionVariant* chosen,
            const QoreTypeInfo* receiver_type_info, const QoreTypeParamInstantiation* chosen_type_param_inst,
            const type_vec_t& argTypeInfo, const qore_class_private* class_ctx, QoreParseOptions po,
            const arg_value_vec_t* args_with_value = nullptr,
            const std::vector<bool>* named_positions = nullptr, const QoreTypeInfo** union_rt = nullptr) const;

    //! Returns true if a variant other than the given one could take all the arguments of a call at run time
    /** The given variant has fewer parameters than the call has arguments and would leave an argument that can have
        a value unused; it ranks below every variant that takes all the arguments when the argument has one at run
        time, so it is not committed at parse time if such a variant could match the call (qore#8433)

        @param union_rt if given, it gives the return type of the given variant, and is set to the return type that
        covers it and every variant that could take all the arguments (qore_union_return_type()), or nullptr if there
        is no such type
    */
    DLLLOCAL bool parseTakesAllVariantMayMatch(const AbstractQoreFunctionVariant* chosen,
            const type_vec_t& argTypeInfo, const qore_class_private* class_ctx, QoreParseOptions po,
            const QoreTypeInfo** union_rt) const;

    //! Finds the variant of a call at parse time
    /** @param drop_pass true for the search made again when no variant matches a call that gives more arguments than
        some variants have parameters: only a variant that leaves an argument that always has a value unused is a
        candidate then; such a variant ranks below every variant that takes all the arguments (qore#8433)
        @param deferred_candidate receives the positional candidate deferred by parseOtherVariantMayMatch(), if any,
        for a stronger check of argument values after the ordinary parse checks (qore#9765)
    */
    DLLLOCAL const AbstractQoreFunctionVariant* parseFindVariant(const QoreProgramLocation* loc,
            const type_vec_t& argTypeInfo, const qore_class_private* class_ctx, int& err,
            const QoreTypeInfo* receiver_type_info = nullptr,
            QoreTypeParamInstantiation* type_param_inst = nullptr,
            const type_vec_t* explicit_type_args = nullptr,
            const arg_value_vec_t* args_with_value = nullptr,
            const QoreTypeInfo** deferred_rt = nullptr, bool drop_pass = false,
            const AbstractQoreFunctionVariant** deferred_candidate = nullptr) const;

    //! Finds a variant using parse-time type-vector semantics without emitting parse diagnostics.
    /** @param runtime_possible if not nullptr, set to true if no variant is returned because the variant is selected
        at run time (another variant can match then), false otherwise
    */
    DLLLOCAL const AbstractQoreFunctionVariant* parseFindVariantNoDiagnostics(const type_vec_t& argTypeInfo,
            const qore_class_private* class_ctx, const QoreTypeInfo* receiver_type_info = nullptr,
            QoreTypeParamInstantiation* type_param_inst = nullptr,
            const type_vec_t* explicit_type_args = nullptr, bool* runtime_possible = nullptr) const;

    DLLLOCAL const AbstractQoreFunctionVariant* parseFindVariantNamed(const QoreProgramLocation* loc,
            const type_vec_t& argTypeInfo, const name_vec_t& argNames,
            const qore_class_private* class_ctx, int& err, QoreNamedArgBinding& binding,
            const QoreTypeInfo* receiver_type_info = nullptr,
            QoreTypeParamInstantiation* type_param_inst = nullptr,
            const type_vec_t* explicit_type_args = nullptr,
            const arg_value_vec_t* args_with_value = nullptr,
            const QoreTypeInfo** deferred_rt = nullptr, bool allow_runtime_names = false,
            const type_vec_t* declared_arg_types = nullptr) const;

    //! Returns true if at least one accessible named-callable variant matches \a argTypeInfo and \a argNames
    //! without emitting parse diagnostics (qore#10455)
    DLLLOCAL bool parseHasNamedVariantMatch(const type_vec_t& argTypeInfo, const name_vec_t& argNames,
            const qore_class_private* class_ctx, const QoreTypeInfo* receiver_type_info = nullptr,
            const type_vec_t* explicit_type_args = nullptr) const;

    //! Collects all accessible method variants (including inherited ones) that can accept a runtime value of each
    //! declared argument type in \a argTypeInfo (optionally bound by \a argNames for runtime-named calls, taking
    //! into account \a args_with_value for arguments that may have no value at run time;
    //! used by check_readonly_receiver_method_call(), qore#10455)
    DLLLOCAL void parseCollectMatchingMethodVariants(const type_vec_t& argTypeInfo,
            const name_vec_t* argNames, const arg_value_vec_t* args_with_value,
            const qore_class_private* class_ctx, QoreParseOptions po,
            std::vector<const MethodVariantBase*>& out) const;

    //! Returns a variant that is not const and that a call can run although \a chosen was selected at parse time, or
    //! nullptr if there is none (qore#10455)
    /** At run time another variant is searched for if \a chosen does not accept an argument, which is so for an
        argument without a value and for an object that is deleted before the call: only these arguments are looked at,
        so that a variant that accepts the types of the arguments, but is never selected for them, is not returned

        @param chosen the variant selected at parse time
        @param argTypeInfo the types of the arguments
        @param argNames the names of the arguments, if they are bound by name at run time, or nullptr
        @param args_with_value the arguments whose expressions always have a value
        @param class_ctx the class of the code that makes the call, if any
        @param po the parse options of the call
    */
    DLLLOCAL const MethodVariantBase* parseFindMutableRetryVariant(const MethodVariantBase* chosen,
            const type_vec_t& argTypeInfo, const name_vec_t* argNames, const arg_value_vec_t* args_with_value,
            const qore_class_private* class_ctx, QoreParseOptions po) const;

    //! Returns the union of the return types of the variants that the arguments of a named call can be bound to by
    //! name, for a call resolved at run time by parameter name, or nullptr if it is not known
    //! If supplied, \a matched distinguishes no matching parameter names from a match with an unknown return type.
    DLLLOCAL const QoreTypeInfo* parseRuntimeNamedReturnType(const type_vec_t& argTypeInfo, const name_vec_t& argNames,
            const qore_class_private* class_ctx, QoreParseOptions po, bool* matched = nullptr) const;

    //! Returns the return type of a call whose variant is resolved at run time (qore#5896, qore#6151)
    /** The type parameters of a generic variant's return type are those of the callee, not of the code that makes the
        call: they are substituted with the call's explicit type arguments, or else with their bounds if the bounds
        are basic types that convert no value, or else with auto, as the type arguments that the call binds at run
        time are not known; the type is the union of the return types of the variants that the call can be resolved
        to, or nullptr if it is not known; the variants that a method call can be resolved to include those of the
        ancestor classes that no variant of a descendant overrides (the run-time search takes a variant of an ancestor
        if none of the descendant's accepts the arguments), so that a method of a subclass is not typed from its own
        variants only (qore#8489)

        @param class_ctx the class context of the call, which the variants that it can be resolved to are accessible
        in
        @param all_variants true to take every variant, accessible in the class context or not: the union is then the
        type of the call or a wider one (for a call whose class context is not known)
    */
    DLLLOCAL const QoreTypeInfo* parseRuntimeCallReturnType(const qore_class_private* class_ctx,
            const QoreTypeInfo* receiver_type_info, const type_vec_t* explicit_type_args, bool all_variants = false);

    //! returns true if a method call resolved at run time can select a variant of an ancestor class that no variant of
    //! a descendant overrides and that does not return the type "rt" (qore#8489)
    /** The ancestor's abstract variants are not counted, as they are never selected.  A variant of an ancestor that
        a descendant's variant with the same parameter types overrides is not counted either: the search finds the
        descendant's first and takes it for the same arguments.

        @param rt the return type of the function's own variants, if they have one in common
    */
    DLLLOCAL bool parseHasDifferentInheritedReturnType(const QoreTypeInfo* rt);

    //! returns true if a variant of an ancestor class is overridden by a variant of a class that comes before it in
    //! the inheritance list (qore#8489)
    /** @param idx the index of the ancestor's function in the inheritance list, which is 1 or more
        @param v the variant of the ancestor
    */
    DLLLOCAL bool parseInheritedVariantOverridden(size_t idx, const AbstractQoreFunctionVariant* v) const;

    //! Returns a variant that run-time resolution could select for a named call and that does not have the parameter
    //! names of the binding at the positions of the arguments, or nullptr if there is none
    /** The arguments of a named call are passed at the positions of the binding's variant at run time; resolving the
        variant at run time (for a call without a committed variant, or again for a committed variant that an
        argument without a value or a deleted object does not match) selects among all variants by position, which
        is resolution by name only if each variant it can select has the same parameter names at those positions.

        @param bind_variant the variant of the binding
        @param param_types the argument types by parameter position of the binding (no type for a position not given)
        @param supplied true for each parameter position that an argument is given for
        @param param_with_value true for each parameter position whose argument always has a value of its type
        @param committed true if the variant is committed at parse time, so it is resolved again only for an argument
        that has no value or is a deleted object
    */
    DLLLOCAL const AbstractQoreFunctionVariant* parseNamedBindingConflict(
            const AbstractQoreFunctionVariant* bind_variant, const type_vec_t& param_types,
            const std::vector<bool>& supplied, const arg_value_vec_t& param_with_value, bool committed,
            const qore_class_private* class_ctx, QoreParseOptions po) const;

    //! Infers a concrete receiver type for a raw generic class constructor or static method call
    /** @param loc source location for diagnostics
        @param argTypeInfo parse-time argument types
        @param argNames named argument names, or nullptr for positional calls
        @param class_ctx current class context for access checks
        @param err parse error flag
        @param expected_type_info surrounding expected type hint, or nullptr
        @param infer_from_args true to infer from formal/actual constructor arguments
        @param explicit_type_args explicit method/function type arguments, or nullptr
        @return the inferred parameterized class type, or nullptr if no unique inference is available
    */
    DLLLOCAL const QoreTypeInfo* parseInferClassReceiverTypeInfo(const QoreProgramLocation* loc,
            const type_vec_t& argTypeInfo, const name_vec_t* argNames,
            const qore_class_private* class_ctx, int& err, const QoreTypeInfo* expected_type_info,
            bool infer_from_args, const type_vec_t* explicit_type_args = nullptr,
            const char* call_desc = nullptr) const;

    //! Returns the receiver of a call of a static method of a generic class made at run time without one
    /** The type arguments of the class are inferred from the types of the values of the arguments, as
        parseInferClassReceiverTypeInfo() infers them from the types of the arguments of a call G::m(...): for a call
        through a call reference \\G::m() or with call_static_method("G", "m", ...) (qore#6285); the type parameters
        that no argument binds take their defaults; nullptr is returned if they cannot be inferred, and the call's
        variant search then raises the error

        @param args the arguments of the call
        @param xsink TYPE-LIMIT-ERROR is raised here if one of the types could not be made; nullptr is returned then
        @param bound a receiver of the method's class whose type arguments without type parameters are kept: only
        the others are inferred
    */
    DLLLOCAL const QoreTypeInfo* runtimeInferClassReceiverTypeInfo(const QoreListNode* args,
            ExceptionSink* xsink, const QoreTypeInfo* bound = nullptr) const;

    // returns true if there are no uncommitted parse variants in the function
    DLLLOCAL bool pendingEmpty() const {
        return vlist.empty() || !check_parse;
    }

    // returns true if there are no committed parse variants in the function
    DLLLOCAL bool committedEmpty() const {
        return vlist.empty() || check_parse;
    }

    DLLLOCAL bool existsVariant(const type_vec_t& paramTypeInfo) const;

    // find variant at runtime
    // class_ctx is only for use in a class hierarchy and is only set if there is a current class context and it's reachable from the object being executed
    // arg_names: for a named call resolved by parameter name, the names of "args" (in source order; "" for a
    // positional argument): each variant is matched with the arguments bound to its parameters by name, and a variant
    // to whose parameters they cannot be bound is skipped; the arguments bound to the selected variant's parameters
    // are returned in "named_bound_args" (which must then be set)
    // call_ref_creator: for a call through a call reference, the options of the context that created it (see
    // QoreCallRefCreatorOptions, qore#7832): the domain check of the selected variant then takes them in place of
    // "user_dom_po" and "user_dom_code", which the caller passes as for any other call; nullptr otherwise.  Only
    // the out-of-line domain check reads them, so a call that is not made through a call reference does not pay for
    // choosing between the two sets
    DLLLOCAL const AbstractQoreFunctionVariant* runtimeFindVariant(ExceptionSink* xsink, const QoreListNode* args,
            unsigned variant_filter, const qore_class_private* class_ctx,
            const QoreTypeInfo* receiver_type_info = nullptr,
            QoreTypeParamInstantiation* type_param_inst = nullptr,
            const QoreTypeParamInstantiation* explicit_type_param_inst = nullptr,
            bool* content_dependent = nullptr, const QoreParseOptions* user_dom_po = nullptr,
            const QoreCallerCode* user_dom_code = nullptr, const QoreCallerCode* caller_code = nullptr,
            const name_vec_t* arg_names = nullptr, QoreListNode** named_bound_args = nullptr,
            const QoreCallRefCreatorOptions* call_ref_creator = nullptr,
            const QoreObject* self = nullptr) const;

    //! runtimeFindVariant() for a named call resolved by parameter name, with the semantic policy of the call
    /** @param invocation_policy the semantic policy of a legacy AST call (default for any other call)
    */
    DLLLOCAL QORE_INTERN_NOINLINE const AbstractQoreFunctionVariant* runtimeFindVariantNamed(ExceptionSink* xsink,
            const QoreListNode* args, unsigned variant_filter, const qore_class_private* class_ctx,
            const QoreTypeInfo* receiver_type_info, QoreTypeParamInstantiation* type_param_inst,
            const QoreTypeParamInstantiation* explicit_type_param_inst, bool* content_dependent,
            LexicalSemanticPolicy invocation_policy, const QoreParseOptions* user_dom_po,
            const QoreCallerCode* user_dom_code, const QoreCallerCode* caller_code, const name_vec_t& arg_names,
            QoreListNode** named_bound_args, const QoreCallRefCreatorOptions* call_ref_creator = nullptr,
            const QoreObject* self = nullptr) const;

    DLLLOCAL const AbstractQoreFunctionVariant* runtimeFindVariant(ExceptionSink* xsink, const QoreListNode* args,
            unsigned variant_filter, const qore_class_private* class_ctx, const QoreTypeInfo* receiver_type_info,
            QoreTypeParamInstantiation* type_param_inst, const QoreTypeParamInstantiation* explicit_type_param_inst,
            bool* content_dependent, LexicalSemanticPolicy invocation_policy,
            const QoreParseOptions* user_dom_po = nullptr, const QoreCallerCode* user_dom_code = nullptr,
            const QoreCallerCode* caller_code = nullptr,
            const QoreCallRefCreatorOptions* call_ref_creator = nullptr,
            const QoreObject* self = nullptr) const;

    //! the variant search; LexicalInvocation: a legacy AST call; NAMED: a named call resolved by parameter name
    //! (see runtimeFindVariantNamed()); AnyAccess: a variant with QCF_CONDITIONAL_ACCESS is a candidate whether it
    //! can be called now or not (see runtimeFindInaccessibleVariant()); DropPass: only a variant that would leave an
    //! argument with a value unused is a candidate, which is searched for when no other variant matches (qore#8433);
    //! \a self is the object that the call is made for (nullptr for a static method or a function), which the check
    //! of a variant with QCF_CONDITIONAL_ACCESS gets (qore#8566)
    template <bool LexicalInvocation, bool NAMED, bool AnyAccess = false, bool DropPass = false>
    DLLLOCAL const AbstractQoreFunctionVariant* runtimeFindVariantImpl(ExceptionSink* xsink, const QoreListNode* args,
            unsigned variant_filter, const qore_class_private* class_ctx, const QoreTypeInfo* receiver_type_info,
            QoreTypeParamInstantiation* type_param_inst, const QoreTypeParamInstantiation* explicit_type_param_inst,
            bool* content_dependent, LexicalSemanticPolicy invocation_policy,
            const QoreParseOptions* user_dom_po = nullptr, const QoreCallerCode* user_dom_code = nullptr,
            const QoreCallerCode* caller_code = nullptr, const name_vec_t* arg_names = nullptr,
            QoreListNode** named_bound_args = nullptr,
            const QoreCallRefCreatorOptions* call_ref_creator = nullptr,
            const QoreObject* self = nullptr) const;

    //! returns true if a variant of the function or of an ancestor has QCF_CONDITIONAL_ACCESS (qore#8285)
    /** Called only by the run-time variant search of a call that no variant matched
    */
    DLLLOCAL QORE_INTERN_NOINLINE QORE_INTERN_COLD bool hasConditionalAccessVariant() const;

    //! returns true if a run-time search of this function reported as content-dependent can have depended on whether
    //! a variant with QCF_CONDITIONAL_ACCESS can be called now (qore#8285)
    /** For the code that binds or folds a call from a search made at parse or load time with the values of the
        arguments: such a result is not bound.  A search is content-dependent also when it checked the elements of a
        container argument; that depends only on the values of the arguments, so it does not prevent binding when the
        function has no variant with QCF_CONDITIONAL_ACCESS (the result is then the one bound before qore#8285)
    */
    DLLLOCAL bool searchDependsOnCallableCheck(bool content_dependent) const {
        return content_dependent && hasConditionalAccessVariant();
    }

    //! the variant search of a call that no variant matched once the variants with QCF_CONDITIONAL_ACCESS that
    //! cannot be called now were skipped: the search again, with them as candidates (qore#8285)
    /** The best of them is then called, so that its module raises its own error for the call; if none matches the
        call, the error of a call that no variant matches is raised
    */
    template <bool LexicalInvocation, bool NAMED>
    DLLLOCAL QORE_INTERN_NOINLINE QORE_INTERN_COLD const AbstractQoreFunctionVariant* runtimeFindInaccessibleVariant(
            ExceptionSink* xsink, const QoreListNode* args, unsigned variant_filter,
            const qore_class_private* class_ctx, const QoreTypeInfo* receiver_type_info,
            QoreTypeParamInstantiation* type_param_inst, const QoreTypeParamInstantiation* explicit_type_param_inst,
            bool* content_dependent, LexicalSemanticPolicy invocation_policy, const QoreParseOptions* user_dom_po,
            const QoreCallerCode* user_dom_code, const QoreCallerCode* caller_code, const name_vec_t* arg_names,
            QoreListNode** named_bound_args, const QoreCallRefCreatorOptions* call_ref_creator,
            const QoreObject* self) const;

    //! the variant search of a call with positional arguments that no variant taking all its arguments matched,
    //! once the variants that would leave an argument with a value unused were skipped: the search again, with only
    //! them as candidates (qore#8433)
    /** The best of them is selected, as before qore#8433 when no other variant matched; if none matches the call, the
        rest of the search is made as for any call that no variant matches (see runtimeFindVariantImpl())
    */
    template <bool LexicalInvocation, bool AnyAccess>
    DLLLOCAL QORE_INTERN_NOINLINE QORE_INTERN_COLD const AbstractQoreFunctionVariant* runtimeFindDropVariant(
            ExceptionSink* xsink, const QoreListNode* args, unsigned variant_filter,
            const qore_class_private* class_ctx, const QoreTypeInfo* receiver_type_info,
            QoreTypeParamInstantiation* type_param_inst, const QoreTypeParamInstantiation* explicit_type_param_inst,
            bool* content_dependent, LexicalSemanticPolicy invocation_policy, const QoreParseOptions* user_dom_po,
            const QoreCallerCode* user_dom_code, const QoreCallerCode* caller_code,
            const QoreCallRefCreatorOptions* call_ref_creator,
            const QoreObject* self) const;

    // finds the best match with the given arg types
    DLLLOCAL const AbstractQoreFunctionVariant* runtimeFindVariant(ExceptionSink* xsink, const type_vec_t& args,
            const qore_class_private* class_ctx, const QoreTypeInfo* receiver_type_info = nullptr,
            QoreTypeParamInstantiation* type_param_inst = nullptr,
            const QoreTypeParamInstantiation* explicit_type_param_inst = nullptr,
            unsigned variant_filter = 0) const;

    //! returns true if \a v is skipped by a runtime variant search with the given QRFV_* filter (not 0)
    DLLLOCAL static bool skipFilteredVariant(unsigned variant_filter, const AbstractQoreFunctionVariant* v) {
        if ((variant_filter & QRFV_ONLY_USER) && !v->isUser()) {
            return true;
        }
        // a user module's variant that the module does not export
        return (variant_filter & QRFV_EXPORTED_ONLY) && v->isUser() && !v->isModulePublic();
    }
    // finds only an exact match with the given arg types
    DLLLOCAL const AbstractQoreFunctionVariant* runtimeFindExactVariant(ExceptionSink* xsink, const type_vec_t& args, const qore_class_private* class_ctx) const;

    DLLLOCAL void parseAssimilate(QoreFunction& other) {
        while (!other.vlist.empty()) {
            addPendingVariant(*(other.vlist.begin()));
            other.vlist.pop_front();
        }
        other.program_uvb.store(nullptr, std::memory_order_relaxed);
    }

    //! returns a committed user variant of the function, or nullptr if it has none
    /** All user variants of a function are defined by one Program, so any of them identifies the Program that the
        function runs in (see qore_get_function_pgm_context()); the variant found first is kept, as committed variants
        stay with the function for its life
    */
    DLLLOCAL const UserVariantBase* getProgramVariant() const {
        const UserVariantBase* uvb = program_uvb.load(std::memory_order_acquire);
        return uvb ? uvb : findProgramVariant();
    }

    DLLLOCAL bool hasUser() const {
        return has_user;
    }

    //! Returns true if the function has a user variant, also one of the parse that is not committed yet (qore#9207)
    /** Unlike hasUser(), which is set when the variants are committed.
    */
    DLLLOCAL bool parseHasUserVariant() const {
        for (vlist_t::const_iterator i = vlist.begin(), e = vlist.end(); i != e; ++i) {
            if ((*i)->isUser()) {
                return true;
            }
        }
        return false;
    }

    DLLLOCAL bool hasBuiltin() const {
        return has_builtin;
    }

    DLLLOCAL bool hasPublic() const {
        return has_pub;
    }

    DLLLOCAL bool hasUserPublic() const {
        return has_user_pub;
    }

    DLLLOCAL bool injected() const {
        return inject;
    }

    DLLLOCAL bool hasPrivate() const {
        return has_priv;
    }

    DLLLOCAL bool allPrivate() const {
        return all_priv;
    }

    DLLLOCAL const std::string& getNameStr() const {
        return name;
    }

    DLLLOCAL const char* getModuleName() const {
        return from_module.empty() ? nullptr : from_module.c_str();
    }

    //! References the declarations that the signatures of the user variants name, for a function imported from
    //! another Program
    /** The types of the parameters, the return type, and the default types and bounds of the type parameters are
        read, with the types nested in them.  The variants are those of the other Program, which releases its
        declarations when it is deleted, while this function's Program goes on reading the signatures.  Called before
        the function can be found in its Program.  The references are released with this function and the copies that
        were made of it; they are references to declarations, never to a Program.  A builtin variant holds the
        declarations that it names itself (BuiltinFunctionVariantBase::refMortalDecls()).

        If std::bad_alloc is thrown, the function is unchanged
    */
    DLLLOCAL void refImportedDecls();

    //! returns the committed variants of the function (qore#6948)
    DLLLOCAL const VList& getVariantList() const {
        return vlist;
    }

protected:
    //! parse-initializes the pending variants in the thread's current parse context; see parseInit()
    DLLLOCAL int parseInitIntern(qore_ns_private* ns);

    //! resolves the signatures of the pending variants in the thread's current parse context
    DLLLOCAL void resolvePendingSignaturesIntern();

    //! records an ancestor added to the inheritance list for hasGenericClassAncestor()
    /** out of line: the inheritance lists are built when classes are initialized, not on a call's path
    */
    DLLLOCAL void noteAncestor(const QoreFunction& ancestor);

    std::string name;

    //! the declarations that the signatures of an imported function name (refImportedDecls()), or null; shared with
    //! the copies of the function, whose variants are some or all of the same ones
    /** Declared before the list of variants, so that the declarations are released after the variants
    */
    std::shared_ptr<const QoreTypeDeclRefs> imported_decl_refs;

    // list of function variants
    VList vlist;

    // list of inherited methods for variant matching; the first pointer is always a pointer to "this"
    IList ilist;

    // count of variants without QCF_RUNTIME_NOOP for nn_uniqueReturnType
    int nn_count = 0;

    // if true means all variants have the same return value
    bool same_return_type : 1;
    bool nn_same_return_type : 1;
    bool parse_rt_done : 1;
    bool parse_init_done : 1;
    bool parse_init_in_progress : 1;
    bool has_user : 1;                   // has at least 1 committed user variant
    bool has_builtin : 1;                // has at least 1 committed builtin variant
    bool has_pub : 1;                    // has at least 1 committed public (user or builtin) variant
    bool has_user_pub : 1;               // has at least 1 committed user variant with public visibility (qore#8708)
    bool inject : 1;
    bool check_parse : 1;
    bool has_priv : 1;                   // has at least 1 private variant
    bool all_priv : 1;                   // all variants are private
    //! the inheritance list has a method of a generic class; see hasGenericClassAncestor()
    bool has_generic_class_ancestor = false;
#ifdef DEBUG
public:
    //! true if the parser chose a variant of the function for a call with a type that is no fact about the argument
    //! (FunctionCallBase::variantMayChange()): the call can run another variant, whatever its arguments are
    std::atomic<bool> dbg_variant_may_change{false};

protected:
#endif

    const QoreTypeInfo* nn_uniqueReturnType = nullptr;

    std::string from_module;

    //! a committed user variant of the function, once one has been looked up; see getProgramVariant()
    mutable std::atomic<const UserVariantBase*> program_uvb{nullptr};

    //! finds a committed user variant and keeps it; see getProgramVariant()
    DLLLOCAL QORE_INTERN_NOINLINE const UserVariantBase* findProgramVariant() const;

    DLLLOCAL int parseCheckReturnType() {
        if (parse_rt_done)
            return 0;

        parse_rt_done = true;

        if (!same_return_type)
            return 0;


        int err = 0;
        for (vlist_t::iterator i = vlist.begin(), e = vlist.end(); i != e; ++i) {
            if (reinterpret_cast<UserSignature*>((*i)->getUserVariantBase()->getUserSignature())->resolve() && !err) {
                err = -1;
            }
            const QoreTypeInfo* rti = (*i)->getReturnTypeInfo();

            if (i == vlist.begin()) {
                continue;
            }

            if (!QoreTypeInfo::isOutputIdentical(rti, first()->getReturnTypeInfo())) {
                same_return_type = false;
                break;
            }
        }
        //printd(5, "QoreFunction::parseCheckReturnType() '%s' srt: %d\n", name.c_str(), same_return_type);
        return err;
    }

    // returns QTI_NOT_EQUAL, QTI_AMBIGUOUS, or QTI_IDENT
    DLLLOCAL static int parseCompareResolvedSignature(const VList& vlist, const AbstractFunctionSignature* sig,
            const AbstractFunctionSignature*& vs);

    // returns 0 for OK (not a duplicate), -1 for error (duplicate) - parse exceptions are raised if a duplicate is found
    DLLLOCAL int parseCheckDuplicateSignature(AbstractQoreFunctionVariant* variant);

    // FIXME: does not check unparsed types properly
    DLLLOCAL void addVariant(AbstractQoreFunctionVariant* variant) {
        const QoreTypeInfo* rti = variant->getReturnTypeInfo();
        if (same_return_type && !vlist.empty() && !QoreTypeInfo::isOutputIdentical(rti, first()->getReturnTypeInfo())) {
            same_return_type = false;
        }

        if (!(variant->getFlags() & QCF_RUNTIME_NOOP)) {
            if (!nn_count) {
                nn_uniqueReturnType = rti;
                ++nn_count;
            } else {
                if (nn_uniqueReturnType && !QoreTypeInfo::isOutputIdentical(rti, nn_uniqueReturnType)) {
                    nn_uniqueReturnType = nullptr;
                }
                ++nn_count;
            }
        }

        vlist.push_back(variant);
    }

    DLLLOCAL virtual ~QoreFunction() {
        //printd(5, "QoreFunction::~QoreFunction() this: %p %s\n", this, name.c_str());
    }

    DLLLOCAL const AbstractQoreFunctionVariant* checkVariant(ExceptionSink* xsink, const type_vec_t& args,
        const qore_class_private* class_ctx, const QoreFunction* aqf, const qore_class_private* last_class,
        bool internal_access, const QoreParseOptions& ppo, const AbstractQoreFunctionVariant* variant,
        const QoreTypeInfo* receiver_type_info = nullptr,
        const QoreTypeParamInstantiation* explicit_type_param_inst = nullptr, unsigned variant_filter = 0) const;

    DLLLOCAL const AbstractQoreFunctionVariant* checkVariantDomain(ExceptionSink* xsink, const QoreParseOptions& ppo,
        const AbstractQoreFunctionVariant* variant) const;

private:
    QORE_DEBUG_LIVE_COUNTER(QDLT_FUNCTION);
};

//! Holds the Programs whose code is read without running it, so that their teardowns do not free it meanwhile
/** A batch JIT compile collects the code of the root function's callees and of their callees
    (collectBatchCallees()), and the IR interpreter's effect analysis walks the same callees
    (refineInterpreterEffectSummary()), as its analysis of a call reads the callee's body
    (qore_ir_call_known_to_take_no_arg_over(), interpreterCalleeBodyIsContextFree()); their Programs free that
    code with their namespaces when they are deleted, also while another thread reads it.  Each Program reached is held (qore_program_private::tryHoldForCompile()), which its
    teardown waits for without the hold being visible to its code (qore#5874).  A Program that its teardown has marked
    (UserVariantBase::pgmDeleted(), or qore_program_private::ptid, which refuses the hold) is not held, and its code is
    not read: the function is called through the call path, which refuses the call (qore#5822).  The root function's
    Program is held as well (holdRoot()): the thread that reads its code need not be counted in it (the fast call path
    can run code of the current Program without entering it).  The holds are released with release() or when the
    object is destroyed.
*/
class QoreProgramCodeHolds {
public:
    //! @param hook_name the name of the root function, for a test hook (debug builds), or nullptr
    DLLLOCAL QoreProgramCodeHolds(const std::string* hook_name = nullptr) : hook_name(hook_name) {
    }

    DLLLOCAL ~QoreProgramCodeHolds();

    //! Holds \a p; returns false if its teardown has marked it (its code must not be read then)
    /** In debug builds, the test hook (see qore_dbg_hold_batch_collection()) runs after a hold is taken
    */
    DLLLOCAL bool hold(QoreProgram* p) {
        return holdIntern(p, true);
    }

    //! Holds the Program of the root function, without the test hook; returns false if its teardown has marked it
    DLLLOCAL bool holdRoot(QoreProgram* p) {
        return holdIntern(p, false);
    }

    //! Holds the Program of \a variant; returns false if its teardown has marked it
    /** The variant must be allocated: it belongs to code whose Program is held or that the caller runs
    */
    DLLLOCAL bool holdVariant(const AbstractQoreFunctionVariant* variant);

    //! Releases the holds
    DLLLOCAL void release() noexcept;

    QoreProgramCodeHolds(const QoreProgramCodeHolds&) = delete;
    QoreProgramCodeHolds& operator=(const QoreProgramCodeHolds&) = delete;

private:
    const std::string* hook_name;
    //! the Programs held, each once
    std::vector<QoreProgram*> held;

    DLLLOCAL bool holdIntern(QoreProgram* p, bool hook);
};

//! Reads the types of the signature of a function's variant, which can outlive the Program that declared them
/** A closure or a call reference keeps the function, and a function its variants, after the Program that defined them
    has been deleted, but the types of a class, hashdecl or enum that the signature names are freed with the Program.
    The types are read only while the Program's teardown is kept from releasing the declarations
    (qore_program_private::tryHoldForSignature()), and are compared with other types without that hold: with the typed
    callable type, which the signature holds, or while this object references the declarations.  A comparison can
    initialize classes, which must not be done with the hold.

    No hold is taken for a signature that names no such declaration (AbstractFunctionSignature::namesMortalDecls()),
    for builtin code, and for a method, whose class keeps the declarations that its signatures name.

    Must not be used with the lock of a Program held; a debug build checks this.
*/
class QoreSignatureTypeAccess {
public:
    //! Creates the object for the variant \a v of \a f, both of which the caller keeps
    DLLLOCAL QoreSignatureTypeAccess(const QoreFunction& f, const AbstractQoreFunctionVariant& v)
            : sig(v.getSignature()) {
        if (sig->namesMortalDecls() && !f.getClass()) {
            initProgram(v);
        }
    }

    //! Releases the references, or hands them over (QoreTypeDeclRefs::defer()) if that could free a declaration
    DLLLOCAL ~QoreSignatureTypeAccess() {
        if (!refs.empty()) {
            releaseRefs();
        }
    }

    DLLLOCAL QoreSignatureTypeAccess(const QoreSignatureTypeAccess&) = delete;
    DLLLOCAL QoreSignatureTypeAccess& operator=(const QoreSignatureTypeAccess&) = delete;

    //! Returns true if the types of the signature can only be read after refTypes() has returned true
    DLLLOCAL bool isGuarded() const {
        return pgm;
    }

    //! Returns the typed callable type of the signature, or the type \c code if it has not been made before the
    //! variant's Program was deleted; never nullptr
    DLLLOCAL const QoreTypeInfo* getCodeType() const {
        if (const QoreTypeInfo* ti = sig->getCachedRuntimeCodeTypeInfo()) {
            return ti;
        }
        return getCodeTypeSlow();
    }

    //! References the declarations that the types of the signature are built on until this object is destroyed
    //! or longer
    /** @return true if the types can be read while this object exists, false if the variant's Program was deleted
    */
    DLLLOCAL bool refTypes() {
        if (!pgm || referenced) {
            return true;
        }
        return refTypesSlow();
    }

private:
    DLLLOCAL void initProgram(const AbstractQoreFunctionVariant& v);
    DLLLOCAL void releaseRefs() noexcept;
    DLLLOCAL const QoreTypeInfo* getCodeTypeSlow() const;
    DLLLOCAL bool refTypesSlow();

    const AbstractFunctionSignature* sig;
    //! the variant's Program, which the variant keeps allocated, or nullptr if the types can be read without a hold
    qore_program_private* pgm = nullptr;
    //! true if refs was filled
    bool referenced = false;
    QoreTypeDeclRefs refs;
};

class QoreFunctionIterator {
public:
    DLLLOCAL QoreFunctionIterator(const QoreFunction& f) : f(f) {
        i = f.vlist.end();
    }

    DLLLOCAL bool next() {
        if (i == f.vlist.end()) {
            i = f.vlist.begin();
        }
        else {
            ++i;
        }

        return i != f.vlist.end();
    }

    DLLLOCAL const AbstractQoreFunctionVariant* getVariant() const {
        return *i;
    }

private:
    const QoreFunction& f;
    VList::const_iterator i;
};

class MethodVariantBase;
class MethodFunctionBase;

//! Gives the parameter type error of a fast call path the outcome of the AST interpreter (issue #5686)
/** A call whose variant was resolved at parse time binds its arguments in the native and IR fast call paths, which
    raise the parameter type error when an argument does not match.  The AST interpreter checks the arguments before it
    evaluates anything and, when they do not match, resolves the variant again with the arguments (see
    CodeEvaluationHelper::init()): when no variant matches them, the call raises RUNTIME-OVERLOAD-ERROR instead.  This
    function makes the same decision: called with the type error in \a xsink, it replaces it with the overload error
    when no variant of \a func matches \a args, and leaves it otherwise.

    @param func the function or method called; nothing is done if it is nullptr
    @param receiver_type_info the type of the receiver of a method of a generic class, if any
    @param args the arguments of the call, as passed (before parameter type conversions)
    @param xsink holds the parameter type error of the fast call path
*/
DLLLOCAL void qore_fast_call_param_mismatch(const QoreFunction* func, const QoreTypeInfo* receiver_type_info,
        const QoreListNode* args, ExceptionSink* xsink);
#define METHFB(f) (reinterpret_cast<MethodFunctionBase*>(f))
#define METHFB_const(f) (reinterpret_cast<const MethodFunctionBase*>(f))

class MethodFunctionBase : public QoreFunction {
friend struct AbstractMethod;
protected:
    const QoreClass* qc;

    // for concrete variants for local abstract variants inherited from base classes
    VList pending_save;

    // pointer to copy, only valid during copy
    mutable MethodFunctionBase* new_copy = nullptr;

    bool is_static,
        has_final = false,
        is_abstract = true,
        has_private_internal_variants = false;

    ClassAccess access;

    //! the variants of parent classes that implement abstract variants of the method with an access more restrictive
    //! than their own, which the abstract declaration gives them in this method: the variant objects are shared with
    //! the methods of their classes (qore#7277)
    std::vector<std::pair<const AbstractQoreFunctionVariant*, ClassAccess>> implemented_access;

    DLLLOCAL int checkFinalVariant(const MethodFunctionBase* m, const MethodVariantBase* v) const;

    DLLLOCAL void replaceAbstractVariantIntern(MethodVariantBase* variant);

    //! returns the access of a variant of the method: the more restrictive of its own and of the abstract variant of
    //! the method that it implements, if any (qore#7277)
    DLLLOCAL ClassAccess getImplementedVariantAccess(const MethodVariantBase* v) const;

public:
    DLLLOCAL MethodFunctionBase(const char* nme, const QoreClass* n_qc, bool n_is_static) : QoreFunction(nme),
        qc(n_qc), is_static(n_is_static), has_final(false), access(Internal) {
    }

    // copy constructor, only copies committed variants
    DLLLOCAL MethodFunctionBase(const MethodFunctionBase& old, const QoreClass* n_qc)
        : QoreFunction(old, 0, true),
            qc(n_qc),
            is_static(old.is_static),
            has_final(old.has_final),
            is_abstract(old.is_abstract),
            has_private_internal_variants(old.has_private_internal_variants),
            access(old.access),
            implemented_access(old.implemented_access) {
        //printd(5, "MethodFunctionBase() copying old=%p -> new=%p %p %s::%s() %p %s::%s()\n",& old, this, old.qc, old.qc->getName(), old.getName(), qc, qc->getName(), old.getName());

        // set a pointer to the new function; the copy of the class restores the pointer that it replaces if it fails,
        // also when this constructor fails afterwards (qore#7708)
        old.new_copy = this;
        QORE_CLASS_COPY_FAULT_POINT();

        // copy ilist, will be adjusted for new class pointers after all classes have been copied
        ilist.reserve(old.ilist.size());
        ilist_t::const_iterator i = old.ilist.begin(), e = old.ilist.end();
        ++i;
        for (; i != e; ++i) {
            ilist.push_back(*i);
        }
        has_generic_class_ancestor = old.has_generic_class_ancestor;
    }

    //! returns the copy of the function made by the last copy of its class (only valid while the copy is made)
    DLLLOCAL MethodFunctionBase* getNewCopy() const {
        return new_copy;
    }

    //! restores the pointer to the copy of the function that a failed copy of its class replaced (qore#7708)
    DLLLOCAL void restoreNewCopy(MethodFunctionBase* prev) const {
        new_copy = prev;
    }

    DLLLOCAL void resolveCopy() {
        ilist_t::iterator i = ilist.begin(), e = ilist.end();
        ++i;
        for (; i != e; ++i) {
            MethodFunctionBase* mfb = METHFB((*i).func);
#ifdef DEBUG
            if (!mfb->new_copy)
                printd(0, "error resolving %p %s::%s() base method %p %s::%s() nas no new method pointer\n", qc, qc->getName(), getName(), mfb->qc, mfb->qc->getName(), getName());
            assert(mfb->new_copy);
            //printd(5, "resolving %p %s::%s() base method %p %s::%s() from %p -> %p\n", qc, qc->getName(), getName(), mfb->qc, mfb->qc->getName(), getName(), mfb, mfb->new_copy);
#endif
            (*i).func = mfb->new_copy;
        }
        resolveOwnerCopies();
    }

    //! makes the sets of the classes of the private:internal paths of the inheritance list sets of their copies
    /** The classes are in the hierarchy, which is copied with the class; a set shared by several entries is copied
        once (qore#7410)
    */
    DLLLOCAL void resolveOwnerCopies();

    DLLLOCAL const MethodFunctionBase* findVariantOwnerFunction(const AbstractQoreFunctionVariant* variant) const {
        for (ilist_t::const_iterator ai = ilist.begin(), ae = ilist.end(); ai != ae; ++ai) {
            const MethodFunctionBase* mfb = METHFB_const((*ai).func);
            for (vlist_t::const_iterator vi = mfb->vlist.begin(), ve = mfb->vlist.end(); vi != ve; ++vi) {
                if (*vi == variant) {
                    return mfb;
                }
            }
        }
        return nullptr;
    }

    DLLLOCAL bool parseHasAmbiguousSignature(const MethodFunctionBase& other, bool relaxed_match) const;

    DLLLOCAL int parseInit();
    DLLLOCAL void parseCommit();
    DLLLOCAL void parseRollback();

    // returns -1 for error, 0 = OK
    DLLLOCAL int parseAddUserMethodVariant(MethodVariantBase* variant);

    // maintains access flag and commits the builtin variant
    DLLLOCAL void addBuiltinMethodVariant(MethodVariantBase* variant);

    // maintains access flag and commits user variants
    DLLLOCAL void parseCommitMethod();
    // processes method signatures (the variants in the order of the variant list)
    DLLLOCAL void parseSignatures(QoreString& csig, const char* mod) const;

    // if an identical signature is found to the passed variant, then it is removed from the abstract list
    //! @param receiver see AbstractFunctionSignature::compare()
    DLLLOCAL MethodVariantBase* parseHasVariantWithSignature(MethodVariantBase* v, bool relaxed_match = false,
            const QoreTypeInfo* receiver = nullptr) const;

    // runtime version - assumes signatures are already resolved
    DLLLOCAL MethodVariantBase* runtimeHasVariantWithSignature(MethodVariantBase* v, bool relaxed_match = false) const;

    //! replaces the abstract variant that \a variant of a parent class implements
    /** @param variant the concrete variant of a parent class
        @param min_access the more restrictive of the access of the abstract variant and of the access of \a variant
        in the method of its class: the variant has at least this access in this method (qore#7277)
    */
    DLLLOCAL void replaceAbstractVariant(MethodVariantBase* variant, ClassAccess min_access);

    DLLLOCAL void parseRollbackMethod();

    DLLLOCAL bool isUniquelyPrivate() const {
        return access > Public;
    }

    DLLLOCAL bool isAbstract() const {
        return is_abstract;
    }

    //! returns the abstract variants of the method that concrete variants of parent classes implement
    /** they are no longer in the variant list (see replaceAbstractVariant()); the AOT image keeps them, so that its
        loader resolves them again (qore#7277)
    */
    DLLLOCAL const VList& getReplacedAbstractVariants() const {
        return pending_save;
    }

    DLLLOCAL ClassAccess getAccess() const {
        return access;
    }

    //! returns true if a variant of a parent class has another access in this method (see getVariantAccess())
    DLLLOCAL bool hasImplementedVariantAccess() const {
        return !implemented_access.empty();
    }

    //! returns the access of the variant \a v in this method, whose own access is \a va: more restrictive for a
    //! variant of a parent class that implements a more restrictive abstract variant of the method (qore#7277)
    /** called only if hasImplementedVariantAccess() is true, so that ordinary calls do not search
    */
    DLLLOCAL ClassAccess getVariantAccess(const AbstractQoreFunctionVariant* v, ClassAccess va) const {
        for (const std::pair<const AbstractQoreFunctionVariant*, ClassAccess>& i : implemented_access) {
            if (i.first == v) {
                return i.second;
            }
        }
        return va;
    }

    //! returns true if the method inherits a public variant of an ancestor through a public path that none of its
    //! own variants overrides (qore#7074); defined in QoreClass.cpp
    DLLLOCAL bool hasInheritedPublicVariant() const;

    DLLLOCAL virtual const QoreClass* getClass() const {
        return qc;
    }

    DLLLOCAL const char* getClassName() const {
        return qc->getName();
    }

    DLLLOCAL std::string classPath() const {
        if (!qc) {
            return std::string();
        }
        return qc->getNamespacePath(true);
    }

    DLLLOCAL bool isStatic() const {
        return is_static;
    }

    //! returns the concrete method type based on the function subclass
    DLLLOCAL virtual method_type_e getMethodType() const = 0;

    DLLLOCAL bool hasPrivateInternalVariants() const {
        return has_private_internal_variants;
    }

    DLLLOCAL int checkFinal() const;
    DLLLOCAL bool hasOverrideVariant() const;
    DLLLOCAL int checkOverride(const std::vector<const MethodFunctionBase*>& ancestors, bool has_bases) const;
    DLLLOCAL int checkConstOverrides() const;

    //! raises a parse exception if a variant that calls of the class resolve before the parent class method returns a
    //! type that the parent class method's return type does not accept, when a call of it can select the variant
    /** This method is the method that calls of the class \a cls start at (its own method of the name, or the one
        that it inherits first); the variants of the methods before \a parent_func in its resolution order are
        selected before the parent class method's, and all of them when \a parent_func is not in it; with \a own_only,
        only the variants of this method itself (issue #5838)
    */
    DLLLOCAL int checkReturnTypeResolution(const qore_class_private& cls, const MethodFunctionBase& parent_func,
            bool own_only) const;

    //! raises a parse exception for each override that does not declare a functional domain declared on the user
    //! method variant that it overrides; returns -1 if any
    DLLLOCAL int checkDomainOverrides() const;

    //! returns true if the method has a final variant
    DLLLOCAL bool hasFinal() const {
        return has_final;
    }

    //! checks that a class's resolution of the method's name reaches the final variants of a parent class's method
    /** This function is the one that the class's lookup of the name starts with: the class's own method if it has
        one, otherwise the first method of that name found depth-first in its parent classes; its inheritance list
        is the order in which a call's variant is selected, and an earlier variant wins a tie.  Raises a parse
        exception if \a final_func is not in that order, or if a variant of a method before it accepts arguments
        that a final variant of \a final_func accepts (issue #5591).

        @param cls the class being initialized
        @param final_func the parent class's method with final variants
        @param local true if this function is the class's own method, whose variants checkFinal() checks
        @param hierarchy the functions of the method's name in the class hierarchy in the order of the inheritance
        list, computed from the hierarchy as it is now; the inheritance list of the function itself is used if it is
        not given.  The inheritance list is built when the method is added, and is incomplete if a parent class had
        not resolved its own parent classes then (qore#5994)

        @return 0 for OK, -1 if a parse exception was raised
    */
    DLLLOCAL int checkFinalResolution(const qore_class_private& cls, const MethodFunctionBase& final_func,
            bool local, const ilist_t* hierarchy = nullptr) const;

    // virtual copy constructor
    DLLLOCAL virtual MethodFunctionBase* copy(const QoreClass* n_qc) const = 0;
};

class UserParamListLocalVarHelper {
protected:
    UserSignatureTypeParamContextHelper type_param_context;
    UserVariantBase* uvb;

public:
    DLLLOCAL UserParamListLocalVarHelper(UserVariantBase* n_uvb, const QoreTypeInfo* classTypeInfo = nullptr)
            : type_param_context(n_uvb->getUserSignature()), uvb(n_uvb) {
        uvb->parseInitPushLocalVars(classTypeInfo);
    }

    DLLLOCAL ~UserParamListLocalVarHelper() {
        uvb->parseInitPopLocalVars();
    }
};

class UserClosureVariant : public UserFunctionVariant {
protected:
    //! the location of the block of a closure read from an AOT image, which has no block; see getAOTBlockLocation()
    const QoreProgramLocation* aot_block_loc = nullptr;
    //! the options of a closure read from an AOT image, which has no block; see setAOTParseOptions()
    QoreParseOptions aot_parse_options;
    bool aot_parse_options_set = false;
    bool aot_parse_options_vary = false;

public:
    DLLLOCAL UserClosureVariant(StatementBlock* b, int n_sig_first_line, int n_sig_last_line, QoreValue params, RetTypeInfo* rv, bool synced = false, int64 n_flags = QCF_NO_FLAGS) : UserFunctionVariant(b, n_sig_first_line, n_sig_last_line, params, rv, synced, n_flags) {
        is_closure = true;
        signature.closure = true;
    }

    //! Sets the location of the block of a closure read from an AOT image (see getAOTBlockLocation())
    DLLLOCAL void setAOTBlockLocation(const QoreProgramLocation* loc) {
        aot_block_loc = loc;
    }

    //! Returns the location of the block of a closure read from an AOT image, or nullptr
    /** The debugger's events of the closure's code are given with a block at this location
        (getAOTClosureDebugBlock()), as the AST interpreter gives them with the closure's block, while its signature has
        the location of its declaration, as a parsed closure's has (qore#7787)
    */
    DLLLOCAL const QoreProgramLocation* getAOTBlockLocation() const {
        return aot_block_loc;
    }

    //! Sets the parse options of a closure read from an AOT image, as the entry block of a function has them
    /** @param po the options of the closure's block in the source; the restrictions that the closure's Program
        inherited when the image was loaded are added
        @param vary true if the options change inside the closure (StatementBlock::parse_options_vary)
    */
    DLLLOCAL void setAOTParseOptions(const QoreParseOptions& po, bool vary);

    //! Returns the options set with setAOTParseOptions(), or nullptr
    DLLLOCAL const QoreParseOptions* getAOTParseOptions() const {
        return aot_parse_options_set ? &aot_parse_options : nullptr;
    }

    //! Returns true if the options set with setAOTParseOptions() are not the ones of all of the closure's code
    DLLLOCAL bool aotParseOptionsVary() const {
        return aot_parse_options_vary;
    }

    DLLLOCAL virtual int parseInit(QoreFunction* f);

    DLLLOCAL QoreValue evalClosure(CodeEvaluationHelper& ceh, const QoreClosureBase& closure_base,
            QoreObject* self, ExceptionSink* xsink, bool ref_obj) const;
};

#define UCLOV(f) (reinterpret_cast<UserClosureVariant*>(f))
#define UCLOV_const(f) (reinterpret_cast<const UserClosureVariant*>(f))

class UserClosureFunction : public QoreFunction {
protected:
    LVarSet varlist;  // closure local variable environment
    const QoreTypeInfo* classTypeInfo;
    bool has_nested_closures = false;  // set during parse if body contains nested closures
    bool defaults_need_object = false; // set during parse if default values use self or create a closure
    bool const_method_context = false; // true when created inside a const method
    //! the identity of the closure function and of its one variant, which is never reused, unlike their addresses
    /** The IR interpreter's cache of closure calls is keyed by it, as the call has the closure function at hand: a
        closure function is freed with the code that parsed it, also while its Program lives (the code of an
        Expression), and the allocator can give its memory, and that of its variant and the variant's IR, to a closure
        function parsed after it; see UserVariantBase::serial
    */
    const uint64_t serial;

public:
    DLLLOCAL UserClosureFunction(StatementBlock* b, int n_sig_first_line, int n_sig_last_line, QoreValue params, RetTypeInfo* rv, bool synced = false, int64 n_flags = QCF_NO_FLAGS) : QoreFunction("<anonymous closure>"), classTypeInfo(0), serial(UserVariantBase::getNextSerial()) {
        addPendingVariant(qore_make_user_variant<UserClosureVariant>(params, b, n_sig_first_line, n_sig_last_line,
            params, rv, synced, n_flags));
    }

    //! parse-initializes the closure in the current parse context: the class and namespace of the code it is in
    DLLLOCAL int parseInitClosure() {
        return parseInitIntern(nullptr);
    }

    //! a closure keeps the class context of the code it is in; use parseInitClosure()
    DLLLOCAL int parseInit(qore_ns_private* ns) = delete;

    //! returns the identity of the closure function and of its variant, which is never reused; see \a serial
    DLLLOCAL uint64_t getSerial() const {
        return serial;
    }

    //! calls the closure
    /** @param tmp_args true if \a args is a temporary list that the caller owns, whose values the parameters take
        over, as the AST interpreter's call moves its evaluated arguments into the parameters, so that the last
        reference of a temporary argument is released in the closure's frame (issue #5882)
    */
    DLLLOCAL QoreValue evalClosure(const QoreClosureBase& closure_base, QoreProgram* pgm, const QoreListNode* args,
        QoreObject* self, const qore_class_private* class_ctx, ExceptionSink* xsink, bool tmp_args = false) const;

    //! evalClosure() for a closure whose own Program is not the one that compiled its code: runs it in the Program
    //! that compiled it, which it holds before anything of the variant is read (qore#7202); out of line, so that the
    //! other closures only test for it
    DLLLOCAL QORE_INTERN_NOINLINE QoreValue evalForeignClosure(const QoreClosureBase& closure_base, QoreProgram* pgm,
        const QoreListNode* args, QoreObject* self, const qore_class_private* class_ctx, ExceptionSink* xsink,
        bool tmp_args) const;

    //! the call of evalClosure() and evalForeignClosure(); inlined into both, so that the call of a closure keeps one
    //! frame on its path
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE QoreValue evalClosureBody(const QoreClosureBase& closure_base, QoreProgram* pgm, const QoreListNode* args,
        QoreObject* self, const qore_class_private* class_ctx, ExceptionSink* xsink, bool tmp_args) const;

    //! evalClosure() with arguments in source order with the names in \a arg_names, which are bound to the
    //! parameters of the closure's variant by name (M4 phase 3)
    DLLLOCAL QoreValue evalClosureNamed(const QoreClosureBase& closure_base, QoreProgram* pgm,
            const QoreListNode* args, const name_vec_t& arg_names, QoreObject* self,
            const qore_class_private* class_ctx, ExceptionSink* xsink) const;

    //! a call of the closure in two steps (qore#9731)
    /** As evalClosure() or, with \a arg_names, evalClosureNamed()

        @param policy a policy with a call step (see QoreCallArgumentRecord)
    */
    DLLLOCAL QORE_INTERN_NOINLINE QoreValue evalClosureStep(const QoreClosureBase& closure_base, QoreProgram* pgm,
            const QoreListNode* args, const name_vec_t* arg_names, QoreObject* self,
            const qore_class_private* class_ctx, LexicalSemanticPolicy policy, ExceptionSink* xsink) const;

    DLLLOCAL void setClassType(const QoreTypeInfo* cti) {
        classTypeInfo = cti;
    }

    DLLLOCAL const QoreTypeInfo* getClassType() const {
        return classTypeInfo;
    }

    DLLLOCAL LVarSet* getVList() {
        return &varlist;
    }

    // returns true if at least one variable in the set of closure-bound local variables could contain an object or a closure (also through a container)
    DLLLOCAL bool needsScan() const {
        return varlist.needsScan();
    }

    DLLLOCAL bool hasNestedClosures() const {
        return has_nested_closures;
    }

    DLLLOCAL void setHasNestedClosures() {
        has_nested_closures = true;
    }

    //! Returns true if the default values of the closure use self or create a closure (issue #5931)
    DLLLOCAL bool defaultsNeedObject() const {
        return defaults_need_object;
    }

    //! Marks a closure whose default values use self or create a closure
    DLLLOCAL void setDefaultsNeedObject() {
        defaults_need_object = true;
    }

    DLLLOCAL void setConstMethodContext() {
        const_method_context = true;
    }

    DLLLOCAL bool isConstMethodContext() const {
        return const_method_context;
    }
};

#endif // _QORE_FUNCTION_H
