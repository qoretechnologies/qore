/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreAOTBinary.h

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

#ifndef _QORE_INTERN_QOREAOTBINARY_H
#define _QORE_INTERN_QOREAOTBINARY_H

#include <atomic>
#include <cassert>
#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>
#include <string_view>
#include <functional>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>
#include <qore/QoreEncoding.h>
#include <qore/QoreStringNode.h>
#include <qore/QoreValue.h>
#include <qore/QoreEnumDecl.h>
#include <qore/QoreParseOptions.h>
#include <qore/SystemEnvironment.h>
#include <qore/TypedHashDecl.h>
#include "qore/intern/qore_aot_deps.h"
#include "qore/intern/QoreRetryableOnce.h"
#include "qore/intern/SyncParseOptions.h"

class AbstractQoreNode;
class AbstractQoreZoneInfo;
class QoreValue;
class QoreProgram;
class QoreTypeInfo;
class HashDeclMemberInfo;
class qore_class_private;
class qore_ns_private;
class QoreIRFunction;
class QoreNumberNode;
class LocalVar;
class Var;
class UserVariantBase;
class UserSignature;
class QoreFunction;
class FunctionCallNode;
class FunctionCallBase;
class AbstractQoreFunctionVariant;
class QoreParseListNode;
struct QoreTypeParamInstantiation;
class ExceptionSink;
class RuntimeConstantRefNode;
class ConstantEntry;
struct QoreProgramLocation;
struct AOTCompiledFuncWithSlots;

bool qore_check_cancel(ExceptionSink* xsink, const char* operation);

//! The constant path a shared value node is recorded under, and who declared that constant
struct AOTConstantReversePath {
    //! fully-qualified constant name, optionally followed by an encoded subscript chain
    std::string path;
    //! ConstantEntry::getInitSeq() of the constant \a path names; lower wins a contested node
    uint64_t init_seq = 0;
    //! true when the constant \a path names is populated by a deferred initializer (__const_init)
    /** Such a constant has no value in the image; it is computed at load time, and its value node is
        shared with the expression that computes it, so AOT-lowered code must not name it.  See
        QoreIRLowering::constantContainerLoadsByReference().
    */
    bool deferred_init = false;
};

//! Tells whether a constant path belongs to one of \a fqns or to \a direct_fqn
/** A plain path belongs to \a direct_fqn only if it is \a direct_fqn; an encoded subscript path belongs to the
    constant it starts from.  \a fqns may be null.
*/
bool qore_aot_constant_path_belongs_to_fqns(const std::string& path, const std::unordered_set<std::string>* fqns,
    const std::string& direct_fqn);

//! Reverse map from constant value node pointer to the constant path it is recovered from
/** A map either owns its entries, or is a view of an owning map without the entries whose constant path belongs
    to excluded constants (see filtered()).  The lowering of a unit needs the program's whole map less the paths
    into the constants that are still being initialized, and each constant initializer needs that less its own
    constant; the filtered maps used to be full copies, made for every initializer and kept until the object was
    written, so a unit with many constant initializers held one copy of the program's map per initializer (over
    300 MiB of a 500 MiB unit of an application batch).  A view keeps only the exclusions; lookups apply them, so it
    gives exactly what the copy gave.

    Invariant: a view must not outlive the map it filters, unless that map is owned by a std::shared_ptr, which
    the view then holds; and the filtered map must not change while a view of it is used.  The constant sets a
    view refers to (the pending initializer set) must outlive it as well.  Only find() / end() / count() may be
    used on a view.
*/
class AOTConstantReverseMap : public std::unordered_map<const AbstractQoreNode*, AOTConstantReversePath>,
        public std::enable_shared_from_this<AOTConstantReverseMap> {
public:
    typedef std::unordered_map<const AbstractQoreNode*, AOTConstantReversePath> map_type;

    AOTConstantReverseMap() = default;
    AOTConstantReverseMap(const AOTConstantReverseMap& old) : map_type(old), std::enable_shared_from_this<
            AOTConstantReverseMap>(), view_base(old.view_base), view_keep(old.view_keep),
            view_filters(old.view_filters) {
    }
    AOTConstantReverseMap(AOTConstantReverseMap&& old) noexcept : map_type(std::move(old)),
            std::enable_shared_from_this<AOTConstantReverseMap>(), view_base(old.view_base),
            view_keep(std::move(old.view_keep)), view_filters(std::move(old.view_filters)) {
        old.view_base = nullptr;
    }
    AOTConstantReverseMap& operator=(const AOTConstantReverseMap& old) {
        if (this != &old) {
            map_type::operator=(old);
            view_base = old.view_base;
            view_keep = old.view_keep;
            view_filters = old.view_filters;
        }
        return *this;
    }
    AOTConstantReverseMap& operator=(AOTConstantReverseMap&& old) noexcept {
        if (this != &old) {
            map_type::operator=(std::move(old));
            view_base = old.view_base;
            view_keep = std::move(old.view_keep);
            view_filters = std::move(old.view_filters);
            old.view_base = nullptr;
        }
        return *this;
    }

    //! Returns a view of \a src without the entries whose constant path belongs to \a fqns or to \a direct_fqn
    /** \a fqns may be null; if not, it must outlive the view.  A view of a view filters the same owning map.
    */
    static AOTConstantReverseMap filtered(const AOTConstantReverseMap& src,
            const std::unordered_set<std::string>* fqns, const std::string& direct_fqn);

    //! Returns a view of \a src without the entries whose constant path belongs to one of \a fqns or to
    //! \a direct_fqn; the view keeps its own copy of \a fqns
    static AOTConstantReverseMap filtered(const AOTConstantReverseMap& src, const std::vector<std::string>& fqns,
            const std::string& direct_fqn);

    //! Returns true if this map is a view of another one
    bool isView() const {
        return view_base != nullptr;
    }

    const_iterator find(const key_type& key) const;
    iterator find(const key_type& key) {
        assert(!view_base);
        return map_type::find(key);
    }
    const_iterator end() const {
        return view_base ? view_base->map_type::end() : map_type::end();
    }
    iterator end() {
        assert(!view_base);
        return map_type::end();
    }
    size_type count(const key_type& key) const {
        return find(key) == end() ? 0 : 1;
    }
    const_iterator begin() const {
        assert(!view_base);
        return map_type::begin();
    }
    iterator begin() {
        assert(!view_base);
        return map_type::begin();
    }
    size_type size() const {
        assert(!view_base);
        return map_type::size();
    }

private:
    //! one exclusion of a view
    struct Filter {
        //! the excluded constants, not owned; may be null
        const std::unordered_set<std::string>* fqns = nullptr;
        //! the excluded constants, owned
        std::shared_ptr<const std::unordered_set<std::string>> owned_fqns;
        //! the constant excluded by its own path
        std::string direct_fqn;
    };

    //! the owning map this map is a view of; null for an owning map
    const AOTConstantReverseMap* view_base = nullptr;
    //! the owner of the filtered map, if it is owned by a std::shared_ptr
    std::shared_ptr<const AOTConstantReverseMap> view_keep;
    //! the exclusions of a view
    std::vector<Filter> view_filters;

    //! Returns a view of \a src with the exclusions of \a src
    static AOTConstantReverseMap viewOf(const AOTConstantReverseMap& src);
};

//! Adds a constant value and any nested hash/list node values to the AOT reverse map.
/** \a init_seq is ConstantEntry::getInitSeq() of the constant \a path names.  A node reached from more than
    one constant is kept under the lowest sequence, which is the constant that defines the value: initializing
    a constant finishes everything its initializer reads first, so every alias or container is finished after
    what it holds.  References therefore always point from a later-finished constant to an earlier one, which
    is both acyclic and resolvable from any unit that can see the holder.
*/
void qore_aot_add_constant_value_reverse_mappings(AOTConstantReverseMap& crm,
    const QoreValue& v, const std::string& path, uint64_t init_seq, bool deferred_init = false);

//! Ranks a constant for ownership of a shared value node; lower wins
/** An entry that has not finished initializing has no sequence yet and must never win a contested node, so it
    ranks last rather than first.
*/
static inline uint64_t qore_aot_constant_owner_rank(uint64_t init_seq) {
    return init_seq ? init_seq : UINT64_MAX;
}

//! Resolves a RuntimeConstantRefNode to an AOT-serializable constant path.
bool qore_aot_resolve_runtime_constant_path(const RuntimeConstantRefNode* node,
    const AOTConstantReverseMap* const_reverse_map, std::string& path);

#ifdef DEBUG
//! Reads a value of the constant \a base of the current Program through a constant path reference, as AOT code that
//! was compiled with a reference into the value of a constant that was not initialized yet reads it (debug builds
//! only: dbg_read_constant_path(), qore#8741)
/** @param base the name of the constant
    @param keys the path in its value: strings for hash keys, non-negative integers for list indexes
*/
DLLLOCAL QoreValue qore_dbg_read_constant_path(const char* base, const QoreListNode* keys, ExceptionSink* xsink);
//! Converts a constant of the current Program to a string through a reference that AOT code holds to a constant that
//! was not initialized yet, in the two ways that a value is converted (debug builds only:
//! dbg_read_constant_as_strings(), qore#8741)
/** @return a list of the two strings: the conversion that appends to a string, and the one that returns one
*/
DLLLOCAL QoreValue qore_dbg_read_constant_as_strings(const char* name, ExceptionSink* xsink);
#endif

//! Resolves a top-level or encoded nested AOT constant path to a runtime value.
QoreValue qore_aot_resolve_constant_path_value(QoreProgram* pgm, const char* path,
    bool defer_if_pending, bool wrap_top_level_if_ready = false, bool* resolved = nullptr);

//! Resolves the time zone of a date literal for the loading Program
/** A zoneinfo file path (other than the name of the local zone) is refused with \c ILLEGAL-FILESYSTEM-ACCESS if
    \a pgm is restricted, before anything else, also if the zone is loaded already; otherwise a zone that is loaded
    already is found by its exact name (QoreTimeZoneManager::findLoadedZone()) without access to a file, a path is
    loaded from its file, and a region subject to the restrictions of \a pgm.  A null Program permits only region
    names and UTC offsets.
*/
DLLLOCAL const AbstractQoreZoneInfo* qore_aot_date_zone(const char* name, QoreProgram* pgm, ExceptionSink* xsink);

//! Returns the canonical AOT-serializable type path for \a ti.
std::string qore_get_aot_serializable_type_path(const QoreTypeInfo* ti, bool no_narrow = false);

//! Marker for method-ref payloads that carry deferred call argument type metadata.
constexpr const char* QORE_AOT_STATIC_CALL_ARG_TYPES_MARKER = "@qore-aot-static-call-arg-types-v1";
constexpr const char* QORE_AOT_EXPLICIT_TYPE_ARGS_MARKER = "@qore-aot-explicit-type-args-v1";
//! Marker for the method-ref payload of a self call to an abstract method (SelfFunctionCallNode::isAbstractCall()),
//! which is looked up by name at run time and has no variant (issue #5824)
constexpr const char* QORE_AOT_ABSTRACT_SELF_CALL_MARKER = "@qore-aot-abstract-self-call-v1";

//! returns the signature whose type parameters the code of the function whose AOT context is being built names
/** (see QoreAOTTypeParamOwnerHelper); a closure read in that context names them (qore#5733)
*/
DLLLOCAL const UserSignature* qore_aot_get_type_param_owner();

//! sets the signature returned by qore_aot_get_type_param_owner() for its scope
class QoreAOTTypeParamOwnerHelper {
public:
    DLLLOCAL QoreAOTTypeParamOwnerHelper(const UserSignature* owner);
    DLLLOCAL ~QoreAOTTypeParamOwnerHelper();

private:
    const UserSignature* old_owner;
};

struct QoreAOTStaticMethodRef {
    const char* method_name = nullptr;
    const char* variant_class_path = nullptr;
    const char* sig_text = nullptr;
    const char* arg_type_sig = nullptr;
    //! a self call to an abstract method (QORE_AOT_ABSTRACT_SELF_CALL_MARKER)
    bool abstract_self_call = false;
    bool explicit_type_args_present = false;
    bool explicit_type_args_valid = true;
    std::vector<std::string> explicit_type_arg_paths;
    std::string encoded_storage;
    std::string method_name_storage;
    std::string variant_class_storage;

    QoreAOTStaticMethodRef(const char* encoded);
};

//! Returns the variant of @a method (or of the method of the same name of the variant's class, which @a method is then
//! set to) given by @a variant_ref ("<variant class>\n<signature text>"), or nullptr if it is not found
/** The variant of the method call of an EN_DOT_EVAL expression node (issue #5823).
*/
const AbstractQoreFunctionVariant* qore_aot_find_method_variant(QoreProgram* pgm, const QoreMethod*& method,
        const char* method_name, const char* variant_ref, bool pseudo);

class SelfFunctionCallNode;

//! Encodes the method reference of a self call: a call to an abstract method is marked as such and has no variant
//! (QORE_AOT_ABSTRACT_SELF_CALL_MARKER), as parsing marks it (SelfFunctionCallNode::parseInitCall()); otherwise as
//! qore_aot_encode_static_method_ref(), with the call's argument types if @a arg_types and it has no variant
std::string qore_aot_encode_self_method_ref(const SelfFunctionCallNode* call, bool arg_types);

//! Encodes a static method reference, optionally with an exact variant or deferred argument type signature.
std::string qore_aot_encode_static_method_ref(const char* method_name,
    const AbstractQoreFunctionVariant* variant = nullptr,
    const type_vec_t* arg_types = nullptr,
    const QoreTypeParamInstantiation* explicit_type_param_instantiation = nullptr);

//! Marker of the explicit type arguments of a function or method call in a call reference (FUNC_CALL signature
//! references, method references of method call slots and of serialized method calls): the marker and the count,
//! followed by "\n<type path>" for each argument
/** The signature text that precedes it has the default values of the parameters, whose strings can hold anything,
    also the marker: the type arguments are found by the last marker in the reference (qore_aot_find_call_type_args()),
    as they come last and a type path has no marker
*/
constexpr const char* QORE_AOT_CALL_TYPE_ARGS_MARKER = "\n@qore-aot-call-type-args-v1:";

//! Returns the explicit type arguments of an encoded call reference (its last QORE_AOT_CALL_TYPE_ARGS_MARKER) or 0
DLLLOCAL const char* qore_aot_find_call_type_args(const char* ref);

//! Appends the explicit type arguments of a call to its encoded reference (see QORE_AOT_CALL_TYPE_ARGS_MARKER)
DLLLOCAL void qore_aot_append_call_type_args(std::string& ref, const QoreTypeParamInstantiation* inst);

//! Returns the signature reference of a serialized FUNC_CALL expression: "sig:<signature text>" of its variant, if
//! resolved, and its explicit type arguments (see qore_aot_append_call_type_args())
DLLLOCAL std::string qore_aot_get_function_call_signature_ref(const FunctionCallNode* call);

//! Decodes the explicit type arguments of a call encoded by qore_aot_append_call_type_args()
/** @param encoded the encoded type arguments, starting with QORE_AOT_CALL_TYPE_ARGS_MARKER
    @param callee_signature the signature of the variant called, if known: the owner of the type arguments, whose
    number of type parameters they must match; a call whose variant is chosen at run time has none, and its type
    arguments are checked against the variant chosen then, as for the parsed call (qore#5791)
    @param containing_signature the signature of the code that makes the call, whose type parameters the type
    arguments can name, or nullptr

    @return true if the type arguments were decoded into \a inst, which has none for a marker without type arguments
    (see qore_aot_append_call_type_args()), false if they cannot be decoded or resolved
*/
DLLLOCAL bool qore_aot_decode_call_type_args(QoreProgram* pgm, const char* encoded,
    const UserSignature* callee_signature, const UserSignature* containing_signature,
    QoreTypeParamInstantiation& inst);

//! Sets the explicit type arguments of a method reference on a call (QORE_AOT_EXPLICIT_TYPE_ARGS_MARKER)
/** @param containing_signature the signature of the code that makes the call, whose type parameters the type
    arguments can name, or nullptr

    @return true if the reference has no type arguments or they were set, false if they cannot be resolved
*/
DLLLOCAL bool qore_aot_apply_explicit_type_args(FunctionCallBase& call, const QoreAOTStaticMethodRef& method_ref,
    QoreProgram* pgm, const UserSignature* containing_signature);

//! Restores the parser's chosen variant by declaring class, method kind and signature.
/** Both inline expressions (including base constructor arguments) and body slots must use the recorded
    declaration, even when the class loading the expression cannot see that declaration (qore#9781).
*/
DLLLOCAL const AbstractQoreFunctionVariant* qore_aot_resolve_static_method_variant(
        QoreProgram* pgm, const QoreMethod*& method, const QoreAOTStaticMethodRef& method_ref,
        bool pseudo);

//! Returns the local static method of an unbound call before any lookup using the loader's access
DLLLOCAL const QoreMethod* qore_aot_local_static_call(const QoreClass* qc, const QoreAOTStaticMethodRef& ref);

//! Resolves a static-call argument type signature and uses it to find a method variant.
const AbstractQoreFunctionVariant* qore_aot_resolve_variant_from_arg_type_signature(QoreProgram* pgm,
    QoreFunction* func, const char* arg_type_sig, const qore_class_private* class_ctx,
    const QoreTypeInfo* receiver_type_info, QoreTypeParamInstantiation* type_param_instantiation,
    std::string& error);

//! Resolves a serialized hashdecl path, including parameterized hashdecl paths.
const TypedHashDecl* qore_aot_resolve_hashdecl_path(QoreProgram* pgm, const char* path);

//! Returns the path written for the hashdecl of a construction or a cast in an expression tree, an expression slot or
//! a default value
/** The namespace path of the hashdecl, or for a hashdecl with type arguments, whose name has only the names of its
    arguments, its serializable type path with the paths of all arguments (hash<::NS::HD<hash<::NS::Arg>>>, qore#10145).
    So is one with type parameters (HD<U> in generic code: hash<NS::HD<typeparam<, 0, U>>>), whose type parameters the
    reader resolves with the signature or the receiver that owns them (qore#6173)
*/
DLLLOCAL std::string qore_aot_encode_expr_hashdecl_path(const TypedHashDecl* hd);

//! what the conversion of a constant value to a declared type needs besides the value
enum class QoreAOTConversionNeed : uint8_t {
    //! only the value
    Nothing = 0,
    //! it evaluates an initializer
    Initializer = 1,
    //! it makes a hash of a hashdecl whose members are not all known yet, as it or a parent is declared in the source
    //! that is compiled and not committed yet; only while a binary is loaded for a compile
    Members = 2,
};

//! returns what the conversion of a constant value to a declared type needs besides the value
/** It evaluates an initializer if it makes a hash of a hashdecl from a hash that has no hashdecl and no value for a
    member whose initializer is an expression.

    @param v the value
    @param ti the declared type
    @param depth the nesting level; the default value of a member of a hashdecl can need a hash of the same hashdecl, so
    that the conversion has no end: QoreAOTConversionNeed::Initializer is returned above a fixed number of levels, and
    the conversion raises the error when the program needs the value

    @return the first need that is found
*/
DLLLOCAL QoreAOTConversionNeed qore_aot_get_conversion_need(const QoreValue& v, const QoreTypeInfo* ti,
        unsigned depth = 0);

//! Resolves a path written by qore_aot_encode_expr_hashdecl_path() when the expression is read
/** A path with type parameters is resolved with the signature whose default value is being read (see
    QoreAOTDefaultTypeParamSignatureHelper) or the class that owns them; the hashdecl has type parameters, which are
    substituted with the types of the running instantiation when the expression is evaluated (qore#5720).

    @return the hashdecl, or nullptr if it cannot be resolved when read: the caller then resolves the path when the
    expression is evaluated, with qore_aot_resolve_call_hashdecl_path()
*/
DLLLOCAL const TypedHashDecl* qore_aot_decode_expr_hashdecl_path(QoreProgram* pgm, const char* path);

//! Resolves a serialized hashdecl path in the current call
/** The type parameters of the receiver's class and of the generic function or method running are substituted with
    their types in the current call (hash<HD<U>> is hash<HD<int>> in a call of m<int>(), qore#5661); a type parameter
    of a signature is resolved with the signature of the type parameter instantiation of the call.

    @param pgm the Program
    @param path the hashdecl type path
    @param receiver_type_info the receiver's type, whose class's type parameters are substituted
    @param xsink if not nullptr, TYPE-LIMIT-ERROR is raised here if a type argument was refused

    @return the hashdecl, or nullptr if it cannot be resolved
*/
DLLLOCAL const TypedHashDecl* qore_aot_resolve_call_hashdecl_path(QoreProgram* pgm, const char* path,
    const QoreTypeInfo* receiver_type_info, ExceptionSink* xsink);

//! Magic number: "QORD" in little-endian (0x44524F51)
constexpr uint32_t QORE_AOT_BINARY_MAGIC = 0x44524F51;

//! Current binary format version
//! v1: initial format with full 128-bit parse options + source hash
//! v2: added BCA (Base Class Constructor Arguments) serialization for constructors
//! v3: added timezone metadata for IR date constants
//! v4: all serialized cast expression kinds carry their inner expression
//! v5: fixed-offset IR date constants serialize their UTC offset instead of an empty zone name
//! v6: added char value serialization tag
//! v7: serialized Find instructions include the explicit find mode
//! v8: serialized Phi instructions include the PHI value representation kind
//! v9: optional CALL_RELOCATIONS section describes pre-resolved direct call slots
//! v10: callable generic type-parameter declarations are preserved in variant signatures
//! v11: all serialized source line numbers use signed 32-bit values
//! v12: whole-body and sectioned Zstandard metadata compression are supported
//! v13: lazy debugger IR is stored in a separate section referenced by SLOT_MAPS ranges
//! v14: init-function descriptors can target namespace global variables
//! v15: constants with a pending init function also record the value the producing parse computed, so a
//!      `qcc -c -L` parse resolving against `.qo` declaration shells can evaluate a constant initializer that
//!      reads them (see ConstantEntry::setAOTParseShellValue())
//! v16: native function descriptors encode whether their contexts contain closures, allowing closure-free
//!      ordinary function contexts to be reconstructed safely on first execution
//! v17: serialized LValuePath instructions record the full assignment mode rather than a weak flag, so an
//!      opaque assignment ('@=') is no longer written as a weak one.  The byte is the one the flag used and
//!      Normal/Weak are still 0/1, so a v9-v16 file reads back unchanged; the version is what tells an
//!      artifact produced before this fix -- which silently stores '@=' as ':=' -- from one produced after
//! v18: serialized numbers record the precision they were computed at beside their digits.  A number was
//!      written as digits alone and rebuilt with QoreNumberNode(const char*), which derives a precision from
//!      the string LENGTH (strlen * 5) -- so a folded constant came back as a different number from the one
//!      the runtime computes and the two compared unequal (issue #5461).  A v9-v17 file carries no precision
//!      and is read exactly as before.
//! v19: local slot records identify the variable they bind to instead of leaving it to be matched by name and
//!      type at load time.  An AOT context local slot of a Program top-level local carries
//!      QORE_AOT_LOCAL_SLOT_TOP_LEVEL and its index in the top-level local list, and every IR local slot record
//!      (handler, closure and debug IR) carries an AOTIRLocalBinding kind and index naming the variable of the
//!      enclosing AOT context it binds to.  A function-local that shadowed a top-level local with the same name
//!      and type was bound to the top-level variable (and a handler's or closure's reference to an outer
//!      variable to a same-named local of the function).  A v9-v18 file carries no binding and is resolved by
//!      name and type as before.
//! v20: a serialized background instruction can be of the helper kind (issue #5482): the record carries whether
//!      the helper runs with the object of the starting code, the helper's parameters and the helper's IR, whose
//!      locals bind to the variables of the enclosing context.  A v9-v19 file has no such instruction.  The
//!      on_block_exit handlers of a compiled function are native functions of the function, so a function record has
//!      no statement slots (num_stmts is 0, and no handler IR follows its LValuePath entries); a record of an older
//!      version with statement slots is refused.  An lvalue path can have Cast steps (LVPathStepKind::Cast, for a
//!      cast<T>(lvalue)): in a function record the step's slot_id is the expression slot of its cast operator, and
//!      in serialized IR the cast operator follows the step as an expression.
//! v21: a function record has no location table before its statement location table.  AOT code holds its source
//!      locations as constants in its image and stores their addresses as the runtime location, so nothing read
//!      the table; a v9-v20 record's table is skipped.  The PC-to-location maps that AOT artifacts carried in a
//!      trailer and in a `qore_aot_pcloc` section are no longer written or read either.
//! v22: a class record has a class-flags byte after its base classes; bit 0 (QORE_AOT_CLASS_FLAG_PUBLIC_MEMDECL)
//!      records a public member declaration in the class or a class it inherits, whatever the declaration holds
//!      (members, static variables, constants or nothing), so that the class refuses undeclared members as it does
//!      when parsed.  A v9-v21 record has no such byte: the class gets the flag only from its public members, as
//!      before.
//! v23: a serialized IR function has, after its local slot table, the number of its handler-own local slots and
//!      their slot ids (u32 each): the locals that an on_block_exit handler declares itself (closure-bound ones;
//!      since #6002 all of them), which the lowering does not mark pre-instantiated in the handler (zero for a
//!      function that is not a handler).  A handler
//!      read from serialized IR marks its other parent slots pre-instantiated, as its lowering does.  A v9-v22 IR
//!      function has no such list; its handler-own locals are derived from its IR (an approximation: see
//!      QoreIRFunction::deriveHandlerOwnClosureLocalsFromIR()).
//! v24: a string value that is not in UTF-8 is serialized with its encoding (QoreAOTValueTag::VT_STRING_ENC), and a
//!      string constant in an expression that is not in UTF-8 or that has a null byte is a CONST_VALUE and not a
//!      CONST_STRING, whose text ends at the first null byte and which is rebuilt in the default encoding.
//! v25: the variant flags byte of a FUNCTIONS record has QORE_AOT_VARIANT_FLAG_PUBLIC for a variant that its user
//!      module exports (a function can have public and private variants); an older function record has only the
//!      function's public flag, which applies to all of its variants.
//! v26: source locations (#5745): an inline expression of a call (a function, method, static method, self method,
//!      constructor or call reference call) that has a source location is preceded by AOTExprKind::SOURCE_LOCATION
//!      and its location (qore_aot_write_source_location()), which the call node that is read gets, so that the
//!      frame of the call and its exceptions have the lines of the call; a class member record ends with the
//!      location of its declaration; a call form of a default argument (has_default 2, 4 or 6) ends with the
//!      location of the call; a closure record (CLOSURE_CREATE) has the location of the closure's block after its
//!      native body key (#5816).  The locations are kept out of the aggregate digests
//!      (QoreAOTBinaryWriter::omit_source_locations).  A DebugStatement or DebugBlock instruction of the debug IR has
//!      the nesting of its statement (QoreIRDebugStatementInstruction::nest_depth and nest_flags: u16 + u8), and the
//!      debug IR marks the end of each statement (QORE_IR_DEBUG_NEST_END), so that the debugger's exception events
//!      of the statements that contain the one that raised an exception are those of the AST interpreter (#5816).
//! v27: a ListIndexSlice step of an lvalue path (in a function record and in serialized IR) has, after its operand ids,
//!      one byte per selector: 1 if the selector is a range (LVPathStep::slice_ranges).  A v9-v24 step has no such
//!      bytes; each of its selectors is taken as a range, which selects every index of a list value, as before.
//! v28: an IteratorNext record of serialized IR has a u16 count and that many u32 value ids after its targets: the
//!      values that the instruction releases after the previous element (QoreIRIteratorNextInstruction::
//!      release_values).  A v9-v27 record has none.
//! v29: the flags of a local slot record of a function record mark the parameters and local variables of the function
//!      whose values its native code keeps in native storage (QORE_AOT_LOCAL_SLOT_NATIVE_STORAGE and
//!      QORE_AOT_LOCAL_SLOT_NATIVE_WRITES), which get_local_vars() and set_local_var_value() refuse (issue #5890).  A
//!      v9-v28 record has no such flags: every parameter and local variable of the function that is neither
//!      closure-bound nor a reference is taken to have both.
//! v30: a ScopeEnter instruction ends with the locals of its block that an exception leaving the scope releases
//!      (QoreIRScopeEnterInstruction::locals: u32 count + N x (name stringref + slot u32)), so that the debug IR
//!      releases them before the debugger's exception events of the statements that contain the block (#5867).
//! v31: a DebugBlock instruction of the debug IR ends with the locals of its block (QoreIRDebugStatementInstruction::
//!      block_locals: u32 count + N x (name stringref + slot u32)), so that an exception that leaves a block without
//!      an exception path of its own releases them before the debugger's exception event of the statement that
//!      contains the block (#5921).
//! v32: the pending flag byte of a namespace or class constant (QORE_AOT_FEAT_CONST_PENDING) has the bit
//!      QORE_AOT_CONST_FLAG_EXPLICIT_TYPE (0x02) if the constant has an explicit declared type
//!      (ConstantEntry::explicit_type); the pending flag is bit 0x01.  The value of a constant that its init function
//!      computes is retyped to the declared type only when the constant has one, as with the AST interpreter
//!      (#5925); a v9-v31 constant is taken to have one, as before.
//! v33: a user variant's signature flags have bit 4 (0x0010) when the variant declares functional domains in Qore
//!      source (\c [dom=...]); the declared QDOM_* bits follow the variant's parse options as an i64.  A v9-v32
//!      variant declares none (#5803).
//! v34: the string of a LOCAL_VARREF expression in the default argument of a parameter is "top:<index>:<name>" for a
//!      local variable of the top level of the Program (a %modern script's `K k();` at the top level), where <index>
//!      is the index in the Program's top-level local list and <name> the name of the variable; every other
//!      LOCAL_VARREF string is the decimal index of a local slot.  A reader that does not know it reads the string as
//!      the slot 0 (#5868).
//!      An expression that is a find expression is written natively (AOTExprKind::FIND, with its node form EN_FIND),
//!      so that a find expression can be nested in the expressions of another one (#5974); the earlier formats have no
//!      such expression, and a reader of them refuses the kind.
//!      An init function descriptor can have the target type MODULE_DEL (7): the compiled body of the module's \c del
//!      closure, which is loaded with the module but run when the module is unloaded (#6015), or, for a local source
//!      module that a compiled script embeds, when the script's Program is cleared; a reader of the earlier
//!      formats refuses the type, and a module has none without a \c del closure.
//! v35: a call through a call reference or closure with named arguments is written natively with the names of its
//!      arguments (AOTExprKind::CALLREF_CALL_NAMED, 128: the CALLREF_CALL layout followed by a name string ref per
//!      argument; its node form EN_CALLREF_CALL_NAMED, 27), so that the names are bound when the call is made (M4
//!      phase 3); the earlier formats have no such expression, and a reader of them refuses the kind.
//! v36: the name of a capture of a closure that is the default argument of a function, and whose variable is a
//!      top-level local of the Program, is "top:<index>:<name>" (the index in the Program's top-level local list), as
//!      the reference of a default argument expression to one is (v34); the reader binds the capture to that variable
//!      and reads the closure again when the Program has its top-level locals.  An earlier reader takes the text as
//!      the name of a variable that does not exist (#5998).
//! v37: a recorded `%module-cmd` directive (MODULE_COMMANDS section) has the restricting parse options that were in
//!      force at the directive after its command (two u64: the low and the high 64 bits), so that the command is
//!      replayed with the restrictions that the interpreted program had when it issued it (QoreModuleCommandContext).
//!      A v9-v36 directive has none: its command is replayed with the parse options that the program is declared
//!      with, which are a superset.
//! v38: the flags of an AOTExprKind::DOT_EVAL_TARGET slot have the bit QORE_AOT_DOT_EVAL_TARGET_NAME_DISPATCH (0x02)
//!      for a call dispatched by name, whose slot records the class, method and variant resolved at parse time for the
//!      check of the call's target; and the method-ref payload of a self call to an abstract method is
//!      QORE_AOT_ABSTRACT_SELF_CALL_MARKER (#5824).  A v9-v37 image has neither.
//! v39 (batch S; one format version for the format changes of the batch, one line each):
//!      - a return statement of a handler compiled as a function of its own (an out-of-line on_exit, on_success or
//!        on_error handler) is followed by a HandlerReturn instruction (QoreIROpcode::HandlerReturn, 438), with the
//!        value of the return as its operand, or none for a return without a value, which hands the value to the
//!        function that the handler runs for; native code calls qore_rt_handler_return(), and
//!        qore_rt_exec_on_block_exit_hold() takes the values of the interrupted return that the first hand-over
//!        releases (two more arguments).  A handler of an earlier format returned its value, which the runtime no
//!        longer reads; the AOT runtime identity changes with the runtime entry, so a module compiled for an earlier
//!        format is refused and must be rebuilt (#6074).
//! v40 (batch T; one format version for the format changes of the batch, one line each):
//!      - the hashdecl path of HASHDECL_NEW/CAST_HASHDECL expressions, slots and member defaults is written as the
//!        serializable type path when the hashdecl has type parameters (qore#6173, qore#6241)
//! v41 (batch V; one format version for the format changes of the batch, one line each):
//!      - the IR of an OnBlockExit instruction whose handler function an earlier one of the same function or of its
//!        handlers has is written as handler flag 2 and the u32 index of that function (QoreAOTSharedHandlerTable),
//!        and the slot map entry of a function has a u32 count of its LValuePath instructions (qore#6087, qore#6127)
//!      - an expression that is a unary plus (AOTExprKind::UNARY_PLUS, 129: the operand), a binary not (~, BIT_NOT,
//!        130: the operand), a comparison (<=>, LOG_CMP, 131: the left and the right operand), a list assignment
//!        (LIST_ASSIGN, 132: the lvalue list as a LIST_LITERAL and the value) or a backquote (BACKQUOTE, 133: the
//!        command as a string ref) is written natively, so that a default argument with one that is not folded at
//!        parse time can be written (qore#6229, qore#6302); the earlier formats have no such expressions, and a reader
//!        of them refuses the kinds
//!      - an optional TIME_ZONE section (34) records the time zone that the code sets with %set-time-zone and whether
//!        its directive follows the header of a module (qore#6270)
//! v42 (batch AA; one format version for the format changes of the batch, one line each):
//!      - the serialized IR of an LValuePath instruction has a u8 after its ternary operator: 1 if the value of the
//!        operation is used (ref_rv), 0 if not, so that an unused post increment or decrement copies no old value and
//!        an unused remove or delete releases its value in the operation in the IR rebuilt from the image (debug IR,
//!        closure bodies without native code); an earlier image has none, and its instructions use their values, as
//!        before (qore#6328)
//!      - top-level code whose statements have different parse options sets the options of each statement where they
//!        change with a SetCodeParseOptions instruction (QoreIROpcode::SetCodeParseOptions, 439: the options as four
//!        32-bit ConstInt words), whose native code calls qore_rt_set_code_parse_options(); the AOT runtime identity
//!        changes with the runtime entry (qore#6293); in a function it has a fifth operand and calls
//!        qore_rt_set_function_parse_options()
//! v43 (batch AC; one format version for the format changes of the batch, one line each):
//!      - the encoded metadata is followed by the XXH64 checksum (seed 0, u64 little-endian) of all of its bytes,
//!        and the header flags have QORE_AOT_FLAG_METADATA_CHECKSUM; the reader checks it before it reads anything
//!        else, so that metadata corrupted after it was written is refused (qore#6451)
//! v44 (batch AE; one format version for the format changes of the batch, one line each):
//!      - the module metadata record of an AOT module (QORE_AOT_MODULE_INFO_VERSION 3) has the restrictions that its
//!        code gives the modules it requires, each with QMDR_* flags, which the loader applies before the module's
//!        initialization (qore#6406, qore#6386)
//! v45 (batch AF; one format version for the format changes of the batch, one line each):
//!      - the module metadata record of an AOT module (QORE_AOT_MODULE_INFO_VERSION 4) has the functional domains
//!        that the module declares in its header, the dependencies that it requires only after its header and the
//!        functional domains that its own code restricts, with which the module loader removes the declared domains
//!        from the restrictions that those dependencies inherit when the module is loaded as library code (qore#6351)
//!      - the flags byte of the TIME_ZONE section has bit 2 set for a directive that applies only to a load of the
//!        module as library code: one after the header of a module that declares the locale control domain, which
//!        the module's own restriction disallowed when it was compiled (qore#6352)
//! v46: the DebugStatement, DebugBlock and ScopeExit records of the debug IR end with the paths of a debugger's
//!      flow requests (a u8 mask: bit 0 break, bit 1 continue, bit 2 return, then the u16 block index of each path in
//!      that order), and the flags of a block record have the bit 0x10 for a block of such a path (#6200, #6201).  A
//!      v9-v45 image has none: a request at a step event of its code returns from the function.
//! v47 (batch AK; one format version for the format changes of the batch, one line each):
//!      - each serialized IR instruction ends with its runtime location (QoreIRInstruction::stmt_loc), the location of
//!        the innermost statement whose code it is: a u8 (QoreAOTStmtLocTag): 0 none, 1 the one of the instruction
//!        written before it in its function, 2 an earlier entry of the function's statement location table (a u32
//!        index), 3 a new entry (start line, end line and file, as the instruction's own location), so that the IR
//!        rebuilt from the image (debug IR, closure bodies without native code, handler and background helper IR)
//!        locates an exception at the statement, as all other code does; a v9-v46 image has none, and its IR takes
//!        the location of each instruction (qore#6646)
//! v48 (batch AL; the reader refuses v47 and older images):
//!      - the block cleanups of a return statement that run handlers out of line past the inline cap have a ScopeExit
//!        with flag bit 2 (hand_over_return), whose handlers hand the values of their returns to the frame's
//!        handed-over return, and the return takes it with TakeHandedOverReturn (QoreIROpcode 441), or a return in a
//!        handler that replaces it releases it with ReleaseHandedOverReturn (442); native code calls
//!        qore_rt_exec_on_block_exit_return_hold(), qore_rt_take_handed_over_return() and
//!        qore_rt_release_handed_over_return(); a ScopeExit outside return cleanups can produce a boolean that
//!        branches to the handed-over return if a handler returned (#6137, #6552)
//!      - ReleaseHandedOverReturn (442) can have one operand, the result of a ScopeExit past the inline cap, which it
//!        only clears; the ScopeExit with flag bit 2 can have a result: whether its handlers handed a value over (#6552)
//!      - debug IR can encode ReleasePlainLocalRead (opcode 443, Base group, one operand) to release a functional
//!        operator's source after a plain local read (#5959); the maximum opcode in the AOT header is 443
//!      - IR functions have their catch-exit depths and catch-cleanup results after their blocks, as (u16 block, u16
//!        instruction, u32 value) entries, so that a module's debug IR closes its catch blocks as the IR it was made
//!        from (qore#6733)
//!      - the method name of an object method reference (OBJ_METHOD_REF_EXPR and EN_OBJ_METH_REF expressions, and the
//!        name that native code passes to qore_rt_create_object_method_ref_aot()) is
//!        "\x02<declared class reference>\x01<method class reference>\x01<method name>" for a normal method of a
//!        parent class that the compiler resolved for the receiver's declared class (qore_aot_object_method_ref_name(),
//!        qore#6680); an earlier reader would take it for the name of a method that does not exist
//! v49 (batch AM; the reader refuses v48 and older images, also those that a qcc executable embeds):
//!      - the class string of a NEW_OBJECT expression (also the base class constructor calls that a SCOPED_NEW_OBJECT
//!        record gives) of a call with named arguments starts with the named-call prefix that gives the binding of
//!        its arguments (qore_aot_named_call_arg_prefix()) and ends with a line feed and the key of the constructor
//!        variant that the call selected by parameter name (its parameter types and ellipsis), so that the arguments
//!        keep their source evaluation order and bind to the selected overload (qore_aot_inline_constructor_ref(),
//!        qore#6699); a v48 reader would take the string for a class name or bind the arguments by position
//!      - static method call references in compiled code, also one through an object, record the class that declares
//!        the method (name + LF + declaring-class ref when it differs from the written class; qore#6679)
//!      - no format change, but the code and the IR that a v48 compiler wrote differ (an image must be rebuilt):
//!        the accumulator of a fold is released once the fold's value has a reference of its own (qore#6442); the
//!        exception targets of the handlers that a ScopeExit runs after it has closed its scope and of the end of a try
//!        statement (qore#6658); the location of an exception raised by a summary that replaces a call in native code
//!        (qore#6673)
//! v50 (batch AN; the reader refuses v49 and older images, also those that a qcc executable embeds):
//!      - each serialized IR instruction ends, after its runtime location, with its temp scope id and the id of the
//!        innermost temp scope that an exception at it unwinds (two varu32: QoreIRInstruction::temp_scope_id and
//!        unwind_inner_temp_scope_id), so that the IR rebuilt from an image (debug IR, closure bodies without native
//!        code, handler and background helper IR) drains the temp scopes on the paths of exceptions as the IR that the
//!        compiler lowered, and the IR verification follows them; a v49 image has none, and its temp scope ids are all
//!        0 (qore#6742)
//!      - no format change, but the code and the IR that a v49 compiler wrote differ (an image must be rebuilt): an
//!        indexed map no longer releases an element after its read becomes borrowed (qore#5959); the cleanups of a
//!        return past the handler cap keep the return's value when one of them raises (qore#6762, qore#6763); a closure
//!        that an outlined helper creates finds the coordinator's locals that it captures, and an outlined helper's
//!        calls of a bound private:internal method and the locals that it can write (qore#6653, qore#6654); native
//!        code calls the debugger-aware binder for the direct calls and typed native entries of a frame that a
//!        debugger attached to mid-frame (qore#6601)
//! v51 (batch AO; the reader refuses v50 and older images, also those that a qcc executable embeds):
//!      - each serialized IR function appends a u16 count after its catch tables, followed by (u32 local slot, enclosing
//!        statement location) pairs in strictly increasing slot order; a None location selects the saved caller
//!        statement (qore#6672)
//!      - DOT_EVAL_TARGET (kind 35, inline and slot) and DotEvalMethodDirect / InvokeDotEvalMethodDirect (debug and lazy
//!        IR groups 14/15) encode the parsed instance or static method family and its declaring class independently of
//!        overload selection (qore#6805)
//!      - the flags byte of a body-local record has bit 0x04 (QORE_AOT_BODY_LOCAL_NATIVE_ONLY) for an unshadowed root
//!        declaration that the standard native entry owns; the loader omits the runtime stack value only with a
//!        matching native-written slot; widths, ordinals and the IR are unchanged (qore#5946)
//!      - no format change, but the code that a v50 compiler wrote differs (an image must be rebuilt): string literals
//!        that an earlier compiler folded with the encoding of the source tagged as the default encoding are
//!        materialized as UTF-8 CONST_STRING values, as the source is decoded as UTF-8 (qore#6816, qore#6815)
//! v52 (the AOT-identity batch; the reader refuses v51 and older images, also those that a qcc executable embeds):
//!      - wildcard bounds in type paths record the declaring type parameter owner and index recursively;
//!        older readers cannot safely restore these bounds (qore#7184)
//!      - METHODS records carry the position of each method in the declaration order of the user methods of its map
//!        (instance or static) after the static flag, as a u32; the records keep the order of the method maps, so
//!        the loader builds the maps as the parser did, and restores the declaration order that reflection
//!        enumerates (qore#7169)
//!      - a serialized background instruction of the helper kind (group 62) has an i32 after the helper's self mode:
//!        the callee of its expression as the lowering classified it (QoreIRBackgroundInstruction::helper_callee:
//!        the index of the parameter that holds the callee, QBH_CHECK_IN_THREAD or QBH_CALLEE_UNKNOWN; qore#7087)
//!      - the class flags of a CLASSES record have QORE_AOT_CLASS_DECLARED_BY_PROGRAM (qore#7049)
//!      - the module-info record is version 5 (QORE_AOT_MODULE_INFO_VERSION): it carries the builtin API identity of
//!        the libqore that compiled the module (qore#7183)
//!      - no other format change, but the code that a v51 compiler wrote calls other runtime entry points: a qcc
//!        executable or script object calls qore_aot_run_v4(), qore_aot_script_register_v2() and
//!        qore_aot_script_register_native_v2() and checks the AOT runtime identity, and the earlier entry points refuse
//!        (qore#6898)
//! The shared format version for the changes of the AOT-identity batch (see v52 above).
constexpr uint16_t QORE_AOT_BATCH_AOT_IDENTITY_VERSION = 52;
//! v53 (the second AOT-identity batch; the reader refuses v52 and older images, also those that a qcc executable
//! embeds):
//!      - the catch tables of each serialized IR function (QORE_AOT_CATCH_TABLES_VERSION) end with a third table of the
//!        same form, the exit restorations: the instructions whose implicit context the frame's exit on an exception
//!        restores (QoreIRInstruction::restore_on_exception_exit) with its QoreIRExceptionExitRestore value (1 before
//!        the frame's handlers: the implicit arguments, element and iterator of an operator; 2 after them: the
//!        element of a foreach statement), so that the IR interpreter that runs a module's debug IR restores them as
//!        the IR that it was made from (qore#7379)
//!      - PopImplicitElement (opcode 278, Base group) can have a second operand, the element that a foreach statement
//!        saved before its loop, with which it sets the index of the loop's next element (its first operand) and
//!        leaves the push open (qore#7379)
//!      - ReleaseOwnedTemp (opcode 411) can be in the TypedBase group, with the type object and one operand: in debug
//!        IR, the release of a pending return that a return replaces, which releases the value only if that can run
//!        an object destructor (an object, or a value that owns one), and keeps any other value for a debugger request
//!        that resumes the replaced return (qore#7022)
//!      - no format change, but the class signature hashes of the CLASSES records that a v52 compiler wrote differ (an
//!        image must be rebuilt): the signature of a user class starts with the path of its namespace
//!        (qore_class_private::initializeIntern(), qore#7397), so that classes with the same name and declarations in
//!        different namespaces are different types; the hashes of an earlier image do not have it, and its classes of
//!        the same name and declarations in different namespaces would be one type
//!      - type paths retain the variance of concrete wildcard bounds, including class bounds in local variable
//!        declarations, as they do for bounds containing a type parameter (qore#7152)
//!      - the signature of a user class includes the resolved declared types of its members and static variables and
//!        the return types of its methods, with namespace paths (qore#7457): the hashes of an earlier image have
//!        \c any for the member types that were not resolved yet, and its classes that differ only in such a type
//!        would be one type
//!      - the methods of a user class are in its signature in the order of their names (qore#7458), not in the
//!        iteration order of its method map: the hashes of an earlier image of a class with several method names
//!        depend on the hash map of the compiler's build
//!      - statement-location table entries and the source locations of debug-step instructions carry the start
//!        and exclusive end column (two u16 values, 0xffff for unknown), for source-level stepping (qore#7490)
//!      - native date literals use the checked zone constructor; recompile earlier native code (qore#7496)
//!      - IR can encode CopyCallArg (opcode 444, Base group), which takes an argument's own reference and copies a list
//!        or hash that a weak reference designates, and ReleaseCallArgSource (opcode 445, Base group), which releases
//!        the owned source of CopyCallArg (qore#7426); with a second operand, the source again, CopyCallArg captures
//!        the list that an indexed loop walks (qore#9670)
//!      - IR can encode ReadReferenceThrough (opcode 446, Base group, one operand, a result), which reads the value
//!        of the lvalue that a reference element names for a typed assignment (qore#6662); the maximum opcode in the
//!        AOT header is 446
//!      - an expression that reads through a reference element (QoreReadReferenceOperatorNode) is written natively
//!        (AOTExprKind::READ_REFERENCE, 134: the operand; its node form EN_READ_REFERENCE, 56) (qore#6662); a reader
//!        of an earlier format refuses the kind
//! The shared format version for the changes of the second AOT-identity batch (see v53 above).
constexpr uint16_t QORE_AOT_BATCH_AOT_IDENTITY2_VERSION = 53;
//! v54 (the AOT3 batch; the reader refuses v53 and older images, also those that a qcc executable embeds):
//!      - IR can encode HandlerAbandonReturn (opcode 447, Base group, no result; QoreIROpcode::HandlerAbandonReturn),
//!        only on the paths of a debugger's requests in the debug IR of the body of a handler compiled as a function
//!        of its own: the release of what the handler run has handed over to the function that it runs for when a
//!        break or a continue request abandons the return of the block that it leaves, where the block decides it, as
//!        the AST interpreter's block releases the return (qore#7625); no operand: the function takes the request;
//!        one operand, the request (an integer constant): the run decides; the maximum opcode in the AOT header is 447
//!      - header flag QORE_AOT_FLAG_DEBUGGING (0x0008): the code was compiled with debugging (qcc -g; qore#7676);
//!        readers before v54 ignore it, and qcc refuses to link objects with and without it
//!      - no other format change, but the code that a v53 compiler wrote calls other runtime entry points: images
//!        register call-reference entries from constructor/destructor functions (qore_aot_register_callref_entries_v1()
//!        / qore_aot_unregister_callref_entries_v1(), weak) and call qore_rt_call_ref_*_v1() (qore#5578 A1b)
//!      - no format change of the image, but a change of the native ABI (native code must be recompiled): the
//!        runtime helper qore_rt_coerce_nothing_return_by_type_path_aot(), which the fast entry of code that ends
//!        without a return statement calls to apply its declared return type to the missing value, takes the
//!        location of the code's signature (a constant source location of the image) after the type path, and locates
//!        the error of a type that rejects NOTHING there, as the caller of a standard entry does (qore#7787)
//!      - a closure record (CLOSURE_CREATE) has the location of the closure's signature after the location of its
//!        block (qore_aot_write_closure_locations()): the signature of a closure that is read gets it, as a parsed
//!        closure's signature has it, and the debugger's block of the closure keeps the location of its block
//!        (UserClosureVariant::getAOTBlockLocation()); the signature had the location of the block, and the errors
//!        located at the signature, such as the error of a missing return value, had another line than in AST
//!        (qore#7787)
//! The shared format version for the changes of the AOT3 batch (see v54 above).
constexpr uint16_t QORE_AOT_BATCH_AOT3_VERSION = 54;
//! First format version whose debug IR can have HandlerAbandonReturn (see v54 above, qore#7625).
constexpr uint16_t QORE_AOT_HANDLER_ABANDON_RETURN_VERSION = QORE_AOT_BATCH_AOT3_VERSION;
//! First format version whose native code passes the location of the signature to the missing return value helper
//! of a fast entry (see v54 above, qore#7787)
constexpr uint16_t QORE_AOT_MISSING_RETURN_LOCATION_VERSION = QORE_AOT_BATCH_AOT3_VERSION;
//! First format version whose closure records have the location of the closure's signature (see v54 above, qore#7787)
constexpr uint16_t QORE_AOT_CLOSURE_SIGNATURE_LOCATION_VERSION = QORE_AOT_BATCH_AOT3_VERSION;
//! v55 (the AOT4 batch; the reader refuses v54 and older images, also those that a qcc executable embeds):
//!      - the signature flags of a user variant (a function, constructor, method or static method variant) have the
//!        bit QORE_AOT_SIG_FLAG_DEPRECATED (0x0020) when the variant is declared deprecated: the variant read gets
//!        QCF_DEPRECATED, and a call to it gives the DEPRECATED warning that a call to the variant parsed from source
//!        gives; no record grows (qore#7899)
//!      - call-reference entry records (QoreAOTCallRefEntry) are 48 bytes: a closure's entry (<closure>_direct_fast_cref)
//!        has the number (ncaptures) and names (capture_names) of its captured values after the parameter kinds, and
//!        images register them with qore_aot_register_callref_entries_v2() / qore_aot_unregister_callref_entries_v2()
//!        (weak); qore_aot_register_callref_entries_v1() / _unregister_..._v1(), which v54 images call from their
//!        constructor functions with 40-byte records before the reader can refuse them, are kept as no-ops (qore#5578 A2)
//!      - no other format change, but the code that a v54 compiler wrote calls other runtime entry points:
//!        qore_rt_call_ref_*_v1() also call closures and calls into a module's Program, and call sites keep no per-site
//!        slot (qore#5578 A2)
//!      - SetImplicitArgv (opcode 275, Base group) can have two operands, the values of a fold's implicit argument
//!        list (the accumulator and the element), which it sets in one of the thread's spare lists; its result, the
//!        old arguments, is borrowed by the IR interpreter (no ReleaseOwnedTemp of it follows the PopImplicitArg) and
//!        referenced by native code (its PopImplicitArg releases it); no other format change, but the code that a v55
//!        compiler writes calls qore_rt_push_implicit_args2() for it instead of building the list per element
//!        (qore#5809)
//!      - debugger steps record their matching statement end, and source throw and rethrow records can name
//!        the fallthrough block used when a debugger dismisses the exception (qore#5825, qore#7919)
//!      - the exit restoration table of a serialized IR function (qore_aot_write_ir_catch_tables()) is followed by the
//!        exit releases of its iterators: a u32 count and, sorted by position, (u16 block index, u16 instruction
//!        index, u16 value count, u32 value id for each value) entries, the values that the frame's exit on an
//!        exception releases before the iterator of a fold whose expression has no handler around it (its accumulator
//!        and its element, QoreIRIteratorCreateInstruction::exit_release_values), which the IR interpreter that runs a
//!        module's debug IR releases in the AST interpreter's order (qore#7930); each entry's values are followed by a
//!        u16 count and the u32 value ids of the temporaries of the fold's expression, which the exit releases before
//!        them (QoreIRIteratorCreateInstruction::exit_release_temps, qore#7976), in which a value id 0 separates their
//!        temp scopes; an entry has values or temporaries
//!      - the exit release table of a serialized IR function is followed by its exception cleanup releases: a u32
//!        count and, sorted by position, (u16 block index, u16 instruction index, u32 value 1) entries, the
//!        ReleaseOwnedTemp instructions of the exception cleanup of a functional operator
//!        (QoreIRInstruction::exception_cleanup_release), which the IR interpreter that runs a module's debug IR does
//!        not count as uses of the values that they release, as for the IR that it was made from: a fold over an
//!        iterator then releases its first element when the next accumulator replaces it (qore#7975)
//! The shared format version for the changes of the AOT4 batch (see v55 above).
constexpr uint16_t QORE_AOT_BATCH_AOT4_VERSION = 55;
//! v56 (the AOT5 batch; the reader refuses v55 and older images, also those that a qcc executable embeds):
//!      - a date literal without an explicit time zone (an absolute date whose zone is the ambient one) is written as
//!        value tag VT_AMBIENT_DATE (23) with its civil fields: year (u16), month, day, hour, minute and second (u8
//!        each) and microseconds (u32); the reader resolves them in the time zone that the loading Program has when
//!        the image is loaded, before any %set-time-zone directive of the image is replayed; a date literal with an
//!        explicit offset is written as before (qore#8045)
//!      - the reverse iterator of a foldr (IteratorCreateReverse, opcode 294) is written in the IteratorCreate group
//!        (45, QoreIRIteratorCreateInstruction) instead of the Base group, with a u32 iterable value id of 0 after its
//!        common fields (its iterable is its only operand), so that the exit release table of a serialized IR function
//!        gives its exit releases (the accumulator and the element of a foldr with no handler around it, and the
//!        temporaries of its expression), as for the iterator of a foldl; the reader takes the opcode only in the
//!        IteratorCreate group (qore#8076)
//! The shared format version for the changes of the AOT5 batch (see v56 above).
constexpr uint16_t QORE_AOT_BATCH_AOT5_VERSION = 56;
//! v57 (the AOT6 batch; the reader refuses v56 and older images, also those that a qcc executable embeds):
//!      - the implicit-argument context of a loop that is set once per loop (qore#7917): opcodes 448
//!        (PushImplicitLoopContext, no operands, its result the handle), 449 (SetImplicitLoopElement: handle, element,
//!        index), 450 (ClearImplicitLoopElement: handle) and 451 (PopImplicitLoopContext: handle), written in the Base
//!        group; 448 and 449 may have an entry in the exit restoration table (restored before the handlers); the
//!        native code of an image keeps the context in a frame slot of QORE_IR_IMPLICIT_LOOP_CONTEXT_SIZE (24) bytes,
//!        which the runtime's QoreImplicitLoopContext must fit
//!      - the pin of the code that a call to a member holding code calls, read before the arguments of the call
//!        (qore#8409, qore#8419): opcodes 452 (PinCallTarget: the callee of a call through a call reference, its result
//!        the value to call) and 453 (PinMemberCallTarget: the receiver and the method name of a direct call, its
//!        result the code of the member or NOTHING), written in the Base and Expr groups as the unary and binary
//!        operations are
//!        (an AOT5 reader, v56, refuses a v57 image by its version and by its max opcode ID)
//!      - bit 7 (0x0080, QORE_AOT_CLASS_DEPRECATED) of the 16-bit class flags of a CLASSES record: the class is
//!        declared deprecated, and the reader sets its deprecated flag, so that a reference to it in code parsed
//!        against the image gives the same DEPRECATED warning as with the source; the record's layout is unchanged:
//!        the CLASSES reader ignores flag bits that it does not know, but no reader sees the bit with another
//!        meaning, as a v56 reader refuses a v57 image by its version and a v57 reader refuses older images
//!        (qore#8172)
//! The shared format version for the changes of the AOT6 batch (see v57 above).
constexpr uint16_t QORE_AOT_BATCH_AOT6_VERSION = 57;
//! v58 (the AOT7 batch; the reader refuses v57 and older images, also those that a qcc executable embeds):
//!      - bit 5 (0x0020, QORE_AOT_CLOSURE_FLAG_READS_IMPLICIT_ARGS) of the closure flags of a CLOSURE_CREATE record
//!        (in an expression and in a closure expression slot): the closure reads the implicit arguments of its own
//!        call ($1, $$), and the reader marks its variant (UserVariantBase::readsImplicitArgs()), which keeps it off
//!        the fast, inlined, native and direct call paths as the closure parsed from source is (qore#5805,
//!        qore#8613); the record's layout is unchanged, but the readers of the closure flags refuse the bits that
//!        they do not know, so a v57 reader would refuse a closure with the bit; it refuses a v58 image by its
//!        version first
//!      - the header is 68 bytes: a second word of required features, feature_flags2 (QORE_AOT_FEAT2_*), follows
//!        feature_flags at bytes 60-67, as all 64 bits of the first word are used; an image that requires a feature
//!        of either word that the reader does not know is refused; the reader checks the magic and the version before
//!        the size of the rest of the header, so a v57 image is refused by its version (qore#8615,
//!        design/aot-feature-words.md)
//!      - a u8 of timeout flags (QORE_AOT_TIMEOUT_DATE_FLAG, QORE_AOT_DATE_TIMEOUT_FLAG) follows the kind of a PLUS
//!        and a MINUS expression (AOTExprKind) and is the metadata of an EN_PLUS and an EN_MINUS node
//!        (AOTExprNodeKind): the parser found a timeout on one side of the operator and a date on the other, so the
//!        operator adds or subtracts the timeout as milliseconds (issue #3157); the readers refuse the bits that they
//!        do not know (qore#9000)
//!      - each LValuePath slot-identity record and each serialized IR LValuePath instruction carries an
//!        initial_assignment byte after its ref_rv byte: the defining (declaration-initializer) write of a read-only
//!        local (a typed local \c const whose initializer needs runtime construction, e.g. a softlist/list coercion),
//!        which the runtime permits in LocalVar::tryGetLValue() and the IR verifier allows for this one write
//!        (a v57 reader refuses a v58 image by its version) (qore#9952)
//! The shared format version for the changes of the AOT7 batch (see v58 above).
constexpr uint16_t QORE_AOT_BATCH_AOT7_VERSION = 58;
//! v59 (the AOT8 batch; the reader refuses v58 and older images, also those that a qcc executable embeds):
//!      - the class reference of a CAST_CLASS record (AOTExprKind) can have the path of the cast's type before it, for
//!        a type with type parameters in its type arguments: "@cast-type:<type path>\n<class reference>"; the record's
//!        layout is unchanged, but a v58 reader would take the whole text for the reference of a class
//!        (a v58 reader refuses a v59 image by its version first)
//!      - the IR opcode IteratorElementType (454): the element type of the iterator of a streaming list, which a v58
//!        reader does not know (qore#10175)
//! The shared format version for the changes of the AOT8 batch (see v59 above).
constexpr uint16_t QORE_AOT_BATCH_AOT8_VERSION = 59;
//! v60 (the AOT9 batch; the reader refuses v59 and older images, also those that a qcc executable embeds):
//!      - the source kind of an IteratorCreateSource instruction (opcode 430) can be QoreIRIteratorSourceKind::Value,
//!        the source of map or select, for which a buffer is one value; the layout is unchanged, but a v59 reader would
//!        make no iterator for the kind, so that the operator would give no value
//!      - the IsCollectionType instruction (opcode 342) can have a second operand, a constant, which marks a slice, for
//!        which a buffer is a collection (qore_rt_is_collection_slice()); a v59 reader would refuse the operand count
//!        (a v59 reader refuses a v60 image by its version first)
//!      - the CheckCancelEvery instruction (opcode 418) can have the cancellation points 10 to 17
//!        (QoreIRCancelPoint::Map to TakeUntilElement), the checks of the limits of sandboxed code between the elements
//!        of map, select, foldl, foldr and of a streaming operator that another operator consumes, and the native code
//!        of an image calls qore_rt_check_element_limits() for them; the record's layout is unchanged; a v59
//!        reader would take the points for unknown ones, and refuses a v60 image by its version first (qore#10192)
//!      - bit 0x04 of the flag byte of a constant (QORE_AOT_CONST_FLAG_UNTYPED_INIT) records that its
//!        untyped initializer must produce a value even when evaluated again at startup (qore#10189)
//! The shared format version for the changes of the AOT9 batch (see v60 above).
constexpr uint16_t QORE_AOT_BATCH_AOT9_VERSION = 60;
//! v61 stores class hashes made from the declarations of constants.  The same source in an earlier image
//! can have another hash depending on which initializer was resolved first (qore#10212).
constexpr uint16_t QORE_AOT_CLASS_CONSTANT_SIGNATURE_VERSION = 61;
//! v62 (the checks of declared types in compiled code; the reader refuses v61 and older images, also those that a qcc
//! executable embeds):
//!      - the ListSetScannedType instruction (opcode 416) can have up to 3 operands (up to 2 before): the third, a
//!        constant, has the QoreIRListSourceFlag flags of the source, for which native code calls
//!        qore_rt_list_set_scanned_type_from_source_flags()
//!      - the MapHashKeyValue instruction (opcode 215) can have a second operand: an empty list with the declared type
//!        of the values, for which native code calls qore_rt_map_hash_key_value_checked()
//!      - native code calls qore_rt_check_typed_foreach_element(), which checks each element of a typed foreach loop,
//!        in place of qore_rt_raise_typed_foreach_nothing(), which the runtime no longer has
//!        (a v61 reader refuses a v62 image by its version first)
constexpr uint16_t QORE_AOT_DECLARED_TYPE_CHECKS_VERSION = 62;
//! v63 (the reader refuses v62 and older images, also those that a qcc executable embeds):
//!      - the inline weak share test of native code leaves out the mark of a pinned container in the word that it
//!        reads, and CopyCallArg can have a second operand (see v52 above): earlier native code takes a pinned list or
//!        hash for one that a weak reference designates (qore#9670)
//!      - native code gives qore_rt_hashdecl_member_peek_slot() and its variants a slot that holds the member's value
//!        read from a hash that a weak reference designates, and releases the slot at the end of the statement; the
//!        calls of earlier native code have fewer arguments (qore#9670)
constexpr uint16_t QORE_AOT_WEAK_CONTAINER_READ_VERSION = 63;
//! v64 (the sources of the loops that read a list through the address of its values; the reader refuses v63 and older
//! images, also those that a qcc executable embeds):
//!      - native code calls qore_rt_list_loop_source(), which gives such a loop a copy of a list that a weak reference
//!        designates, and reads the entries of an unchecked list read from the list whose size bounds its loop
//!      - the flags operand of an IteratorCreateSource instruction with QoreIRIteratorSourceKind::Value can have
//!        QoreIRIteratorValueFlag::WeakTargets
//!        (a v63 reader refuses a v64 image by its version first)
constexpr uint16_t QORE_AOT_LOOP_LIST_SOURCE_VERSION = 64;
//! v65 (the parse options of compiled code; the reader refuses v64 and older images, also those that a qcc executable
//! embeds):
//!      - each CLOSURE_CREATE record has the parse options of the closure's own code
//!        (QORE_AOT_CLOSURE_FLAG_PARSE_OPTIONS), and a record without them is refused
//!      - closure records and the signatures of user variants mark code whose parse options change inside its body
//!        (QORE_AOT_CLOSURE_FLAG_PARSE_OPTIONS_VARY, QORE_AOT_SIG_FLAG_PARSE_OPTIONS_VARY); in an earlier image a
//!        missing mark says nothing
//!        (a v64 reader refuses a v65 image by its version first)
constexpr uint16_t QORE_AOT_BODY_PARSE_OPTIONS_VERSION = 65;
//! v66 (release of unobservable index receivers, qore#9234):
//!      - adds opcode ReleaseIndexReceiver (455) at the end of QoreIROpcode / aot_opcode_layouts
//!        (a v65 reader refuses a v66 image by its version first; v65 images use only opcodes 0..454, so this change
//!        by itself left QORE_AOT_BINARY_MIN_VERSION at v65)
constexpr uint16_t QORE_AOT_RELEASE_INDEX_RECEIVER_VERSION = 66;
//! v67 (comparisons in the form of a reference's target type; allocation checks of native code, qore#8958; the inline
//! size and element read of a list; the reader refuses v66 and older images, also those that a qcc executable embeds):
//!      - adds the opcodes EqReferenceInt, EqReferenceFloat, EqReferenceBool, NeReferenceInt, NeReferenceFloat and
//!        NeReferenceBool (456-461) at the end of QoreIROpcode / aot_opcode_layouts
//!      - native code calls helpers that report a failed allocation (qore_rt_make_string_len_v2() and the other
//!        helpers with this suffix), which a libqore of an earlier format does not have
//!      - helpers that keep their name, such as qore_rt_make_list() and qore_rt_create_sized_list_typed(), report a failed
//!        allocation as a Qore exception and return no value, and native code checks for it after the call; the native
//!        code of an earlier image was not made for this
//!      - native code reads the size and the elements of a list itself, at the offsets that the list_length_offset
//!        and list_entry_offset fields of qore_rt_value_layout give; a libqore of an earlier format has no such
//!        fields
//!      - every image has a CONTAINED_MODULES section with the sorted names of the modules that were compiled into
//!        an executable; it is empty if there are none and for the other artifacts.  The executable's compiled code
//!        takes the declarations of these modules from the executable's own Program only.  An image without the section
//!        or with one that cannot be read is refused (qore#10145)
//!      - a reference to a global variable has the variable's path from the root namespace instead of its name, and a
//!        hashdecl with type arguments in an expression has the full paths of its arguments instead of their names, so
//!        that own and builtin declarations with one name stay apart; a function outside of a namespace that is called
//!        with a leading "::" is recorded with it (qore#10145)
//!      - native code makes a weak reference with qore_rt_make_designated_weak_value(), which also gives back the
//!        container that the reference designates; the helpers qore_rt_make_weak_value_from() and
//!        qore_rt_weak_source_container() of earlier images are gone (qore#9670)
//!      - bit 1 of the byte of a serialized LValuePath instruction that tells in bit 0 if its value is used is set for a
//!        compound assignment that holds its operand until the end of the statement
//!        (QoreIRLValuePathInstruction::operand_held, qore#10035); it is clear in earlier images
//!        (a v66 reader refuses a v67 image by its version first)
constexpr uint16_t QORE_AOT_REFERENCE_COMPARISONS_VERSION = 67;
//! First format version whose images name the modules that were compiled into an executable (see v67 above, qore#10145)
constexpr uint16_t QORE_AOT_CONTAINED_MODULES_VERSION = QORE_AOT_REFERENCE_COMPARISONS_VERSION;
//! First format version whose native code reads the size and the elements of a list itself (see v67 above)
constexpr uint16_t QORE_AOT_LIST_LENGTH_OFFSET_VERSION = QORE_AOT_REFERENCE_COMPARISONS_VERSION;
//! First format version whose IR and native code check the limits of sandboxed code between the elements of an operator
//! (see v60 above, qore#10192)
constexpr uint16_t QORE_AOT_ELEMENT_LIMITS_VERSION = QORE_AOT_BATCH_AOT9_VERSION;
//! First format version whose header has the second word of required features (see v58 above, qore#8615)
constexpr uint16_t QORE_AOT_FEATURE_WORD2_VERSION = QORE_AOT_BATCH_AOT7_VERSION;
//! First format version with the civil fields of an ambient date literal (VT_AMBIENT_DATE, see v56 above, qore#8045)
constexpr uint16_t QORE_AOT_AMBIENT_DATE_VERSION = QORE_AOT_BATCH_AOT5_VERSION;
//! First format version whose user variant signatures record that the variant is deprecated (see v55 above,
//! qore#7899)
constexpr uint16_t QORE_AOT_DEPRECATED_VARIANT_VERSION = QORE_AOT_BATCH_AOT4_VERSION;
//! First format version whose serialized IR functions record the values that the frame's exit releases before the
//! iterator of a fold, and the temporaries of the fold's expression released before them (see v55 above, qore#7930,
//! qore#7976)
constexpr uint16_t QORE_AOT_EXIT_RELEASE_VALUES_VERSION = QORE_AOT_BATCH_AOT4_VERSION;
//! First format version whose serialized IR functions record the releases of the exception cleanup of their
//! functional operators (see v55 above, qore#7975)
constexpr uint16_t QORE_AOT_EXCEPTION_CLEANUP_RELEASE_VERSION = QORE_AOT_BATCH_AOT4_VERSION;
//! First format version in which the reverse iterator of a foldr is written in the IteratorCreate group with its exit
//! releases (see v56 above, qore#8076)
constexpr uint16_t QORE_AOT_FOLDR_EXIT_RELEASE_VERSION = QORE_AOT_BATCH_AOT5_VERSION;
//! First format version whose serialized IR functions can have the opcodes of a loop's implicit-argument context
//! (448-451, see v57 above, qore#7917)
constexpr uint16_t QORE_AOT_IMPLICIT_LOOP_CONTEXT_VERSION = QORE_AOT_BATCH_AOT6_VERSION;
//! First format version whose serialized IR functions can have the opcodes that pin the code of a call to a member
//! holding code (452 and 453, see v57 above, qore#8409, qore#8419)
constexpr uint16_t QORE_AOT_PIN_CALL_TARGET_VERSION = QORE_AOT_BATCH_AOT6_VERSION;
//! First format version whose CLOSURE_CREATE records preserve the closure's synchronized gate, deprecated flag,
//! and deprecation message (see v57 above, qore#8236)
constexpr uint16_t QORE_AOT_CLOSURE_FLAGS_VERSION = QORE_AOT_BATCH_AOT6_VERSION;
//! First format version whose CLOSURE_CREATE records mark the closures that read the implicit arguments of their own
//! call (QORE_AOT_CLOSURE_FLAG_READS_IMPLICIT_ARGS, see v58 above, qore#8613)
constexpr uint16_t QORE_AOT_CLOSURE_IMPLICIT_ARGS_VERSION = QORE_AOT_BATCH_AOT7_VERSION;
//! First format version whose PLUS and MINUS expressions and EN_PLUS and EN_MINUS nodes have the timeout flags of
//! their operator (see v58 above, qore#9000)
constexpr uint16_t QORE_AOT_TIMEOUT_FLAGS_VERSION = QORE_AOT_BATCH_AOT7_VERSION;
//! Timeout flag of a PLUS or MINUS expression or an EN_PLUS or EN_MINUS node: the left operand is a timeout and the
//! right one a date (qore#9000)
constexpr uint8_t QORE_AOT_TIMEOUT_DATE_FLAG = 0x01;
//! Timeout flag of a PLUS or MINUS expression or an EN_PLUS or EN_MINUS node: the left operand is a date and the
//! right one a timeout (qore#9000)
constexpr uint8_t QORE_AOT_DATE_TIMEOUT_FLAG = 0x02;
//! The timeout flags that a reader knows; it refuses an expression with another bit (qore#9000)
constexpr uint8_t QORE_AOT_TIMEOUT_FLAGS_KNOWN = QORE_AOT_TIMEOUT_DATE_FLAG | QORE_AOT_DATE_TIMEOUT_FLAG;
//! Returns the timeout flags of a plus or minus operator as an AOT image stores them (qore#9000)
template <typename T>
DLLLOCAL inline uint8_t qore_aot_timeout_flags(const T& op) {
    return (op.hasTimeoutDateVariant() ? QORE_AOT_TIMEOUT_DATE_FLAG : 0)
        | (op.hasDateTimeoutVariant() ? QORE_AOT_DATE_TIMEOUT_FLAG : 0);
}
//! Sets the timeout flags that an AOT image stores on a plus or minus operator that it rebuilds (qore#9000)
template <typename T>
DLLLOCAL inline void qore_aot_set_timeout_flags(T& op, uint8_t flags) {
    op.setTimeoutVariants((flags & QORE_AOT_TIMEOUT_DATE_FLAG) != 0, (flags & QORE_AOT_DATE_TIMEOUT_FLAG) != 0);
}
//! First format version whose CLASSES records record that a class is deprecated (QORE_AOT_CLASS_DEPRECATED, see v57
//! above, qore#8172)
constexpr uint16_t QORE_AOT_DEPRECATED_CLASS_VERSION = QORE_AOT_BATCH_AOT6_VERSION;
//! First format version whose LValuePath slot-identity and serialized IR records carry the initial_assignment byte of
//! the defining write of a read-only local (see v58 above, qore#9952)
constexpr uint16_t QORE_AOT_LVPATH_INITIAL_ASSIGNMENT_VERSION = QORE_AOT_BATCH_AOT7_VERSION;
//! The shared format version for the changes in batch AL (see v48 above).
constexpr uint16_t QORE_AOT_BATCH_AL_VERSION = 48;
//! The shared format version for the changes in batch AM (see v49 above).
constexpr uint16_t QORE_AOT_BATCH_AM_VERSION = 49;
//! The shared format version for the changes in batch AN (see v50 above).
constexpr uint16_t QORE_AOT_BATCH_AN_VERSION = 50;
//! The shared format version for the changes in batch AO (see v51 above).
constexpr uint16_t QORE_AOT_BATCH_AO_VERSION = 51;
//! First format version that resolves owner-qualified type parameters inside wildcard bounds (see v52 above, qore#7184).
constexpr uint16_t QORE_AOT_WILDCARD_BOUND_VERSION = 52;
//! First format version whose METHODS records carry the declaration index of their method (see v52 above, qore#7169).
constexpr uint16_t QORE_AOT_METHOD_DECL_INDEX_VERSION = 52;
//! First format version whose static method call references record the class that declares their method (see v49
//! above, qore#6679): the method name of a STATIC_METHOD_REF or EN_STATIC_METH_REF expression, and the name that
//! native code passes to qore_rt_create_static_method_call_ref_aot(), is followed by a newline and the class
//! reference of the class that declares the method when that is not the class that the reference names
//! (qore_aot_encode_static_method_ref_target())
constexpr uint16_t QORE_AOT_STATIC_METHOD_REF_TARGET_VERSION = 49;
static_assert(QORE_AOT_STATIC_METHOD_REF_TARGET_VERSION == QORE_AOT_BATCH_AM_VERSION,
    "the format changes of batch AM share one format version (v49)");
//! First format version whose serialized background helpers record the callee of their expression (see v52 above,
//! qore#7087)
constexpr uint16_t QORE_AOT_BACKGROUND_HELPER_CALLEE_VERSION = 52;
static_assert(QORE_AOT_WILDCARD_BOUND_VERSION == QORE_AOT_BATCH_AOT_IDENTITY_VERSION
    && QORE_AOT_METHOD_DECL_INDEX_VERSION == QORE_AOT_BATCH_AOT_IDENTITY_VERSION
    && QORE_AOT_BACKGROUND_HELPER_CALLEE_VERSION == QORE_AOT_BATCH_AOT_IDENTITY_VERSION,
    "the format changes of the AOT-identity batch share one format version (v52)");
//! Serialized IR functions record the implicit contexts that the frame's exit on an exception restores (see v53 above,
//! qore#7379)
constexpr uint16_t QORE_AOT_EXIT_RESTORE_VERSION = QORE_AOT_BATCH_AOT_IDENTITY2_VERSION;
//! First format version whose debug IR can have the typed ReleaseOwnedTemp of a replaced pending return (see v53
//! above, qore#7022)
constexpr uint16_t QORE_AOT_TYPED_RELEASE_OWNED_TEMP_VERSION = QORE_AOT_BATCH_AOT_IDENTITY2_VERSION;
//! Old compiled artifacts must be rebuilt (see v53 above): the reader refuses older images, the program image of a qcc
//! executable included (qore_aot_run_v4() reads it before anything else), before it reads any record; the reader of a
//! v53 image always has the temp scopes of its IR (qore#6742), the local unwind locations of its IR functions
//! (qore#6672), the owner-qualified wildcard bounds of its type paths (qore#7184), the declaration index of each
//! METHODS record (qore#7169), the callee of each background helper (qore#7087), the exit restorations of its IR
//! functions (qore#7379), the layout of the typed ReleaseOwnedTemp of its debug IR (qore#7022) and class signature
//! hashes with the namespace path of their class (qore#7397), the declared types of their members, static variables
//! and method return types (qore#7457) and their methods in the order of their names (qore#7458).
//! Old compiled artifacts must be rebuilt (see v54 above): the reader refuses v53 and older images the same way; the
//! debug IR of a v54 image has the release of what a handler compiled as a function of its own handed over on the
//! paths of a debugger's requests that abandon its return (qore#7625), its closure records have the location of the
//! closure's signature, and its native code passes the location of the signature to the missing return value helper
//! of a fast entry (qore#7787).
//! Old compiled artifacts must be rebuilt (see v55 above): the reader refuses v54 and older images the same way; the
//! signature of each deprecated user variant of a v55 image records that it is deprecated (qore#7899), and its IR
//! functions record the exit releases of their iterators (qore#7930).
//! Old compiled artifacts must be rebuilt (see v56 above): the reader refuses v55 and older images the same way; the
//! ambient date literals of a v56 image keep their civil fields and are resolved in the loading Program's zone
//! (qore#8045), and the reverse iterators of its foldr operators have their exit releases (qore#8076)
//! Old compiled artifacts must be rebuilt (see v57 above): the reader refuses v56 and older images the same way; the
//! IR functions of a v57 image can have the opcodes of a loop's implicit-argument context (qore#7917) and the opcodes
//! that pin the code of a call to a member holding code (qore#8409), its CLOSURE_CREATE records preserve the
//! closure's synchronized gate, deprecated flag, and deprecation message (qore#8236), and its CLASSES records mark its
//! deprecated classes (QORE_AOT_CLASS_DEPRECATED, qore#8172)
//! Old compiled artifacts must be rebuilt (see v58 above): the reader refuses v57 and older images the same way; the
//! CLOSURE_CREATE records of a v58 image mark the closures that read the implicit arguments of their own call
//! (QORE_AOT_CLOSURE_FLAG_READS_IMPLICIT_ARGS, qore#8613), its header has the second word of required features
//! (qore#8615), and each LValuePath slot-identity record and serialized IR LValuePath instruction carries the
//! initial_assignment byte of the defining write of a read-only local (qore#9952)
//! Old compiled artifacts must be rebuilt (see v59 above): the reader refuses v58 and older images the same way; the
//! CAST_CLASS records of a v59 image can have the path of the cast's type
//! Rebuild v60 and older images for the new class signatures (v61, qore#10212).  The
//! code of a v59 image can iterate the elements of a buffer that is the source of map or select,
//! and does not check the limits of sandboxed code between the elements of its operators (qore#10192)
//! Old compiled artifacts must be rebuilt (see v62 above): the reader refuses v61 and older images the same way; the
//! ListSetScannedType instructions of a v62 image can have a third operand and its MapHashKeyValue instructions a
//! second one, and its native code checks the elements of a typed foreach loop with another helper
//! Old compiled artifacts must be rebuilt (see v63 above): the reader refuses v62 and older images the same way; the
//! native code of a v62 image calls the helpers of member reads with other arguments (qore#9670)
//! Old compiled artifacts must be rebuilt (see v64 above): the reader refuses v63 and older images
//! the same way; the native code of a v64 image gives the loops that read a list through the address of its values
//! their source with qore_rt_list_loop_source(), and its IteratorCreateSource instructions can have
//! QoreIRIteratorValueFlag::WeakTargets
//! Old compiled artifacts must be rebuilt (see v65 above): the reader refuses v64 and older images the same way; the
//! closure records of a v65 image have the parse options of the closure's code, and its closures and variants are
//! marked when these options change inside them
//! Old compiled artifacts must be rebuilt (see v67 above): the reader refuses v66 and older images the same way; the
//! native code of a v67 image checks for a failed allocation after the calls of helpers that report it as an exception,
//! and makes weak references with another helper, and every v67 image has the CONTAINED_MODULES section
constexpr uint16_t QORE_AOT_BINARY_MIN_VERSION = QORE_AOT_REFERENCE_COMPARISONS_VERSION;
//! Member-flags bit of an instance member of a CLASSES record: the member's initialization expression needs an object
//! (it refers to self, a member or a method of the object, or starts a background expression in its context; see
//! QoreParseObjectUseRecorder, qore#8987)
/** Read only if QORE_AOT_MEMBER_FLAG_INIT_OBJECT_USE_RECORDED is set too.  The record's layout is unchanged and no
    format version is needed: a reader ignores the member-flags bits that it does not know, and a reader that knows
    them takes an image whose writer did not set QORE_AOT_MEMBER_FLAG_INIT_OBJECT_USE_RECORDED as one whose members'
    initialization expressions all need an object
*/
constexpr uint8_t QORE_AOT_MEMBER_FLAG_INIT_NEEDS_OBJECT = 0x02;
//! Member-flags bit of an instance member of a CLASSES record: the writer recorded whether the initialization
//! expression needs an object in QORE_AOT_MEMBER_FLAG_INIT_NEEDS_OBJECT (qore#8987)
constexpr uint8_t QORE_AOT_MEMBER_FLAG_INIT_OBJECT_USE_RECORDED = 0x04;
//! First format version whose function variant flags record each variant's public flag (see v25 above).
constexpr uint16_t QORE_AOT_VARIANT_PUBLIC_VERSION = 25;
//! Variant-flags bit of FUNCTIONS and METHODS records (QORE_AOT_FEAT_METHOD_SYNC): the variant is synchronized
constexpr uint8_t QORE_AOT_VARIANT_FLAG_SYNCHRONIZED = 0x01;
//! Variant-flags bit of FUNCTIONS records (QORE_AOT_VARIANT_PUBLIC_VERSION): the variant is module-public
constexpr uint8_t QORE_AOT_VARIANT_FLAG_PUBLIC = 0x02;
//! Signature-flags bit of a user variant's signature (writeVariantSignature(), see v55 above): the variant is declared
//! deprecated (QCF_DEPRECATED), and a call to it gives a DEPRECATED warning as with its source (qore#7899)
constexpr uint16_t QORE_AOT_SIG_FLAG_DEPRECATED = 0x0020;
//! Signature-flags bit of a user variant's signature (writeVariantSignature()): the variant reads the implicit
//! arguments of its own call ($1, $$) outside any operator that sets them - its body, or for a constructor also its
//! base class constructor arguments - which the parse of its source notes and which keeps it off the fast, inlined,
//! native and direct call paths (UserVariantBase::readsImplicitArgs(), qore#5805); the reader marks the variant, so
//! that the variant read takes the call paths of the variant parsed from source (qore#8601).  It came with format v58,
//! which is not above the format floor (QORE_AOT_BINARY_MIN_VERSION), so every image that a reader accepts has it
//! where the parse of the source sets the mark
constexpr uint16_t QORE_AOT_SIG_FLAG_READS_IMPLICIT_ARGS = 0x0040;
//! Signature-flags bit of a user variant's signature (writeVariantSignature()): the parse options change inside the
//! variant's body (StatementBlock::parse_options_vary), so that the options in the record, which are those of its
//! block, are not the ones of all of its code, and no direct native call is made of it or by it
constexpr uint16_t QORE_AOT_SIG_FLAG_PARSE_OPTIONS_VARY = 0x0080;
//! Closure-flags bits of CLOSURE_CREATE records (QORE_AOT_FEAT_CLOSURE_VARARGS_FLAGS; bits 1, 3, and 4 added in v57,
//! qore#8236; bit 5 added in v58, qore#8613; bits 7 and 8: the options of the closure's own code)
constexpr uint16_t QORE_AOT_CLOSURE_FLAG_USES_EXTRA_ARGS     = 0x0001; //!< variant->hasVarargs() (QCF_USES_EXTRA_ARGS)
constexpr uint16_t QORE_AOT_CLOSURE_FLAG_SYNCHRONIZED        = 0x0002; //!< variant->isSynchronized() (per-closure VRMutex gate)
constexpr uint16_t QORE_AOT_CLOSURE_FLAG_SIG_VARARGS         = 0x0004; //!< sig->hasVarargs() (literal `...` in signature)
constexpr uint16_t QORE_AOT_CLOSURE_FLAG_DEPRECATED          = 0x0008; //!< variant->getFlags() & QCF_DEPRECATED
constexpr uint16_t QORE_AOT_CLOSURE_FLAG_HAS_DEPRECATION_MSG = 0x0010; //!< u32 string ref deprecation message follows
//! the closure reads the implicit arguments of its own call ($1, $$): the reader marks its variant
//! (UserVariantBase::readsImplicitArgs(), see v58 above, qore#8613)
constexpr uint16_t QORE_AOT_CLOSURE_FLAG_READS_IMPLICIT_ARGS = 0x0020;
//! the parse options of the closure's block follow the deprecation message, if any, as two i64 words; the closure runs
//! with them, and not with those of its Program, as the functions of the image do (UserClosureVariant::
//! setAOTParseOptions()); always set: a closure has a block, and a record without the bit is refused; bit 6 is unknown
//! (aot-closure-flags.qtest)
constexpr uint16_t QORE_AOT_CLOSURE_FLAG_PARSE_OPTIONS       = 0x0080;
//! only with QORE_AOT_CLOSURE_FLAG_PARSE_OPTIONS: they change inside the closure, as in
//! QORE_AOT_SIG_FLAG_PARSE_OPTIONS_VARY
constexpr uint16_t QORE_AOT_CLOSURE_FLAG_PARSE_OPTIONS_VARY  = 0x0100;
constexpr uint16_t QORE_AOT_CLOSURE_FLAG_VALID_MASK = QORE_AOT_CLOSURE_FLAG_USES_EXTRA_ARGS
    | QORE_AOT_CLOSURE_FLAG_SYNCHRONIZED
    | QORE_AOT_CLOSURE_FLAG_SIG_VARARGS
    | QORE_AOT_CLOSURE_FLAG_DEPRECATED
    | QORE_AOT_CLOSURE_FLAG_HAS_DEPRECATION_MSG
    | QORE_AOT_CLOSURE_FLAG_READS_IMPLICIT_ARGS
    | QORE_AOT_CLOSURE_FLAG_PARSE_OPTIONS
    | QORE_AOT_CLOSURE_FLAG_PARSE_OPTIONS_VARY;
static_assert(QORE_AOT_CLOSURE_FLAG_USES_EXTRA_ARGS
    && (QORE_AOT_CLOSURE_FLAG_USES_EXTRA_ARGS & (QORE_AOT_CLOSURE_FLAG_USES_EXTRA_ARGS - 1)) == 0
    && QORE_AOT_CLOSURE_FLAG_SYNCHRONIZED
    && (QORE_AOT_CLOSURE_FLAG_SYNCHRONIZED & (QORE_AOT_CLOSURE_FLAG_SYNCHRONIZED - 1)) == 0
    && QORE_AOT_CLOSURE_FLAG_SIG_VARARGS
    && (QORE_AOT_CLOSURE_FLAG_SIG_VARARGS & (QORE_AOT_CLOSURE_FLAG_SIG_VARARGS - 1)) == 0
    && QORE_AOT_CLOSURE_FLAG_DEPRECATED
    && (QORE_AOT_CLOSURE_FLAG_DEPRECATED & (QORE_AOT_CLOSURE_FLAG_DEPRECATED - 1)) == 0
    && QORE_AOT_CLOSURE_FLAG_HAS_DEPRECATION_MSG
    && (QORE_AOT_CLOSURE_FLAG_HAS_DEPRECATION_MSG & (QORE_AOT_CLOSURE_FLAG_HAS_DEPRECATION_MSG - 1)) == 0
    && QORE_AOT_CLOSURE_FLAG_READS_IMPLICIT_ARGS
    && (QORE_AOT_CLOSURE_FLAG_READS_IMPLICIT_ARGS & (QORE_AOT_CLOSURE_FLAG_READS_IMPLICIT_ARGS - 1)) == 0
    && QORE_AOT_CLOSURE_FLAG_PARSE_OPTIONS
    && (QORE_AOT_CLOSURE_FLAG_PARSE_OPTIONS & (QORE_AOT_CLOSURE_FLAG_PARSE_OPTIONS - 1)) == 0
    && QORE_AOT_CLOSURE_FLAG_PARSE_OPTIONS_VARY
    && (QORE_AOT_CLOSURE_FLAG_PARSE_OPTIONS_VARY & (QORE_AOT_CLOSURE_FLAG_PARSE_OPTIONS_VARY - 1)) == 0,
    "closure flag constants must each be a single non-zero bit");
static_assert(static_cast<uint32_t>(QORE_AOT_CLOSURE_FLAG_VALID_MASK)
    == static_cast<uint32_t>(QORE_AOT_CLOSURE_FLAG_USES_EXTRA_ARGS)
        + static_cast<uint32_t>(QORE_AOT_CLOSURE_FLAG_SYNCHRONIZED)
        + static_cast<uint32_t>(QORE_AOT_CLOSURE_FLAG_SIG_VARARGS)
        + static_cast<uint32_t>(QORE_AOT_CLOSURE_FLAG_DEPRECATED)
        + static_cast<uint32_t>(QORE_AOT_CLOSURE_FLAG_HAS_DEPRECATION_MSG)
        + static_cast<uint32_t>(QORE_AOT_CLOSURE_FLAG_READS_IMPLICIT_ARGS)
        + static_cast<uint32_t>(QORE_AOT_CLOSURE_FLAG_PARSE_OPTIONS)
        + static_cast<uint32_t>(QORE_AOT_CLOSURE_FLAG_PARSE_OPTIONS_VARY)
    && static_cast<uint32_t>(QORE_AOT_CLOSURE_FLAG_VALID_MASK) <= 0xFFFFu,
    "closure flag constants must be pairwise distinct and fit in uint16_t");
//! First format version with source locations of calls, members and default arguments (see v26 above).
constexpr uint16_t QORE_AOT_SOURCE_LOCATIONS_VERSION = 26;
//! First format version whose ListIndexSlice steps record which selectors are ranges (see v27 above).
constexpr uint16_t QORE_AOT_SLICE_RANGES_VERSION = 27;
//! First format version whose IteratorNext records have release values (see v28 above).
constexpr uint16_t QORE_AOT_ITERATOR_RELEASES_VERSION = 28;
//! First format version whose local slot records flag the variables kept in native storage (see v29 above).
constexpr uint16_t QORE_AOT_NATIVE_LOCAL_FLAGS_VERSION = 29;
//! First format version whose ScopeEnter instructions record the locals of their block (see v30 above).
constexpr uint16_t QORE_AOT_SCOPE_LOCALS_VERSION = 30;
//! First format version whose DebugBlock instructions record the locals of their block (see v31 above).
constexpr uint16_t QORE_AOT_DEBUG_BLOCK_LOCALS_VERSION = 31;
//! First format version whose constant flag bytes record an explicit declared type (see v32 above).
constexpr uint16_t QORE_AOT_CONST_EXPLICIT_TYPE_VERSION = 32;
//! Bit of the pending flag byte of a constant: the constant has an init expression (QORE_AOT_FEAT_CONST_PENDING)
constexpr uint8_t QORE_AOT_CONST_FLAG_PENDING = 0x01;
//! Bit of the pending flag byte of a constant: the constant has an explicit declared type (see v32 above)
constexpr uint8_t QORE_AOT_CONST_FLAG_EXPLICIT_TYPE = 0x02;
//! First format version that distinguishes untyped initializers from optional ones (qore#10189).
constexpr uint16_t QORE_AOT_CONST_UNTYPED_INIT_VERSION = QORE_AOT_BATCH_AOT9_VERSION;
//! Bit of the pending flag byte: a value is required from the untyped initializer at startup.
constexpr uint8_t QORE_AOT_CONST_FLAG_UNTYPED_INIT = 0x04;
//! First format version whose user variant signatures can carry declared functional domains (see v33 above).
constexpr uint16_t QORE_AOT_DECLARED_DOMAIN_VERSION = 33;
//! First format version whose LOCAL_VARREF expressions of parameter defaults can name a top-level local (see v34 above).
constexpr uint16_t QORE_AOT_TOP_LEVEL_LOCAL_DEFAULT_VERSION = 34;
//! First format version with native find expressions (see v34 above).
constexpr uint16_t QORE_AOT_NATIVE_FIND_VERSION = 34;
//! First format version with named call reference calls (see v35 above).
constexpr uint16_t QORE_AOT_NAMED_CALLREF_VERSION = 35;
//! First format version whose closure captures can name a top-level local by its index (see v36 above).
constexpr uint16_t QORE_AOT_CLOSURE_TOP_LEVEL_CAPTURE_VERSION = 36;
//! First format version whose recorded `%module-cmd` directives have the parse options in force at them (see v37
//! above).
constexpr uint16_t QORE_AOT_MODULE_CMD_OPTIONS_VERSION = 37;
//! First format version whose call targets can be dispatched by name and self calls marked abstract (see v38 above).
constexpr uint16_t QORE_AOT_CALL_TARGET_NAME_DISPATCH_VERSION = 38;
//! First format version whose out-of-line handlers hand their return values over with HandlerReturn (see v39 above).
constexpr uint16_t QORE_AOT_HANDLER_RETURN_VERSION = 39;
//! First format version with shared handler functions and wide LValuePath instruction counts (see v41 above)
/** The IR of an OnBlockExit instruction whose handler function an earlier OnBlockExit instruction of the same function
    or of its handlers has (a handler nested in other handlers, whose function the copies of its statement share) is
    written as the handler flag 2 followed by the u32 index of that function in the order in which the handler
    functions of the function are written (see QoreAOTSharedHandlerTable); flag 1 is followed by the function itself,
    as before.  A reader of an earlier format would read flag 2 as flag 1, so it is the header's format version, which
    such a reader refuses, that keeps it from reading these images (#6087).

    The slot map entry of a function has the u32 count of its LValuePath instructions after the u8 one (its low byte,
    which readers of this format ignore), which a function with more than 255 of them overflowed (#6127).
*/
constexpr uint16_t QORE_AOT_SHARED_HANDLER_VERSION = 41;
//! First format version whose serialized LValuePath instructions record whether their value is used (see v42 above)
constexpr uint16_t QORE_AOT_LVPATH_REF_RV_VERSION = 42;
//! First format version whose top-level code can set the parse options of its statements (see v42 above)
constexpr uint16_t QORE_AOT_CODE_PARSE_OPTIONS_VERSION = 42;
static_assert(QORE_AOT_LVPATH_REF_RV_VERSION == QORE_AOT_CODE_PARSE_OPTIONS_VERSION,
    "the format changes of batch AA share one format version (v42)");
//! First format version whose encoded metadata is followed by its checksum (see v43 above)
/** The checksum is the XXH64 (seed 0) of all the bytes of the encoded metadata (compressed, if it is compressed),
    written as a u64 little-endian after them; the header flags have QORE_AOT_FLAG_METADATA_CHECKSUM.  The reader checks
    it before it reads anything else (QoreAOTBinaryReader::open()), so that metadata corrupted after qcc wrote it is
    refused as a whole: a module whose metadata does not match is not loaded, as a module whose metadata cannot be
    read, and its source module is loaded instead when there is one (qore#6451)
*/
constexpr uint16_t QORE_AOT_METADATA_CHECKSUM_VERSION = 43;
//! The size of the checksum that follows the encoded metadata (see QORE_AOT_METADATA_CHECKSUM_VERSION)
constexpr uint32_t QORE_AOT_METADATA_CHECKSUM_SIZE = 8;
//! First format version whose modules have the module metadata record with dependency restrictions (see v44 above)
/** The record is outside the metadata, and its own version (QORE_AOT_MODULE_INFO_VERSION) gives its readers its
    layout; the format version of the artifacts that carry it changes with it, so that the format that a module
    reports (qcc --dump-info, the aot-format-version of its build information) tells which record it has (qore#6406,
    qore#6386)
*/
constexpr uint16_t QORE_AOT_MODULE_DEPENDENCY_RESTRICTIONS_VERSION = 44;
//! First format version whose modules have the module metadata record with the declared domains (see v45 above)
/** The record is outside the metadata, and its own version (QORE_AOT_MODULE_INFO_VERSION, 4 from this format) gives
    its readers its layout; the format version of the artifacts that carry it changes with it, so that the format that
    a module reports (qcc --dump-info, the aot-format-version of its build information) tells which record it has; a
    record of an earlier version is refused, asking for the module to be rebuilt (qore#6351, qore#6352)
*/
constexpr uint16_t QORE_AOT_MODULE_INFO_DOMAINS_VERSION = 45;
//! First format version whose modules have the module metadata record with the builtin API identity (see v52 above)
/** The record is outside the metadata, and its own version (QORE_AOT_MODULE_INFO_VERSION, 5 from this format) gives
    its readers its layout; the format version of the artifacts that carry it changes with it, so that the format that
    a module reports (qcc --dump-info, the aot-format-version of its build information) tells which record it has; a
    record of an earlier version is refused, asking for the module to be rebuilt (qore#7183)
*/
constexpr uint16_t QORE_AOT_MODULE_INFO_API_IDENTITY_VERSION = 52;
static_assert(QORE_AOT_MODULE_INFO_API_IDENTITY_VERSION == QORE_AOT_BATCH_AOT_IDENTITY_VERSION,
    "the format changes of the AOT-identity batch share one format version (v52)");
//! First format version whose debug IR has the paths of a debugger's flow requests (see v46 above).
constexpr uint16_t QORE_AOT_DEBUG_FLOW_VERSION = 46;
//! The format version of the format changes of batch AK (see v47 above)
/** Each change of the batch adds its line to the v47 history above and, if it needs one, a feature version of its own
    that a static_assert keeps equal to this one
*/
constexpr uint16_t QORE_AOT_BATCH_AK_VERSION = 47;
//! First format version whose serialized IR instructions have their runtime locations (see v47 above)
/** The locations of the statements of an IR function form a table of the function, whose entries are written where
    an instruction first has them; the IR of a handler, a closure or a background helper written in an instruction of
    the function has a table of its own.  The reader gives the instructions with the same entry the same location, so
    that the IR interpreter and native code store the location only where the statement changes, as for IR lowered
    from the code (qore#6646)
*/
constexpr uint16_t QORE_AOT_STATEMENT_LOCATIONS_VERSION = 47;
static_assert(QORE_AOT_STATEMENT_LOCATIONS_VERSION == QORE_AOT_BATCH_AK_VERSION,
    "the format changes of batch AK share one format version (v47)");
//! First format version whose return statements can take the values that handlers run out of line past the inline
//! cap handed over (see v48 above, #6137)
constexpr uint16_t QORE_AOT_HANDED_OVER_RETURN_VERSION = 48;
static_assert(QORE_AOT_HANDED_OVER_RETURN_VERSION == QORE_AOT_BATCH_AL_VERSION,
    "the format changes of batch AL share one format version (v48)");
//! First format version whose IR functions record their catch-exit depths and catch-cleanup results (qore#6733)
/** QoreIRFunction::catch_exit_depths and catch_cleanup_results (#5968, #6079) are written after the blocks of the
    function as (block index, instruction index, value) entries, the index of an instruction being that of the
    written IR (in which a PushTempMarkPair is two instructions); a change of batch AL (see v48 above)
*/
constexpr uint16_t QORE_AOT_CATCH_TABLES_VERSION = 48;
static_assert(QORE_AOT_CATCH_TABLES_VERSION == QORE_AOT_BATCH_AL_VERSION,
    "the format changes of batch AL share one format version (v48)");
//! First format version whose object method references can give the method resolved for the receiver's declared
//! class (see v48 above, qore#6680); a reader of an earlier image reads plain method names.
constexpr uint16_t QORE_AOT_INHERITED_OBJECT_METHOD_REF_VERSION = 48;
static_assert(QORE_AOT_INHERITED_OBJECT_METHOD_REF_VERSION == QORE_AOT_BATCH_AL_VERSION,
    "the format changes of batch AL share one format version (v48)");
//! The current format version: the newest version of the history above, which is the newest feature version above
//! when a reader branches on it (a merge with another format change takes the next version after the newest, here and
//! in the history above)
//! First format version whose inline constructor records give the binding of named arguments and the constructor
//! variant that they selected (see v49 above, qore#6699)
constexpr uint16_t QORE_AOT_INLINE_CONSTRUCTOR_BINDING_VERSION = 49;
static_assert(QORE_AOT_INLINE_CONSTRUCTOR_BINDING_VERSION == QORE_AOT_BATCH_AM_VERSION,
    "the format changes of batch AM share one format version (v49)");
//! The format version from which the IR of an image carries the temp scopes of its instructions (qore#6742)
/** QoreIRInstruction::temp_scope_id and QoreIRInstruction::unwind_inner_temp_scope_id are written after the runtime
    location of each instruction, so that the IR interpreter drains the temp scopes of IR read from an image on the
    paths of exceptions as it does those of IR that it lowered, and the verification of the IR follows them.  Part of
    the format bump of batch AN (see v50 above).
*/
constexpr uint16_t QORE_AOT_TEMP_SCOPES_VERSION = 50;
static_assert(QORE_AOT_TEMP_SCOPES_VERSION == QORE_AOT_BATCH_AN_VERSION,
    "the format changes of batch AN share one format version (v50)");
//! Serialized IR functions end with a map of local slots to their enclosing statement at destruction (#6672).
constexpr uint16_t QORE_AOT_LOCAL_UNWIND_LOCATIONS_VERSION = 51;
static_assert(QORE_AOT_LOCAL_UNWIND_LOCATIONS_VERSION == QORE_AOT_BATCH_AO_VERSION,
    "the format changes of batch AO share one format version (v51)");
constexpr uint16_t QORE_AOT_BINARY_VERSION = QORE_AOT_REFERENCE_COMPARISONS_VERSION;
static_assert(QORE_AOT_EXIT_RESTORE_VERSION == QORE_AOT_BATCH_AOT_IDENTITY2_VERSION
    && QORE_AOT_TYPED_RELEASE_OWNED_TEMP_VERSION == QORE_AOT_BATCH_AOT_IDENTITY2_VERSION,
    "the format changes of the second AOT-identity batch share one format version (v53)");
static_assert(QORE_AOT_HANDLER_ABANDON_RETURN_VERSION == QORE_AOT_BATCH_AOT3_VERSION
    && QORE_AOT_MISSING_RETURN_LOCATION_VERSION == QORE_AOT_BATCH_AOT3_VERSION
    && QORE_AOT_CLOSURE_SIGNATURE_LOCATION_VERSION == QORE_AOT_BATCH_AOT3_VERSION,
    "the format changes of the AOT3 batch share one format version (v54)");
static_assert(QORE_AOT_DEPRECATED_VARIANT_VERSION == QORE_AOT_BATCH_AOT4_VERSION
    && QORE_AOT_EXIT_RELEASE_VALUES_VERSION == QORE_AOT_BATCH_AOT4_VERSION,
    "the format changes of the AOT4 batch share one format version (v55)");
static_assert(QORE_AOT_AMBIENT_DATE_VERSION == QORE_AOT_BATCH_AOT5_VERSION
    && QORE_AOT_FOLDR_EXIT_RELEASE_VERSION == QORE_AOT_BATCH_AOT5_VERSION,
    "the format changes of the AOT5 batch share one format version (v56)");
static_assert(QORE_AOT_IMPLICIT_LOOP_CONTEXT_VERSION == QORE_AOT_BATCH_AOT6_VERSION
    && QORE_AOT_PIN_CALL_TARGET_VERSION == QORE_AOT_BATCH_AOT6_VERSION
    && QORE_AOT_CLOSURE_FLAGS_VERSION == QORE_AOT_BATCH_AOT6_VERSION
    && QORE_AOT_DEPRECATED_CLASS_VERSION == QORE_AOT_BATCH_AOT6_VERSION,
    "the format changes of the AOT6 batch share one format version (v57)");
static_assert(QORE_AOT_CLOSURE_IMPLICIT_ARGS_VERSION == QORE_AOT_BATCH_AOT7_VERSION
    && QORE_AOT_TIMEOUT_FLAGS_VERSION == QORE_AOT_BATCH_AOT7_VERSION
    && QORE_AOT_FEATURE_WORD2_VERSION == QORE_AOT_BATCH_AOT7_VERSION
    && QORE_AOT_LVPATH_INITIAL_ASSIGNMENT_VERSION == QORE_AOT_BATCH_AOT7_VERSION,
    "the format changes of the AOT7 batch share one format version (v58)");
static_assert(QORE_AOT_ELEMENT_LIMITS_VERSION == QORE_AOT_BATCH_AOT9_VERSION
    && QORE_AOT_CONST_UNTYPED_INIT_VERSION == QORE_AOT_BATCH_AOT9_VERSION,
    "the format changes of the AOT9 batch share one format version (v60)");
static_assert(QORE_AOT_CLASS_CONSTANT_SIGNATURE_VERSION < QORE_AOT_DECLARED_TYPE_CHECKS_VERSION
    && QORE_AOT_DECLARED_TYPE_CHECKS_VERSION < QORE_AOT_WEAK_CONTAINER_READ_VERSION
    && QORE_AOT_WEAK_CONTAINER_READ_VERSION < QORE_AOT_LOOP_LIST_SOURCE_VERSION
    && QORE_AOT_LOOP_LIST_SOURCE_VERSION < QORE_AOT_BODY_PARSE_OPTIONS_VERSION
    && QORE_AOT_BODY_PARSE_OPTIONS_VERSION < QORE_AOT_RELEASE_INDEX_RECEIVER_VERSION
    && QORE_AOT_RELEASE_INDEX_RECEIVER_VERSION < QORE_AOT_REFERENCE_COMPARISONS_VERSION
    && QORE_AOT_BINARY_MIN_VERSION == QORE_AOT_CONTAINED_MODULES_VERSION
    && QORE_AOT_BINARY_VERSION == QORE_AOT_REFERENCE_COMPARISONS_VERSION,
    "rebuild images whose native code was not made for helpers that report a failed allocation as an exception "
    "(v67), those whose closures have no parse options of their own (v65), those whose loops read a list through "
    "the address of its values without their source (v64), those "
    "whose native code calls the helpers of member reads with their earlier arguments (v63), whose code takes the "
    "declared type of a value as proven (v62), and those whose class hashes depend on constant "
    "initialization order (v61)");

//! The tag of the runtime location of a serialized IR instruction (QORE_AOT_STATEMENT_LOCATIONS_VERSION)
enum class QoreAOTStmtLocTag : uint8_t {
    //! the instruction has no runtime location (code outside the statements of the function)
    None = 0,
    //! the runtime location of the instruction written before it in its function
    Previous = 1,
    //! an entry of the statement location table of the function: its u32 index follows
    Entry = 2,
    //! a new entry of the table, which takes the next index: its start line, end line and file follow
    New = 3,
};
//! First format version whose serialized IR functions record their handler-own local slots (see v23 above).
constexpr uint16_t QORE_AOT_HANDLER_OWN_LOCALS_VERSION = 23;
//! First format version whose class records have a class-flags byte (see v22 above).
constexpr uint16_t QORE_AOT_CLASS_FLAGS_VERSION = 22;
//! Class-flags bit: the class has a public member declaration in its hierarchy (has_public_memdecl)
constexpr uint8_t QORE_AOT_CLASS_FLAG_PUBLIC_MEMDECL = 0x01;
//! The declaring Program is the one serialized in this CLASSES record (16-bit class flags).
constexpr uint16_t QORE_AOT_CLASS_DECLARED_BY_PROGRAM = 0x0040;
//! The class is declared deprecated (16-bit class flags of a CLASSES record; QORE_AOT_DEPRECATED_CLASS_VERSION,
//! qore#8172)
constexpr uint16_t QORE_AOT_CLASS_DEPRECATED = 0x0080;
//! First format version whose function records have no location table (see v21 above).
constexpr uint16_t QORE_AOT_NO_LOCATION_TABLE_VERSION = 21;
//! First format version in which a serialized background instruction can be of the helper kind.
constexpr uint16_t QORE_AOT_BACKGROUND_HELPER_VERSION = 20;
//! First format version identifying the variable each local slot record binds to (see
//! QORE_AOT_LOCAL_SLOT_TOP_LEVEL and AOTIRLocalBinding).
constexpr uint16_t QORE_AOT_LOCAL_BINDING_VERSION = 19;
//! First format version recording a serialized number's precision beside its digits.
constexpr uint16_t QORE_AOT_NUMBER_PRECISION_VERSION = 18;
//! First format version recording a compile-time value beside a pending constant's init-function flag.
constexpr uint16_t QORE_AOT_CONST_PARSE_VALUE_VERSION = 15;
//! First format version storing lazy debugger IR in a separate section.
constexpr uint16_t QORE_AOT_SPLIT_DEBUG_IR_VERSION = 13;
//! First format version encoding context-laziness safety flags in native function descriptors.
constexpr uint16_t QORE_AOT_LAZY_CONTEXT_FLAGS_VERSION = 16;

constexpr uint8_t QORE_AOT_COMPRESSION_NONE = 0;
constexpr uint8_t QORE_AOT_COMPRESSION_ZLIB = 1;
constexpr uint8_t QORE_AOT_COMPRESSION_ZSTD = 2;
constexpr uint8_t QORE_AOT_COMPRESSION_SECTIONED_ZSTD = 3;

//! The maximum size of compressed AOT metadata once decompressed: of the metadata after the header, of a section or
//! of the string pool, and of all metadata together with sectioned compression; the reader refuses more, so the
//! writer must not compress more (qore#6127)
constexpr size_t QORE_AOT_MAX_DECOMPRESSED_METADATA_SIZE = 100 * 1024 * 1024;

//! NEW_OBJECT expression-slot ref2 marker for constructors that must resolve their class at runtime.
constexpr const char* QORE_AOT_DEFERRED_CREATE_OBJECT_SLOT = "deferred-create-object";

//! FUNC_CALL variant reference (expression slot ref2, inline call signature) of a call that the compiler left to
//! another source object (FunctionCallNode::getAOTDeferredSourceFunction()): its function is resolved with
//! qore_aot_resolve_deferred_source_function_entry(), every other with qore_aot_resolve_function_entry_for_slot()
constexpr const char* QORE_AOT_DEFERRED_SOURCE_CALL_SLOT = "deferred-source-call";

//! On-disk header size (68 bytes; 60 before QORE_AOT_FEATURE_WORD2_VERSION)
constexpr uint32_t QORE_AOT_HEADER_SIZE = 68;
//! The size of the start of the header that has the magic and the version, which the reader checks first
constexpr uint32_t QORE_AOT_HEADER_VERSION_PREFIX_SIZE = 6;

//! Binary header flags
constexpr uint16_t QORE_AOT_FLAG_HAS_TOPLEVEL = 0x0001;
constexpr uint16_t QORE_AOT_FLAG_IS_MODULE    = 0x0002;
//! The encoded metadata is followed by its checksum (QORE_AOT_METADATA_CHECKSUM_VERSION)
constexpr uint16_t QORE_AOT_FLAG_METADATA_CHECKSUM = 0x0004;
//! The code was compiled with debugging (qcc -g; qore#7676): its calls check whether a debugger is attached, and the
//! functions whose native code's IR is not one that a debugger can interpret have debug IR of their own
/** Without it, a debugger can miss the entry and exit of its calls, and such functions run their native code under a
    debugger; a debugger that attaches while such code is loaded gets a warning once
    (qore_aot_note_code_without_debugging()).  A flag of the AOT3 format (v54), which readers before it ignore.
*/
constexpr uint16_t QORE_AOT_FLAG_DEBUGGING = 0x0008;

//! Returns the length of the encoded AOT metadata at \a data without its checksum, from its header
/** The data can be longer than the metadata (\a avail): a symbol of an object file, whose size is taken up to the next
    symbol in a format without symbol sizes; compressed metadata is decompressed to find its end.  Used by the reader to
    find the checksum after the metadata in such data, and by the library and qcc to cut a symbol's data to its
    metadata and checksum (qore#6451); exported for qcc

    @param data the data
    @param avail the size of \a data
    @param len receives the length of the encoded metadata without its checksum
    @param cancelled if not null, set to true if the scan was ended by a cancellation of the thread (qore_check_cancel())

    @return true if \a data has the header of encoded AOT metadata that fits in \a avail bytes, with its length set
*/
bool qore_aot_encoded_metadata_length(const uint8_t* data, size_t avail, size_t& len, bool* cancelled = nullptr);

//! Returns the checksum of encoded AOT metadata: the XXH64 (seed 0) of its bytes (QORE_AOT_METADATA_CHECKSUM_VERSION)
DLLLOCAL uint64_t qore_aot_metadata_checksum(const uint8_t* data, size_t size);

//! Seals encoded AOT metadata whose format has a checksum: sets QORE_AOT_FLAG_METADATA_CHECKSUM in its header and
//! appends its checksum (QORE_AOT_METADATA_CHECKSUM_VERSION); metadata of an earlier format is left as it is
DLLLOCAL void qore_aot_seal_metadata(std::vector<uint8_t>& metadata);

//! Removes the checksum of sealed AOT metadata, so that its encoding can be changed (it is sealed again after)
/** @return true if the metadata was sealed
*/
DLLLOCAL bool qore_aot_unseal_metadata(std::vector<uint8_t>& metadata);

//! Feature flags for binary compatibility (64-bit bitmask in header.feature_flags)
constexpr uint64_t QORE_AOT_FEAT_FOREACH_REF    = 1ULL << 0;  //!< RefForeach* opcodes (323-328)
constexpr uint64_t QORE_AOT_FEAT_NATIVE_CAST     = 1ULL << 1;  //!< Cast* opcodes (249-254)
constexpr uint64_t QORE_AOT_FEAT_BLOCK_EXIT      = 1ULL << 2;  //!< OnBlockExit opcode
constexpr uint64_t QORE_AOT_FEAT_DIRECT_INDEX    = 1ULL << 3;  //!< ListGet* opcodes (13-15)
constexpr uint64_t QORE_AOT_FEAT_HASH_KEY_ACCESS = 1ULL << 4;  //!< HashKeyAccess opcodes
constexpr uint64_t QORE_AOT_FEAT_FAST_CALL       = 1ULL << 5;  //!< CallMethodDirect/CallStaticDirect
constexpr uint64_t QORE_AOT_FEAT_COMPLEX_RETURN  = 1ULL << 6;  //!< reserved, set to 0 for now
constexpr uint64_t QORE_AOT_FEAT_HASH_KEY_STORE  = 1ULL << 7;  //!< HashKeyStore opcode (333)
constexpr uint64_t QORE_AOT_FEAT_LIST_INDEX_STORE = 1ULL << 8;  //!< ListIndexStore opcode (335)
constexpr uint64_t QORE_AOT_FEAT_TYPE_TABLE      = 1ULL << 9;  //!< per-blob pre-resolved type-path table (TYPE_TABLE section)
constexpr uint64_t QORE_AOT_FEAT_CONST_PENDING   = 1ULL << 10; //!< per-constant pending-init-func flag in CONSTANTS / CLASSES
constexpr uint64_t QORE_AOT_FEAT_SIG_LINES       = 1ULL << 11; //!< per-variant signature start/end line pair follows the flags u16 in writeVariantSignature
constexpr uint64_t QORE_AOT_FEAT_CONTEXT_IR      = 1ULL << 12; //!< native IR lowering of `context` statement (Context carries name+exp+where+sort; ContextMaxPos/SetPos/Destroy opcodes present)
constexpr uint64_t QORE_AOT_FEAT_LVPATH_SLICE    = 1ULL << 13; //!< LVPathStepKind::HashKeySlice / ListIndexSlice / ListRangeSlice with slice_operand_ids vector (multi-key hash / multi-index/range list remove/delete)
constexpr uint64_t QORE_AOT_FEAT_MODULE_PATH_LISTS = 1ULL << 14; //!< per-Program %prepend-module-path / %append-module-path lists (MODULE_PATH_PREPEND / MODULE_PATH_APPEND sections)
constexpr uint64_t QORE_AOT_FEAT_LVPATH_DELETE_EXPR = 1ULL << 15; //!< Legacy: LValuePath records include an AST delete/remove expression; readers skip it, writers no longer emit it.
constexpr uint64_t QORE_AOT_FEAT_LVPATH_PATTERN = 1ULL << 16; //!< serialized IR LValuePath records include optional regex/transliteration pattern metadata
constexpr uint64_t QORE_AOT_FEAT_FUNC_CALL_VARIANT = 1ULL << 17; //!< FUNC_CALL expression slots include parse-time variant signature metadata
constexpr uint64_t QORE_AOT_FEAT_BACKQUOTE = 1ULL << 18; //!< native IR Backquote opcode
constexpr uint64_t QORE_AOT_FEAT_FIND = 1ULL << 19; //!< native IR Find opcode
constexpr uint64_t QORE_AOT_FEAT_BACKGROUND_IR = 1ULL << 20; //!< native IR background call metadata
constexpr uint64_t QORE_AOT_FEAT_INLINE_CALL_ARGS = 1ULL << 21; //!< inline FUNC_CALL expression payloads include serialized argument expressions
constexpr uint64_t QORE_AOT_FEAT_LIST_SELECTOR_RANGE = 1ULL << 22; //!< ListIndexDynamic expression records include range-selector metadata
constexpr uint64_t QORE_AOT_FEAT_ENTRY_STMT_LINES = 1ULL << 23; //!< per-variant function-entry StatementBlock start/end line pair follows signature lines
constexpr uint64_t QORE_AOT_FEAT_PARSE_REF_TYPE = 1ULL << 24; //!< PARSE_REF records include the parse-time reference type path before the lvalue expression
constexpr uint64_t QORE_AOT_FEAT_STMT_LOC_TABLE = 1ULL << 25; //!< SLOT_MAPS entries may carry source-stripped metadata-only statement locations
constexpr uint64_t QORE_AOT_FEAT_DEBUG_IR = 1ULL << 26; //!< Function metadata carries full IR for source-stripped debugging
constexpr uint64_t QORE_AOT_FEAT_SELF_CALL_ARGS = 1ULL << 27; //!< inline SELF_METHOD_CALL expression payloads include serialized argument expressions
constexpr uint64_t QORE_AOT_FEAT_BODY_LOCAL_SLOT = 1ULL << 28; //!< body-local records include their local slot id for duplicate-name disambiguation
constexpr uint64_t QORE_AOT_FEAT_BCA_LINES = 1ULL << 29; //!< BCA records include source line ranges for parent-constructor argument callstacks
constexpr uint64_t QORE_AOT_FEAT_BCA_NATIVE_ARGS = 1ULL << 30; //!< BCA arg blobs contain native inline AOT expressions, not legacy EXPR_TREE blobs
constexpr uint64_t QORE_AOT_FEAT_CLOSURE_VARARGS_FLAGS = 1ULL << 31; //!< closure records split effective varargs from signature ellipsis
constexpr uint64_t QORE_AOT_FEAT_CONTAINER_TYPEINFO = 1ULL << 32; //!< MakeList/MakeHash records carry parse-time container typeInfo
//! CLASSES records carry parser-produced class signature hashes (with the namespace path of the class from v53, see
//! QORE_AOT_BATCH_AOT_IDENTITY2_VERSION)
constexpr uint64_t QORE_AOT_FEAT_CLASS_HASH = 1ULL << 33;
constexpr uint64_t QORE_AOT_FEAT_METHOD_SYNC = 1ULL << 34; //!< FUNCTIONS/METHODS variant flags preserve synchronized gates
constexpr uint64_t QORE_AOT_FEAT_TYPED_VALUE_CONTAINERS = 1ULL << 35; //!< Serialized list/hash values preserve complex/hashdecl runtime typeInfo
constexpr uint64_t QORE_AOT_FEAT_MODULE_COMMANDS = 1ULL << 36; //!< `%module-cmd` directives replayed from source-stripped AOT metadata
constexpr uint64_t QORE_AOT_FEAT_WIDE_IR_OPERANDS = 1ULL << 37; //!< Serialized debug/handler IR instruction operand counts are u16, not legacy u8
constexpr uint64_t QORE_AOT_FEAT_WIDE_LOC_TABLES = 1ULL << 38; //!< SLOT_MAPS statement-location table counts (and before v21 location table counts) are u32, not legacy u16
constexpr uint64_t QORE_AOT_FEAT_LOCAL_DECL_ORDINAL = 1ULL << 39; //!< local slot records carry body-local ordinal for duplicate-name disambiguation
constexpr uint64_t QORE_AOT_FEAT_CLASS_INJECTION = 1ULL << 40; //!< class records preserve import/injection compatibility metadata
constexpr uint64_t QORE_AOT_FEAT_VARIANT_PARSE_OPTIONS = 1ULL << 41; //!< variant signatures carry original body parse options for source-stripped domain checks
constexpr uint64_t QORE_AOT_FEAT_BCA_NAMED_ARG_MAP = 1ULL << 42; //!< BCA records preserve named-argument source-to-parameter evaluation maps
constexpr uint64_t QORE_AOT_FEAT_NEW_OBJECT_TYPEINFO = 1ULL << 43; //!< NewObject records and slots preserve instantiated object type paths
constexpr uint64_t QORE_AOT_FEAT_CLASS_TYPE_PARAMS = 1ULL << 44; //!< class records preserve source generic type parameter names
constexpr uint64_t QORE_AOT_FEAT_CLASS_PARAM_BASES = 1ULL << 45; //!< class base records preserve parameterized generic parent type paths
constexpr uint64_t QORE_AOT_FEAT_CLASS_RAW_GENERIC = 1ULL << 46; //!< class records preserve source raw generic compatibility flags
constexpr uint64_t QORE_AOT_FEAT_STATIC_CALL_RECEIVER_TYPE = 1ULL << 47; //!< static method calls preserve parameterized receiver typeInfo
constexpr uint64_t QORE_AOT_FEAT_HASHDECL_TYPE_PARAMS = 1ULL << 48; //!< hashdecl records preserve source generic type parameter names
constexpr uint64_t QORE_AOT_FEAT_TYPE_PARAM_DEFAULTS = 1ULL << 49; //!< class/hashdecl type parameter records preserve default type arguments
constexpr uint64_t QORE_AOT_FEAT_HASHDECL_PARAM_PARENTS = 1ULL << 50; //!< hashdecl parent records may preserve parameterized generic parent type paths
constexpr uint64_t QORE_AOT_FEAT_TYPE_PARAM_BOUNDS = 1ULL << 51; //!< class/hashdecl type parameter records preserve bound type arguments
constexpr uint64_t QORE_AOT_FEAT_PLUGIN_DISPATCH = 1ULL << 52; //!< IR debug/AOT records may contain plugin dispatch opcodes
constexpr uint64_t QORE_AOT_FEAT_COMPLEX_BUFFER_INIT_KIND = 1ULL << 53; //!< complex buffer records/slots preserve sized/filled factory kind
constexpr uint64_t QORE_AOT_FEAT_READONLY_LOCALS = 1ULL << 54; //!< signatures and local slot metadata preserve read-only local bindings
constexpr uint64_t QORE_AOT_FEAT_CONST_METHODS = 1ULL << 55; //!< METHODS variant flags preserve const-method receiver contracts
constexpr uint64_t QORE_AOT_FEAT_CALL_CLOSURE_REF_ARGS = 1ULL << 56; //!< Closure-call records preserve caller-cache invalidation metadata
constexpr uint64_t QORE_AOT_FEAT_TYPED_PHI = 1ULL << 57; //!< Serialized Phi records preserve native/QoreValue representation metadata
constexpr uint64_t QORE_AOT_FEAT_CALL_RELOCATIONS = 1ULL << 58; //!< CALL_RELOCATIONS section records safe direct-call link candidates
constexpr uint64_t QORE_AOT_FEAT_HASH_DEREF_TYPEINFO = 1ULL << 59; //!< HASH_DEREF records preserve parse-time result typeInfo
constexpr uint64_t QORE_AOT_FEAT_GLOBAL_SLOT_FLAGS = 1ULL << 60; //!< SLOT_MAPS global records preserve required import flags
constexpr uint64_t QORE_AOT_FEAT_SELF_CALL_SLOT_ARGS = 1ULL << 61; //!< SLOT_MAPS SELF_METHOD_CALL records carry serialized call args (u8 num_args + N×expr), so AST/IR-interpreter fallback evaluation dispatches the self call with its arguments
constexpr uint64_t QORE_AOT_FEAT_DOT_EVAL_PSEUDO_FLAGS = 1ULL << 62; //!< DotEvalMethodDirect records preserve pseudo analysis flags for safe LLVM fast paths
constexpr uint64_t QORE_AOT_FEAT_NATIVE_CLOSURE_BODY = 1ULL << 63; //!< Closure records carry an optional native AOT body key
//! Mask of all currently supported features
constexpr uint64_t QORE_AOT_SUPPORTED_FEATURES   = 0xFFFFFFFFFFFFFFFFULL;

//! Required features of the second feature word (QoreAOTBinaryHeader::feature_flags2, qore#8615)
/** All 64 bits of the first word are used; a new feature that a reader must know to read an image takes the next
    free bit here (see design/aot-feature-words.md for which changes use a feature bit and which a per-record flag).
*/
//! The byte of the operation of an lvalue path has the bits of a length or substitution that is given but can have no
//! value (QoreIRLValuePathInstruction::getTernaryByte(), qore#9944): a reader that does not know them takes another
//! operation; set only on an image with such a record
constexpr uint64_t QORE_AOT_FEAT2_LVPATH_OPERANDS_GIVEN = 1ULL << 0;
//! OnBlockExit records check the stack left and have an exception target
constexpr uint64_t QORE_AOT_FEAT2_EXIT_BLOCK_STACK = 1ULL << 1;
//! Mask of all currently supported features of the second word
constexpr uint64_t QORE_AOT_SUPPORTED_FEATURES2  = QORE_AOT_FEAT2_LVPATH_OPERANDS_GIVEN
    | QORE_AOT_FEAT2_EXIT_BLOCK_STACK;

//! Section type IDs
enum class QoreAOTSectionType : uint16_t {
    STRINGS       = 1,
    NAMESPACES    = 2,
    CLASSES       = 3,
    HASHDECLS     = 4,
    ENUMS         = 5,
    TYPEDEFS      = 6,
    CONSTANTS     = 7,
    GLOBALS       = 8,
    FUNCTIONS     = 9,
    METHODS       = 10,
    SLOT_MAPS     = 11,
    TOPLEVEL      = 12,
    FUNC_SOURCES  = 13,  //!< Embedded source plus the legacy source-fallback function list
    DEPENDENCIES  = 14,  //!< Module dependencies (for strip-source modules)
    REEXPORT_MODULES = 15,  //!< Modules that should be reexported (for strip-source modules)
    PROGRAM_METADATA = 16,  //!< Program-level metadata (exec-class name, etc.)
    INIT_FUNCS       = 17,  //!< Init functions for constants/static vars with lowered init expressions
    TYPE_TABLE       = 18,  //!< Per-blob interned type-path table (bulk-resolved at shell phase)
    MODULE_PATH_PREPEND = 19,  //!< Per-Program %prepend-module-path expanded path list (count u32 + count × StringRef)
    MODULE_PATH_APPEND  = 20,  //!< Per-Program %append-module-path expanded path list (count u32 + count × StringRef)
    BUILD_INFO      = 21,  //!< Producer/build metadata as key-value string pairs
    MODULE_COMMANDS = 22,  //!< `%module-cmd` directives (count u32 + count × module StringRef + command StringRef)
    PLUGIN_TYPE_REGISTRY = 23,  //!< Plugin module/type/operation metadata for referenced plugin imports
    PLUGIN_IMPORTS       = 24,  //!< Required plugin modules and local type/operation ids
    PLUGIN_HELPER_REFS   = 25,  //!< AOT plugin helper slot refs to plugin imports
    SYMBOL_INDEX         = 26,  //!< Optional versioned Qore/native symbol and dependency index
    CALL_RELOCATIONS     = 27,  //!< Optional direct-call slot relocation candidates
    DEBUG_IR             = 28,  //!< Lazy debugger IR payloads referenced by SLOT_MAPS entries
    IMPORT_DEPENDENCIES  = 29,  //!< Direct module dependencies imported into an AOT module Program
    SOURCE_STAT_FINGERPRINT = 30,  //!< Source size and nanosecond mtime; written by earlier qcc versions only
    UNRUN_TOP_LEVEL_CODE = 31,  //!< Optional top-level statements of a script fragment's sources that never run
    FUNCTIONAL_DOMAIN    = 32,  //!< The functional domains the code uses (u64 lo + u64 hi); absent if none
    MODULE_DOMAINS       = 33,  //!< The functional domains a user module declares in its header (u64); absent if none
    TIME_ZONE            = 34,  //!< The time zone set with `%set-time-zone` (StringRef, then u8 flags: 1 if the
                                //!< directive follows the header of a module, 2 if it applies only to a load of the
                                //!< module as library code); absent if none (qore#6270, qore#6352)
    MODULE_VERSIONS      = 35,  //!< Versioned provider requirements. Older files have no constraints (qore#9750).
    CONTAINED_MODULES    = 36,  //!< The names of the modules that were compiled into an executable, sorted (u32 count,
                                //!< then a StringRef for each); always present, empty if there are none
};

//! Symbol kinds written to the optional SYMBOL_INDEX section.
enum class QoreAOTSymbolKind : uint8_t {
    NAMESPACE     = 1,
    CLASS         = 2,
    HASHDECL      = 3,
    ENUM          = 4,
    ENUM_MEMBER   = 5,
    TYPEDEF       = 6,
    CONSTANT      = 7,
    GLOBAL        = 8,
    FUNCTION      = 9,
    METHOD        = 10,
    STATIC_METHOD = 11,
    CONSTRUCTOR   = 12,
    STATIC_VAR    = 13,
    NATIVE        = 14,
};

//! Dependency class for symbol-index imports and advisory native records.
enum class QoreAOTDependencyClass : uint8_t {
    UNKNOWN        = 0,
    SOURCE_TEXT    = 1,
    QORE_API       = 2,
    QORE_VALUE     = 3,
    NATIVE_BODY    = 4,
    MODULE_API     = 5,
    MODULE_RUNTIME = 6,
    DYNAMIC        = 7,
};

//! SYMBOL_INDEX record flag: native symbol is defined by this object.
constexpr uint16_t QORE_AOT_SYMBOL_FLAG_NATIVE_DEFINED = 0x0001;
//! SYMBOL_INDEX record flag: import is advisory/optional and may fall back to runtime lookup.
constexpr uint16_t QORE_AOT_SYMBOL_FLAG_OPTIONAL_IMPORT = 0x0002;

//! Version of the optional SYMBOL_INDEX section wire format.
constexpr uint16_t QORE_AOT_SYMBOL_INDEX_VERSION = 37;

//! Maximum source files in one serialized body-summary provenance set.
constexpr size_t QORE_AOT_WIRE_BODY_DEPENDENCY_MAX_FILES = 100000;

//! Maximum serialized nodes in a bounded pure native-integer expression summary.
constexpr size_t QORE_AOT_WIRE_INT_EXPRESSION_MAX_NODES = 64;

//! Serialized node in a bounded pure native-integer expression summary.
struct QoreAOTIntExpressionNodeRecord {
    uint8_t kind = 0;
    uint8_t lhs = UINT8_MAX;
    uint8_t rhs = UINT8_MAX;
    uint8_t third = UINT8_MAX;
    int8_t param = -1;
    int64_t constant = 0;
    std::string key;
};

//! Maximum serialized nodes in a bounded pure native-float expression summary.
constexpr size_t QORE_AOT_WIRE_FLOAT_EXPRESSION_MAX_NODES = 64;

//! Serialized node in a bounded pure native-float expression summary.
struct QoreAOTFloatExpressionNodeRecord {
    uint8_t kind = 0;
    uint8_t lhs = UINT8_MAX;
    uint8_t rhs = UINT8_MAX;
    int8_t param = -1;
    double constant = 0.0;
    std::string key;
};

//! Serialized node in a bounded typed string expression summary.
constexpr size_t QORE_AOT_WIRE_STRING_EXPRESSION_MAX_NODES = 64;

struct QoreAOTStringExpressionNodeRecord {
    uint8_t kind = 0;
    uint8_t lhs = UINT8_MAX;
    uint8_t rhs = UINT8_MAX;
    uint8_t third = UINT8_MAX;
    int8_t param = -1;
    int64_t int_constant = 0;
    std::string string_constant;
};

struct QoreAOTAggregateReturnValueRecord {
    uint8_t kind = 0;
    int8_t param = -1;
    int64_t int_value = 0;
    double float_value = 0.0;
};

struct QoreAOTAggregateReturnSelectRecord {
    uint8_t value_index = 0;
    int8_t condition_param = -1;
    QoreAOTAggregateReturnValueRecord true_value;
    QoreAOTAggregateReturnValueRecord false_value;
};

constexpr uint32_t QORE_AOT_FAST_ENTRY_PRESENT = 0x0001; //!< Record describes a callable fast entry
constexpr uint32_t QORE_AOT_FAST_ENTRY_CONTEXT_INDEPENDENT = 0x0002; //!< No callee AOT context required
constexpr uint32_t QORE_AOT_FAST_ENTRY_MAY_INVALIDATE = 0x0004; //!< Callee may mutate caller-visible state
constexpr uint32_t QORE_AOT_FAST_ENTRY_NEVER_NOTHING = 0x0008; //!< All normal returns are non-NOTHING
constexpr uint32_t QORE_AOT_FAST_ENTRY_IMPLICIT_SELF = 0x0010; //!< Entry reuses caller self/class context
//! Runtime-local effect metadata is present; without this bit readers fall back
//! to QORE_AOT_FAST_ENTRY_MAY_INVALIDATE.
constexpr uint32_t QORE_AOT_FAST_ENTRY_PRECISE_LOCAL_EFFECTS = 0x0020;
constexpr uint32_t QORE_AOT_FAST_ENTRY_MAY_MODIFY_RUNTIME_LOCALS = 0x0040;
//! Entry is valid only for the serialized generic specialization dispatch key.
constexpr uint32_t QORE_AOT_FAST_ENTRY_GENERIC_SPECIALIZATION = 0x0080;
//! The declared return type rejects NOTHING: a summary whose value can be NOTHING cannot take the place of a call
constexpr uint32_t QORE_AOT_FAST_ENTRY_RETURN_REJECTS_NOTHING = 0x0100;

//! One record in the optional SYMBOL_INDEX section.
struct QoreAOTSymbolIndexRecord {
    QoreAOTSymbolKind kind = QoreAOTSymbolKind::NAMESPACE;
    QoreAOTDependencyClass dependency_class = QoreAOTDependencyClass::UNKNOWN;
    uint16_t flags = 0;
    uint32_t metadata_slot = UINT32_MAX;
    //! Serialization-only declaration location; represented as SYMBOL_INDEX
    //! context and deliberately not part of the per-record wire format.
    int32_t declaration_start_line = -1;
    int32_t declaration_end_line = -1;
    int32_t declaration_entry_start_line = -1;
    int32_t declaration_entry_end_line = -1;
    std::string qore_path;
    std::string source_file;
    std::string visibility;
    std::string signature_hash;
    std::string declaration_hash;
    std::string value_hash;
    std::string body_contract_hash;
    std::string native_symbol;
    std::string abi_kind;
    std::string consumer_source_file;
    std::string provider_source_file;
    uint32_t fast_entry_flags = 0;
    uint32_t fast_entry_num_params = 0;
    uint8_t fast_return_kind = 0;
    std::vector<uint8_t> fast_param_kinds;
    std::vector<uint8_t> fast_param_rejects_nothing;
    std::vector<uint8_t> fast_param_noescape;
    std::vector<uint8_t> fast_param_may_modify;
    uint8_t scalar_leaf_kind = 0;
    uint16_t scalar_leaf_opcode = 0;
    int8_t scalar_leaf_lhs_param = -1;
    int8_t scalar_leaf_rhs_param = -1;
    int64_t scalar_leaf_lhs_int = 0;
    int64_t scalar_leaf_rhs_int = 0;
    double scalar_leaf_lhs_float = 0.0;
    double scalar_leaf_rhs_float = 0.0;
    int64_t scalar_leaf_true_scale = 0;
    int64_t scalar_leaf_true_offset = 0;
    int64_t scalar_leaf_false_scale = 0;
    int64_t scalar_leaf_false_offset = 0;
    std::string object_getter_member;
    std::string object_set_get_member;
    int8_t object_set_get_param = -1;
    std::string object_compound_get_member;
    int8_t object_compound_get_param = -1;
    uint8_t object_compound_get_op = 0;
    uint8_t string_op_kind = 0;
    int8_t string_op_base_param = -1;
    int8_t string_op_arg0_param = -1;
    int8_t string_op_arg1_param = -1;
    uint8_t collection_op_kind = 0;
    int8_t collection_op_base_param = -1;
    int8_t collection_op_index_param = -1;
    bool collection_op_string_index_char = false;
    std::string collection_op_key;
    uint8_t composed_int_source_kind = 0;
    int8_t composed_int_base_param = -1;
    int8_t composed_int_value_param = -1;
    int64_t composed_int_source_scale = 0;
    int64_t composed_int_value_scale = 0;
    int64_t composed_int_offset = 0;
    int8_t global_int_value_param = -1;
    int32_t global_int_slot = -1;
    int64_t global_int_value_scale = 0;
    int64_t global_int_global_scale = 0;
    int64_t global_int_offset = 0;
    std::vector<QoreAOTIntExpressionNodeRecord> int_expression_nodes;
    std::vector<QoreAOTFloatExpressionNodeRecord> float_expression_nodes;
    std::vector<QoreAOTStringExpressionNodeRecord> string_expression_nodes;
    uint8_t aggregate_return_kind = 0;
    std::vector<int8_t> aggregate_return_value_params;
    std::vector<uint8_t> aggregate_return_value_kinds;
    std::vector<int64_t> aggregate_return_value_ints;
    std::vector<double> aggregate_return_value_floats;
    std::vector<std::string> aggregate_return_keys;
    int8_t aggregate_return_shape_condition_param = -1;
    uint8_t aggregate_return_shape_true_size = 0;
    uint8_t aggregate_return_shape_false_size = 0;
    std::vector<QoreAOTAggregateReturnSelectRecord>
        aggregate_return_value_selects;
    int8_t boxed_return_param = -1;
    std::string fast_specialization_key;
    uint8_t boxed_return_kind = 0;
    std::vector<std::string> body_dependency_files;
    std::vector<QoreAOTBodyContractDependency> body_contract_dependencies;
};

//! Compile-time fast-entry metadata keyed by the resolved variant.
struct QoreAOTFastEntryIndexInfo {
    std::string native_symbol;
    uint32_t flags = 0;
    uint32_t num_params = 0;
    uint8_t return_kind = 0;
    std::vector<uint8_t> param_kinds;
    std::vector<uint8_t> param_rejects_nothing;
    std::vector<uint8_t> param_noescape;
    std::vector<uint8_t> param_may_modify;
    uint8_t scalar_leaf_kind = 0;
    uint16_t scalar_leaf_opcode = 0;
    int8_t scalar_leaf_lhs_param = -1;
    int8_t scalar_leaf_rhs_param = -1;
    int64_t scalar_leaf_lhs_int = 0;
    int64_t scalar_leaf_rhs_int = 0;
    double scalar_leaf_lhs_float = 0.0;
    double scalar_leaf_rhs_float = 0.0;
    int64_t scalar_leaf_true_scale = 0;
    int64_t scalar_leaf_true_offset = 0;
    int64_t scalar_leaf_false_scale = 0;
    int64_t scalar_leaf_false_offset = 0;
    std::string object_getter_member;
    std::string object_set_get_member;
    int8_t object_set_get_param = -1;
    std::string object_compound_get_member;
    int8_t object_compound_get_param = -1;
    uint8_t object_compound_get_op = 0;
    uint8_t string_op_kind = 0;
    int8_t string_op_base_param = -1;
    int8_t string_op_arg0_param = -1;
    int8_t string_op_arg1_param = -1;
    uint8_t collection_op_kind = 0;
    int8_t collection_op_base_param = -1;
    int8_t collection_op_index_param = -1;
    bool collection_op_string_index_char = false;
    std::string collection_op_key;
    uint8_t composed_int_source_kind = 0;
    int8_t composed_int_base_param = -1;
    int8_t composed_int_value_param = -1;
    int64_t composed_int_source_scale = 0;
    int64_t composed_int_value_scale = 0;
    int64_t composed_int_offset = 0;
    int8_t global_int_value_param = -1;
    int32_t global_int_slot = -1;
    int64_t global_int_value_scale = 0;
    int64_t global_int_global_scale = 0;
    int64_t global_int_offset = 0;
    std::vector<QoreAOTIntExpressionNodeRecord> int_expression_nodes;
    std::vector<QoreAOTFloatExpressionNodeRecord> float_expression_nodes;
    std::vector<QoreAOTStringExpressionNodeRecord> string_expression_nodes;
    uint8_t aggregate_return_kind = 0;
    std::vector<int8_t> aggregate_return_value_params;
    std::vector<uint8_t> aggregate_return_value_kinds;
    std::vector<int64_t> aggregate_return_value_ints;
    std::vector<double> aggregate_return_value_floats;
    std::vector<std::string> aggregate_return_keys;
    int8_t aggregate_return_shape_condition_param = -1;
    uint8_t aggregate_return_shape_true_size = 0;
    uint8_t aggregate_return_shape_false_size = 0;
    std::vector<QoreAOTAggregateReturnSelectRecord>
        aggregate_return_value_selects;
    int8_t boxed_return_param = -1;
    std::string specialization_key;
    uint8_t boxed_return_kind = 0;
    std::string body_contract_source_file;
    std::string body_contract_hash;
    std::vector<std::string> body_dependency_files;
    std::vector<QoreAOTBodyContractDependency> body_contract_dependencies;
};

//! Parsed contents of the optional SYMBOL_INDEX section.
struct QoreAOTSymbolIndex {
    uint16_t version = 0;
    std::vector<QoreAOTSymbolIndexRecord> defined;
    std::vector<QoreAOTSymbolIndexRecord> imported;
    std::vector<QoreAOTSymbolIndexRecord> native;
    std::vector<std::pair<std::string, std::string>> context;
};

//! Direct-call target kind written to CALL_RELOCATIONS.
enum class QoreAOTCallRelocationTargetKind : uint8_t {
    NONE          = 0,
    FUNCTION      = 1,
    METHOD        = 2,
    STATIC_METHOD = 3,
    CONSTRUCTOR   = 4,
};

//! Whether a call relocation must resolve during link.
enum class QoreAOTCallRelocationStrictness : uint8_t {
    OPTIONAL = 0,
    REQUIRED = 1,
};

//! Version of the optional CALL_RELOCATIONS section wire format.
constexpr uint16_t QORE_AOT_CALL_RELOCATIONS_VERSION = 1;

//! One direct-call relocation candidate in a compiled function.
struct QoreAOTCallRelocationRecord {
    std::string function_name;
    uint32_t expr_slot = UINT32_MAX;
    QoreAOTCallRelocationTargetKind target_kind = QoreAOTCallRelocationTargetKind::NONE;
    QoreAOTCallRelocationStrictness strictness = QoreAOTCallRelocationStrictness::OPTIONAL;
    std::string qore_path;
    std::string signature_hash;
    std::string declaration_hash;
    std::string native_symbol;
    std::string fallback_descriptor;
};

//! Parsed contents of the optional CALL_RELOCATIONS section.
struct QoreAOTCallRelocations {
    uint16_t version = 0;
    std::vector<QoreAOTCallRelocationRecord> records;
};

//! Value type tags for serialized constant values
enum class QoreAOTValueTag : uint8_t {
    VT_NOTHING    = 0,
    VT_NULL       = 1,
    VT_BOOL       = 2,
    VT_INT64      = 3,
    VT_FLOAT64    = 4,
    VT_STRING     = 5,
    VT_ABS_DATE   = 6,
    VT_REL_DATE   = 7,
    VT_LIST       = 8,
    VT_HASH       = 9,
    VT_NUMBER     = 10,
    VT_BINARY     = 11,
    //! Marks a default parameter value that is a complex expression (e.g. function call)
    //! and cannot be serialized as a constant value. Deserialized as boolean True
    //! to mark the parameter as optional in the function signature.
    VT_OPAQUE_DEFAULT = 12,
    //! Absolute date with region name for DST-aware timezone reconstruction
    VT_ABS_DATE_REGION = 13,
    //! Enum value: namespace path + member name
    VT_ENUM = 14,
    //! New object constructor call expression: class path + serialized constructor args
    //! Used for member initializers like "Mutex m()" that need runtime evaluation
    VT_NEW_OBJECT = 15,
    //! Reference to another constant by fully-qualified name.
    //! Used when a serialized value (typically an object inside a folded hash/list
    //! literal, e.g. `{"int": IntType}` where IntType is a reflection constant)
    //! shares a node pointer with another constant in the program reverse map.
    //! At load time, the value is resolved by looking up the referenced constant.
    VT_CONST_REF  = 16,
    //! Complex-type default construction expression: NewComplexListNode /
    //! NewComplexHashNode / NewComplexBufferNode / NewHashDeclNode. Encoded as kind(u8) + type path +
    //! num_args + recursive args. Used for class member initializers declared
    //! with the constructor-call form, e.g. `list<auto> elems()`.
    VT_NEW_COMPLEX_DEFAULT = 17,
    //! Serialized expression tree for computed member defaults.
    //! Used when a member initializer is an AST expression such as a function call.
    VT_EXPR_TREE = 18,
    //! Native AOT expression payload for computed member defaults.
    //! Encoded as size(u32) + one inline AOTExprKind expression.
    VT_EXPR_NATIVE = 19,
    //! Module-defined plugin value instance.
    //! Encoded as import_idx(u16) + local_type_id(u16) + serializer_format_version(u16)
    //! + reserved(u16) + payload_len(u32) + payload bytes.
    VT_PLUGIN_INSTANCE = 20,
    //! Unicode char value.
    //! Encoded as codepoint(u32).
    VT_CHAR = 21,
    //! String in an encoding other than UTF-8 (from format version 24).
    //! Encoded as byte length(u32) + string offset(u32) + encoding name offset(u32).
    VT_STRING_ENC = 22,
    //! Civil date resolved in the loading Program: year(u16), month/day/hour/minute/second(u8), microseconds(u32).
    VT_AMBIENT_DATE = 23,
};

//! Returns true if a string constant cannot be an AOTExprKind::CONST_STRING (see format version 24)
/** which is UTF-8 text up to its first null byte; such a string is a CONST_VALUE
*/
inline bool qore_aot_string_needs_value(const char* str, size_t len, const QoreEncoding* enc) {
    return enc != QCS_UTF8 || memchr(str, '\0', len);
}

//! Returns true if a string value cannot be an AOTExprKind::CONST_STRING; \a v must be a string
inline bool qore_aot_string_needs_value(const QoreValue& v) {
    QoreStringDataHelper str(v);
    return qore_aot_string_needs_value(str.c_str(), str.size(), str.getEncoding());
}

//! Returns true for values that a CONST_VALUE slot can serialize without a runtime reference.
DLLLOCAL bool qoreAOTContainerHoldsPlainData(const QoreValue& v);

//! Returns true if a hash or list value has a type that a literal of it does not give (#5895); false for a container
//! that needs evaluation, which is an expression, and for one that holds anything but plain data (such as an object)
/** a hash of a hashdecl or of a complex type, or a list of a complex type, such as the hash<ExceptionInfo> of a
    %try-module error variable and the lists and hashes in it; such a value is an AOTExprKind::CONST_VALUE, whose value
    keeps the type and exactly the keys and their order: a HASH_LITERAL or LIST_LITERAL is untyped, and a construction
    of the hashdecl from the members would order the keys as the hashdecl does and give a member that the value does
    not have its default value
*/
DLLLOCAL bool qore_aot_value_container_is_typed(const AbstractQoreNode* node);

//! Optional value-container type metadata kind, present in VT_LIST/VT_HASH
//! payloads when QORE_AOT_FEAT_TYPED_VALUE_CONTAINERS is set.
enum class QoreAOTContainerValueType : uint8_t {
    Plain = 0,
    Complex = 1,
    HashDecl = 2,
};

//! Section header in the binary format
struct QoreAOTSectionHeader {
    uint16_t type;      //!< QoreAOTSectionType
    uint16_t reserved;  //!< per-section QORE_AOT_COMPRESSION_* value in sectioned metadata
    uint32_t offset;    //!< byte offset from start of data area
    uint32_t size;      //!< stored size on disk; exposed as decompressed size by the reader
};

//! Binary file header (68 bytes total, no version dispatch needed)
struct QoreAOTBinaryHeader {
    uint32_t magic;              //!< QORE_AOT_BINARY_MAGIC
    uint16_t version;            //!< QORE_AOT_BINARY_VERSION
    uint16_t flags;              //!< QORE_AOT_FLAG_*
    int64_t parse_options_lo;    //!< low 64 bits of parse options (0-63)
    uint32_t section_count;      //!< number of sections
    uint32_t label_offset;       //!< offset into string pool for source label
    uint32_t label_length;       //!< length of source label
    uint16_t max_opcode_id;      //!< maximum IR opcode ID that this binary may use
    uint8_t qore_version_major;  //!< Qore version major that compiled this binary
    uint8_t qore_version_minor;  //!< Qore version minor
    uint16_t qore_version_patch; //!< Qore version patch
    uint8_t compression;         //!< QORE_AOT_COMPRESSION_* value
    uint8_t reserved;            //!< string-pool codec for sectioned metadata; otherwise 0
    int64_t parse_options_hi;    //!< high 64 bits of parse options (64-127)
    uint64_t source_hash;        //!< xxHash64 of source file bytes (0 = not set)
    uint64_t feature_flags;      //!< QORE_AOT_FEAT_* bitset of required IR features
    uint64_t feature_flags2;     //!< QORE_AOT_FEAT2_* bitset of required features (QORE_AOT_FEATURE_WORD2_VERSION)
};

//! Checks that the required features of an AOT image are known (qore#8615)
/** @param header the header of the image
    @param label the label of the image for the error, or nullptr
    @param error the reason for the refusal
    @param supported the known features of the first word
    @param supported2 the known features of the second word

    @return true if the image requires no feature of either word outside \a supported and \a supported2
*/
bool qore_aot_check_features(const QoreAOTBinaryHeader& header, const char* label, std::string& error,
        uint64_t supported = QORE_AOT_SUPPORTED_FEATURES, uint64_t supported2 = QORE_AOT_SUPPORTED_FEATURES2);

//! String pool with deduplication for efficient string storage
class QoreAOTStringPool {
    std::vector<char> data;
    std::unordered_map<std::string, uint32_t> dedup;

public:
    QoreAOTStringPool() {
        // Reserve offset 0 for empty string
        data.push_back('\0');
    }

    //! Add a string to the pool and return its offset
    /** @param str the string to add (null-terminated)
        @return offset into pool data
    */
    uint32_t add(const char* str) {
        if (!str || !*str) {
            return 0;  // empty string at offset 0
        }
        std::string key(str);
        auto it = dedup.find(key);
        if (it != dedup.end()) {
            return it->second;
        }
        uint32_t offset = static_cast<uint32_t>(data.size());
        size_t len = key.size();
        data.insert(data.end(), str, str + len + 1);  // include null terminator
        dedup[std::move(key)] = offset;
        return offset;
    }

    //! Add a string with explicit length to the pool
    /** @param str pointer to string data
        @param len length of string (not including null terminator)
        @return offset into pool data
    */
    uint32_t add(const char* str, size_t len) {
        if (!str || len == 0) {
            return 0;
        }
        std::string key(str, len);
        auto it = dedup.find(key);
        if (it != dedup.end()) {
            return it->second;
        }
        uint32_t offset = static_cast<uint32_t>(data.size());
        data.insert(data.end(), str, str + len);
        data.push_back('\0');
        dedup[std::move(key)] = offset;
        return offset;
    }

    //! Get a string from the pool by offset
    /** @param offset byte offset into pool data
        @return null-terminated string, or nullptr if offset is out of range
    */
    const char* get(uint32_t offset) const {
        if (offset >= data.size()) {
            return nullptr;
        }
        return &data[offset];
    }

    //! Get the raw pool data
    const std::vector<char>& getData() const { return data; }

    //! Get the total size of the pool
    uint32_t size() const { return static_cast<uint32_t>(data.size()); }
};

//! Binary format writer for AOT metadata
struct AOTIRLocalBindingSource;

//! Formats a decimal value for AOT metadata; the writer records the number's precision separately.
DLLLOCAL bool qore_aot_format_number(const QoreNumberNode& number, QoreString& str);

class QoreAOTBinaryWriter {
public:
    struct PluginImportRecord {
        std::string module_name;
        std::string plugin_abi_version;
        std::string operation_set_version;
        std::vector<uint16_t> required_type_ids;
        std::vector<uint16_t> required_operation_ids;
    };

    struct PluginHelperRefRecord {
        uint16_t slot_idx = 0;
        uint16_t import_idx = 0;
        uint16_t op_local_id = 0;
        uint8_t canonical_signature_version = 0;
        uint64_t signature_hash = 0;
    };

    QoreAOTStringPool strings;
    //! Optional program-wide constant reverse map, used by writeValue to encode
    //! unserializable node pointers (e.g. QoreObject inside a folded hash literal)
    //! as VT_CONST_REF entries. Set before calling section writers that serialize
    //! user constant values.
    const AOTConstantReverseMap* const_reverse_map = nullptr;
    //! true while a payload is written for a digest (aotRecordAggregateDeclarationDigest()): the source locations of
    //! expressions (AOTExprKind::SOURCE_LOCATION), of members and of default arguments are left out, so that a
    //! digest does not depend on lines or on the path of a source file
    bool omit_source_locations = false;
    //! true while the default argument of a parameter is written: a top-level local that the expression reads is then
    //! written by its index in the Program's top-level local list ("top:<index>:<name>"), which the loader binds
    //! once the top-level locals exist (qore#5868)
    bool allow_top_level_local_ref = false;

    //! Header feature flags used by payload-level compatibility choices while
    //! section writers serialize values.
    uint64_t feature_flags = 0;

    //! The second word of required features (QORE_AOT_FEAT2_*): a serializer that writes a record in a form that
    //! needs one sets its bit here; finalize() writes them with those of the header it is given (qore#8615)
    uint64_t feature_flags2 = 0;

    //! The names of the modules that are compiled into an executable; finalize() writes the CONTAINED_MODULES section of
    //! every image from them
    std::set<std::string> contained_modules;

    //! Writes the byte of the operation of an lvalue path (QoreIRLValuePathInstruction::getTernaryByte())
    void writeLVPathTernaryByte(uint8_t code);

    //! The function with the most slot map and debug IR metadata written by serializeSlotMaps() and the size of
    //! that metadata, to name it when the metadata exceeds QORE_AOT_MAX_DECOMPRESSED_METADATA_SIZE (qore#6127)
    std::string largest_func_metadata_name;
    size_t largest_func_metadata_size = 0;

    //! Keep evaluated pending constants for incremental object declaration preloads.
    //! Final executables/modules run their native initializers and must not retain
    //! this build-only cache, which can contain source directories and schema dates.
    bool emit_parse_constant_values = true;

    //! Record a digest of each class, hashdecl, function and method record the declaration sections write.
    //! Incremental object writers set this: the digests become aggregate-only rows of the symbol index, so the
    //! aggregate contract moves when anything a script aggregate embeds from the object's records moves.
    bool emit_aggregate_declaration_digests = false;

    //! The digests recorded when emit_aggregate_declaration_digests is set, as symbol-index context rows;
    //! consumed by serializeSymbolIndex()
    std::vector<std::pair<std::string, std::string>> aggregate_declaration_digests;

    //! Fully-qualified constant currently being serialized. Used to avoid
    //! encoding self-referential VT_CONST_REF values when a top-level constant's
    //! own container node appears in the program reverse map.
    std::string current_const_path;

    //! Position of the value writeValue() is currently serializing relative to
    //! the top-level value it was called with, rendered as a subscript chain
    //! (e.g. `["java-max-heap"]["desc"]`).  Maintained by the list and hash
    //! cases so a nested failure can name the member that could not be written.
    std::string current_value_path;

    //! Describes the innermost value writeValue() could not serialize: its
    //! position within the top-level value and its type name.  Set on the first
    //! failure and left alone by outer frames, so the reported location is the
    //! offending leaf rather than the container that propagated the failure.
    std::string value_failure_detail;

    //! Constants serialized by the current AOT blob.  If set, writeValue()
    //! must not emit references to same-blob constants unless they are already
    //! available at the current section's deserialization point.
    const std::unordered_set<std::string>* current_blob_const_fqns = nullptr;

    //! Constants already available to the reader while serializing the current
    //! value.  When current_blob_const_fqns is set, this is the complete allow
    //! list for VT_CONST_REF emission from namespace-constant values; constants
    //! from later same-blob positions or sibling `.qo` fragments are not
    //! available yet and must be serialized by value.
    const std::unordered_set<std::string>* available_const_ref_fqns = nullptr;

    //! The AOT context that the handler or closure IR currently being serialized runs against; set with
    //! QoreAOTIRLocalBindingSourceHelper.  Null when the IR has no enclosing context.
    const AOTIRLocalBindingSource* ir_local_binding_source = nullptr;

    //! Program and module ownership context for distinguishing constants
    //! provided by dependencies from constants emitted by this artifact.
    QoreProgram* serialization_program = nullptr;
    //! The Program in which the types of typed container values that are written must be resolvable, as the reader
    //! resolves them in the Program that loads the image; set while the slot maps are written (serializeSlotMaps())
    QoreProgram* value_type_program = nullptr;
    const char* serialization_module_name = nullptr;
    const std::unordered_set<std::string>* serialization_keep_modules = nullptr;

    //! Per-blob type-path interner — when non-empty, `writeVariantSignature`
    //! emits a `u32` index into this table instead of the legacy inline
    //! string.  The TYPE_TABLE section is written at the tail of
    //! serialization (see writeTypeTableSection) and the module header has
    //! the `QORE_AOT_FEAT_TYPE_TABLE` feature bit set so readers know to
    //! use the table.  Eliminates ~3.3 M per-param hash lookups in qwf.
    std::vector<std::string> type_path_table;
    std::unordered_map<std::string, uint32_t> type_path_index;

    //! Plugin imports collected while serializing plugin-dispatch IR.
    //! Process-global operation ids are intentionally not serialized; QORD
    //! stores module-local symbolic refs that resolve against the live process
    //! registry when the artifact is loaded.
    std::vector<PluginImportRecord> plugin_imports;
    std::unordered_map<std::string, uint16_t> plugin_import_index;
    std::vector<PluginHelperRefRecord> plugin_helper_refs;

    //! Intern a type path.  Returns a u32 index that the reader dereferences
    //! against the TYPE_TABLE section.  Empty/null path gets index 0
    //! (reserved — resolves to nullptr/no-constraint).
    uint32_t internTypePath(const char* path) {
        if (!path || !*path) {
            // Reserve index 0 for "empty" so readers can treat 0 as the
            // auto/no-constraint sentinel without consulting the table.
            if (type_path_table.empty()) {
                type_path_table.emplace_back();
                type_path_index.emplace(std::string(), 0u);
            }
            return 0;
        }
        if (type_path_table.empty()) {
            type_path_table.emplace_back();
            type_path_index.emplace(std::string(), 0u);
        }
        auto it = type_path_index.find(path);
        if (it != type_path_index.end()) {
            return it->second;
        }
        uint32_t idx = static_cast<uint32_t>(type_path_table.size());
        type_path_table.emplace_back(path);
        type_path_index.emplace(type_path_table.back(), idx);
        return idx;
    }

    //! Emit the TYPE_TABLE section: u32 count, then count × StringRef.
    //! Called once after all functions/methods have been serialized so
    //! the table contains every path referenced in variant signatures.
    void writeTypeTableSection();

    //! Record a module-local plugin operation reference for later PLUGIN_*
    //! section emission.
    bool addPluginOperationRef(const char* module_name, uint16_t op_local_id,
        uint8_t canonical_signature_version, uint64_t signature_hash);

    //! Record a module-local plugin type reference for later PLUGIN_* section emission.
    bool addPluginTypeRef(const char* module_name, uint16_t local_type_id, uint16_t* import_idx = nullptr);

    //! Emit PLUGIN_IMPORTS / PLUGIN_TYPE_REGISTRY / PLUGIN_HELPER_REFS.
    bool writePluginSections(std::string& error);

private:
    std::vector<uint8_t> buffer;
    std::vector<QoreAOTSectionHeader> sections;

public:
    //! Write an unsigned 8-bit integer
    void writeU8(uint8_t v) {
        buffer.push_back(v);
    }

    //! Write an unsigned 16-bit integer (little-endian)
    void writeU16(uint16_t v) {
        buffer.push_back(static_cast<uint8_t>(v & 0xFF));
        buffer.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    }

    //! Write an unsigned 32-bit integer (little-endian)
    void writeU32(uint32_t v) {
        buffer.push_back(static_cast<uint8_t>(v & 0xFF));
        buffer.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
        buffer.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
        buffer.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
    }

    //! Write an unsigned 64-bit integer (little-endian)
    void writeU64(uint64_t v) {
        for (int i = 0; i < 8; ++i) {
            buffer.push_back(static_cast<uint8_t>((v >> (i * 8)) & 0xFF));
        }
    }

    //! Write a signed 64-bit integer (little-endian)
    void writeI64(int64_t v) {
        uint64_t uv;
        memcpy(&uv, &v, sizeof(uv));
        for (int i = 0; i < 8; ++i) {
            buffer.push_back(static_cast<uint8_t>((uv >> (i * 8)) & 0xFF));
        }
    }

    //! Write a 64-bit float (little-endian, IEEE 754)
    void writeF64(double v) {
        uint64_t bits;
        memcpy(&bits, &v, sizeof(bits));
        for (int i = 0; i < 8; ++i) {
            buffer.push_back(static_cast<uint8_t>((bits >> (i * 8)) & 0xFF));
        }
    }

    //! Write raw bytes
    void writeBytes(const void* data, uint32_t len) {
        const uint8_t* p = static_cast<const uint8_t*>(data);
        buffer.insert(buffer.end(), p, p + len);
    }

    //! Intern an emitted source path, applying the current compiler's prefix maps.
    /** @param path physical source path
        @return string-pool offset of its mapped label
    */
    uint32_t addSourcePath(const char* path);

    //! Write a source-path reference; ordinary string values must use writeStringRef().
    /** @param path physical source path */
    void writeSourcePath(const char* path) {
        noteStringRef();
        writeU32(addSourcePath(path));
    }

    //! Write a string reference (adds to pool, writes offset)
    void writeStringRef(const char* str) {
        uint32_t offset = strings.add(str);
        noteStringRef();
        writeU32(offset);
    }

    //! Write a string reference with explicit length
    void writeStringRef(const char* str, size_t len) {
        uint32_t offset = strings.add(str, len);
        noteStringRef();
        writeU32(offset);
    }

    //! The positions of the string references written while set (see noteStringRef()), or nullptr
    /** The offset of a string in the pool depends on the strings written before it, so a digest of a payload takes
        the strings of its references instead (QORE_AOT_DEBUG_IR_DIGEST, #6201)
    */
    std::vector<uint32_t>* string_ref_positions = nullptr;

    //! Records the position of the string reference written next, if string_ref_positions is set
    void noteStringRef() {
        if (string_ref_positions) {
            string_ref_positions->push_back(position());
        }
    }

    //! Returns the string at an offset of the pool, or nullptr
    const char* getPoolString(uint32_t offset) const {
        return strings.get(offset);
    }

    //! Write a QoreValue (serializes constant value)
    /** Supports: nothing, null, bool, int64, float64, string, abs_date,
        rel_date, list, hash, number, binary.
        @param v the value to serialize
        @return true on success, false if value type is unsupported
    */
    bool writeValue(const QoreValue& v);

    //! Write a literal computed by a deferred initializer without referring back to its pending constant.
    bool writeDeferredLiteral(const QoreValue& v, const std::string& path);

    //! Get current write position in buffer
    uint32_t position() const { return static_cast<uint32_t>(buffer.size()); }

    //! Get the bytes written so far
    const std::vector<uint8_t>& getBuffer() const { return buffer; }

    //! Overwrite a U32 at a previously recorded position (for patching size fields)
    void patchU32(uint32_t pos, uint32_t v) {
        assert(pos + 4 <= buffer.size());
        buffer[pos]     = static_cast<uint8_t>(v & 0xFF);
        buffer[pos + 1] = static_cast<uint8_t>((v >> 8) & 0xFF);
        buffer[pos + 2] = static_cast<uint8_t>((v >> 16) & 0xFF);
        buffer[pos + 3] = static_cast<uint8_t>((v >> 24) & 0xFF);
    }

    //! Truncate the output buffer to a previous position.
    /** Used by speculative serializers that must roll back a partially
        emitted payload when native lowering/classification reports a gap. */
    void truncate(uint32_t pos) {
        assert(pos <= buffer.size());
        buffer.resize(pos);
    }

    //! Begin a new section
    /** @param type the section type
        @return section index
    */
    uint32_t beginSection(QoreAOTSectionType type) {
        uint32_t idx = static_cast<uint32_t>(sections.size());
        QoreAOTSectionHeader hdr;
        hdr.type = static_cast<uint16_t>(type);
        hdr.reserved = 0;
        hdr.offset = position();
        hdr.size = 0;
        sections.push_back(hdr);
        return idx;
    }

    //! End a section (records its size)
    void endSection(uint32_t idx) {
        assert(idx < sections.size());
        sections[idx].size = position() - sections[idx].offset;
    }

    //! Finalize the binary and produce the complete output
    /** @param header the binary header to write
        @param output receives the complete binary blob
        @return true on success
    */
    bool finalize(const QoreAOTBinaryHeader& header, std::vector<uint8_t>& output);
};

//! The end of the section that the code of the thread reads, and whether a read went past it (qore#6265)
/** See QoreAOTSectionBounds
*/
struct QoreAOTReadBounds {
    //! the start of the section that is read, or nullptr if no section is read
    const uint8_t* start = nullptr;
    //! the end of the section that is read, or nullptr if no section is read
    const uint8_t* end = nullptr;
    //! true if a read of the section went past its end
    bool overrun = false;
};

//! The bounds of the section that the code of the current thread reads (see QoreAOTSectionBounds)
/** An inline variable, as the readers are used by libqore and by the tools that include this header (qcc)
*/
DLLLOCAL inline thread_local QoreAOTReadBounds qore_aot_read_bounds;

//! Bounds the reads of a section of an AOT binary while it exists (qore#6265)
/** While an object of this class exists, the reads of QoreAOTBinaryReader (readU8() ... readF64(), readStringRef())
    in the current thread are checked against the end of the section: a read that does not fit returns 0, leaves the
    read pointer at the end of the section and marks the read as overrun (overrun()), which the reader of the section
    reports as an error.  A malformed or truncated binary is therefore never read out of the section.  The bounds of
    the enclosing section are restored when the object is destroyed, so a reader can bound a part of its section.

    A reader also checks a count that it reads against the bytes that are left (fits()) before it allocates for it.
*/
class QoreAOTSectionBounds {
public:
    //! Bounds the reads to the \a size bytes at \a ptr
    DLLLOCAL QoreAOTSectionBounds(const uint8_t* ptr, uint32_t size) : saved(qore_aot_read_bounds) {
        qore_aot_read_bounds.start = ptr;
        qore_aot_read_bounds.end = ptr + size;
        qore_aot_read_bounds.overrun = false;
    }

    //! Restores the bounds of the enclosing section
    DLLLOCAL ~QoreAOTSectionBounds() {
        qore_aot_read_bounds = saved;
    }

    QoreAOTSectionBounds(const QoreAOTSectionBounds&) = delete;
    QoreAOTSectionBounds& operator=(const QoreAOTSectionBounds&) = delete;

    //! Returns true if a read went past the end of the section
    DLLLOCAL bool overrun() const {
        return qore_aot_read_bounds.overrun;
    }

    //! Returns the end of the section
    DLLLOCAL const uint8_t* end() const {
        return qore_aot_read_bounds.end;
    }

    //! Returns the number of bytes that are left in the section from \a ptr
    DLLLOCAL size_t remaining(const uint8_t* ptr) const {
        const uint8_t* e = qore_aot_read_bounds.end;
        return ptr < e ? static_cast<size_t>(e - ptr) : 0;
    }

    //! Returns true if \a count records of at least \a min_size bytes each fit in the rest of the section
    /** A reader checks a count read from the binary with it before it allocates for the count
    */
    DLLLOCAL bool fits(uint64_t count, size_t min_size, const uint8_t* ptr) const {
        return count <= remaining(ptr) / (min_size ? min_size : 1);
    }

private:
    QoreAOTReadBounds saved;
};

//! The decompressed metadata of an opened AOT image, which every reader of the open shares (qore#6702)
/** QoreAOTBinaryReader::open() decompresses compressed metadata into an object of this type, once; a copy of the
    reader, or a reader that it is moved to (a deserializer, the debug metadata of the image), reads the same buffers,
    which live as long as one of the readers that refer to them.

    The body (metadata compressed whole) and the string pool (sectioned metadata) are set by open() before the
    object is shared, and are not changed afterwards.  A section of sectioned metadata is decompressed the first time
    a reader reads it, once, under @ref section_mutex, so that readers in several threads can share the object.  The
    buffers are shared themselves, so that a reader kept for later (QoreAOTBinaryReaderRef) can keep only the parts
    that it reads.
*/
struct QoreAOTDecodedMetadata {
    //! The metadata after the header, if it was compressed whole (QORE_AOT_COMPRESSION_ZLIB or _ZSTD)
    std::shared_ptr<const std::vector<uint8_t>> body;

    //! The string pool of sectioned metadata (QORE_AOT_COMPRESSION_SECTIONED_ZSTD), if it was compressed
    std::shared_ptr<const std::vector<uint8_t>> string_pool;

    //! A section of sectioned metadata, decompressed when first read
    struct Section {
        //! true once @ref data holds the decompressed section; set with release order, under @ref section_mutex
        std::atomic<bool> ready{false};
        //! the decompressed section; not changed once @ref ready is set
        std::shared_ptr<const std::vector<uint8_t>> data;
    };

    //! The sections of sectioned metadata, indexed like the section directory; null for other metadata
    std::unique_ptr<Section[]> sections;

    //! The number of entries in @ref sections
    size_t section_count = 0;

    //! Serializes the decompression of the sections
    QoreForkSafeMutex section_mutex;
};

class QoreAOTBinaryReader;

//! A reader of an opened AOT image kept for later use, which shares the decompressed metadata of the open (qore#6702)
/** A later reader of the image (the debug metadata of its lazily built function contexts) is made from it instead
    of opening the image again, so that its metadata is not decompressed again.  The reference to the decompressed
    metadata is either strong, which keeps it alive, or weak, which lets the readers of the load free it when they are
    done (QoreAOTBinaryReader::releaseDecompressedBody()); lock() then fails, and the caller opens the image again.

    The image's encoded metadata must outlive the reference: it is metadata mapped with the image of a native binary.
*/
class QoreAOTBinaryReaderRef {
public:
    DLLLOCAL QoreAOTBinaryReaderRef();
    DLLLOCAL ~QoreAOTBinaryReaderRef();

    //! Makes this a reference to the open of \a reader, which must be open
    /** @param reader the reader of the open
        @param strong true to keep the decompressed metadata alive, false to refer to it weakly
        @param keep_types the sections that the later reader reads, if \a strong: the sections of sectioned metadata
        that are kept decompressed; the other sections that the readers of the load decompressed are freed with them,
        and are decompressed again if the later reader reads them
        @param keep_count the number of entries in \a keep_types
    */
    DLLLOCAL void set(const QoreAOTBinaryReader& reader, bool strong, const QoreAOTSectionType* keep_types = nullptr,
            size_t keep_count = 0);

    QoreAOTBinaryReaderRef(const QoreAOTBinaryReaderRef&) = delete;
    QoreAOTBinaryReaderRef& operator=(const QoreAOTBinaryReaderRef&) = delete;

    //! Returns a new reader of the open, or nullptr if there is none or its decompressed metadata was freed
    DLLLOCAL std::unique_ptr<QoreAOTBinaryReader> lock() const;

private:
    //! a copy of the reader without its reference to the decompressed metadata
    std::unique_ptr<QoreAOTBinaryReader> shell;
    //! the decompressed metadata, if it is held strongly
    std::shared_ptr<QoreAOTDecodedMetadata> strong_decoded;
    //! the decompressed metadata, if it is held weakly
    std::weak_ptr<QoreAOTDecodedMetadata> weak_decoded;
    //! true if the reader reads decompressed metadata
    bool needs_decoded = false;
};

//! Binary format reader for AOT metadata
/** A reader instance is used by one thread at a time; its copies can be used in other threads.  The decompressed
    metadata is shared by the copies of a reader (QoreAOTDecodedMetadata): the sections of sectioned metadata are
    decompressed by getSectionData() when first read, once, for all of them (qore#6702).

    The reads of a section are bounded by QoreAOTSectionBounds (qore#6265).
*/
class QoreAOTBinaryReader {
    friend class QoreAOTBinaryReaderRef;

    const uint8_t* data = nullptr;
    //! true if the last open() refused the metadata because it does not match its checksum
    bool checksum_mismatch = false;
    uint32_t total_size = 0;
    const uint8_t* input_data = nullptr;
    uint32_t input_size = 0;

    // Parsed header
    QoreAOTBinaryHeader header;

    // Section directory
    std::vector<QoreAOTSectionHeader> sections;

    // String pool location
    const char* string_pool = nullptr;
    uint32_t string_pool_size = 0;

    // Data area start (after header + section directory)
    const uint8_t* data_area = nullptr;
    uint32_t data_area_size = 0;

    // The decompressed metadata, if it was compressed: the whole body, or the string pool and the lazily
    // decompressed sections of QORE_AOT_COMPRESSION_SECTIONED_ZSTD metadata; shared by the readers of this open
    // (qore#6702)
    std::shared_ptr<QoreAOTDecodedMetadata> decoded;

    // Physical section sizes of QORE_AOT_COMPRESSION_SECTIONED_ZSTD metadata.
    std::vector<uint32_t> section_stored_sizes;

    //! The names in the CONTAINED_MODULES section
    std::vector<std::string> contained_modules;

public:
    //! Returns the names of the modules that were compiled into the executable, sorted; empty for other artifacts
    DLLLOCAL const std::vector<std::string>& getContainedModules() const {
        return contained_modules;
    }

    //! Releases this reader's reference to the decompressed metadata pool and invalidates the reader
    /** Whole-body compressed metadata is inflated into @ref decoded at
        open() time. Sectioned metadata uses the string pool and the
        lazily populated sections of @ref decoded instead. For a large program
        these buffers are substantial, and they are only needed while the namespace
        tree, classes, functions, and slot maps are being deserialized.

        Once deserialization and function registration are complete, nothing may
        reference the pool any more: string refs that outlive it (e.g.
        QoreProgramLocation::file) are interned into the program's string pool at
        deserialization time, and the debug metadata is copied by value.  Call this
        once registration is done to return the pool to the allocator instead of
        holding it for the life of the process.

        The buffers are freed unless another reader of the same open still refers to them (qore#6702).

        The reader is unusable afterwards: all section pointers are cleared so that
        any use-after-release faults immediately rather than reading recycled memory.
    */
    DLLLOCAL void releaseDecompressedBody() {
        decoded.reset();
        // free the buffer's storage (clear() alone would keep the capacity)
        std::vector<uint32_t>().swap(section_stored_sizes);
        data = nullptr;
        total_size = 0;
        input_data = nullptr;
        input_size = 0;
        data_area = nullptr;
        data_area_size = 0;
        string_pool = nullptr;
        string_pool_size = 0;
        sections.clear();
        sections.shrink_to_fit();
    }

    //! Controls the VT_CONST_REF reader return path.  When true (set by the
    //! hashdecl-member reader), VT_CONST_REF resolves to a fresh
    //! `RuntimeConstantRefNode` wrapping the ConstantEntry rather than
    //! eagerly evaluating the constant's current value.  This preserves the
    //! lazy-eval semantics that source-parse provides — crucial for hashdecl
    //! member defaults like `hash<string, hash<MapperRuntimeKeyInfo>>
    //! mapper_keys = Mapper::MapperKeyInfo;` where the referenced constant
    //! has a looser declared type (hash<auto>) than the member.  Without the
    //! wrap, parse-time folding of `<DataProviderInfo>{...}` in a downstream
    //! module hits the stricter member type via the already-resolved loose
    //! value and fails narrowing.  Mutable so readValue can be called on a
    //! const-referenced reader (common from handler paths).
    mutable bool wrap_const_ref_in_rcr = false;

    //! Zone inherited when loading this image, before replaying any %set-time-zone directive.
    //! An engaged null pointer represents UTC.
    std::optional<const AbstractQoreZoneInfo*> ambient_literal_zone;

    //! When true, VT_CONST_REF returns a deferred RuntimeConstantRefNode if
    //! the ConstantEntry exists but its value has not been materialized yet.
    //! Used while resolving class-constant value blobs after all constant
    //! shells have been registered.
    mutable bool defer_unresolved_const_refs = false;

    //! When non-null, VT_EXPR_NATIVE copies its payload here and returns NOTHING
    //! instead of deserializing the expression tree in place.
    /** Set while reading param defaults so that the caller can resolve the tree in a
        later phase, once every symbol the tree can reference is registered; see
        QoreAOTBinaryDeserializer::PendingNativeExprDefault.  Mutable so readValue can be
        called on a const-referenced reader (common from handler paths).
    */
    mutable std::vector<uint8_t>* expr_native_capture = nullptr;

    //! Open and validate a binary blob
    /** @param data pointer to the binary data
        @param size size of the binary data
        @param error receives error message on failure
        @param verify_checksum false for metadata that a reader of the same load has already checked against its
        checksum (QORE_AOT_METADATA_CHECKSUM_VERSION): the metadata that QoreAOTDebugMetadata keeps from the reader of
        the module, or a copy of it that it makes; the checksum is then not computed again, but the metadata must
        still have one (qore#6451)
        @return true on success, false on failure
    */
    bool open(const uint8_t* data, uint32_t size, std::string& error, bool verify_checksum = true);

    //! Get the parsed binary header
    const QoreAOTBinaryHeader& getHeader() const { return header; }

    // Optional fields shared by the slot loader, inline expression reader and qcc --dump-info.
    //! SELF_METHOD_CALL has two references, then optionally a count and that many inline expressions.
    bool hasSelfCallArgs(bool slot_form) const {
        return header.feature_flags & (slot_form ? QORE_AOT_FEAT_SELF_CALL_SLOT_ARGS : QORE_AOT_FEAT_SELF_CALL_ARGS);
    }

    //! NEW_OBJECT and SCOPED_NEW_OBJECT carry the type after the class and any slot signature.
    bool hasNewObjectTypeInfo() const {
        return header.feature_flags & QORE_AOT_FEAT_NEW_OBJECT_TYPEINFO;
    }

    //! Inline constructors always have arguments on the wire. Only deferred slots use the same encoding.
    static bool hasConstructorArgs(bool slot_form, const char* signature) {
        return !slot_form || (signature && !std::strcmp(signature, QORE_AOT_DEFERRED_CREATE_OBJECT_SLOT));
    }

    //! CONST_NUMBER has a precision after the digits (string reference in a slot, u32 inline).
    bool hasNumberPrecision() const {
        return header.version >= QORE_AOT_NUMBER_PRECISION_VERSION;
    }

    //! Original encoded metadata passed to open(); valid until the caller releases it.
    const uint8_t* getInputData() const { return input_data; }
    uint32_t getInputSize() const { return input_size; }

    //! Returns true if the last open() refused the metadata because its checksum does not match or is missing
    /** The metadata has the magic number and a supported version of a format with a checksum
        (QORE_AOT_METADATA_CHECKSUM_VERSION), so it is most likely metadata that was changed after it was written
        rather than other bytes (qore#6451)
    */
    bool checksumMismatch() const { return checksum_mismatch; }

    //! Returns the offset of a pointer into the (decompressed) metadata, or SIZE_MAX if it points elsewhere
    /** For metadata written uncompressed, it is the offset in the encoded metadata (QORE_AOT_TRACE_IR_DESER prints it
        for each IR instruction, which tests use to find the instructions in a module)
    */
    size_t getDataOffset(const uint8_t* p) const {
        return (data && p >= data && p < data + total_size) ? static_cast<size_t>(p - data) : SIZE_MAX;
    }

    //! Get the number of sections
    uint32_t getSectionCount() const { return static_cast<uint32_t>(sections.size()); }

    //! Get a section header by index
    const QoreAOTSectionHeader* getSection(uint32_t idx) const {
        if (idx >= sections.size()) {
            return nullptr;
        }
        return &sections[idx];
    }

    //! Find a section by type
    /** @param type the section type to find
        @return pointer to the section header, or nullptr if not found
    */
    const QoreAOTSectionHeader* findSection(QoreAOTSectionType type) const {
        for (auto& s : sections) {
            if (s.type == static_cast<uint16_t>(type)) {
                return &s;
            }
        }
        return nullptr;
    }

    //! Get a pointer to section data
    /** @param section the section header
        @return pointer to the section data, or nullptr if invalid
    */
    const uint8_t* getSectionData(const QoreAOTSectionHeader& section) const;

    //! Get a string from the string pool
    /** @param offset byte offset into the string pool
        @return null-terminated string, or nullptr if offset is out of range
    */
    const char* getString(uint32_t offset) const {
        if (!string_pool || offset >= string_pool_size) {
            return nullptr;
        }
        return string_pool + offset;
    }

    //! Get a string of the given length from the string pool, or nullptr if it does not fit in the pool (qore#5848)
    const char* getString(uint32_t offset, uint32_t len) const {
        if (!string_pool || offset >= string_pool_size || len > string_pool_size - offset) {
            return nullptr;
        }
        return string_pool + offset;
    }

    //! Get the decoded string-pool bytes.
    const uint8_t* getStringPoolData() const {
        return reinterpret_cast<const uint8_t*>(string_pool);
    }

    //! Get the decoded string-pool size.
    uint32_t getStringPoolSize() const {
        return string_pool_size;
    }

    //! Get the source label from the header
    const char* getLabel() const {
        return getString(header.label_offset);
    }

    //! Returns true if \a n bytes at \a ptr are in the section that is read, if any (see QoreAOTSectionBounds)
    /** If they are not, the read pointer is set to the end of the section and the read is marked as overrun.
        Keep the inline readers local to the binary that establishes the section bounds: libqore and its tools
        each have their own qore_aot_read_bounds.
    */
    DLLLOCAL __attribute__((always_inline)) static bool readFits(const uint8_t*& ptr, size_t n) {
        const uint8_t* end = qore_aot_read_bounds.end;
        // a read of another buffer while a section is bounded is a reader that sets no bounds of its own
        assert(!end || ptr >= qore_aot_read_bounds.start);
        if (end && (ptr > end || static_cast<size_t>(end - ptr) < n)) {
            qore_aot_read_bounds.overrun = true;
            ptr = end;
            return false;
        }
        return true;
    }

    //! Read an unsigned 8-bit integer from a data pointer
    DLLLOCAL static uint8_t readU8(const uint8_t*& ptr) {
        if (!readFits(ptr, 1)) {
            return 0;
        }
        return *ptr++;
    }

    //! Read an unsigned 16-bit integer (little-endian) from a data pointer
    DLLLOCAL static uint16_t readU16(const uint8_t*& ptr) {
        if (!readFits(ptr, 2)) {
            return 0;
        }
        uint16_t v = static_cast<uint16_t>(ptr[0])
                   | (static_cast<uint16_t>(ptr[1]) << 8);
        ptr += 2;
        return v;
    }

    //! Read an unsigned 32-bit integer (little-endian) from a data pointer
    /** Always inlined: the record readers read most of their fields with it, and a call per field is a large part of
        the cost of reading a record
    */
    DLLLOCAL __attribute__((always_inline)) static uint32_t readU32(const uint8_t*& ptr) {
        if (!readFits(ptr, 4)) {
            return 0;
        }
        uint32_t v = static_cast<uint32_t>(ptr[0])
                   | (static_cast<uint32_t>(ptr[1]) << 8)
                   | (static_cast<uint32_t>(ptr[2]) << 16)
                   | (static_cast<uint32_t>(ptr[3]) << 24);
        ptr += 4;
        return v;
    }

    //! Read an unsigned 64-bit integer (little-endian) from a data pointer
    DLLLOCAL static uint64_t readU64(const uint8_t*& ptr) {
        if (!readFits(ptr, 8)) {
            return 0;
        }
        uint64_t v = 0;
        for (int i = 0; i < 8; ++i) {
            v |= static_cast<uint64_t>(ptr[i]) << (i * 8);
        }
        ptr += 8;
        return v;
    }

    //! Read a signed 64-bit integer (little-endian) from a data pointer
    DLLLOCAL static int64_t readI64(const uint8_t*& ptr) {
        if (!readFits(ptr, 8)) {
            return 0;
        }
        uint64_t uv = 0;
        for (int i = 0; i < 8; ++i) {
            uv |= static_cast<uint64_t>(ptr[i]) << (i * 8);
        }
        ptr += 8;
        int64_t v;
        memcpy(&v, &uv, sizeof(v));
        return v;
    }

    //! Read a 64-bit float (little-endian, IEEE 754) from a data pointer
    DLLLOCAL static double readF64(const uint8_t*& ptr) {
        if (!readFits(ptr, 8)) {
            return 0;
        }
        uint64_t bits = 0;
        for (int i = 0; i < 8; ++i) {
            bits |= static_cast<uint64_t>(ptr[i]) << (i * 8);
        }
        ptr += 8;
        double v;
        memcpy(&v, &bits, sizeof(v));
        return v;
    }

    //! Read a string reference (offset into string pool) from a data pointer
    DLLLOCAL const char* readStringRef(const uint8_t*& ptr) const {
        uint32_t offset = readU32(ptr);
        return getString(offset);
    }

    //! Read a serialized QoreValue from a data pointer
    /** @param loading_pgm Program whose restrictions apply to a date literal that names a zone file
        @param ptr data pointer (advanced past the value)
        @param end pointer past the end of valid data
        @param error receives error message on failure
        @return the deserialized value, or NOTHING on failure

        @note After an error, the read pointer is past the value, or at \a end if the value is malformed: a reader
        that reads on after the error must check it against \a end (qore#5848)
    */
    QoreValue readValue(const uint8_t*& ptr, const uint8_t* end, std::string& error,
            QoreProgram* loading_pgm = nullptr) const;

    //! Skip a serialized QoreValue without reading it; returns false if it is malformed
    bool skipValue(const uint8_t*& ptr, const uint8_t* end, std::string& error) const;

    //! Check if a data pointer range is valid
    bool checkRange(const uint8_t* ptr, uint32_t needed) const {
        return ptr && data_area && ptr >= data_area
            && (ptr + needed) <= (data_area + data_area_size);
    }

private:
    //! Reads a value for readValue(), which places the read pointer after an error
    QoreValue readValueIntern(const uint8_t*& ptr, const uint8_t* end, std::string& error,
            QoreProgram* loading_pgm) const;
};

//! Serializes a source line number in the current wire format.
/** Source line numbers were originally written as u16, which silently truncated any file with more than 65535 lines
    and made lines 32768 - 65535 deserialize as negative numbers (one application generates single source files well over
    32767 lines). Version 11 and later use u32; the legacy encoding is retained when reading older blobs.

    -1 (unknown location) round-trips in both encodings.
*/
static inline void qore_aot_write_line(QoreAOTBinaryWriter& writer, int line) {
    writer.writeU32(static_cast<uint32_t>(line));
}

//! Deserializes a source line number written by qore_aot_write_line()
/** @param signed_legacy if true, the legacy u16 encoding reserves 0xffff for -1 (unknown), matching the call sites
    that stored the value in an int16_t; if false, 0xffff is a line number like any other, matching the call sites
    that stored it in a uint16_t.  The distinction only affects legacy blobs; the wide encoding is always
    sign-preserving.

    Legacy blobs were written from int16_t-narrowed line numbers, so a line in 32768 - 65535 was stored with its
    high bit set.  Zero-extending recovers the original line exactly (the narrowing was mod 65536); sign-extending
    would instead yield a negative line, which is not a legal QoreProgramLineLocation value and asserts (or produces
    negative lines in stack traces) as soon as a location is built from it.  Only the 0xffff sentinel is read back
    as -1, and only for the signed call sites.
*/
//! Writes an unsigned 32-bit value in 7-bit groups, least significant first (a small value takes one byte)
static inline void qore_aot_write_varu32(QoreAOTBinaryWriter& writer, uint32_t v) {
    while (v >= 0x80) {
        writer.writeU8(static_cast<uint8_t>(v | 0x80));
        v >>= 7;
    }
    writer.writeU8(static_cast<uint8_t>(v));
}

//! Reads a value written by qore_aot_write_varu32(); returns false if it is truncated or too long
static inline bool qore_aot_read_varu32(const uint8_t*& ptr, const uint8_t* end, uint32_t& v) {
    v = 0;
    for (unsigned shift = 0; shift < 35; shift += 7) {
        if (ptr >= end) {
            return false;
        }
        uint8_t b = *ptr++;
        if (shift == 28 && (b & 0xf0)) {
            return false;
        }
        v |= static_cast<uint32_t>(b & 0x7f) << shift;
        if (!(b & 0x80)) {
            return true;
        }
    }
    return false;
}

static inline int qore_aot_read_line(const QoreAOTBinaryReader& reader, const uint8_t*& ptr,
        bool signed_legacy = true) {
    if (reader.getHeader().version >= 11) {
        return static_cast<int32_t>(QoreAOTBinaryReader::readU32(ptr));
    }
    uint16_t v = QoreAOTBinaryReader::readU16(ptr);
    if (signed_legacy && v == 0xffff) {
        return -1;
    }
    return static_cast<int>(v);
}

//! Serializes a source location: start and end line, offset, file and source label
/** A missing location is written with lines 0 (see
    qore_aot_read_source_location())
*/
DLLLOCAL void qore_aot_write_source_location(QoreAOTBinaryWriter& writer, const QoreProgramLocation* loc);

//! Returns true if a node has a source location that AOT serializes (qore_aot_write_source_location())
DLLLOCAL bool qore_aot_has_source_location(const QoreProgramLocation* loc);

class UserClosureFunction;
class UserClosureVariant;
class UserSignature;
//! Returns the source location of a closure, which its record carries from format version 26 (#5816)
/** the location of the block of its code, which the debugger's events of the closure are given with (its signature
    gets the location of its signature, which the record has after it from v54: qore_aot_write_closure_locations())
*/
DLLLOCAL const QoreProgramLocation* qore_aot_closure_location(const UserClosureFunction* ucf);

//! Serializes the locations of a closure in its record: its block's (qore_aot_closure_location()), then its signature's
/** The location of the signature (v54, qore#7787) locates the errors that the AST interpreter locates at the
    declaration of the closure, such as the error of a missing return value; both are written without a location when
    the writer omits source locations (QoreAOTBinaryWriter::omit_source_locations)
*/
DLLLOCAL void qore_aot_write_closure_locations(QoreAOTBinaryWriter& writer, const UserClosureFunction* ucf);

//! Serializes closure flags (varargs, synchronized gate, QCF_* code flags, and optional deprecation message; v57,
//! qore#8236) in a CLOSURE_CREATE record
DLLLOCAL void qore_aot_write_closure_flags(QoreAOTBinaryWriter& writer, const UserClosureVariant* variant,
        const UserSignature* sig);

//! Deserializes a source location written by qore_aot_write_source_location()
/** @return the location, interned in the Program, or nullptr if none was written (lines 0) or there is no Program
*/
DLLLOCAL const QoreProgramLocation* qore_aot_read_source_location(const QoreAOTBinaryReader& reader,
        const uint8_t*& ptr, QoreProgram* pgm);

//! Clamps a deserialized source line number to a value that is legal for QoreProgramLineLocation
/** Any line below -1 is impossible in a well-formed blob; a corrupt or hand-edited artifact must not be able to
    abort the process on the QoreProgramLineLocation assertions, so such values are reported as "unknown" (0).
*/
static inline int qore_aot_valid_line(int line) {
    return line >= -1 ? line : 0;
}

//! Returns a source line offset read from a blob, or 0 if it is out of the range of a program location (qore#6265)
static inline int qore_aot_valid_source_offset(int64_t offset) {
    return offset >= 0 && offset <= 0xffff ? static_cast<int>(offset) : 0;
}

//! Returns true and the constructor argument of a QoreImplicitArgumentNode for an implicit argument offset read from a
//! blob (-1 for all the arguments, otherwise the index of the argument), false if it is invalid (qore#6265)
static inline bool qore_aot_implicit_arg_ctor_offset(int64_t offset, int& ctor_offset) {
    if (offset < -1 || offset >= INT_MAX) {
        return false;
    }
    ctor_offset = offset >= 0 ? static_cast<int>(offset + 1) : -1;
    return true;
}

//! Returns true if a context stack offset read from a blob is valid (qore#6265)
static inline bool qore_aot_valid_context_stack_offset(int64_t offset) {
    return offset >= 0 && offset <= INT_MAX;
}

//! Returns the serialized size in bytes of a single source line number in the given blob
static inline unsigned qore_aot_line_size(const QoreAOTBinaryReader& reader) {
    return reader.getHeader().version >= 11 ? 4 : 2;
}

//! Returns true if an AOT type path contains a type parameter of a generic function or method signature
/** such a type parameter is serialized without its owner, since the path of a signature is not stable; it can only
    be resolved with the signature that owns it (see QoreAOTTypeResolver::resolveForSignature())
*/
static inline bool qore_aot_type_path_has_signature_type_param(const char* type_path) {
    return type_path && strstr(type_path, "typeparam<,") != nullptr;
}

//! Sets the signature whose type parameters the type paths of a default value of its parameter use (issue #5928)
/** A default value is read as an expression tree (VT_EXPR_NATIVE), whose readers resolve type paths without the
    callable that owns them; while one is set, QoreAOTTypeResolver::resolve() resolves a path with a signature type
    parameter with it
*/
class QoreAOTDefaultTypeParamSignatureHelper {
public:
    DLLLOCAL QoreAOTDefaultTypeParamSignatureHelper(const UserSignature* sig);
    DLLLOCAL ~QoreAOTDefaultTypeParamSignatureHelper();

    QoreAOTDefaultTypeParamSignatureHelper(const QoreAOTDefaultTypeParamSignatureHelper&) = delete;
    QoreAOTDefaultTypeParamSignatureHelper& operator=(const QoreAOTDefaultTypeParamSignatureHelper&) = delete;

private:
    const UserSignature* old;
};

//! Returns a regex substitution operator node read from an AOT image (issue #5947), or NOTHING with an error
DLLLOCAL QoreValue qore_aot_make_regex_subst(const char* pattern, const char* replacement, int64_t options,
        bool global, QoreValue operand, std::string& error);

//! Returns a transliteration operator node read from an AOT image (issue #5947)
DLLLOCAL QoreValue qore_aot_make_transliteration(const char* source, const char* target, QoreValue operand);

//! Returns true if a string of a regex substitution or transliteration can be written as a string reference
/** a string reference is read as a C string, which ends at a NUL character
*/
static inline bool qore_aot_regex_string_ok(const QoreString* str) {
    return !str || strlen(str->c_str()) == str->size();
}

//! Type resolver: maps type path strings back to const QoreTypeInfo* pointers at runtime
/** In batch mode (multiple AOT blobs registered into one Program),
    every session's methods reference the same builtin types (`string`,
    `*hash<auto>`, etc.) — without a shared cache, each session redoes
    the linear-scan against the 60-entry builtin table plus the
    namespace-walk for class types.  On qwf (132 sessions, ~3.3M param
    type lookups) this is ~77% of `deserializeMethods`.

    `QoreAOTBinaryMultiDeserializer` creates one cache map and hands
    its pointer to every session via `setSharedCache()`.  Each
    session's resolve() then reads/writes the same map, so each path
    is looked up at most once per batch. */
class QoreAOTTypeResolver {
    using cache_t = std::unordered_map<std::string, const QoreTypeInfo*>;

    QoreProgram* pgm;
    cache_t owned_cache;
    cache_t* cache_ptr = &owned_cache;  // default: own our own cache
    const UserSignature* signature_type_param_owner = nullptr;

public:
    explicit QoreAOTTypeResolver(QoreProgram* pgm) : pgm(pgm) {}

    //! Resolve a type path string to a QoreTypeInfo pointer
    /** @param path the type path (from QoreTypeInfo::getPath())
        @param error receives error message on failure
        @return the resolved type, or nullptr on failure
    */
    const QoreTypeInfo* resolve(const char* path, std::string& error);

    //! Resolve a type path containing callable-owned type parameters.
    /** Signature-owned type parameters cannot use the shared path cache because
        equal serialized paths belong to distinct UserSignature instances.

        @param path the serialized type path
        @param error receives an error message on failure
        @param signature the callable that owns any signature type parameters
        @return the resolved type, or nullptr on failure
    */
    const QoreTypeInfo* resolveForSignature(const char* path, std::string& error,
        const UserSignature* signature);

    //! Swap in a caller-owned cache (for cross-session sharing).
    //! The caller must keep the map alive for the resolver's lifetime.
    void setSharedCache(cache_t* shared) { cache_ptr = shared ? shared : &owned_cache; }

    //! Returns the Program used for program-local type and class resolution.
    QoreProgram* getProgram() const { return pgm; }

private:
    const QoreTypeInfo* resolveBuiltin(const char* path);
    const QoreTypeInfo* resolveClassType(const char* path);
    const QoreTypeInfo* resolveHashDeclType(const char* path);
    const QoreTypeInfo* resolveEnumType(const char* path);
    const QoreTypeInfo* resolveTypeParameterType(const char* path);
    const QoreTypeInfo* resolveUnionShorthandType(const char* path);
    const QoreTypeInfo* resolveStructuredComplexType(const char* path);
    const QoreTypeInfo* resolveComplexType(const char* path);
};

//! Serialize the namespace tree metadata into binary sections
/** Writes all namespace structure sections (NAMESPACES, CLASSES, HASHDECLS,
    ENUMS, TYPEDEFS, CONSTANTS, GLOBALS, FUNCTIONS, METHODS) into the
    binary writer. Only user-defined (non-builtin) items are serialized.

    @param writer the binary writer to write to
    @param root_ns pointer to the root namespace private data
    @param module_name optional module name; when provided, only items belonging to this module are
           serialized (items from reexported dependencies are filtered out)
    @param keep_modules optional allow-list of module names; items in those modules are always kept
    @param compile_file optional per-file filter (Phase 4 slice 4); when
           provided, only items whose AST declaration location matches
           the given file path are serialized — used for per-file
           `.qo` metadata fragments
    @param compile_files optional multi-file filter; when provided, only
           items whose AST declaration location appears in the set are
           serialized — used for aggregate script metadata
    @param shared_const_reverse_map optional immutable program-wide constant
           map to reuse instead of rebuilding it for this serialization
    @param error optional output diagnostic; set on failure with enough
           owner/source/expression context to fix the unsupported lowering
    @return true on success, false if serialization failed
*/
bool serializeNamespaceTree(QoreAOTBinaryWriter& writer, qore_ns_private* root_ns,
    const char* module_name = nullptr,
    const std::unordered_set<std::string>* keep_modules = nullptr,
    const char* compile_file = nullptr,
    std::string* error = nullptr,
    const std::unordered_set<std::string>* compile_files = nullptr,
    const AOTConstantReverseMap* shared_const_reverse_map = nullptr);

//! Serialize the optional SYMBOL_INDEX section.
/** The section is advisory metadata for build tools and future linkers. It is
    not required by the runtime loader, and absence of the section is valid for
    older `.qo` files.

    @param writer the binary writer to write to
    @param root_ns pointer to the root namespace private data
    @param module_name optional module name filter matching serializeNamespaceTree()
    @param keep_modules optional allow-list matching serializeNamespaceTree()
    @param compile_file optional single-source filter matching serializeNamespaceTree()
    @param native_symbol_map optional Qore body key -> LLVM/native symbol map
    @param init_native_symbol_map optional init function key -> LLVM/native symbol map
    @param func_slots optional compiled slot identities used to emit advisory call imports
    @param error optional output diagnostic
    @param compile_files optional multi-source filter matching serializeNamespaceTree()
    @param fast_entry_map optional resolved variant -> native fast-entry ABI/effect metadata
    @return true on success, false on cancellation or serialization failure
*/
bool serializeSymbolIndex(QoreAOTBinaryWriter& writer, qore_ns_private* root_ns,
    const char* module_name = nullptr,
    const std::unordered_set<std::string>* keep_modules = nullptr,
    const char* compile_file = nullptr,
    const std::unordered_map<std::string, std::string>* native_symbol_map = nullptr,
    const std::unordered_map<std::string, std::string>* init_native_symbol_map = nullptr,
    const std::vector<AOTCompiledFuncWithSlots>* func_slots = nullptr,
    std::string* error = nullptr,
    const std::unordered_set<std::string>* compile_files = nullptr,
    const std::unordered_map<const AbstractQoreFunctionVariant*, QoreAOTFastEntryIndexInfo>*
        fast_entry_map = nullptr,
    const QoreAOTBodyContractDependencyMap* body_contract_imports = nullptr);

//! Read the optional SYMBOL_INDEX section.
/** @return true on success or if the section is absent, false on corrupt data
*/
bool readSymbolIndex(const QoreAOTBinaryReader& reader, QoreAOTSymbolIndex& index,
    std::string& error);

//! Read the optional CALL_RELOCATIONS section.
/** @return true on success or if the section is absent, false on corrupt data
*/
bool readCallRelocations(const QoreAOTBinaryReader& reader, QoreAOTCallRelocations& relocs,
    std::string& error);

const char* qoreAOTSymbolKindName(QoreAOTSymbolKind kind);
const char* qoreAOTDependencyClassName(QoreAOTDependencyClass dependency_class);
const char* qoreAOTCallRelocationTargetKindName(QoreAOTCallRelocationTargetKind kind);

//! Serialize module dependencies into the DEPENDENCIES binary section
/** Writes all module dependencies (including reexport) so they can be loaded
    before deserializing the namespace tree in strip-source mode.

    @param writer the binary writer to write to
    @param dependencies vector of dependency module names
*/
void serializeDependencies(QoreAOTBinaryWriter& writer, const std::vector<std::string>& dependencies);

//! Read module dependencies from binary metadata
/** Reads the DEPENDENCIES section from serialized binary metadata.
    This should be called before deserializeIntoProgram() to load dependencies
    that are needed for namespace tree deserialization (e.g., base classes).

    @param data pointer to the binary metadata blob
    @param size size of the binary metadata blob
    @param dependencies receives the list of dependency module names
    @param error receives error message on failure
    @return true on success, false on failure
*/
bool readDependencies(const uint8_t* data, uint32_t size, std::vector<std::string>& dependencies, std::string& error);
bool readDependencies(const QoreAOTBinaryReader& reader, std::vector<std::string>& dependencies,
        std::string& error);

//! Optional version constraints, separate from the provider names used for linking and imports.
void serializeModuleVersions(QoreAOTBinaryWriter& writer, const std::vector<std::string>& specs);
bool readModuleVersions(const QoreAOTBinaryReader& reader, std::vector<std::string>& specs, std::string& error);

//! Serialize direct namespace-import dependencies into the IMPORT_DEPENDENCIES section
/** DEPENDENCIES contains every provider required by compiled metadata/code. This narrower list contains only
    source-level module directives that succeeded at compile time and whose namespaces must be merged into the
    AOT module's private Program.
*/
void serializeImportDependencies(QoreAOTBinaryWriter& writer,
        const std::vector<std::string>& dependencies);

//! Read the optional direct namespace-import dependency list
/** @param present set to true when the metadata contains IMPORT_DEPENDENCIES; false selects legacy behavior
    @return true on success or if the section is absent, false on corrupt data
*/
bool readImportDependencies(const QoreAOTBinaryReader& reader,
        std::vector<std::string>& dependencies, bool& present, std::string& error);
bool readImportDependencies(const uint8_t* data, uint32_t size,
        std::vector<std::string>& dependencies, bool& present, std::string& error);

//! Collect the set of source files that contributed user declarations to the
//! program rooted at @p ns (used by the single-file `-L` preload to avoid
//! re-registering declarations the target parse already produced).
/** @param ns root namespace to walk recursively
    @param files receives the (raw, parse-recorded) source file paths
*/
void collectDeclaredSourceFiles(qore_ns_private* ns, std::unordered_set<std::string>& files);

//! Serialize reexported module names into the REEXPORT_MODULES binary section
/** Writes the list of modules that should be reexported when this module is imported.
    When a compiled module is loaded as a binary module, the reexport mechanism from
    \%requires(reexport) must be preserved so that dependency namespaces (especially
    system classes from binary modules) are made available to importing programs.

    @param writer the binary writer to write to
    @param reexport_modules vector of module names to reexport
*/
void serializeReexportModules(QoreAOTBinaryWriter& writer, const std::vector<std::string>& reexport_modules);

//! Read reexported module names from binary metadata
/** Reads the REEXPORT_MODULES section from serialized binary metadata.

    @param data pointer to the binary metadata blob
    @param size size of the binary metadata blob
    @param reexport_modules receives the list of reexported module names
    @param error receives error message on failure
    @return true on success, false on failure
*/
bool readReexportModules(const uint8_t* data, uint32_t size, std::vector<std::string>& reexport_modules, std::string& error);
bool readReexportModules(const QoreAOTBinaryReader& reader, std::vector<std::string>& reexport_modules,
        std::string& error);

//! Serialize the per-Program %prepend-module-path / %append-module-path lists
//! into MODULE_PATH_PREPEND / MODULE_PATH_APPEND sections (if non-empty).
//! Also ORs `QORE_AOT_FEAT_MODULE_PATH_LISTS` into `feature_flags` when any list has entries.
/** Wire format per section: `u32 count` followed by `count × StringRef`.
    Readers without the feature bit set see empty lists (back-compat).
    @param writer the binary writer to emit sections into
    @param prepended the expanded %prepend-module-path list (front = most-recently-added)
    @param appended the expanded %append-module-path list (insertion order)
    @param feature_flags in/out bitset; gets `QORE_AOT_FEAT_MODULE_PATH_LISTS` OR'd in when needed
*/
void serializeModulePathLists(QoreAOTBinaryWriter& writer,
        const std::vector<std::string>& prepended,
        const std::vector<std::string>& appended,
        uint64_t& feature_flags);

//! Serialized `%module-cmd(<module>) <command>` directive.
struct AOTModuleCommand {
    std::string module;
    std::string command;
    //! true if the restricting parse options in force at the directive are recorded (v37 and later)
    bool has_options = false;
    //! the low 64 bits of the restricting parse options in force at the directive
    int64_t options_lo = 0;
    //! the high 64 bits of the restricting parse options in force at the directive
    int64_t options_hi = 0;
};

//! Serialize `%module-cmd` directives into the MODULE_COMMANDS section.
/** Wire format: `u32 count`, then `count × (module StringRef, command StringRef, u64 options_lo, u64 options_hi)`
    (the two options words are v37; before it an entry was the two string references only).
    `feature_flags` is ORed with `QORE_AOT_FEAT_MODULE_COMMANDS` when commands are emitted.
*/
void serializeModuleCommands(QoreAOTBinaryWriter& writer,
        const std::vector<AOTModuleCommand>& commands,
        uint64_t& feature_flags);

//! Read serialized `%module-cmd` directives from MODULE_COMMANDS.
bool readModuleCommands(const QoreAOTBinaryReader& reader,
        std::vector<AOTModuleCommand>& commands,
        std::string& error);

//! Read serialized `%module-cmd` directives from a raw metadata blob.
bool readModuleCommands(const uint8_t* data, uint32_t size,
        std::vector<AOTModuleCommand>& commands,
        std::string& error);

//! Read the MODULE_PATH_PREPEND / MODULE_PATH_APPEND sections (if present).
/** Populates `prepended` and `appended` from the blob.  Returns true on success
    (including the case where the sections are absent — this is back-compat for
    old blobs predating QORE_AOT_FEAT_MODULE_PATH_LISTS).  On failure sets `error`
    and returns false.
*/
bool readModulePathLists(const QoreAOTBinaryReader& reader,
        std::vector<std::string>& prepended,
        std::vector<std::string>& appended,
        std::string& error);

//! data+size convenience overload of readModulePathLists
bool readModulePathLists(const uint8_t* data, uint32_t size,
        std::vector<std::string>& prepended,
        std::vector<std::string>& appended,
        std::string& error);

//! Merge the given prepended/appended path lists onto a target Program's per-Program
//! search-path lists with silent dedup.  Used by the AOT runtime to apply a blob's
//! %prepend-module-path / %append-module-path state to the freshly created Program
//! BEFORE dependency modules load.
void applyModulePathListsToProgram(QoreProgram* pgm,
        const std::vector<std::string>& prepended,
        const std::vector<std::string>& appended);

//! Serialize program-level metadata into the PROGRAM_METADATA binary section
/** Writes exec-class name and other program-level settings.
    @param writer the binary writer to write to
    @param exec_class_name the exec-class name (empty string if not set)
*/
void serializeProgramMetadata(QoreAOTBinaryWriter& writer, const char* exec_class_name);

//! Read program-level metadata from binary metadata
/** Reads the PROGRAM_METADATA section from serialized binary metadata.
    @param data pointer to the binary metadata blob
    @param size size of the binary metadata blob
    @param exec_class_name receives the exec-class name (empty if not set)
    @param error receives error message on failure
    @return true on success, false on failure (missing section is not an error)
*/
bool readProgramMetadata(const uint8_t* data, uint32_t size, std::string& exec_class_name, std::string& error);
bool readProgramMetadata(const QoreAOTBinaryReader& reader, std::string& exec_class_name, std::string& error);

//! Names the Program that loads an AOT module while the module's initialization runs in this thread
/** A source module is parsed with the restrictions of the Program loading it (see
    qore_get_inherited_module_parse_options()); an AOT module's Program inherits them from the Program named here,
    or from the current Program if none is named (see qore_aot_module_init_v3()).
*/
class QoreAOTModuleInitLoaderHelper {
public:
    DLLLOCAL QoreAOTModuleInitLoaderHelper(QoreProgram* loader);
    DLLLOCAL ~QoreAOTModuleInitLoaderHelper();

    DLLLOCAL QoreAOTModuleInitLoaderHelper(const QoreAOTModuleInitLoaderHelper&) = delete;
    DLLLOCAL QoreAOTModuleInitLoaderHelper& operator=(const QoreAOTModuleInitLoaderHelper&) = delete;

private:
    QoreProgram* old_loader;
};

//! returns the restrictions and permissions that a module inherits from the Program loading it
/** see QoreModuleManager::loadSeparatedModule(); \a exclude names the options the caller handles itself
*/
DLLLOCAL QoreParseOptions qore_get_inherited_module_parse_options(const QoreParseOptions& parent_po,
        const QoreParseOptions& exclude);

struct QoreModuleParseOptionMask;

//! returns the parse options that a user module loaded by \a p inherits from it, with the module parse option mask
//! applied; see QoreModuleParseOptionMask
/** \a p may be nullptr; \a exclude names the options the module does not inherit
*/
//! Names the functional domains that the module metadata record of an AOT module declares while the module's
//! initialization runs in this thread (qore#6351)
/** The module loader relieves the dependencies of a module loaded as library code with the domains of its record
    (QoreAOTModuleFileInfo::declared_domains), which it reads before the module is mapped; the initialization of the
    module named \a module refuses the module if its MODULE_DOMAINS section declares other domains: the record is
    damaged.  Only the first initialization of that module in the scope checks them.
*/
class QoreAOTModuleExpectedDomainsHelper {
public:
    DLLLOCAL QoreAOTModuleExpectedDomainsHelper(const char* module, int64 domains);
    DLLLOCAL ~QoreAOTModuleExpectedDomainsHelper();

    DLLLOCAL QoreAOTModuleExpectedDomainsHelper(const QoreAOTModuleExpectedDomainsHelper&) = delete;
    DLLLOCAL QoreAOTModuleExpectedDomainsHelper& operator=(const QoreAOTModuleExpectedDomainsHelper&) = delete;

private:
    std::string old_module;
    int64 old_domains;
    bool old_set;
};

//! Returns the parse options that the Program of AOT module \a feature inherits from the Program \a p loading it
/** A library module inherits none of them but PO_ENABLE_DEBUG (qore#6874), if the innermost module load of the thread
    is the load of \a feature; otherwise the module inherits the restrictions of \a p
*/
DLLLOCAL QoreParseOptions qore_get_masked_module_parse_options(QoreProgram* p, const QoreParseOptions& exclude,
        const QoreModuleParseOptionMask& mask, const char* feature);

//! Returns true if \a po, the options of a module's Program, or the code that loads the module restrict anything
/** The one test for whether a failed initialization can have restrictions as its reason
    (design/aot-optional-module-variants.md); the restrictions that the module sets itself count, too (fails closed)
*/
DLLLOCAL bool qore_load_has_restrictions(const QoreParseOptions& po);

//! Returns true if the innermost module load of the thread is the load of compiled module \a feature as library code
/** The one test of the initialization of a compiled module for whether it is library code (qore#6874): its inherited
    options (qore_get_masked_module_parse_options()), the restrictions of the calling code that a module that is not
    library code takes (qore#8119, qore#7860) and the domains that its header declares; an initialization outside
    its own load is not library code (fails closed)
*/
DLLLOCAL bool qore_module_load_is_own_library_load(const char* feature);

//! Returns true if the innermost module load of the thread is the load of compiled module \a feature as a dependency
//! of a library AOT module before that module's initialization (qore#6874)
/** Such a dependency is required by the library module's compiled code, not by the code that loads the library
    module: it takes none of the restrictions of the calling code (qore#7860), as its inherited options do not
    (qore_get_masked_module_parse_options()); an initialization outside its own load is not such a dependency (fails
    closed)
*/
DLLLOCAL bool qore_module_load_is_own_library_aot_dependency(const char* feature);

//! Serialize the functional domains that the code of a Program uses into the FUNCTIONAL_DOMAIN section
/** Nothing is written if \a dom is empty.  Loading an AOT module checks the restrictions of the Program loading it
    against these domains, as parsing the module's source does (issue #5556).
*/
void serializeFunctionalDomain(QoreAOTBinaryWriter& writer, const QoreParseOptions& dom);

//! Read the functional domains recorded in the FUNCTIONAL_DOMAIN section; empty if there is no such section
bool readFunctionalDomain(const QoreAOTBinaryReader& reader, QoreParseOptions& dom, std::string& error);

//! Serialize the functional domains that a user module declares in its module header (\c domains) into the
//! MODULE_DOMAINS section; nothing is written if \a dom is QDOM_DEFAULT
void serializeModuleDomains(QoreAOTBinaryWriter& writer, int64 dom);

//! Read the functional domains recorded in the MODULE_DOMAINS section; QDOM_DEFAULT if there is no such section
bool readModuleDomains(const QoreAOTBinaryReader& reader, int64& dom, std::string& error);

//! Serialize the time zone that the code sets with `%set-time-zone` (the directive's argument: a region name or a UTC
//! offset) into the TIME_ZONE section, with \a after_module_header true if the directive follows the header of a
//! module, whose \c domains can have removed the restriction the loader checks it against; nothing is written if
//! \a zone is empty (qore#6270)
void serializeTimeZone(QoreAOTBinaryWriter& writer, const std::string& zone, bool after_module_header,
        bool trusted_only = false);

//! Read the time zone recorded in the TIME_ZONE section and whether its directive follows the header of a module;
//! an empty zone if there is no such section
bool readTimeZone(const QoreAOTBinaryReader& reader, std::string& zone, bool& after_module_header,
        bool& trusted_only, std::string& error);

//! Serialize producer/build metadata into the BUILD_INFO binary section.
/** Wire format: u32 count, then count x (StringRef key, StringRef value).
    The section is informational only; runtimes can ignore it safely.
*/
void serializeBuildInfo(QoreAOTBinaryWriter& writer,
        const std::vector<std::pair<std::string, std::string>>& info);

//! Filesystem metadata used to avoid hashing an unchanged AOT source file.
struct QoreAOTSourceStatFingerprint {
    uint64_t size = 0;       //!< source size in bytes
    uint64_t mtime_ns = 0;   //!< source modification time in nanoseconds since the Unix epoch
};

//! Read the current filesystem fingerprint for a source file.
/** @param path source file path; the caller must perform any required sandbox policy check
    @param fingerprint receives the source fingerprint on success
    @return true for a regular file with a representable size and modification time, false otherwise
*/
bool getAOTSourceStatFingerprint(const char* path, QoreAOTSourceStatFingerprint& fingerprint);

//! Read the source fingerprint recorded in an AOT binary written by an earlier qcc
/** qcc no longer writes the section: an artifact's bytes must not depend on its source file's modification time.

    @param reader opened AOT binary reader
    @param fingerprint receives the recorded source fingerprint on success
    @return true when both fingerprint fields are present and valid, false otherwise
*/
bool readAOTSourceStatFingerprint(const QoreAOTBinaryReader& reader,
        QoreAOTSourceStatFingerprint& fingerprint);

//! A top-level statement of a script fragment's source that the fragment does not carry
/** Script fragments (`qcc -c`) carry declarations, functions and the initializers of global variables, but never
    their sources' top-level statements: no host runs them, so an executable linked from fragments silently skips
    them.  A fragment records each such statement that would execute code in its optional
    QoreAOTSectionType::UNRUN_TOP_LEVEL_CODE section, so that a link can refuse it instead.
*/
struct QoreAOTUnrunTopLevelStatement {
    std::string file;         //!< the source file of the statement
    int32_t line = 0;         //!< the first line of the statement
    std::string description;  //!< what the statement is, e.g. "top-level local variable initialization"
    //! for a call of a function without arguments (e.g. <tt>main();</tt>), the function's namespace-qualified name
    //! (without a leading \c "::"), otherwise empty: an executable whose entry function it is makes that very call
    std::string call;
};

//! Serialize the top-level statements of a script fragment's sources that the fragment does not carry
/** Nothing is written for an empty list; older runtimes ignore the unknown optional section.

    @param writer AOT binary writer receiving the section
    @param statements the statements
*/
void serializeAOTUnrunTopLevelCode(QoreAOTBinaryWriter& writer,
        const std::vector<QoreAOTUnrunTopLevelStatement>& statements);

//! Read the top-level statements a script fragment does not carry from an AOT binary
/** @param reader opened AOT binary reader
    @param statements receives the recorded statements; empty if the section is absent
    @param error receives the reason on failure

    @return true on success (including when the section is absent), false if the section is malformed
*/
bool readAOTUnrunTopLevelCode(const QoreAOTBinaryReader& reader,
        std::vector<QoreAOTUnrunTopLevelStatement>& statements, std::string& error);

//! Read producer/build metadata from an opened binary reader.
bool readBuildInfo(const QoreAOTBinaryReader& reader,
        std::vector<std::pair<std::string, std::string>>& info,
        std::string& error);

//! data+size convenience overload of readBuildInfo
bool readBuildInfo(const uint8_t* data, uint32_t size,
        std::vector<std::pair<std::string, std::string>>& info,
        std::string& error);

/** Read embedded source from an AOT binary metadata blob without full deserialization.
    @param data pointer to the metadata blob
    @param size size of the metadata blob
    @param source receives the embedded source text (empty if not present)
    @param source_len receives the embedded source length
    @param error receives error message on failure
    @return true on success, false on failure
*/
bool readEmbeddedSource(const uint8_t* data, uint32_t size, const char*& source, size_t& source_len,
    std::string& error);

// ---- Slot Map Serialization (Phase 5) ----

//! AOTExprKind::DOT_EVAL_TARGET flag: a pseudo-method call
constexpr uint8_t QORE_AOT_DOT_EVAL_TARGET_PSEUDO = (1 << 0);
//! AOTExprKind::DOT_EVAL_TARGET flag: the call is dispatched by name; the class, method and variant recorded are those
//! resolved at parse time, used only by the check of the call's target (issue #5824)
constexpr uint8_t QORE_AOT_DOT_EVAL_TARGET_NAME_DISPATCH = (1 << 1);
//! AO v51 (#6805): kind 35 and direct/invoke instruction groups 14/15 store the parsed method family here.
//! A bound family appends its declaring-class StringRef even when overload selection is deferred.
//! The name-dispatch bit belongs only to slot records for the separate CheckCallTarget operation.
constexpr uint8_t QORE_AOT_DOT_EVAL_TARGET_INSTANCE = 0x04;
constexpr uint8_t QORE_AOT_DOT_EVAL_TARGET_STATIC = 0x08;
constexpr uint8_t QORE_AOT_DOT_EVAL_TARGET_FAMILY = 0x0c;

inline bool qore_aot_valid_dot_target_flags(uint8_t flags, bool slot) {
    const uint8_t allowed = QORE_AOT_DOT_EVAL_TARGET_PSEUDO | QORE_AOT_DOT_EVAL_TARGET_FAMILY
        | (slot ? QORE_AOT_DOT_EVAL_TARGET_NAME_DISPATCH : 0);
    return !(flags & ~allowed) && (flags & QORE_AOT_DOT_EVAL_TARGET_FAMILY) != QORE_AOT_DOT_EVAL_TARGET_FAMILY;
}


enum class AOTExprKind : uint8_t {
    UNSUPPORTED        = 0,   //!< Compile-time-only invalid marker; never serialized in new AOT output
    FUNC_CALL          = 1,   //!< Regular function call: ref1=function_name
    SELF_METHOD_CALL   = 2,   //!< Self method call: ref1=class_path, ref2=method_name
    STATIC_METHOD_CALL = 3,   //!< Static method call: ref1=class_path, ref2=method_name
    NEW_OBJECT         = 4,   //!< New object constructor: ref1=class_name
    RUNTIME_CONST_REF  = 5,   //!< Runtime constant reference: ref1=const_name
    SELF_VARREF        = 6,   //!< Self variable reference (self keyword)
    LOCAL_VARREF       = 7,   //!< Local variable reference: ref1=local_slot_index (as string)
    GLOBAL_VARREF      = 8,   //!< Global variable reference: ref1=global_slot_index or "name:<global-name>"
    CONST_NUMBER       = 9,   //!< Number constant: ref1=string representation,
                              //!< ref2=precision from QORE_AOT_NUMBER_PRECISION_VERSION
    CONST_BINARY       = 10,  //!< Binary constant: ref1=hex-encoded bytes
    CLOSURE_CREATE     = 11,  //!< Closure/lambda: ref1=enclosing class name (empty if none)
    CALL_REF           = 12,  //!< Call reference call: ref1=function_name (if function ref)
    OBJ_METHOD_REF     = 13,  //!< Object method reference: ref1=method_name
    STATIC_VARREF      = 14,  //!< Static class variable: ref1=class_path, ref2=var_name
    SCOPED_NEW_OBJECT  = 15,  //!< Scoped new object: ref1=class_name
    HASHDECL_NEW       = 16,  //!< Hashdecl construction: ref1=hashdecl_path
    COMPLEX_HASH_NEW   = 17,  //!< Complex hash construction: ref1=type_path
    COMPLEX_LIST_NEW   = 18,  //!< Complex list construction: ref1=type_path
    CONST_ENUM         = 19,  //!< Enum constant: ref1=enum_path, ref2=member_name
    CONST_STRING       = 20,  //!< String constant: ref1=string content
    HASH_LITERAL       = 21,  //!< Hash literal: num_pairs(u8) + [key_str(stringref) + value(AOTExprKind)] * N
    HASH_DEREF         = 22,  //!< Hash/object dereference: [type_path if QORE_AOT_FEAT_HASH_DEREF_TYPEINFO] + left(AOTExprKind) + right(AOTExprKind)
    PARSE_REF          = 23,  //!< Parse reference (\var): [type_path if QORE_AOT_FEAT_PARSE_REF_TYPE] + inner_lvalue(AOTExprKind)
    CAST_HASHDECL      = 24,  //!< Hashdecl cast: ref1=hashdecl_path, u8 or_nothing, u8 has_inner, inner?
    CAST_COMPLEX_HASH  = 25,  //!< Complex hash cast: ref1=type_path, u8 or_nothing, u8 has_inner, inner?
    CAST_COMPLEX_LIST  = 26,  //!< Complex list cast: ref1=type_path, u8 or_nothing, u8 has_inner, inner?
    CAST_CLASS         = 27,  //!< Class cast: ref1=class_path, u8 or_nothing, u8 has_inner, inner?
    CAST_ENUM          = 28,  //!< Enum cast: ref1=enum_path, u8 or_nothing, u8 has_inner, inner?
    CONST_INT          = 29,  //!< Integer constant: i64 value (8 bytes LE)
    CONST_FLOAT        = 30,  //!< Float constant: f64 value (8 bytes LE, IEEE 754)
    CONST_BOOL         = 31,  //!< Boolean constant: u8 value (0 or 1)
    CONST_NOTHING      = 32,  //!< Nothing constant: no data
    LIST_LITERAL       = 33,  //!< List literal: count(u8) + [value(AOTExprKind)] * N
    CONST_NULL         = 34,  //!< NULL constant: no data
    DOT_EVAL_TARGET    = 35,  //!< Receiver class, encoded method, flags, and declaring class when bound
    FUNC_CALL_REF      = 36,  //!< Function call reference (\func): ref1=function_name
    BOUND_METHOD_REF   = 37,  //!< Bound method reference (\method): ref1=class_path, ref2=method_name
    STATIC_METHOD_REF  = 38,  //!< Static method reference (\Class::method): ref1=class_path, ref2=method_name
    SELF_METHOD_REF    = 39,  //!< Self method reference (\self.method): ref1=method_name
    OBJ_METHOD_REF_EXPR = 40, //!< Object method reference (\obj.method): ref1=method_name + inline child expr
    CONST_VALUE        = 41,  //!< Serialized QoreValue constant: QoreAOTValueTag payload
    PLUS               = 42,  //!< Plus operator: u8 timeout flags + left(AOTExprKind) + right(AOTExprKind)
    SQUARE_BRACKET     = 43,  //!< Square-bracket operator: left(AOTExprKind) + right(AOTExprKind)
    PARSE_HASH         = 44,  //!< Parse hash: count(u8) + [key(AOTExprKind) + value(AOTExprKind)] * N
    EXISTS             = 45,  //!< Exists operator: operand(AOTExprKind)
    IMPLICIT_ARG       = 46,  //!< Implicit argument reference: offset(i64), -1 for argv
    MINUS              = 47,  //!< Minus operator: u8 timeout flags + left(AOTExprKind) + right(AOTExprKind)
    KEYS               = 48,  //!< Keys operator: operand(AOTExprKind)
    MULTIPLY           = 49,  //!< Multiplication operator: left(AOTExprKind) + right(AOTExprKind)
    DIVIDE             = 50,  //!< Division operator: left(AOTExprKind) + right(AOTExprKind)
    MODULO             = 51,  //!< Modulo operator: left(AOTExprKind) + right(AOTExprKind)
    IMPLICIT_ELEM      = 52,  //!< Implicit element reference ($#): no data
    INSTANCEOF         = 53,  //!< Instanceof operator: ref1=type_path + operand(AOTExprKind)
    REGEX_MATCH        = 54,  //!< Regex match operator: pattern(stringref) + options(i64, incl. QRE_GLOBAL) + operand(AOTExprKind)
    REGEX_NMATCH       = 55,  //!< Regex negative match operator: pattern(stringref) + options(i64, incl. QRE_GLOBAL) + operand(AOTExprKind)
    REGEX_EXTRACT      = 56,  //!< Regex extract operator: pattern(stringref) + options(i64, incl. QRE_GLOBAL) + operand(AOTExprKind)
    PRE_INC            = 57,  //!< Pre-increment operator: lvalue(AOTExprKind)
    PRE_DEC            = 58,  //!< Pre-decrement operator: lvalue(AOTExprKind)
    POST_INC           = 59,  //!< Post-increment operator: lvalue(AOTExprKind)
    POST_DEC           = 60,  //!< Post-decrement operator: lvalue(AOTExprKind)
    LOG_EQ             = 61,  //!< Logical equality operator: left(AOTExprKind) + right(AOTExprKind)
    LOG_NE             = 62,  //!< Logical not-equals operator: left(AOTExprKind) + right(AOTExprKind)
    LOG_NOT            = 63,  //!< Logical not operator: operand(AOTExprKind)
    TRIM               = 64,  //!< Trim operator: lvalue(AOTExprKind)
    CHOMP              = 65,  //!< Chomp operator: lvalue(AOTExprKind)
    POP                = 66,  //!< Pop operator: lvalue(AOTExprKind)
    SHIFT              = 67,  //!< Shift operator: lvalue(AOTExprKind)
    PUSH               = 68,  //!< Push operator: lvalue(AOTExprKind) + value(AOTExprKind)
    UNSHIFT            = 69,  //!< Unshift operator: lvalue(AOTExprKind) + value(AOTExprKind)
    ELEMENTS           = 70,  //!< Elements operator: operand(AOTExprKind)
    DELETE             = 71,  //!< Delete operator: lvalue(AOTExprKind)
    REMOVE             = 72,  //!< Remove operator: lvalue(AOTExprKind)
    BACKGROUND         = 73,  //!< Background operator: operand(AOTExprKind)
    CONTEXT_REF        = 74,  //!< Context member reference: member(stringref)
    CONTEXT_ROW        = 75,  //!< Current context row reference: no data
    COMPLEX_CONTEXT_REF = 76, //!< Named context member reference: name(stringref) + member(stringref) + stack_offset(i64)
    NULL_COAL          = 77,  //!< Null coalescing operator: left(AOTExprKind) + right(AOTExprKind)
    VALUE_COAL         = 78,  //!< Value coalescing operator: left(AOTExprKind) + right(AOTExprKind)
    QUESTION           = 79,  //!< Ternary operator: condition + true expression + false expression
    FOLDL              = 80,  //!< Fold-left operator: fold expression + source expression
    FOLDR              = 81,  //!< Fold-right operator: fold expression + source expression
    MAP                = 82,  //!< Map operator: map expression + source expression
    MAP_SELECT         = 83,  //!< Map-select operator: map expression + source expression + where expression
    HASH_MAP_OP        = 84,  //!< Hash map operator: key expression + value expression + source expression
    HASH_MAP_SELECT_OP = 85,  //!< Hash map-select operator: key expression + value expression + source + where
    SELECT             = 86,  //!< Select operator: source expression + select expression
    LOG_LT             = 87,  //!< Logical less-than operator: left(AOTExprKind) + right(AOTExprKind)
    LOG_GT             = 88,  //!< Logical greater-than operator: left(AOTExprKind) + right(AOTExprKind)
    LOG_LE             = 89,  //!< Logical less-than-or-equals operator: left(AOTExprKind) + right(AOTExprKind)
    LOG_GE             = 90,  //!< Logical greater-than-or-equals operator: left(AOTExprKind) + right(AOTExprKind)
    LOG_AND            = 91,  //!< Logical AND operator: left(AOTExprKind) + right(AOTExprKind)
    LOG_OR             = 92,  //!< Logical OR operator: left(AOTExprKind) + right(AOTExprKind)
    CALLREF_CALL       = 93,  //!< Call reference call: callee expression + arguments
    RANGE              = 94,  //!< Range operator: left(AOTExprKind) + right(AOTExprKind)
    ASSIGN             = 95,  //!< Assignment operator: lvalue(AOTExprKind) + value(AOTExprKind)
    CAST_SCALAR        = 96,  //!< Scalar/identity cast: ref1=type_path, u8 or_nothing, u8 has_inner, inner?
    BIT_AND            = 97,  //!< Bitwise AND operator: left(AOTExprKind) + right(AOTExprKind)
    BIT_OR             = 98,  //!< Bitwise OR operator: left(AOTExprKind) + right(AOTExprKind)
    BIT_XOR            = 99,  //!< Bitwise XOR operator: left(AOTExprKind) + right(AOTExprKind)
    SHIFT_LEFT         = 100, //!< Left shift operator: left(AOTExprKind) + right(AOTExprKind)
    SHIFT_RIGHT        = 101, //!< Right shift operator: left(AOTExprKind) + right(AOTExprKind)
    SQUARE_BRACKET_RANGE = 102, //!< Range subscript operator: source + start + stop
    AST_EXPR           = 103, //!< Slot wrapper for a full inline expression that the runtime evaluates as an AST
                              //!< (a dot-eval expression; the expressions of find and context): the expression
                              //!< (AOTExprKind), with the arguments of a call at its root
    UNARY_MINUS        = 104, //!< Unary minus operator: operand(AOTExprKind)
    LOG_AEQ            = 105, //!< Logical absolute equality operator: left(AOTExprKind) + right(AOTExprKind)
    LOG_ANE            = 106, //!< Logical absolute not-equals operator: left(AOTExprKind) + right(AOTExprKind)
    COMPLEX_BUFFER_NEW = 107, //!< Complex buffer construction: type_path + init kind in expr streams; ref1=type_path, flags=init kind in slot maps
    ITERATE            = 108, //!< Iterate operator: source expression
    STREAMING          = 109, //!< Streaming operator: kind byte + predicate/count expression + source expression
    DEFERRED_STATIC_METHOD_REF = 110, //!< Deferred static method reference: ref1=class_path, ref2=method_name
    DEFERRED_FUNCTION_REF = 111, //!< Deferred function call reference: ref1=function_name
    // Compound-assignment operators: lvalue(AOTExprKind) + value(AOTExprKind).  Native encodings so
    // these expressions round-trip without the legacy EXPR_TREE fallback (e.g. as call args).
    PLUS_EQ            = 112, //!< += operator: lvalue(AOTExprKind) + value(AOTExprKind)
    MINUS_EQ           = 113, //!< -= operator: lvalue(AOTExprKind) + value(AOTExprKind)
    MULTIPLY_EQ        = 114, //!< *= operator: lvalue(AOTExprKind) + value(AOTExprKind)
    DIVIDE_EQ          = 115, //!< /= operator: lvalue(AOTExprKind) + value(AOTExprKind)
    MODULO_EQ          = 116, //!< %= operator: lvalue(AOTExprKind) + value(AOTExprKind)
    AND_EQ             = 117, //!< &= operator: lvalue(AOTExprKind) + value(AOTExprKind)
    OR_EQ              = 118, //!< |= operator: lvalue(AOTExprKind) + value(AOTExprKind)
    XOR_EQ             = 119, //!< ^= operator: lvalue(AOTExprKind) + value(AOTExprKind)
    SHL_EQ             = 120, //!< <<= operator: lvalue(AOTExprKind) + value(AOTExprKind)
    SHR_EQ             = 121, //!< >>= operator: lvalue(AOTExprKind) + value(AOTExprKind)
    //! the source location of the expression that follows (from format version 26): the location
    //! (qore_aot_write_source_location()) + the expression (AOTExprKind), which gets the location
    SOURCE_LOCATION    = 122,
    //! splice operator: lvalue + offset + length + new value (AOTExprKind each; NOTHING if absent)
    SPLICE             = 123,
    //! extract operator: lvalue + offset + length + new value (AOTExprKind each; NOTHING if absent)
    EXTRACT            = 124,
    //! regex substitution (=~ s///): pattern(stringref) + replacement(stringref) + options(i64) + global(u8)
    //! + lvalue(AOTExprKind)
    REGEX_SUBST        = 125,
    //! transliteration (=~ tr///): source(stringref) + target(stringref) + lvalue(AOTExprKind)
    TRANSLIT           = 126,
    //! Find expression (v34): mode byte (FindNode::Mode) + result expression + find-in expression + where expression
    FIND               = 127,
    CALLREF_CALL_NAMED = 128, //!< named call reference call (M4 phase 3): as CALLREF_CALL, then u8 name count + a
                              //!< string ref per argument name ("" for a positional argument)
    UNARY_PLUS         = 129, //!< Unary plus operator: operand(AOTExprKind) (qore#6229)
    BIT_NOT            = 130, //!< Binary not (~) operator: operand(AOTExprKind) (qore#6229)
    LOG_CMP            = 131, //!< Comparison (<=>) operator: left(AOTExprKind) + right(AOTExprKind) (qore#6229)
    //! list assignment operator: lvalue list (LIST_LITERAL; read as a parse list) + value(AOTExprKind) (qore#6229)
    LIST_ASSIGN        = 132,
    BACKQUOTE          = 133, //!< Backquote (shell command) expression: command(stringref) (qore#6302)
    //! read through a reference element (QoreReadReferenceOperatorNode): operand(AOTExprKind) (qore#6662)
    READ_REFERENCE     = 134,
    EXPR_TREE          = 0xFE, //!< Legacy recursive expression tree marker; rejected for new AOT output
    GENERIC_EVAL       = 0xFF //!< Legacy unsupported expression marker; rejected for new AOT output
};

//! Node kinds for recursive expression tree serialization (EXPR_TREE blobs)
/** Each node in the tree blob has: kind (u8), metadata (variable), num_children (u16), children (recursive).
    Metadata format varies by kind. Strings are u16-length-prefixed.
*/
enum class AOTExprNodeKind : uint8_t {
    // Leaf constants (0 children)
    EN_NOTHING       = 0,   //!< QoreValue nothing
    EN_NULL          = 1,   //!< QoreValue null
    EN_INT           = 2,   //!< i64 value
    EN_FLOAT         = 3,   //!< f64 value
    EN_STRING        = 4,   //!< u16 len + bytes
    EN_BOOL          = 5,   //!< u8 (0/1)
    EN_NUMBER        = 6,   //!< u16 len + bytes (string repr)
    EN_BINARY        = 7,   //!< u32 len + bytes

    // Leaf references (0 children)
    EN_LOCAL_VAR     = 10,  //!< u16 slot_index
    EN_GLOBAL_VAR    = 11,  //!< u16 name_len + bytes
    EN_SELF_REF      = 12,  //!< u16 name_len + bytes (member name)
    EN_STATIC_VAR    = 13,  //!< u16 class_len + bytes + u16 var_len + bytes
    EN_CONST_REF     = 14,  //!< u16 name_len + bytes (fully qualified)
    EN_CONTEXT_REF   = 15,  //!< u16 member_len + bytes (%member)
    EN_CONTEXT_ROW   = 16,  //!< whole current context row (%%)
    EN_COMPLEX_CONTEXT_REF = 17, //!< u16 ctx_len + bytes + u16 member_len + bytes + u32 stack_offset (%ctx:member)

    // Call nodes (children = args)
    EN_FUNC_CALL     = 20,  //!< u16 name_len + bytes; children = args
    EN_SELF_CALL     = 21,  //!< u16 class_len + bytes + u16 method_len + bytes; children = args
    EN_STATIC_CALL   = 22,  //!< u16 class_len + bytes + u16 method_len + bytes; children = args
    EN_DOT_EVAL      = 23,  //!< u16 method_len + bytes; children[0] = target, [1..] = args
    EN_NEW           = 24,  //!< u16 class_len + bytes; children = args
    EN_CALLREF_CALL  = 25,  //!< no metadata; children[0] = callref, [1..] = args
    EN_SCOPED_NEW    = 26,  //!< u16 class_len + bytes; children = args
    EN_CALLREF_CALL_NAMED = 27, //!< named call reference call (M4 phase 3): u16 name count + (u16 len + bytes) per
                                //!< argument name ("" for a positional argument); children as EN_CALLREF_CALL

    // Access operators (children = operands)
    EN_HASH_DEREF    = 30,  //!< children = [target, key_expr]
    EN_SQUARE_BRKT   = 31,  //!< children = [target, index_expr]

    // Unary operators (1 child = operand)
    EN_KEYS          = 40,  //!< no metadata
    EN_ELEMENTS      = 41,  //!< no metadata
    EN_EXISTS        = 42,  //!< no metadata
    EN_DELETE        = 43,  //!< no metadata
    EN_REMOVE        = 44,  //!< no metadata
    EN_BACKGROUND    = 45,  //!< no metadata
    EN_RESERVED_46   = 46,  //!< reserved for binary compatibility (previously EN_TYPEOF, no Qore operator)
    EN_TRIM          = 47,  //!< no metadata
    EN_CHOMP         = 48,  //!< no metadata
    EN_POP           = 49,  //!< no metadata
    EN_INSTANCEOF    = 50,  //!< u16 type_path_len + bytes
    EN_UNARY_MINUS   = 51,  //!< no metadata
    EN_UNARY_PLUS    = 52,  //!< no metadata
    EN_LOG_NOT       = 53,  //!< no metadata
    EN_BIT_NOT       = 54,  //!< no metadata
    EN_SHIFT         = 55,  //!< no metadata (shift list)
    EN_READ_REFERENCE = 56, //!< no metadata (read through a reference element, qore#6662)

    // Binary operators (2 children = [left, right])
    EN_PUSH          = 60,  //!< no metadata
    EN_UNSHIFT       = 61,  //!< no metadata
    EN_LIST_ASSIGN   = 62,  //!< no metadata
    EN_PLUS          = 63,  //!< u8 timeout flags (QORE_AOT_TIMEOUT_DATE_FLAG etc.)
    EN_MINUS         = 64,  //!< u8 timeout flags (QORE_AOT_TIMEOUT_DATE_FLAG etc.)
    EN_MULTIPLY      = 65,  //!< no metadata
    EN_DIVIDE        = 66,  //!< no metadata
    EN_MODULO        = 67,  //!< no metadata
    EN_SHIFT_LEFT    = 68,  //!< no metadata
    EN_SHIFT_RIGHT   = 69,  //!< no metadata
    EN_BIT_AND       = 70,  //!< no metadata
    EN_BIT_OR        = 71,  //!< no metadata
    EN_BIT_XOR       = 72,  //!< no metadata
    EN_LOG_CMP       = 73,  //!< no metadata (<=>)
    EN_LOG_AND       = 74,  //!< no metadata (&&)
    EN_LOG_OR        = 75,  //!< no metadata (||)
    EN_LOG_EQ        = 76,  //!< no metadata (==)
    EN_LOG_NE        = 77,  //!< no metadata (!=)
    EN_LOG_AEQ       = 78,  //!< no metadata (===)
    EN_LOG_ANE       = 79,  //!< no metadata (!==)
    EN_LOG_LT        = 80,  //!< no metadata (<)
    EN_LOG_GT        = 81,  //!< no metadata (>)
    EN_LOG_LE        = 82,  //!< no metadata (<=)
    EN_LOG_GE        = 83,  //!< no metadata (>=)
    EN_NULL_COAL     = 84,  //!< no metadata (??)
    EN_VAL_COAL      = 85,  //!< no metadata (?*)
    EN_QUESTION      = 86,  //!< 3 children: [cond, true_expr, false_expr]
    EN_RANGE         = 87,  //!< 3 children: [start, stop, step]

    // Regex operators (1 child = operand)
    EN_REGEX_MATCH   = 90,  //!< u16 pattern_len + bytes + i64 options (incl. QRE_GLOBAL)
    EN_REGEX_NMATCH  = 91,  //!< u16 pattern_len + bytes + i64 options (incl. QRE_GLOBAL)
    EN_REGEX_EXTRACT = 92,  //!< u16 pattern_len + bytes + i64 options (incl. QRE_GLOBAL)
    EN_REGEX_SUBST   = 93,  //!< u16 pat_len + bytes + u16 repl_len + bytes + i64 options + u8 global
    EN_TRANSLIT      = 94,  //!< u16 src_len + bytes + u16 tgt_len + bytes

    // Special nodes
    EN_OBJ_METH_REF  = 100, //!< u16 method_len + bytes; 1 child = target expr
    EN_SELF_METH_REF = 101, //!< u16 method_len + bytes; 0 children
    EN_CLOSURE       = 102, //!< u32 expr_slot_index; 0 children — references CLOSURE_CREATE expr slot
    EN_FUNC_REF      = 103, //!< u16 name_len + bytes; 0 children (function reference)
    EN_STATIC_METH_REF = 104, //!< u16 class_len + bytes + u16 method_len + bytes; 0 children
    EN_BOUND_METH_REF  = 105, //!< u16 class_len + bytes + u16 method_len + bytes; 0 children (bound to self)

    // Assignment (2 children = [lvalue, rvalue])
    EN_ASSIGN        = 110, //!< no metadata
    EN_PLUS_EQ       = 111, //!< no metadata
    EN_MINUS_EQ      = 112, //!< no metadata
    EN_MULTIPLY_EQ   = 113, //!< no metadata
    EN_DIVIDE_EQ     = 114, //!< no metadata
    EN_MODULO_EQ     = 115, //!< no metadata
    EN_AND_EQ        = 116, //!< no metadata
    EN_OR_EQ         = 117, //!< no metadata
    EN_XOR_EQ        = 118, //!< no metadata
    EN_SHL_EQ        = 119, //!< no metadata
    EN_SHR_EQ        = 120, //!< no metadata
    EN_PRE_INC       = 121, //!< 1 child (lvalue)
    EN_PRE_DEC       = 122, //!< 1 child (lvalue)
    EN_POST_INC      = 123, //!< 1 child (lvalue)
    EN_POST_DEC      = 124, //!< 1 child (lvalue)

    // Multi-child
    EN_EXTRACT       = 130, //!< 2-4 children: [lvalue, offset, [length, [new_val]]]
    EN_SPLICE        = 131, //!< 2-4 children: same as extract
    EN_PARSE_LIST    = 132, //!< N children (internal arg list)

    // Cast
    EN_CAST          = 140, //!< u16 type_path_len + bytes + u8 or_nothing; 1 child

    // Literal collections
    EN_LIST          = 150, //!< N children (list elements)
    EN_HASH          = 151, //!< u16 num_keys; for each: u16 key_len + bytes, then 1 child (value)

    // Implicit arguments ($1, $2, $#)
    EN_IMPLICIT_ARG  = 152, //!< i16 offset (-1 = $argv, 0 = $1, 1 = $2, ...); 0 children
    EN_IMPLICIT_ELEM = 153, //!< $# (implicit element index); 0 children

    // Reference to lvalue (\var)
    EN_REF_TO_LVALUE = 154, //!< 1 child (lvalue expression)

    // Parse-time hash literal (key expressions + value expressions)
    EN_PARSE_HASH    = 156, //!< u16 num_entries; for each: 1 child (key expr) + 1 child (value expr)

    // Square brackets range (x[m..n])
    EN_SQ_BRKT_RANGE = 155, //!< 3 children: [target, start, end]

    // List processing operators
    EN_MAP           = 160, //!< 2 children: [map_expr, source]
    EN_MAP_SELECT    = 161, //!< 3 children: [map_expr, source, where_expr]
    EN_HASH_MAP      = 162, //!< 3 children: [key_expr, val_expr, source]
    EN_HASH_MAP_SELECT = 163, //!< 4 children: [key_expr, val_expr, source, where_expr]
    EN_DATE          = 8,   //!< u8 is_relative + date data; 0 children
    EN_ENUM          = 9,   //!< u16 enum_path_len + bytes + u16 member_name_len + bytes; 0 children

    EN_FOLDL         = 164, //!< 2 children: [accumulator_expr, source]
    EN_FOLDR         = 165, //!< 2 children: [accumulator_expr, source]
    EN_ITERATE       = 166, //!< 1 child: [source]
    EN_STREAMING     = 167, //!< u8 kind; 2 children: [predicate_or_count, source]
    EN_FIND          = 168, //!< u8 mode; 3 children: [result_expr, find_expr, where_expr]
};

//! AOT context local slot flag: the slot is a Program top-level local (from QORE_AOT_LOCAL_BINDING_VERSION)
/** The slot record's ordinal field then holds the variable's index in the Program's top-level local list
    (UINT32_MAX if unknown) instead of a body-local ordinal.  A slot without this flag is never bound to a
    top-level local, so a function-local that shadows a top-level local with the same name and type keeps its
    own identity.
*/
constexpr uint8_t QORE_AOT_LOCAL_SLOT_TOP_LEVEL = 0x20;

//! AOT context local slot flag: the native code keeps the variable in native storage (from
//! QORE_AOT_NATIVE_LOCAL_FLAGS_VERSION)
/** Set for a parameter or a local variable of the function whose value the native code of the function's standard
    entry keeps in its own storage and does not read again from the stack of local variables, where a call with a
    frame has the variable too: a value set there, as by set_local_var_value(), is not seen by the code, which
    set_local_var_value() therefore refuses (issue #5890).  Never set for a closure-bound variable, \c self or
    \c argv.
*/
constexpr uint8_t QORE_AOT_LOCAL_SLOT_NATIVE_STORAGE = 0x40;
//! AOT context local slot flag: the value of the variable on the stack of local variables is not known to be its
//! value (from QORE_AOT_NATIVE_LOCAL_FLAGS_VERSION)
/** Set with QORE_AOT_LOCAL_SLOT_NATIVE_STORAGE for every such variable but a parameter that the code never writes
    (before or after the IR is optimized), and for a variable whose writes the IR optimizations removed: the native
    code assigns it in native storage only, or the optimizations replace its stores by its values, so that
    get_local_vars() does not give the value on the stack.  A parameter that has only
    QORE_AOT_LOCAL_SLOT_NATIVE_STORAGE keeps the value that the call gave it on the stack.
*/
constexpr uint8_t QORE_AOT_LOCAL_SLOT_NATIVE_WRITES = 0x80;

//! Identity for a local variable slot
struct AOTLocalSlotId {
    std::string name;        //!< variable name
    std::string type_path;   //!< type path from QoreTypeInfo::getPath()
    //! bit 0: is_param, bit 1: is_closure, bit 2: is_self, bit 3: is_argv, bit 4: read-only,
    //! bit 5: top-level local (QORE_AOT_LOCAL_SLOT_TOP_LEVEL), bit 6: native storage
    //! (QORE_AOT_LOCAL_SLOT_NATIVE_STORAGE), bit 7: native writes (QORE_AOT_LOCAL_SLOT_NATIVE_WRITES)
    uint8_t flags = 0;
    uint16_t param_index = 0;//!< parameter index (valid only if is_param flag set)
    uint32_t body_ordinal = UINT32_MAX; //!< index in all_body_locals when this slot is a body local
    //! index in the Program's top-level local list when QORE_AOT_LOCAL_SLOT_TOP_LEVEL is set (UINT32_MAX if unknown)
    uint32_t top_level_index = UINT32_MAX;
    const void* local_var_ptr = nullptr; //!< compile-time only: pointer to LocalVar for identity matching

    //! Returns the value of the slot record's ordinal field
    uint32_t getSerializedOrdinal() const {
        return (flags & QORE_AOT_LOCAL_SLOT_TOP_LEVEL) ? top_level_index : body_ordinal;
    }
};

//! How a serialized IR local slot record binds to a variable (from QORE_AOT_LOCAL_BINDING_VERSION)
/** Handler, closure and debug IR run against the variables of the AOT context that owns them; each IR local
    slot record names the variable it binds to so that the loader does not have to match it by name and type,
    which picks the wrong variable when a name is shadowed.
*/
enum class AOTIRLocalBinding : uint8_t {
    NONE = 0,                  //!< the IR function's own variable, or not identified (resolved as before v19)
    ENCLOSING_SLOT = 1,        //!< index in the enclosing AOT context's local slot table
    ENCLOSING_BODY_LOCAL = 2,  //!< index in the enclosing AOT context's body-local table
    TOP_LEVEL = 3,             //!< a Program top-level local; index in the top-level local list or UINT32_MAX
};

//! Identity for a global variable slot
struct AOTGlobalSlotId {
    std::string name;        //!< qualified variable name
    std::string type_path;   //!< type path
    bool is_thread_local = false; //!< true if thread-local variable
    bool is_aot_import = false; //!< true if this slot must resolve from the linked/loaded context
    const Var* global_var = nullptr; //!< compile-time only: declaration used for dependency attribution
};

//! Identity for an expression slot
class UserClosureFunction;

struct AOTExprSlotId {
    AOTExprKind kind = AOTExprKind::UNSUPPORTED; //!< expression kind; UNSUPPORTED is compile-time-only
    std::string ref1;        //!< kind-specific: function name or class path
    std::string ref2;        //!< kind-specific: method name (for method calls)
    std::string ref3;        //!< instantiated type for NEW_OBJECT or declaring class for a bound DOT_EVAL_TARGET
    uint8_t flags = 0;       //!< kind-specific flags (e.g., DOT_EVAL_TARGET: QORE_AOT_DOT_EVAL_TARGET_*)
    QoreAOTCallRelocationTargetKind call_relocation_kind = QoreAOTCallRelocationTargetKind::NONE;
    std::string reloc_qore_path; //!< canonical symbol-index path for safe direct-call relocation
    QoreValue child_expr;   //!< kind-specific child expression (e.g., OBJ_METHOD_REF_EXPR target)
    const QoreListNode* call_args = nullptr; //!< call args for NEW_OBJECT/SCOPED_NEW_OBJECT/STATIC_METHOD_CALL
    const QoreParseListNode* parse_args = nullptr; //!< parse args for HASHDECL_NEW
    const UserClosureFunction* closure_func = nullptr; //!< For CLOSURE_CREATE: source closure function
    const name_vec_t* arg_names = nullptr; //!< For CALLREF_CALL_NAMED: the names of the arguments (interned)
};

//! In the body-local record's flags byte: the runtime wrapper may omit the value slot.
constexpr uint8_t QORE_AOT_BODY_LOCAL_NATIVE_ONLY = 0x04;

//! Identity for a body local variable (needed for instantiation management)
struct AOTBodyLocalId {
    std::string name;        //!< variable name
    std::string type_path;   //!< type path
    bool is_closure = false; //!< true if closure variable
    bool read_only = false;  //!< true if read-only binding
    bool native_only = false; //!< the standard native entry owns the value
    uint32_t slot_id = UINT32_MAX; //!< local slot id when available
    const void* local_var_ptr = nullptr; //!< compile-time only: pointer to LocalVar for identity matching
};

//! Compile-time source of the AOTIRLocalBinding records written for handler and closure IR
/** Describes the AOT context that the serialized IR runs against: its local slot table (the domain of
    AOTIRLocalBinding::ENCLOSING_SLOT and of LOCAL_VARREF expression indices) and, for handler IR, the function's
    body locals (AOTIRLocalBinding::ENCLOSING_BODY_LOCAL).
*/
struct AOTIRLocalBindingSource {
    //! the enclosing context's local slot identities, indexed by slot
    const std::vector<AOTLocalSlotId>* locals = nullptr;
    //! the enclosing function's body locals, indexed by body-local ordinal; null if not applicable
    const std::vector<AOTBodyLocalId>* body_locals = nullptr;
};

//! Sets the writer's IR local binding source for the lifetime of the helper and restores the previous one
class QoreAOTIRLocalBindingSourceHelper {
public:
    QoreAOTIRLocalBindingSourceHelper(QoreAOTBinaryWriter& writer, const AOTIRLocalBindingSource* source)
            : writer(writer), old_source(writer.ir_local_binding_source) {
        writer.ir_local_binding_source = source;
    }

    ~QoreAOTIRLocalBindingSourceHelper() {
        writer.ir_local_binding_source = old_source;
    }

    QoreAOTIRLocalBindingSourceHelper(const QoreAOTIRLocalBindingSourceHelper&) = delete;
    QoreAOTIRLocalBindingSourceHelper& operator=(const QoreAOTIRLocalBindingSourceHelper&) = delete;

private:
    QoreAOTBinaryWriter& writer;
    const AOTIRLocalBindingSource* old_source;
};

//! Identity for a regex case slot
struct AOTRegexCaseSlotId {
    std::string pattern;     //!< regex pattern string (from re->getPatternCStr())
    int64_t options = 0;     //!< PCRE2 options (from re->getOptions())
    bool is_negated = false; //!< true for CaseNodeNegRegex (~! match)
};

//! Converts a constant hash key of an AOT image to the default encoding of the process (qore#6840)
/** qcc compiles in UTF-8, while the code of an image runs in the default encoding of its process, in which the keys of
    the hashes that it makes at run time are stored: a key that is not ASCII is converted; one that is not valid UTF-8,
    or that the process encoding cannot represent, is kept as it is, and names no key of a hash in that encoding
*/
DLLLOCAL void qore_aot_key_to_process_encoding(std::string& key);

//! Identity for a single step in an LValuePath instruction
struct AOTLVPathStepId {
    uint8_t kind;              //!< LVPathStepKind
    uint32_t slot_id;          //!< local/global slot for variable resolution
    std::string name;          //!< key name for HashKeyConst/SelfMember/GlobalVar etc.
    uint32_t operand_idx;      //!< dynamic operand index (UINT32_MAX if static)
    //! For HashKeySlice / ListIndexSlice steps: SSA ids for each slice
    //! sub-operand (multi-key hash slice / multi-index list slice).  Empty
    //! for non-slice step kinds.  Gated by QORE_AOT_FEAT_LVPATH_SLICE.
    std::vector<uint32_t> slice_operand_ids;
};

//! Identity for a LValuePath instruction slot
struct AOTLVPathSlotId {
    uint16_t opcode;           //!< QoreIROpcode (LValuePathAssign etc.)
    //! AssignmentMode for LValuePathAssign; the reader reads the whole byte, so Opaque (2)
    //! survives the round trip.  Narrowing this to a boolean made the source-stripped AOT slot
    //! identity write 1 for '@=' and reconstruct it as a weak assignment.
    uint8_t mode;
    uint8_t compound_op;       //!< LVCompoundOp
    uint8_t unary_op;          //!< LVUnaryOp
    uint8_t binary_mut_op;     //!< LVBinaryMutOp
    uint8_t ternary_op;        //!< QoreIRLValuePathInstruction::getTernaryByte()
    uint8_t ref_rv = 1;        //!< whether the return value of the operation is used
    //! whether this op is the defining (declaration-initializer) write of a read-only local
    //! (QoreIRLValuePathInstruction::initial_assignment; QORE_AOT_LVPATH_INITIAL_ASSIGNMENT_VERSION, qore#9952)
    uint8_t initial_assignment = 0;
    //! For RegexSubst / Transliterate binary_mut ops — the pattern info needed to
    //! reconstruct the QoreRegexSubst / QoreTransliteration runtime object.  Empty
    //! (pattern_empty = true) for opcodes that don't use a pattern expression.
    bool pattern_empty = true;
    std::string pattern;       //!< regex or transliteration source pattern
    std::string pattern_newstr;//!< regex substitution / transliteration replacement
    int64_t pattern_options = 0;//!< PCRE2 options bitmask (regex only)
    uint8_t pattern_global = 0;//!< global (/g) flag (regex only)
    std::vector<AOTLVPathStepId> steps;
    //! For a path ending with a ListIndexSlice step: its selectors that are ranges
    //! (QoreIRLValuePathInstruction::slice_ranges), written after the step's operand ids
    std::vector<bool> slice_ranges;
};

//! Complete slot identity set for a single compiled function
//! A static class variable a function reads or writes by name rather than through an expression slot
/** A resolved read is an IR LoadStaticVar with no expression slot, and every write is a LValuePath rooted at the
    variable, so neither appears among the function's expression slots.  Compile-time only: never serialized.
*/
struct AOTStaticVarRefId {
    std::string class_ref;             //!< the class, encoded as an expression slot's class reference
    std::string var_name;              //!< the variable's name in its class
    std::string provider_source_file;  //!< the source declaring the variable; empty when it was not resolved
};

struct AOTSlotIdentities {
    std::vector<AOTLocalSlotId> locals;   //!< indexed by local slot index
    std::vector<AOTGlobalSlotId> globals; //!< indexed by global slot index
    std::vector<AOTExprSlotId> exprs;     //!< indexed by expression slot index
    std::vector<AOTBodyLocalId> body_locals; //!< body locals in order
    std::vector<AOTRegexCaseSlotId> regex_cases; //!< indexed by regex case slot index
    std::vector<AOTLVPathSlotId> lv_path_insts;  //!< indexed by lv_path slot index
    //! static class variables reached by name, for the symbol index only; see AOTStaticVarRefId
    std::vector<AOTStaticVarRefId> static_var_refs;
    bool has_unsupported_exprs = false;   //!< true if any expression cannot be serialized without fallback
    bool has_closure_exprs = false;       //!< true if any expression is CLOSURE_CREATE
    bool has_closure_locals = false;      //!< true if any local uses closure/reference storage
    bool uses_argv = true;                //!< function requires the caller's implicit argv context
    bool uses_self = true;                //!< function requires the caller's implicit self context
    std::vector<std::string> unsupported_expr_details; //!< compile-time diagnostics for unsupported expression slots
};

//! Descriptor for a compiled function with slot identities
struct AOTCompiledFuncWithSlots {
    std::string name;                //!< AOT function name (e.g. "myFunc", "MyClass::method")
    int num_locals = 0;              //!< number of local variable slots
    int num_globals = 0;             //!< number of global variable slots
    int num_exprs = 0;               //!< number of expression slots
    int num_stmts = 0;               //!< number of statement slots (OnBlockExit)
    int num_regex_cases = 0;         //!< number of regex case slots (SwitchRegexMatch)
    int num_lv_path_insts = 0;       //!< number of LValuePath instruction slots
    AOTSlotIdentities slot_ids;      //!< extracted slot identities
    //! Direct constant FQN that must be ignored while serializing this function's slot payloads.
    std::string const_reverse_map_exclude_direct_fqn;
    //! Constant FQNs whose nested reverse-map paths must be ignored while serializing this function's slot payloads.
    std::vector<std::string> const_reverse_map_exclude_fqns;
    //! Optional pre-filtered reverse map for functions whose init context must preserve alternate stable paths.
    std::shared_ptr<const AOTConstantReverseMap> const_reverse_map_override;
    //! Optional full function IR used when source-stripped AOT code is debugged.
    const QoreIRFunction* debug_ir = nullptr;
    //! the source file of the function's code; empty if unknown
    /** Compile-time only: the consumer source file of the function's imports in the symbol index.  Never
        serialized in the function record.
    */
    std::string source_file;
    //! Source-stripped metadata-only statement locations for ProgramControl::findStatementId().
    struct AOTStmtLocEntry {
        int16_t start_column = -1;
        int16_t end_column = -1;
        int32_t start_line = 0;
        int32_t end_line = 0;
        int64_t offset = 0;
        std::string file;
        std::string source;
    };
    std::vector<AOTStmtLocEntry> aot_stmt_locs;
};

//! Opens a file for reading only if it is a regular file; returns nullptr otherwise or if it cannot be opened
/** The module loader reads files that it finds in the module path or next to a module (module images, dependency and
    fingerprint files, sources) with the module manager's mutex held: opening a FIFO or a device with such a name would
    block or read without end, so a file that is not a regular file is not opened, and one that is replaced between
    the check and the open is refused (see ModuleManager.cpp)
*/
DLLLOCAL FILE* qore_open_regular_file(const char* path);

//! AOT module metadata: the module's identity, its dependencies and the optional modules that were unavailable
/** qcc stores this metadata in a section of every AOT qmod that it links, so that it is part of the image and the code
    signature covers it (see design/aot-object-files-and-module-artifacts.md "Module Metadata Section"):
    - Mach-O: the section <tt>__TEXT,__qore_modinfo</tt> holds the record
    - ELF: the allocated note section <tt>.note.qore.modinfo</tt> holds one note with the owner
      <tt>"Qore"</tt> and the type QORE_AOT_MODULE_INFO_NOTE_TYPE whose description is the record; the
      linker places it in a \c PT_NOTE segment, where the loader finds it

    The record is little-endian:
    - uint32 magic ('QAMI'), uint32 version, uint32 payload_size (the bytes that follow)
    - the payload: the module name, then uint32 num_dependencies and the dependencies, then uint32 num_optional and
      the optional modules, each string as uint32 length followed by its bytes; every string is nonempty and
      contains no NUL; then the lists \c compiled_with, \c prepended_module_paths and \c appended_module_paths
      (version 2), then (version 3) uint32 num_dependency_restrictions and for each the module name and its
      restrictions as four uint32 (low 64 bits then high 64 bits, each low word first), then its uint32 QMDR_* flags
      (any other bit makes the record invalid); then (version 4) uint64 declared_domains (two uint32, low word
      first), the list \c post_header_dependencies and uint64 restricted_domains (likewise)

    The loader reads the metadata before it maps the qmod: it loads the dependencies first so the qmod can be
    mapped once with RTLD_NOW, and it checks the optional modules that were unavailable when the module was compiled
    (the failed %try-module requests): when one of them can be loaded now, the module is stale.  Earlier qcc
    versions appended the same data as trailers after the end of the image, outside of its code signature; such a
    module is refused with an error that asks for it to be rebuilt.
*/
struct QoreAOTModuleFileInfo {
    //! the module's feature name
    std::string module_name;
    //! the exact dependency list of the module descriptor
    std::vector<std::string> dependencies;
    //! the %try-module requests that failed when the module was compiled, as written in the directive
    std::vector<std::string> unavailable_optional_modules;
    //! the names of the modules the module was compiled with: every module it requires, directly or through
    //! another module, and every module one of them re-exports; not the module itself
    /** The module loader checks that each of them that it loads for the module is the one the module was compiled
        against (see QoreModuleManager::checkAOTModuleDependencyFiles()); a re-exported module is not in
        \c dependencies (see design/aot-linked-module-sources.md)
    */
    std::vector<std::string> compiled_with;
    //! the module's own %prepend-module-path directories, in the order its initialization searches them
    std::vector<std::string> prepended_module_paths;
    //! the module's own %append-module-path directories, in the order its initialization searches them
    std::vector<std::string> appended_module_paths;
    //! the options that the module's directives gave the modules that they loaded, in directive order (version 3)
    /** The parse options that the module's Program gave each module that a directive loaded, which it inherits from
        it (not those that relieve restrictions); the loader loads the module's dependencies with them, as the module's
        source would (qore#6406; see qore_program_private::parse_module_restrictions); each entry has QMDR_* flags: the
        modules that a module declaring functional domains requested before its header, and every module of a record
        whose requests before the header could not be recorded exactly, are loaded before the module's
        initialization with the restrictions of the loading code (qore#6386)
    */
    std::vector<QoreModuleDependencyRestriction> dependency_restrictions;
    //! the functional domains that the module declares in its header (\c domains), as in the MODULE_DOMAINS
    //! section of the image (version 4)
    /** The module loader loads the module's dependencies before the module's initialization (see
        QoreModuleManager::loadBinaryModuleFromPath()); for a module loaded as library code, they inherit the
        restrictions of the Program loading the module without these domains, as the dependencies of the module's
        source do, which its Program loads after its header has removed them (qore#6351)
    */
    int64 declared_domains = 0;
    //! the dependencies that the module's parse requested only after its header (version 4), which inherit the
    //! restrictions without the declared domains, as those of its source do, which its Program loads after its header
    //! has removed them; the others (requested before the header, or not requested by the parse: in code that a
    //! conditional excludes) inherit them with the domains
    /** Never a module that dependency_restrictions lists with QMDR_BEFORE_HEADER, and empty if an entry of
        dependency_restrictions has QMDR_INEXACT; the loader enforces both for any record (qore#6386)
    */
    std::vector<std::string> post_header_dependencies;
    //! the functional domains that the module's code restricts with its own parse directives (version 4): the
    //! dependencies do not inherit a relief of them from a module loading this one (qore#6351)
    /** QDOM_ALL if an entry of dependency_restrictions has QMDR_INEXACT (qore#6386)
    */
    int64 restricted_domains = 0;
    //! the builtin API identity of the libqore that compiled the module (version 5; qore#7183)
    /** The digest of the API metadata of libqore's builtin classes, functions and constants (qore_builtin_api_identity,
        64 lowercase hexadecimal digits): the module's code can have such metadata built in (the functional domains
        that a class inherits from a builtin base class, those that the module's code uses, calls of builtin functions
        folded because they are pure, ...), so the module loader takes a module that records another identity than
        its own for out of date, as one whose sources have changed: it loads the module's source instead, or refuses
        the module (AOT-MODULE-STALE)
    */
    std::string builtin_api_identity;
};

//! The length of a builtin API identity: a SHA-256 digest in lowercase hexadecimal digits (qore#7183)
static constexpr size_t QORE_BUILTIN_API_IDENTITY_LEN = 64;

//! The magic number of an AOT module metadata record: 'QAMI' little-endian
static constexpr uint32_t QORE_AOT_MODULE_INFO_MAGIC = 0x494d4151u;
//! The format version of AOT module metadata records
/** version 2 added the names of the modules the module was compiled with and its own module path directories;
    version 3 the restrictions that its code gives the modules it requires (qore#6406), each with QMDR_* flags
    (qore#6386), from AOT format version 44 (QORE_AOT_MODULE_DEPENDENCY_RESTRICTIONS_VERSION); version 4 the
    functional domains that the module declares in its header, the dependencies it requires only after its header and
    the functional domains its own code restricts (qore#6351), from AOT format version 45
    (QORE_AOT_MODULE_INFO_DOMAINS_VERSION); version 5 the builtin API identity of the libqore that compiled the module
    (qore#7183), from AOT format version 52 (QORE_AOT_MODULE_INFO_API_IDENTITY_VERSION).  A record of another version is refused, asking for the module to be rebuilt.
*/
static constexpr uint32_t QORE_AOT_MODULE_INFO_VERSION = 5u;
//! The size of the header of an AOT module metadata record: magic, version and payload size
static constexpr size_t QORE_AOT_MODULE_INFO_HEADER_SIZE = 12;
//! The segment of the Mach-O section holding AOT module metadata
#define QORE_AOT_MODULE_INFO_MACHO_SEGMENT "__TEXT"
//! The Mach-O section holding AOT module metadata
#define QORE_AOT_MODULE_INFO_MACHO_SECTION "__qore_modinfo"
//! The ELF note section holding AOT module metadata
#define QORE_AOT_MODULE_INFO_ELF_SECTION ".note.qore.modinfo"
//! The owner name of the ELF note holding AOT module metadata
#define QORE_AOT_MODULE_INFO_NOTE_NAME "Qore"
//! The type of the ELF note holding AOT module metadata (the record magic)
static constexpr uint32_t QORE_AOT_MODULE_INFO_NOTE_TYPE = QORE_AOT_MODULE_INFO_MAGIC;

//! The result of reading AOT module metadata from a file
enum class QoreAOTModuleInfoStatus {
    NONE,     //!< the file has no AOT module metadata, is not an image of this platform, or cannot be opened
    FOUND,    //!< valid metadata was read
    INVALID,  //!< the metadata, or the image holding it, is damaged, truncated or in an unsupported format
};

//! Where AOT module metadata was found in a file
struct QoreAOTModuleInfoLocation {
    //! a description of the section or note, such as <tt>Mach-O section __TEXT,__qore_modinfo</tt>
    std::string container;
    //! the file offset of the record
    uint64_t offset = 0;
    //! the size of the record in bytes
    uint64_t size = 0;
};

//! Returns true if the string is a builtin API identity: QORE_BUILTIN_API_IDENTITY_LEN lowercase hexadecimal digits
//! (qore#7183)
bool qoreAOTIsBuiltinApiIdentity(const std::string& identity);

//! Encodes AOT module metadata as a record
/** @param info the metadata
    @param record receives the record
    @param error receives a description of invalid metadata

    @return true on success, false with @a error set when a string is empty or contains a NUL, or when the metadata
    exceeds the size or count limits
*/
bool qoreAOTEncodeModuleInfo(const QoreAOTModuleFileInfo& info, std::vector<uint8_t>& record,
        std::string& error);

//! Returns the ELF note holding an AOT module metadata record, ready to be placed in its note section
std::vector<uint8_t> qoreAOTModuleInfoNote(const std::vector<uint8_t>& record);

//! Decodes an AOT module metadata record
/** @param data the record
    @param len the size of the record; it must be exactly the size the record header gives
    @param info receives the metadata
    @param error receives a description of a damaged record

    @return QoreAOTModuleInfoStatus::FOUND or QoreAOTModuleInfoStatus::INVALID
*/
QoreAOTModuleInfoStatus qoreAOTDecodeModuleInfo(const uint8_t* data, size_t len,
        QoreAOTModuleFileInfo& info, std::string& error);

//! Reads the AOT module metadata of a qmod without mapping it
/** Reads a thin 64-bit Mach-O image, the slice of a universal (fat) Mach-O file for the running architecture, or a
    linked little-endian ELF image.

    @param path the qmod
    @param info receives the metadata
    @param error receives a description of the problem when QoreAOTModuleInfoStatus::INVALID is returned; it does not
    repeat the path
    @param location if not null, receives where the metadata was found

    @return QoreAOTModuleInfoStatus::NONE if the file cannot be opened, is no image this function reads, or has no
    metadata section; QoreAOTModuleInfoStatus::INVALID if the metadata or the image is damaged or truncated, or if the
    file carries the trailers that earlier qcc versions appended
*/
QoreAOTModuleInfoStatus qoreAOTReadModuleInfo(const std::string& path, QoreAOTModuleFileInfo& info,
        std::string& error, QoreAOTModuleInfoLocation* location = nullptr);

//! Descriptor for a compiled constant/static-var init function
struct AOTCompiledInitFunc {
    std::string name;               //!< init function name (e.g. "__const_init::Ns::ConstName")
    std::string llvm_symbol;        //!< LLVM symbol name in the module
    int num_locals = 0;
    int num_globals = 0;
    int num_exprs = 0;
    int num_stmts = 0;
    int num_regex_cases = 0;
    int num_lv_path_insts = 0;
    AOTSlotIdentities slot_ids;
    //! Direct constant FQN that must be ignored while serializing this init function's slot payloads.
    std::string const_reverse_map_exclude_direct_fqn;
    //! Constant FQNs whose nested reverse-map paths must be ignored while serializing this init function's slot payloads.
    std::vector<std::string> const_reverse_map_exclude_fqns;
    //! Pre-filtered reverse map used for serializing this init function's slot payloads.
    std::shared_ptr<const AOTConstantReverseMap> const_reverse_map_override;
    uint64_t feature_flags = 0;
    uint64_t source_order = 0;      //!< declaration order for ordered global initializers

    //! Target type for the init function result
    enum TargetType : uint8_t {
        NS_CONSTANT = 0,      //!< namespace-level constant
        CLASS_CONSTANT = 1,   //!< class-level constant
        STATIC_VAR = 2,       //!< static class variable
        MODULE_INIT = 3,      //!< module init closure body (side-effects only, return discarded)
        OUTLINED_HELPER = 4,  //!< outlined init-expression helper (Phase 1.5);
                              //!< LLVM-lowered but NOT executed at module load —
                              //!< its outer init calls it as a helper instead.
                              //!< Slot IDs still populate so the helper can
                              //!< resolve globals / constants it references.
        GLOBAL_VAR = 5,       //!< namespace-level global or thread-local variable
        GLOBAL_VAR_CONSTRUCT = 6, //!< initializer expression constructs and stores the value
        MODULE_DEL = 7,       //!< module del closure body (side-effects only): loaded with the module's own Program
                              //!< like MODULE_INIT but NOT run at load; qore_aot_module_delete() runs it when the
                              //!< module is unloaded, as the source module runs its del closure
    };
    TargetType target_type = NS_CONSTANT;
    std::string ns_path;            //!< namespace path or class path
    std::string item_name;          //!< constant or variable name

    //! Names of other init functions this one depends on (for topological sort)
    std::vector<std::string> deps;
};

//! Serialize slot maps for compiled functions into the SLOT_MAPS binary section
/** @param writer the binary writer to write to
    @param funcs vector of compiled function descriptors with slot identities
    @param const_reverse_map optional reverse map for constant node → FQN resolution
*/
/** @param pgm the Program that is serialized, in which the types of typed container values in the slots must be
    resolvable as they are when the image is loaded (#5895); null if it is not known
*/
bool serializeSlotMaps(QoreAOTBinaryWriter& writer, const std::vector<AOTCompiledFuncWithSlots>& funcs,
    const AOTConstantReverseMap* const_reverse_map, std::string& error, QoreProgram* pgm = nullptr);

//! Serialize embedded source into the FUNC_SOURCES binary section
/** Current AOT compilation rejects functions that would require source fallback.
    The section is written only for explicit source embedding, and the legacy
    fallback function-name list must remain empty for newly generated objects.

    @param writer the binary writer to write to
    @param funcs vector of compiled function descriptors with slot identities
    @param source_text the full source text to embed
    @param source_len the length of the source text
*/
void serializeEmbeddedSource(QoreAOTBinaryWriter& writer,
    const std::vector<AOTCompiledFuncWithSlots>& funcs,
    const char* source_text, int source_len);

//! Serialize init function descriptors into the INIT_FUNCS binary section
/** Each entry maps an init function name to its target (namespace constant,
    class constant, or static variable). The init functions themselves are
    registered via the SLOT_MAPS section like regular AOT functions.
*/
void serializeInitFuncs(QoreAOTBinaryWriter& writer,
    const std::vector<AOTCompiledInitFunc>& init_funcs);

//! Descriptor for a deserialized init function (read from INIT_FUNCS section)
struct AOTInitFuncDescriptor {
    std::string name;                               //!< init function name (matches QoreAOTFunc::name)
    AOTCompiledInitFunc::TargetType target_type;    //!< what the init function initializes
    std::string ns_path;                            //!< namespace path or class path
    std::string item_name;                          //!< constant or variable name
};

//! Read init function descriptors from binary metadata
/** Reads the INIT_FUNCS section from serialized binary metadata.
    Returns the list of init function descriptors that map init function names
    to their target constants/static vars.

    @param data pointer to the binary metadata blob
    @param size size of the binary metadata blob
    @param init_funcs receives the list of init function descriptors
    @param error receives error message on failure
    @return true on success (even if section is absent), false on failure
*/
bool readInitFuncs(const uint8_t* data, uint32_t size,
    std::vector<AOTInitFuncDescriptor>& init_funcs, std::string& error);
bool readInitFuncs(const QoreAOTBinaryReader& reader,
    std::vector<AOTInitFuncDescriptor>& init_funcs, std::string& error);

// ---- Namespace Deserialization (Phase 4) ----

class QoreClass;

//! Deserializer: reconstructs namespace tree from binary metadata (replaces parse())
/** Reads the binary metadata sections and creates namespace tree elements
    within an existing QoreProgram, including:
    - Namespace hierarchy
    - Classes with members, base classes, and constants
    - Hashdecls, enums, typedefs
    - Constants and global variables
    - Functions with proper UserSignature (no bodies)
    - Methods on classes with proper UserSignature (no bodies)
*/
class UserConstructorVariant;

//! Non-owning view of a serialized value in an open AOT metadata reader.
struct QoreAOTDeferredValueBlob {
    const uint8_t* ptr = nullptr;
    size_t len = 0;

    bool empty() const { return !len; }
    const uint8_t* data() const { return ptr; }
    size_t size() const { return len; }
    void assign(const uint8_t* data, size_t size) {
        ptr = data;
        len = size;
    }
    void clear() {
        ptr = nullptr;
        len = 0;
    }
};

//! Null-terminated string view backed by an open AOT metadata reader.
struct QoreAOTStringRef {
    const char* ptr = "";

    QoreAOTStringRef() = default;
    QoreAOTStringRef(const char* value) : ptr(value ? value : "") {
    }
    QoreAOTStringRef& operator=(const char* value) {
        ptr = value ? value : "";
        return *this;
    }
    bool empty() const { return !*ptr; }
    const char* c_str() const { return ptr; }
};

//! the error that the reader of an expression sets for a reference to a top-level local that does not exist yet
/** The reader of a default argument keeps the expression and reads it again when the top-level locals exist (see
    QoreAOTBinaryDeserializer::resolveTopLevelNativeExprDefaults())
*/
#define QORE_AOT_DEFER_TOP_LEVEL_LOCAL "AOT-DEFER-TOP-LEVEL-LOCAL"

class VarRefNode;

//! writes the reference of an expression to a top-level local of the Program being serialized as "top:<index>:<name>"
/** @return true if the variable is a top-level local that is in the top-level local list of the serialization Program
    and the writer allows it (a default argument); \a ref then holds the reference
*/
bool qore_aot_top_level_local_ref(const QoreAOTBinaryWriter& writer, const VarRefNode* varref, std::string& ref);

//! As above for a local variable: the reference "top:<index>:<name>" of a top-level local of the Program that is
//! serialized, written while a default argument is (see QoreAOTBinaryWriter::allow_top_level_local_ref)
bool qore_aot_top_level_local_ref(const QoreAOTBinaryWriter& writer, const LocalVar* lv, std::string& ref);

class QoreAOTBinaryDeserializer {
    friend class QoreAOTHashDeclLoad;
    QoreAOTBinaryReader reader;
    QoreAOTTypeResolver* type_resolver = nullptr;
    QoreProgram* pgm = nullptr;

    //! When true, a pending constant's recorded compile-time value (AOT format v15) is deserialized and
    //! attached to its ConstantEntry so a parse resolving against these shells can evaluate an initializer
    //! that reads it.
    /** Set only where `.qo` declaration shells are preloaded for a `qcc -c -L` compile
        (QoreAOTSiblingPreload::load).  A runtime module load leaves it false and skips the payload: there the
        `__const_init` function is the only source of a constant's value, so deserializing a second copy at
        every module load would be pure cost.  See ConstantEntry::setAOTParseShellValue().
    */
    bool preload_parse_constant_values = false;

    //! Entries this session attached a shell-supplied compile-time value to, held for the materialization
    //! pass that runs once every session has registered its constants.  Each entry is referenced while it is
    //! in this list.
    std::vector<ConstantEntry*> parse_shell_value_entries;

    //! Attaches the compile-time value a shell recorded for a pending constant to its entry
    /** Only a `qcc -c -L` parse reads the attached value (ConstantEntry::hasAOTParseShellValue()); it lets
        the consuming parse evaluate an initializer that folds this constant, which is what gives a
        shell-resolved parse the same declared types a whole-group parse publishes.

        A payload that cannot be deserialized is dropped rather than failed: the value only improves type
        fidelity, and a parse without it behaves exactly as it did before the payload existed.

        @param blob the serialized value; cleared on return
        @param ce the constant entry to attach the value to
    */
    void attachAOTParseShellConstantValue(QoreAOTDeferredValueBlob& blob, ConstantEntry* ce);

    // Index maps: serialized index → created object
    std::vector<qore_ns_private*> ns_list;
    std::vector<QoreClass*> class_list;
    std::vector<std::string> class_signature_hashes;
    std::vector<QoreAOTStringRef> class_injected_paths;

    // Exact native slot key -> variant bindings populated while functions and
    // methods are deserialized.  Slot registration can consume these pointers
    // directly instead of walking the namespace/class tree and rebuilding each
    // variant signature a second time.  Only variants that have SLOT_MAPS
    // entries are retained, and the map lives no longer than this session.
    struct SlotVariantBinding {
        UserVariantBase* variant = nullptr;
        const qore_class_private* class_ctx = nullptr;
    };
    // Views borrow immutable names from reader's string pool and remain valid
    // through slot registration, when these lookup tables are consumed.
    std::unordered_set<std::string_view> slot_map_names;
    bool has_slot_map_section = false;
    bool cache_slot_variant_bindings = true;
    std::unordered_map<std::string_view, SlotVariantBinding> slot_variant_bindings;

    //! Batch-wide class lookup map installed by QoreAOTBinaryMultiDeserializer.
    //! Pending defaults can reference classes from sibling .qo sessions; the
    //! per-session class_list map is not sufficient for those references.
    const std::unordered_map<std::string, QoreClass*>* batch_class_lookup_map = nullptr;

    // Embedded source data (from FUNC_SOURCES section)
    const char* embedded_source = nullptr;       //!< embedded source text
    size_t embedded_source_len = 0;              //!< length of embedded source text
    std::vector<std::string> fallback_func_names; //!< legacy names of functions needing source fallback
    //! deserialization failed as it ran short of the stack of this thread; see threadStackExceeded()
    bool thread_stack_exceeded = false;

    // Classes that already existed in the program (from module loading)
    // — skip methods/members for these since they're already committed
    std::unordered_set<uint32_t> preexisting_classes;

    // Pending base class info for two-pass class resolution
    struct PendingBaseClass {
        QoreAOTStringRef base_path;
        QoreAOTStringRef type_path;
        uint8_t access;  //!< ClassAccess value for the base class inheritance
        bool is_virtual;
    };
    std::vector<std::vector<PendingBaseClass>> pending_bases;

    //! Topological order for class processing (bases before derived)
    //! Computed in resolveClassBases(), reused in commitDeserializedClasses()
    std::vector<uint32_t> topo_order;

    // Pending instance member info for two-pass class resolution
    struct PendingInstanceMember {
        QoreAOTStringRef name;
        QoreAOTStringRef type_path;
        uint8_t access;
        uint8_t flags = 0;  // bit 0 = transient
        //! the location of the member's declaration (see v26), or nullptr
        const QoreProgramLocation* loc = nullptr;
        QoreValue default_val;
        //! When set, the member init is a `Class(args)` call whose target
        //! class is a forward reference to a class that has not yet been
        //! registered. Resolved into a ScopedObjectCallNode and installed
        //! into default_val in the second pass, after all classes exist.
        std::string pending_new_class_path;
        //! Evaluated constructor args for pending_new_class_path (owned).
        std::vector<QoreValue> pending_new_args;
        //! When set, the member init references an enum member that was not
        //! yet deserialized at class-read time (enums are deserialized after
        //! classes). Resolved into the enum member value in the second pass.
        std::string pending_enum_path;
        std::string pending_enum_member;
        //! When set, the member init is a complex-type default constructor
        //! (e.g. `hash<ComponentInfo>()`, `hash<string, T>()`, `list<T>()`)
        //! that references a type not yet registered at class-read time.
        //! Resolved in the second pass after all types exist.
        //! kind: 0=complex list, 1=complex hash, 2=hashdecl, 3=complex buffer
        int8_t pending_complex_default_kind = -1;
        int8_t pending_complex_buffer_init_kind = 0;
        std::string pending_complex_default_path;
        std::vector<QoreValue> pending_complex_default_args;
        //! Deferred VT_EXPR_TREE default.  Expression trees can reference
        //! class/namespace constants that are not registered while class shells
        //! are being read, so they are materialized after constants are added.
        std::vector<uint8_t> pending_expr_tree_blob;
        //! Deferred VT_CONST_REF default. Class/static member records are read
        //! before same-class constants are registered, so constant refs must
        //! be resolved during the member-resolution phase.
        std::string pending_const_ref_path;
        //! Deferred VT_EXPR_NATIVE default.  The payload uses string-pool refs,
        //! so it is materialized later with the owning binary reader.
        std::vector<uint8_t> pending_expr_native_blob;
        //! Serialized default payload.  Member records are read while only
        //! declaration shells exist; nested const refs inside values must be
        //! materialized after the batch-wide constant registration phase.
        QoreAOTDeferredValueBlob value_blob;
    };
    std::vector<std::vector<PendingInstanceMember>> pending_instance_members;

    // Pending static member info for two-pass class resolution
    struct PendingStaticMember {
        QoreAOTStringRef name;
        QoreAOTStringRef type_path;
        uint8_t access;
        //! the location of the static variable's declaration (see v26), or nullptr
        const QoreProgramLocation* loc = nullptr;
        QoreValue default_val;
        //! Same deferred-new-object channel as PendingInstanceMember.
        std::string pending_new_class_path;
        std::vector<QoreValue> pending_new_args;
        //! Same deferred-enum channel as PendingInstanceMember.
        std::string pending_enum_path;
        std::string pending_enum_member;
        //! Same deferred-complex-default channel as PendingInstanceMember.
        int8_t pending_complex_default_kind = -1;
        int8_t pending_complex_buffer_init_kind = 0;
        std::string pending_complex_default_path;
        std::vector<QoreValue> pending_complex_default_args;
        //! Same deferred-expression-tree channel as PendingInstanceMember.
        std::vector<uint8_t> pending_expr_tree_blob;
        //! Same deferred-constant-ref channel as PendingInstanceMember.
        std::string pending_const_ref_path;
        //! Same deferred-native-expression channel as PendingInstanceMember.
        std::vector<uint8_t> pending_expr_native_blob;
        //! Same serialized-default channel as PendingInstanceMember.
        QoreAOTDeferredValueBlob value_blob;
    };
    std::vector<std::vector<PendingStaticMember>> pending_static_members;

    // Pending class constant info for two-pass class resolution
    struct PendingClassConstant {
        QoreAOTStringRef name;
        QoreAOTStringRef type_path;
        uint8_t access;
        bool pending_init = false;  //!< init-func has not yet populated the value
        bool untyped_init = false;  //!< the initializer must yield a value (#10189)
        bool explicit_type = true;  //!< the constant has an explicit declared type (format v32, #5925)
        //! Serialized value payload. Class constants are registered as shells
        //! before this blob is deserialized so nested VT_CONST_REF entries can
        //! resolve against same-class or same-module constants.
        QoreAOTDeferredValueBlob value_blob;
        //! Serialized compile-time value of a pending constant (format v15); empty when the producing parse
        //! could not record one.  Read only when preload_parse_constant_values is set.
        QoreAOTDeferredValueBlob parse_value_blob;
    };
    std::vector<std::vector<PendingClassConstant>> pending_class_constants;

    // Namespace constants have the same shell/value split as class constants.
    // Types are resolved only after hashdecl members have been installed.
    struct PendingNamespaceConstant {
        QoreAOTStringRef name;
        QoreAOTStringRef type_path;
        uint32_t ns_idx;
        uint8_t access;
        uint8_t is_pub;
        uint8_t pending;
        const QoreTypeInfo* type_info = nullptr;
        QoreAOTDeferredValueBlob value_blob;
        QoreAOTDeferredValueBlob parse_value_blob;
    };
    std::vector<PendingNamespaceConstant> pending_namespace_constants;

    // Pending hashdecl member info for two-pass resolution.
    //
    // The deferred-resolution fields below mirror PendingInstanceMember so
    // the shared `readDeferredMemberDefault` template can be instantiated
    // against this struct. Hashdecl defaults are read before constant names
    // and before all classes/hashdecls in the module are committed
    // (see openAndDeserializeShells ordering), so member defaults that
    // reference an enum value, a class constructor, or a complex-type
    // default (`hash<X>()`, `list<X>()`, `hash<string, X>()`) need to
    // wait until resolveHashdeclMembers to produce a final QoreValue.
    struct PendingHashdeclMember {
        QoreAOTStringRef name;
        QoreAOTStringRef type_path;
        QoreValue default_val;
        QoreAOTDeferredValueBlob value_blob;

        // Deferred VT_ENUM: pending_enum_path::pending_enum_member.
        // Resolved via QoreProgram::findEnum + QoreEnumDecl::findMember.
        std::string pending_enum_path;
        std::string pending_enum_member;

        // Deferred VT_NEW_OBJECT: the member init was `Class(args)` where
        // Class was not yet registered at hashdecl-read time.  Resolved
        // into a ScopedObjectCallNode after all classes exist.
        std::string pending_new_class_path;
        std::vector<QoreValue> pending_new_args;

        // Deferred VT_NEW_COMPLEX_DEFAULT: kind 0=complex list,
        // 1=complex hash, 2=hashdecl, 3=complex buffer. path is the element/value/hashdecl
        // type path; args are the constructor args (owned).
        int8_t pending_complex_default_kind = -1;
        int8_t pending_complex_buffer_init_kind = 0;
        std::string pending_complex_default_path;
        std::vector<QoreValue> pending_complex_default_args;

        // Deferred VT_EXPR_TREE member default.
        std::vector<uint8_t> pending_expr_tree_blob;
        // Deferred VT_CONST_REF member default.
        std::string pending_const_ref_path;
        // Deferred VT_EXPR_NATIVE member default.
        std::vector<uint8_t> pending_expr_native_blob;
    };
    // Map from hashdecl pointer to pending members
    std::vector<std::pair<TypedHashDecl*, std::vector<PendingHashdeclMember>>> pending_hashdecl_members;

    //! The hashdecls of the binary with a parent that is no parameterized type, and the paths of their parents, which
    //! resolveHashdeclParents() resolves
    std::vector<std::pair<TypedHashDecl*, std::string>> pending_hashdecl_parents;

    //! The expression default value of a hashdecl member, which is read after the member is added (qore#7493)
    /** The expression can reference functions, global variables, static class members and methods, which are
        registered after the members of the hashdecl (resolveTypes()); it is read by
        resolveHashdeclMemberExprDefaults() in resolveMembers(), when they are all registered
    */
    struct PendingHashdeclMemberExpr {
        //! the hashdecl
        TypedHashDecl* hd;
        //! the name of the member
        std::string name;
        //! a VT_EXPR_TREE default value
        std::vector<uint8_t> expr_tree_blob;
        //! a VT_EXPR_NATIVE default value
        std::vector<uint8_t> expr_native_blob;
    };
    //! the hashdecl member expression default values that are read in resolveMembers() (qore#7493)
    std::vector<PendingHashdeclMemberExpr> pending_hashdecl_member_exprs;

    // Pending typedef info for two-pass resolution
    struct PendingTypedef {
        QoreAOTStringRef name;
        QoreAOTStringRef type_path;
        uint32_t ns_idx;
        bool is_pub;
    };
    std::vector<PendingTypedef> pending_typedefs;

    // Pending enum base type info for two-pass resolution
    struct PendingEnumBaseType {
        QoreEnumDecl* ed;
        QoreAOTStringRef base_type_path;
    };
    std::vector<PendingEnumBaseType> pending_enum_base_types;

    //! Pending BCA arg blob for deferred deserialization.
    //! New blobs carry native inline AOT expressions; old blobs carry legacy
    //! EXPR_TREE. Both can reference static methods of the same class that
    //! have not been added yet during method deserialization, so resolution is
    //! deferred until after all methods are committed.
    struct PendingBCAArgBlob {
        const uint8_t* data;
        uint32_t size;
    };
    struct PendingBCAEntry {
        qore_classid_t classid;
        std::string base_path;
        int32_t start_line = 0;
        int32_t end_line = 0;
        size_t eval_result_size = 0;
        std::vector<size_t> source_to_param;
        std::vector<PendingBCAArgBlob> arg_blobs;
    };
    struct PendingBCA {
        QoreClass* qc;
        UserConstructorVariant* ucv;
        std::vector<LocalVar*> local_vars;
        std::vector<PendingBCAEntry> entries;
    };
    std::vector<PendingBCA> pending_bcas;

public:
    // Static-method default-arg fixups for params like
    //   `string b = MultiPartMessage::getBoundary()`
    // The referenced static method is not in the vlist yet during
    // function/method deserialization, so the ref is captured here
    // and resolved in finalize() after commitClasses().
    struct PendingStaticMethodDefault {
        std::string class_path;
        std::string method_name;
        UserVariantBase* uvb = nullptr;
        uint32_t param_index = 0;
        //! the location of the call (see v26)
        const QoreProgramLocation* loc = nullptr;
    };

    //! Native-expression default-arg fixups for params whose default is a general
    //! expression tree (`VT_EXPR_NATIVE`), e.g.
    //!   `int sub f(int d = getDelay().durationSeconds())`
    /** These trees can reference any symbol in the module — including other functions in
        the same module.  Functions are added to their namespace only after their own
        variants have been read (see `deserializeFunctions`), and the FUNCTIONS section is
        written in `func_list` hash order, so whether a referenced sibling is already
        registered when the default is read is not deterministic.  Capturing the blob here
        and resolving it in `finalizePostIndex()` — after every function, method and class
        is registered and indexed — removes the ordering dependency entirely.
    */
    struct PendingNativeExprDefault {
        std::vector<uint8_t> blob;
        UserVariantBase* uvb = nullptr;
        uint32_t param_index = 0;
    };

    //! Function-call default-arg fixups for params whose default is a no-arg call to a
    //! function declared in the same module, e.g.
    //!   `constructor(AbstractAuthenticator auth = createDefaultAuthenticator())`
    /** The FUNCTIONS section is written in `func_list` hash order and each function is
        registered in its namespace only after its own variants have been read, so a
        default that calls a sibling function may be read before that sibling exists.
        Capturing the name here and resolving it in `finalizePostIndex()` — after every
        function is registered and indexed — removes the ordering dependency.  The name is
        namespace-qualified: a function outside the root namespace is not reachable from
        the root function index by its bare identifier.
    */
    struct PendingFunctionDefault {
        std::string func_name;
        UserVariantBase* uvb = nullptr;
        uint32_t param_index = 0;
        //! the location of the call (see v26)
        const QoreProgramLocation* loc = nullptr;
    };

private:
    std::vector<PendingStaticMethodDefault> pending_smd;
    std::vector<PendingNativeExprDefault> pending_ned;
    //! the default arguments that read a top-level local, which are read again when the top-level locals exist
    std::vector<PendingNativeExprDefault> pending_top_level_ned;
    std::vector<PendingFunctionDefault> pending_fd;
    //! the plain functions created by deserializeFunctions() with their namespaces, whose signatures
    //! resolveLoadedFunctionSignatures() resolves
    std::vector<std::pair<QoreFunction*, qore_ns_private*>> loaded_functions;
    //! the hashdecls created by the binary, which initializeLoadedHashDecls() initializes
    std::vector<TypedHashDecl*> loaded_hashdecls;
    //! a static class variable whose initial value is a constant list or hash
    struct PendingStaticValue {
        const QoreClass* qc;
        QoreVarInfo* vi;
        std::string name;
    };
    //! the variables that get their initial values in convertConstantInitialValuesPhase()
    std::vector<PendingStaticValue> pending_static_values;
    //! the default value of a member of a hashdecl that needs a hashdecl whose members are not all known yet
    struct PendingHashDeclDefault {
        const TypedHashDecl* hd;
        const char* name;
        HashDeclMemberInfo* mi;
    };
    //! the default values that convertPendingConstantInitialValuesPhase() converts
    std::vector<PendingHashDeclDefault> pending_hashdecl_defaults;

    //! Legacy owned copies used only for deterministic borrowed-blob A/B tests.
    //! The pointed-to vector buffers remain stable when the outer vector grows.
    std::unique_ptr<std::vector<std::vector<uint8_t>>> deferred_value_copies;
    //! Legacy owned strings used only for deterministic reader-string A/B tests.
    std::unique_ptr<std::deque<std::string>> deferred_string_copies;

    //! Pre-resolved per-blob type table.  Populated at the start of
    //! phase 2b (deserializeFunctionsAndMethods) by reading the
    //! TYPE_TABLE section and resolving every entry via `type_resolver`.
    //! When non-empty, `readAndSetupVariantSignature` pulls return /
    //! param types by index instead of via per-param hash-lookup —
    //! cuts ~3.3 M resolver calls on qwf's 656 k variants.  Empty when
    //! loading a pre-feature-flag .qmod or a blob with no variants.
    std::vector<const QoreTypeInfo*> type_table_resolved;
    //! Non-owning raw paths into reader storage for signature-owned generic types.
    std::vector<const char*> type_table_paths;
    //! qore_get_type_stack_refusals() when the binary was opened
    unsigned type_stack_refusals = 0;
    //! set if the Program's parse sink held no exception when the binary was opened
    bool load_sink_clean = true;

    //! Set when the blob's header advertises QORE_AOT_FEAT_TYPE_TABLE.
    //! Signatures emit a u32 index rather than an inline string for
    //! return + param types.  Decided at `openAndDeserializeShells`
    //! time from the parsed header.
    bool uses_type_table = false;

    //! True after deserializeGlobals() has run successfully.  Globals are
    //! created before function/method signature deserialization so native
    //! default arguments can resolve cross-fragment globals; the older later
    //! phase still calls resolveStaticsAndConstants(), so it must be
    //! idempotent.
    bool globals_deserialized = false;

    //! Resolve every entry in the TYPE_TABLE section into
    //! type_table_resolved.  No-op when the section is absent.  Must
    //! run after shells across all sibling sessions exist so
    //! cross-blob complex types resolve correctly.
    bool resolveTypeTable(std::string& error);
    bool resolvePluginImports(std::string& error);
    QoreAOTStringRef makeDeferredStringRef(const char* value);
    bool readDeferredValueBlob(const uint8_t*& ptr, const uint8_t* end,
        std::string& error, QoreAOTDeferredValueBlob& value_blob);

    bool deserializeNamespaces(std::string& error);
    bool deserializeClasses(std::string& error);
    bool resolveClassBases(std::string& error);
    bool resolveInstanceMembers(std::string& error);
    bool importInheritedMembers(std::string& error);
    bool resolveStaticMembers(std::string& error);
    bool registerClassConstantShells(std::string& error);
    bool resolveClassConstantValues(std::string& error);
    bool resolveNamespaceConstants(std::string& error);
    bool resolveClassConstants(std::string& error);
    //! adds the members of the hashdecls with their types, without default values, and resolves parameterized parents
    bool resolveHashdeclMembers(std::string& error);
    //! reads the default values of the members, which can be converted to types that name any hashdecl of the load
    bool resolveHashdeclMemberDefaults(std::string& error);
    //! reads the expression default values of hashdecl members (qore#7493); see PendingHashdeclMemberExpr
    bool resolveHashdeclMemberExprDefaults(std::string& error);
    bool resolveTypedefs(std::string& error);
    bool resolveEnumBaseTypes(std::string& error);
    bool resolveBCAExpressions(std::string& error);
    enum class IndexPhase {
        TypeAndValue,
        Functions,
    };
    bool rebuildRootIndexes(std::string& error, IndexPhase phase);

    //! resolves deferred general expression-tree param defaults; see PendingNativeExprDefault
    bool resolveNativeExprDefaults(std::string& error);
    //! resolves deferred no-arg function-call param defaults; see PendingFunctionDefault
    bool resolveFunctionCallDefaults(std::string& error);
public:
    //! resolves the types of the signatures of the plain functions of the binary (see
    //! QoreFunction::resolveLoadedTypes()), once the functions of all binaries of the load are read and indexed
    bool resolveLoadedFunctionTypes(std::string& error);
private:
    //! resolves the signatures of the plain functions of the binary (see QoreFunction::resolveLoadedSignatures())
    bool resolveLoadedFunctionSignatures(std::string& error);
    //! initializes the hashdecls of the binary as the parse of their source does (typed_hash_decl_private::parseInit())
    bool initializeLoadedHashDecls(std::string& error);
    bool deserializeHashDecls(std::string& error);
    bool deserializeEnums(std::string& error);
    //! Registers a deserialized enum's members in its member-access namespace, creating the namespace if the
    //! blob did not carry one
    void addEnumMemberNamespace(qore_ns_private* parent, const qore_enum_decl_private& edp);
    bool deserializeTypedefs(std::string& error);
    bool registerNamespaceConstantShells(std::string& error);
    bool deserializeConstants(std::string& error);
    bool deserializeGlobals(std::string& error);
    bool deserializeFunctions(std::string& error);
    bool deserializeMethods(std::string& error);
    bool deserializeEmbeddedSource(std::string& error);
    bool commitDeserializedClasses(std::string& error);
    const QoreClass* resolveClassRefForSession(const char* class_ref,
        const std::unordered_map<std::string, QoreClass*>* local_class_map = nullptr,
        bool pseudo = false) const;
    const QoreProgramLocation* getBlobLocation(int32_t start_line = 0, int32_t end_line = 0) const;
    bool deserializeShellsFromOpenReader(std::string& error);

public:
    //! Phase 4 slice 10: phase-1 entry point — open blob, create type
    //! resolver, create ONLY the shells (namespaces, classes,
    //! hashdecls, enums, typedefs).  Does NOT run any resolution
    //! passes.  After calling this on N blobs against the same
    //! program, call resolveAll() on each session to finish.
    /** Used by `QoreAOTBinaryMultiDeserializer` to enable cross-blob
        reference resolution: all shells across all input blobs land
        in the program's namespace tree before any resolution pass
        runs, so pgm->findClass cross-references resolve regardless
        of blob order.
        @param in_pgm the target program
        @param data blob bytes
        @param size blob byte count
        @param error error string on failure
        @return true on success
    */
    bool openAndDeserializeShells(QoreProgram* in_pgm, const uint8_t* data,
            uint32_t size, std::string& error);
    bool openAndDeserializeShells(QoreProgram* in_pgm, QoreAOTBinaryReader&& open_reader,
            std::string& error);

    //! Enables deserialization of pending constants' recorded compile-time values
    /** Must be called before openAndDeserializeShells(): class-constant payloads are read in the shell phase.
        See preload_parse_constant_values.
    */
    void setPreloadParseConstantValues(bool preload) {
        preload_parse_constant_values = preload;
    }

    //! Swap in a caller-owned type-cache map so this session's
    //! resolver shares lookup results with sibling sessions.
    //! Must be called after openAndDeserializeShells() but before
    //! any resolve() call — typically right after addBlob in the
    //! MultiDeserializer.  The caller owns the map and must keep it
    //! alive for the session's lifetime.
    void setSharedTypeCache(std::unordered_map<std::string, const QoreTypeInfo*>* shared) {
        if (type_resolver) {
            type_resolver->setSharedCache(shared);
        }
    }

    /** Return the exact deserialized variant for a native SLOT_MAPS key.
        @param key the exact native slot key
        @param class_ctx receives the owning class for method variants, or nullptr for functions
        @return the matching variant, or nullptr if no exact binding was cached
    */
    UserVariantBase* findSlotMapVariant(const char* key,
            const qore_class_private*& class_ctx) const {
        class_ctx = nullptr;
        if (!key) {
            return nullptr;
        }
        auto i = slot_variant_bindings.find(std::string_view(key));
        if (i == slot_variant_bindings.end()) {
            return nullptr;
        }
        class_ctx = i->second.class_ctx;
        return i->second.variant;
    }

    //! Add this session's class shells to a caller-owned lookup map, including
    //! anchored/unanchored aliases used by serialized class references.
    void appendClassesToLookupMap(std::unordered_map<std::string, QoreClass*>& map) const;

    //! Install/clear a caller-owned batch class map for the duration of a
    //! multi-blob resolution pass.
    void setBatchClassLookupMap(const std::unordered_map<std::string, QoreClass*>* map) {
        batch_class_lookup_map = map;
    }

    //! Phase 4 slice 10: phase-2 entry point — run all resolution
    //! passes on a session previously opened via
    //! openAndDeserializeShells.  Must be called after every session
    //! in a multi-blob batch has completed its shells-phase, so
    //! pgm->findClass can find cross-blob declarations.
    /** For single-blob callers, this is the complete phase 2.
        For multi-blob batch callers, prefer the phase-split helpers
        below; they let the MultiDeserializer interleave sub-phases
        across sessions so a derived class's parseCommit can't fire
        before its base class's methods have been deserialized in a
        sibling session. */
    bool resolveAll(std::string& error);

    //! Sets the parents of the hashdecls of the binary, except parameterized ones, which parseInit() resolves
    /** Run for every binary of a batch once all of them have created their hashdecls, and before anything that can
        read the members of a hashdecl: the parent of a hashdecl can be in any of the binaries.  A parent that is not
        found, or that inherits the hashdecl itself, is an error.

        @param error the error, if any
        @param preload true before the source of a compile is parsed, which can declare a parent itself: only the
        parents found are set, and the call after the parse reports the others
    */
    bool resolveHashdeclParents(std::string& error, bool preload = false);

    //! Resolve bases, types, and hashdecl members after constant-shell registration.
    /** Runs in the scope of a QoreAOTHashDeclLoad: a parameterized form of a hashdecl of the load that is made here
        has no members until QoreAOTHashDeclLoad::complete() has run, and nothing here reads them.
    */
    bool resolveTypes(std::string& error);

    //! Refuses a class injected in place of a class that reaches it through the classes that it references (the
    //! classes that they are injected in place of, their base classes and import sources; qore#7664)
    /** Run once base classes are attached, whatever the result of the type resolution, which can fail after
        attaching some of them: after resolveTypes() for a single blob (resolveTypesAndMembers()); after the type
        resolution of all the sessions of a batch, as a class of one blob can reach the class that it is injected in
        place of through the classes of another one; and, when a source is parsed with the blobs preloaded, again
        after the source is committed, which attaches the base classes of the source's classes that an AOT class can
        inherit (QoreAOTBinaryMultiDeserializer::finalizeAfterSourceParse()).  Every class that leads back to itself
        releases its reference before the image is refused, so that none of them keeps its classes alive.  The walk
        follows the base classes attached so far: a class whose own base classes are not attached yet, because the
        type resolution failed before reaching it, is still found as the end of a cycle that the base classes attached
        before it form.  A compile that ends between the source-parse resolution and finalizeAfterSourceParse() checks
        them with QoreAOTBinaryMultiDeserializer::checkSourceParseClassInjections().
    */
    bool checkClassInjectionCycles(std::string& error);

    //! Register constant names before resolving types and hashdecl defaults.
    /** Run across all sessions before resolveTypes(): defaults can refer to
        constants in sibling fragments. Constant types and values are resolved
        later, after hashdecl members have been installed. */
    bool registerConstantShellsPhase(std::string& error) {
        return registerClassConstantShells(error) && registerNamespaceConstantShells(error);
    }

    //! Resolve namespace constant types and values after resolveTypes().
    /** All class and namespace constant names must already be registered. */
    bool resolveNamespaceConstantsPhase(std::string& error) {
        return resolveNamespaceConstants(error);
    }

    //! Phase-split 2a-2c — materialize class-constant values.
    /** Must run after class-constant shells and namespace constants are
        registered across all sessions. */
    bool resolveClassConstantValuesPhase(std::string& error) {
        return resolveClassConstantValues(error);
    }

    //! Phase-split 2a-2d — deep-resolve the compile-time values preloaded shells supplied for constants.
    /** Must run after every session has registered its constants: a shell's value can reference a constant
        provided by a sibling fragment, and those references are left deferred while the fragments are still
        being read.  A no-op unless the shells were preloaded for a compile.
    */
    bool materializeParseShellConstantValuesPhase();

    //! Phase-split 2a-2 — register class and namespace constants.
    /** Must run across all sessions after resolveTypes() and before
        resolveMembers(), because member default expressions can reference
        constants from any sibling AOT blob in the batch. */
    bool resolveConstants(std::string& error);

    //! Phase-split 2a-2b — register class static members.
    /** Must run after resolveConstants() and before resolveMembers(), because
        instance-member default expressions can reference class static members. */
    bool resolveStaticMembersPhase(std::string& error);

    //! Phase-split 2a-post — top-level globals.
    /** Must run before function/method deserialization because variant
        signatures can contain native default expressions that reference
        globals declared in a sibling script fragment.  Idempotent after
        the first successful call. */
    bool resolveStaticsAndConstants(std::string& error);

    //! Phase-split 2a-3 — resolve this session's OWN instance members and the expression defaults of its hashdecl
    //! members.
    /** Must run after resolveConstants() and resolveStaticMembersPhase() so
        expression-tree member defaults can resolve constants and static vars,
        after resolveStaticsAndConstants() so they can reference global variables (qore#7493),
        and after deserializeFunctionsAndMethods() so defaults can call functions and class
        static methods. */
    bool resolveMembers(std::string& error);

    //! converts the constant list and hash defaults of this session's hashdecl members and static class variables
    /** Batch mode: must wait until every session has finished resolveMembers(), as the value can be converted to a
        hashdecl of any session.  A value whose conversion would evaluate the initializer of a member of a hashdecl is
        not converted: the initializer is evaluated for each new hash of the hashdecl, and once for a static variable,
        by its init function (or by the first access, if that comes first).

        The hashdecls of the binaries have their parents and members (see QoreAOTHashDeclLoad).  A value that needs a
        hashdecl of the source that is compiled, also as a parent, waits for
        convertPendingConstantInitialValuesPhase(): the types and the default values of its members are resolved when
        the source is committed.
    */
    bool convertConstantInitialValuesPhase(std::string& error);
    //! converts the values that convertConstantInitialValuesPhase() left for the members of their hashdecls
    /** Batch mode: must wait until every session has finished finalizePostIndex()
    */
    bool convertPendingConstantInitialValuesPhase(std::string& error);
    //! converts the initial values of static class variables; see convertConstantInitialValuesPhase()
    bool convertStaticInitialValues(std::string& error);
    //! converts a default value; see convertConstantInitialValuesPhase()
    /** A value that cannot be converted stays as it is: a new hash of the hashdecl raises the error

        @return false, with \a error set, if memory was missing
    */
    bool convertHashDeclDefault(const PendingHashDeclDefault& def, std::string& error);

    //! Phase-split 2a compatibility entry point — resolve base classes, types,
    //! constants, static members, functions/methods, and this session's OWN
    //! members (no inherited imports yet).
    /** Must run before importInheritedMembersPhase() on ANY
        session, because that phase reads members from base
        classes that may live in sibling sessions. */
    bool resolveTypesAndMembers(std::string& error);

    //! Phase-split 2a-sml — re-propagate the super-class map list
    //! (`scl->sml`) on each class in this session, using the
    //! now-fully-populated base-class scls from sibling sessions.
    /** During `resolveClassBases`, `addBaseClass` walks the base's
        `scl->sml` to propagate grandparents into the derived
        class's sml.  If the base is owned by a sibling session
        whose `resolveClassBases` hasn't run yet, its sml is
        incomplete and grandparents never reach the derived
        class — so `processMemberInitializationList` later emits
        an empty `member_init_list` for the grandparents' local
        members.  This phase re-invokes
        `BCSMList::addBaseClassesToSubclass` (which is idempotent
        via duplicate-ID skip in `BCSMList::add`) once every
        session's bases are attached, completing the cross-session
        sml. */
    bool rebuildBaseClassSmlPhase(std::string& error);

    //! marks the list of all ancestors of \a qc complete if it is (issue #6106)
    /** @param resolved the classes of this binary whose base classes have been resolved; a base class that is not
        there must be builtin or initialized; null if the base classes of every class have been resolved
    */
    void markSmlComplete(QoreClass* qc, const std::unordered_set<const QoreClass*>* resolved);

    //! Phase-split 2a-import — copy base-class members into derived
    //! classes.  Batch mode: must wait until every session has
    //! finished resolveMembers() so base classes' member maps are
    //! populated. */
    bool importInheritedMembersPhase(std::string& error);

    //! a class of a batch of images: (the index of its image's session, its index in the session's class_list)
    typedef std::pair<uint32_t, uint32_t> batch_class_ref_t;

    //! Returns the classes of all the images of a batch in one topological order (bases before derived, qore#7591)
    /** The phases that process the classes of a batch bases first (rebuildBaseClassSmlOf(), importInheritedMembersOf(),
        commitClassPrepareOf(), commitClassDoCommitOf(), commitClassImportAbstractOf() and
        commitClassResolveAbstractOf()) process them in this order: a class of an image can inherit a class of a later
        image, and processed image by image, the class was processed before its base classes, and the import of its
        inherited members and its commit recursed through the hierarchy of its base classes, once per level.  The
        classes of an image whose base classes are in the same image or in an earlier one keep the topological order
        of their image.  Must run after the base classes of every image have been resolved.

        @return false if a cycle of base classes across the images was found or if the thread was cancelled, with
        \a error set
    */
    static bool getBatchClassOrder(const std::vector<std::unique_ptr<QoreAOTBinaryDeserializer>>& sessions,
        std::vector<batch_class_ref_t>& order, std::string& error);

    //! rebuildBaseClassSmlPhase() for one class; @p i is its index in class_list
    void rebuildBaseClassSmlOf(uint32_t i);
    //! importInheritedMembersPhase() for one class; @p i is its index in class_list
    bool importInheritedMembersOf(uint32_t i, std::string& error);

    //! Phase-split 2a-2c — deserialize functions and methods.
    /** Adds method variants to every class's pending method map
        (hm/shm).  No parseCommit fires here.  Must run after
        resolveTypes(), resolveConstants(), resolveStaticMembersPhase(), and
        resolveStaticsAndConstants(), and before resolveMembers() so member
        defaults can resolve static calls. */
    bool deserializeFunctionsAndMethods(std::string& error);

    //! Phase-split 2c — commit all newly deserialized classes.
    /** Calls parseCommit on each class in this session's class_list,
        which binds priv->constructor via checkAssignSpecial and moves
        pending method variants into the committed vlist.  Relies on
        every class's method map being populated — in batch mode, the
        MultiDeserializer runs 2b across ALL sessions before running
        2c on any session, so parseCommit's recursive base-class walk
        cannot finalize a sibling-session class before its methods
        were added. */
    bool commitClasses(std::string& error);

    //! Sub-phases of commitClasses, exposed so the MultiDeserializer
    //! can interleave across sessions.
    /** Order: prepare → doCommit → importAbstract → resolveAbstract → validate.
        - prepare: set initialized + has_new_user_changes,
          parseAddAncestors on each method.  No parseCommit.
        - doCommit: parseCommit on each class in topo order.
        - importAbstract: lift parent abstract methods into ahm
          where derived classes don't override them.  Runs after
          doCommit because it checks the committed vlist.
        - resolveAbstract: for each imported abstract, search sibling
          parent classes for a concrete override.  This mirrors the
          source-parse path's `qore_class_private::parseResolveAbstract()`
          which the AOT deserializer bypasses.  Without this, diamond
          inheritance like
              Derived : BaseCxx (provides concrete),
                        BaseQore (inherits abstract)
          is left with stale abstract entries that later trip the
          allow_abstract=false assertion in `execConstructor`.
        - validate: confirm base-class reachability.
        Must run in this order per session.  In batch mode,
        MultiDeserializer runs prepare across all sessions, then
        doCommit across all sessions, etc. */
    bool commitClassesPrepare(std::string& error);
    bool commitClassesDoCommit(std::string& error);
    bool commitClassesImportAbstract(std::string& error);
    bool commitClassesResolveAbstract(std::string& error);
    //! the phases above for one class; @p i is its index in class_list
    void commitClassPrepareOf(uint32_t i);
    void commitClassDoCommitOf(uint32_t i);
    void commitClassImportAbstractOf(uint32_t i);
    void commitClassResolveAbstractOf(uint32_t i);
    //! releases the abstract variants that the classes have implemented, once they have resolved their abstract
    //! methods (the end of commitClassesResolveAbstract())
    void releaseResolvedAbstractVariants();
    bool commitClassesValidate(std::string& error);
    bool resolveBCAExpressionsPhase(std::string& error) {
        return resolveBCAExpressions(error);
    }

    //! Phase-split 2d — resolve pending static-method defaults,
    //! embedded source metadata, rebuild indexes, and resolve BCA
    //! expression blobs.  Must run last.
    /** Single-blob callers invoke this directly.  The multi-deserializer
        instead splits it around a single cross-session index rebuild via
        `finalizePreIndex()` / `finalizePostIndex()` to avoid the O(N*T)
        rebuild (132 sessions × full-tree walk) that dominated the
        finalize phase. */
    bool finalize(std::string& error);

    //! Per-session finalize work that does NOT require rebuilt indexes
    //! (pending static-method defaults + embedded source metadata).
    //! Used by the multi-deserializer before the single cross-session
    //! index rebuild.
    bool finalizePreIndex(std::string& error);

    //! Per-session finalize work that requires rebuilt indexes (BCA
    //! expression resolution).  Used by the multi-deserializer AFTER
    //! the single cross-session index rebuild.
    bool finalizePostIndex(std::string& error);

    //! returns true if the parse sink of the Program holds no exception
    bool isParseSinkClean() const;

    //! returns true if the parse sink of the Program held no exception when the binary was opened
    bool wasParseSinkClean() const {
        return load_sink_clean;
    }

    //! Checks at the end of the last phase of a load that no step of it left an exception in the Program's parse sink
    /** A step can raise an error there and go on, for example when it makes a parameterized form of a declaration: the
        load fails with that error, which would otherwise stay in the Program

        @param sink_clean true if the parse sink held no exception when the load began; if false, nothing is checked,
        as an exception in the sink can be an earlier one
        @param error set to the reason if the load fails

        @return true if the load can go on, false if it fails
    */
    bool checkLoadParseSink(bool sink_clean, std::string& error);

    //! reads the default arguments that read a top-level local, once the top-level locals of the Program exist
    /** The top-level locals of an AOT executable are set when its top-level code is registered
        (TopLevelStatementBlock::setLVarsFromAOTContext()), after the default arguments were first read (qore#5868)
    */
    bool resolveTopLevelNativeExprDefaults(std::string& error);

    //! Install lazy executable IR on source-stripped variants for qcc parse-time calls.
    bool installSourceParseIRFallbacks(std::string& error);

    ~QoreAOTBinaryDeserializer() {
        delete type_resolver;
        // Clean up any pending QoreValues that weren't transferred to the namespace tree
        // (only fires on early-return error paths; normal path transfers ownership)
        for (auto& class_members : pending_instance_members) {
            for (auto& pim : class_members) {
                pim.default_val.discard(nullptr);
            }
        }
        for (auto& hd_pair : pending_hashdecl_members) {
            for (auto& phm : hd_pair.second) {
                phm.default_val.discard(nullptr);
                for (auto& arg : phm.pending_new_args) {
                    arg.discard(nullptr);
                }
                for (auto& arg : phm.pending_complex_default_args) {
                    arg.discard(nullptr);
                }
            }
        }
    }

    //! Deserialize binary metadata into a QoreProgram's namespace tree
    /** @param pgm the target QoreProgram (must be set up with parse options)
        @param data pointer to the binary metadata blob
        @param size size of the binary metadata blob
        @param error receives error message on failure
        @return true on success, false on failure
    */
    bool deserializeIntoProgram(QoreProgram* pgm, const uint8_t* data, uint32_t size, std::string& error);
    bool deserializeIntoProgram(QoreProgram* pgm, QoreAOTBinaryReader&& open_reader, std::string& error);

    //! Get the reader for access to header info after deserialization
    const QoreAOTBinaryReader& getReader() const { return reader; }

    //! Transfer the open reader after all deserialization work is complete.
    QoreAOTBinaryReader takeReader() { return std::move(reader); }

    //! Releases the reader's decompressed metadata pool
    /** Call once deserialization and function registration are complete and the
        reader will not be used again; see
        QoreAOTBinaryReader::releaseDecompressedBody().  The pool is a large,
        process-lifetime allocation for big programs, so releasing it before the
        program runs keeps it out of the steady-state footprint.
    */
    DLLLOCAL void releaseReaderBody() { reader.releaseDecompressedBody(); }

    //! Expose the session's type resolver so the slot-map register
    //! phase can reuse its warmed cache (populated during
    //! deserializeFunctionsAndMethods).  Body-local slot resolutions
    //! for common type paths (`any`, `int`, `*hash<auto>`, ...) hit
    //! the same cache the variant signatures populated, avoiding
    //! ~3 M cold parser round-trips in qwf-scale batches.
    QoreAOTTypeResolver* getTypeResolver() const { return type_resolver; }

    //! Check if explicit --include-source data is present.
    bool hasEmbeddedSource() const { return embedded_source != nullptr; }

    //! Get the embedded source text.
    const char* getEmbeddedSource() const { return embedded_source; }

    //! Get the embedded source text length.
    size_t getEmbeddedSourceLen() const { return embedded_source_len; }

    //! Check if this legacy object names functions that require disabled source fallback.
    bool hasLegacyFallbackFunctions() const { return !fallback_func_names.empty(); }

    //! Returns true if deserialization failed as it ran short of the stack of this thread (QORE_PARSE_STACK_ERR)
    bool threadStackExceeded() const { return thread_stack_exceeded; }

    //! Get the legacy list of function names that need source fallback.
    const std::vector<std::string>& getFallbackFuncNames() const { return fallback_func_names; }

    //! Check if a specific function needs disabled source fallback.
    bool needsFallback(const char* func_name) const {
        for (auto& name : fallback_func_names) {
            if (name == func_name) {
                return true;
            }
        }
        return false;
    }
};

//! Adds the members and default values of the hashdecls of a load in two steps
/** The types of base classes, typedefs, enums and members can name a parameterized form of a hashdecl whose members are
    added later, also by another binary of the batch.  Such a form is made without a parent and without members while the
    object exists, and complete() gives it both, once the hashdecls of all binaries have theirs; the default values of
    the members are read then (see QoreAOTBinaryDeserializer::convertConstantInitialValuesPhase() for their types).

    If the load ends before all forms are complete and within the limits of types (with an error, a cancellation or a C++
    exception), the destructor lets every form of the hashdecls of the load accept no value: the Program can go on after
    a batch that failed.  It runs while the Program lives, with the parse lock of the Program held.
*/
class QoreAOTHashDeclLoad {
public:
    //! The object keeps a reference to \a sessions: all binaries of the load, before the types of any are resolved
    DLLLOCAL QoreAOTHashDeclLoad(const std::vector<QoreAOTBinaryDeserializer*>& sessions);

    DLLLOCAL ~QoreAOTHashDeclLoad();

    DLLLOCAL QoreAOTHashDeclLoad(const QoreAOTHashDeclLoad&) = delete;
    DLLLOCAL QoreAOTHashDeclLoad& operator=(const QoreAOTHashDeclLoad&) = delete;

    //! Completes the forms and reads the default values, when the types of all binaries have been resolved
    /** @return false in case of an error, which is stored in \a error
    */
    DLLLOCAL bool complete(std::string& error);

private:
    const std::vector<QoreAOTBinaryDeserializer*>& sessions;
    //! the forms to complete, with a reference each
    std::vector<const typed_hash_decl_private*> forms;
    //! set when all forms are complete and within the limits of types
    bool forms_done = false;
};

//! Phase 4 slice 10: multi-blob AOT metadata deserializer.
/** Loads N binary metadata blobs into a single QoreProgram with
    DEFERRED resolution — phase 1 (shell creation) runs per blob as it
    arrives, then phase 2 (cross-blob reference resolution) runs once
    after every blob is in.  This lets a caller load a set of per-file
    `.qo`s into a compile program without worrying about topological
    order between them — a class in blob A can inherit from a class in
    blob B regardless of which addBlob() was called first, because both
    classes' shells land in the program's namespace tree before
    resolveClassBases / resolveInstanceMembers / etc. runs.

    Used by:
    - slice 10c's `qcc -c -L<dir>` (preload sibling `.qo`s' decls into
      the compile program before parsing a target source);
    - (future) slice 6b's source-less aggregator (merge fragment
      blobs without re-parsing source).

    The existing single-blob entry point
    `QoreAOTBinaryDeserializer::deserializeIntoProgram` is preserved
    as a 1-blob shortcut (internally: openAndDeserializeShells +
    resolveAll), so existing runtime callers (qore_aot_module_init_v3
    etc.) are unchanged.
*/
class QoreAOTBinaryMultiDeserializer {
    QoreProgram* pgm = nullptr;
    std::vector<std::unique_ptr<QoreAOTBinaryDeserializer>> sessions;

    //! the classes of all the sessions, bases before derived, when there is more than one session (qore#7591)
    /** Set by setBatchClassOrder() once the base classes of every session have been resolved
    */
    std::vector<QoreAOTBinaryDeserializer::batch_class_ref_t> batch_class_order;

    //! Propagated to every session added after it is set; see
    //! QoreAOTBinaryDeserializer::preload_parse_constant_values.
    bool preload_parse_constant_values = false;

    // Shared type-resolver cache across all sessions in the batch.
    // Every addBlob() injects a pointer to this map into the
    // session's type_resolver, so the first session pays for each
    // path lookup and subsequent sessions hit the cache.  Shrinks
    // readAndSetupVariantSignature time from O(sessions × paths)
    // to O(paths) on the hot path.
    std::unordered_map<std::string, const QoreTypeInfo*> shared_type_cache_;

    // Phase-timing accumulators (microseconds).  Populated only
    // when QORE_AOT_PHASE_TIMING env var is set.  Totals across
    // all sessions for each named phase.
    struct PhaseTiming {
        const char* name;
        uint64_t us_total = 0;
    };
    PhaseTiming timings_[13] = {
        {"addBlob",                  0},
        {"resolveTypesAndMembers",   0},
        {"rebuildBaseClassSml",      0},
        {"importInheritedMembers",   0},
        {"resolveStaticsAndConsts",  0},
        {"deserializeFuncsMethods",  0},
        {"commitClassesPrepare",     0},
        {"commitClassesDoCommit",    0},
        {"commitClassesImportAbs",   0},
        {"commitClassesResolveAbs",  0},
        {"commitClassesValidate",    0},
        {"finalize",                 0},
        {"TOTAL",                    0},
    };
    static bool timingEnabled() {
        static int cached = -1;
        if (cached < 0) {
            cached = SystemEnvironment::isSet("QORE_AOT_PHASE_TIMING") ? 1 : 0;
        }
        return cached != 0;
    }
    static uint64_t nowMicros() {
        struct timespec ts;
        clock_gettime(CLOCK_MONOTONIC, &ts);
        return (uint64_t)ts.tv_sec * 1000000ULL + ts.tv_nsec / 1000ULL;
    }

    //! Sets batch_class_order once the base classes of every session have been resolved (qore#7591)
    bool setBatchClassOrder(std::string& error) {
        batch_class_order.clear();
        if (sessions.size() < 2) {
            return true;
        }
        return QoreAOTBinaryDeserializer::getBatchClassOrder(sessions, batch_class_order, error);
    }

    //! Releases the abstract variants that the classes of a batch ordered across its sessions have implemented
    /** Once every class of the batch has resolved its abstract methods; a session that resolves its own classes
        (commitClassesResolveAbstract()) releases them itself
    */
    void releaseResolvedAbstractVariants() {
        if (batch_class_order.empty()) {
            return;
        }
        for (auto& sess : sessions) {
            sess->releaseResolvedAbstractVariants();
        }
    }

    //! Runs a phase that processes the classes bases first on every class of the batch (qore#7591)
    /** The classes of a batch of more than one session are processed in batch_class_order with @p class_fn, so that
        a class whose base classes are in a later session is not processed before them; otherwise each session
        processes its classes in its own order with @p session_fn.
    */
    template <typename SessionFn, typename ClassFn>
    bool runClassPhase(const char* context, std::string& error, SessionFn&& session_fn, ClassFn&& class_fn) {
        if (batch_class_order.empty()) {
            size_t i = 0;
            for (auto& sess : sessions) {
                if (i && !(i % 100) && qore_check_cancel(nullptr, context)) {
                    error = std::string("operation cancelled during ") + context;
                    return false;
                }
                if (!session_fn(*sess)) {
                    return false;
                }
                ++i;
            }
            return true;
        }
        size_t i = 0;
        for (const auto& ref : batch_class_order) {
            if (i && !(i % 100) && qore_check_cancel(nullptr, context)) {
                error = std::string("operation cancelled during ") + context;
                return false;
            }
            if (!class_fn(*sessions[ref.first], ref.second)) {
                return false;
            }
            ++i;
        }
        return true;
    }

public:
    //! Create a multi-deserializer bound to a target program.
    explicit QoreAOTBinaryMultiDeserializer(QoreProgram* in_pgm)
            : pgm(in_pgm) {
    }

    ~QoreAOTBinaryMultiDeserializer() {
        if (timingEnabled()) {
            uint64_t total = 0;
            for (int i = 0; i < 12; ++i) {
                total += timings_[i].us_total;
            }
            timings_[12].us_total = total;
            fprintf(stderr, "[aot-timing] ===== phase totals (usec) "
                "sessions=%zu =====\n", sessions.size());
            for (int i = 0; i < 13; ++i) {
                fprintf(stderr, "[aot-timing]   %-26s %8lu us (%5.1f %%)\n",
                    timings_[i].name,
                    (unsigned long)timings_[i].us_total,
                    total ? 100.0 * timings_[i].us_total / total : 0.0);
            }
            // Sub-breakdown of deserializeFuncsMethods (across all sessions)
            extern uint64_t g_aot_sum_funcs_us;
            extern uint64_t g_aot_sum_methods_us;
            extern uint64_t g_aot_dm_alloc_us;
            extern uint64_t g_aot_dm_sig_us;
            extern uint64_t g_aot_dm_add_us;
            extern uint64_t g_aot_dm_variants;
            fprintf(stderr, "[aot-timing]   (of which: deserializeFunctions   %8lu us)\n",
                (unsigned long)g_aot_sum_funcs_us);
            fprintf(stderr, "[aot-timing]   (of which: deserializeMethods     %8lu us)\n",
                (unsigned long)g_aot_sum_methods_us);
            fprintf(stderr, "[aot-timing]      deserializeMethods variants: %lu\n",
                (unsigned long)g_aot_dm_variants);
            fprintf(stderr, "[aot-timing]      (variant alloc + dynamic_cast  %8lu us)\n",
                (unsigned long)g_aot_dm_alloc_us);
            fprintf(stderr, "[aot-timing]      (readAndSetupVariantSignature  %8lu us)\n",
                (unsigned long)g_aot_dm_sig_us);
            fprintf(stderr, "[aot-timing]      (addUserMethod                 %8lu us)\n",
                (unsigned long)g_aot_dm_add_us);
            extern uint64_t g_aot_dm_sig_setup_us;
            fprintf(stderr, "[aot-timing]         (of signature: setupFromAOTMetadata %8lu us)\n",
                (unsigned long)g_aot_dm_sig_setup_us);
            fflush(stderr);
        }
    }

    //! Deserialize pending constants' recorded compile-time values in every blob added from now on
    /** Set before the first addBlob(); see QoreAOTBinaryDeserializer::preload_parse_constant_values. */
    void setPreloadParseConstantValues(bool preload) {
        preload_parse_constant_values = preload;
    }

    //! Phase 1: open a new blob and create its shells (namespaces,
    //! class declarations, hashdecl/enum/typedef stubs) in the
    //! target program.  Does NOT run resolution passes — call
    //! resolveAll() after every desired blob has been added.
    /** @return true on success; false on blob-open or shell-phase
                failure (error populated) */
    bool addBlob(const uint8_t* data, uint32_t size, std::string& error) {
        uint64_t t0 = timingEnabled() ? nowMicros() : 0;
        QoreAOTBinaryReader reader;
        if (!reader.open(data, size, error)) {
            return false;
        }
        return addBlobIntern(std::move(reader), error, t0);
    }

    //! Phase 1 for a blob whose metadata the caller has already opened (and so decompressed) (qore#6702)
    /** The session takes over the reader, so the metadata is not decompressed again
        @return true on success; false on shell-phase failure (error populated)
    */
    bool addBlob(QoreAOTBinaryReader&& reader, std::string& error) {
        return addBlobIntern(std::move(reader), error, timingEnabled() ? nowMicros() : 0);
    }

private:
    //! Checks the class injections of every session once the base classes of all of them are attached (qore#7664)
    /** A class of one blob can reach the class that it is injected in place of through the classes of another one,
        whose base classes are attached by its own session's type resolution.  Every session is checked, also after
        one has failed, so that each releases the references of its refused classes.
    */
    bool checkClassInjectionCycles(std::string& error) {
        bool ok = true;
        for (auto& sess : sessions) {
            std::string sess_error;
            if (!sess->checkClassInjectionCycles(sess_error) && ok) {
                error = std::move(sess_error);
                ok = false;
            }
        }
        return ok;
    }

    //! Runs the type resolution of every session, then checks the class injections of all of them (qore#7664)
    /** The injections are checked also if the type resolution of a session failed, as the base classes that it and
        the sessions before it attached can close a cycle; the error of the type resolution is reported then.
    */
    template <typename F>
    bool resolveTypesAndCheckInjections(F& runSessionPhase, std::string& error) {
        std::vector<QoreAOTBinaryDeserializer*> all;
        all.reserve(sessions.size());
        for (auto& sess : sessions) {
            all.push_back(sess.get());
        }
        QoreAOTHashDeclLoad hashdecl_load(all);
        bool ok = runSessionPhase("AOT type resolution",
            [&error](QoreAOTBinaryDeserializer& sess) {
                return sess.resolveTypes(error);
            });
        std::string injection_error;
        if (!checkClassInjectionCycles(ok ? error : injection_error)) {
            ok = false;
        }
        return ok && hashdecl_load.complete(error);
    }

    bool addBlobIntern(QoreAOTBinaryReader&& reader, std::string& error, uint64_t t0) {
        // Apply this blob's %prepend-module-path / %append-module-path lists to
        // the target Program BEFORE shell deserialization runs — so any module
        // dependency loads triggered during shell creation see the expected
        // search surface.  Merge is dedup-on-append, matching the semantics of
        // applyModulePathDirective.
        {
            std::vector<std::string> prepended, appended;
            std::string mp_err;
            if (readModulePathLists(reader, prepended, appended, mp_err)) {
                applyModulePathListsToProgram(pgm, prepended, appended);
            }
        }
        auto deser = std::make_unique<QoreAOTBinaryDeserializer>();
        deser->setPreloadParseConstantValues(preload_parse_constant_values);
        if (!deser->openAndDeserializeShells(pgm, std::move(reader), error)) {
            return false;
        }
        // Install the shared type-resolver cache so this session's
        // lookups share results with sibling sessions in the batch.
        deser->setSharedTypeCache(&shared_type_cache_);
        sessions.push_back(std::move(deser));
        if (timingEnabled()) {
            timings_[0].us_total += nowMicros() - t0;
        }
        return true;
    }

public:
    //! Phase 2: run all resolution passes for every blob added since
    //! construction.  Must be called exactly once after all
    //! addBlob()s, before any user code depends on the deserialized
    //! declarations being complete.
    /** Cross-blob references are handled by the existing
        `pgm->findClass` / `runtimeFindClass` lookup paths — each
        resolution pass walks the shared program namespace tree, so
        blob A's class finding blob B's base class "just works" as
        long as both shells have been created.

        The phase-2 sub-steps are interleaved across sessions so
        every class's method map is populated before any session
        commits its classes.  Without the interleave, a sibling
        session that owns a derived class could trigger a recursive
        parseCommit on its base class (owned by a LATER session)
        before that base's methods are deserialized — silently
        committing the base as empty, losing its constructor, and
        breaking base-class-constructor-argument delegation at
        runtime. */
    bool resolveAll(std::string& error) {
        // Phase-sync invariants documented at each sub-phase.
        // Timing (via QORE_AOT_PHASE_TIMING) validates where
        // load-time is actually spent.  Reported in the dtor.
        const bool time_on = timingEnabled();
#define AOT_PHASE_TIME(idx, body)                                    \
        do {                                                         \
            uint64_t _t0 = time_on ? nowMicros() : 0;                \
            body;                                                    \
            if (time_on) {                                           \
                timings_[idx].us_total += nowMicros() - _t0;         \
            }                                                        \
        } while (0)

        auto runSessionPhase = [this, &error](const char* context, auto&& fn) -> bool {
            size_t i = 0;
            for (auto& sess : sessions) {
                if (i && !(i % 100) && qore_check_cancel(nullptr, context)) {
                    error = std::string("operation cancelled during ") + context;
                    return false;
                }
                if (!fn(*sess)) {
                    return false;
                }
                ++i;
            }
            return true;
        };

        std::unordered_map<std::string, QoreClass*> batch_class_lookup_map;
        for (auto& sess : sessions) {
            sess->appendClassesToLookupMap(batch_class_lookup_map);
        }
        for (auto& sess : sessions) {
            sess->setBatchClassLookupMap(&batch_class_lookup_map);
        }
        struct BatchClassLookupScope {
            std::vector<std::unique_ptr<QoreAOTBinaryDeserializer>>& sessions;
            ~BatchClassLookupScope() {
                for (auto& sess : sessions) {
                    sess->setBatchClassLookupMap(nullptr);
                }
            }
        } batch_class_lookup_scope{sessions};

        // Shell creation may add namespace/class/hashdecl declarations before
        // the root lookup indexes are rebuilt.  Cross-blob type and base-class
        // resolution below uses those indexes, so publish the full shell set
        // before any session resolves names.
        if (!sessions.empty()) {
            rebuildRootIndexesOnce();
        }

        // 2a: constant names first, then types/bases, constant values, methods, static members,
        // and each session's OWN instance members.  Methods must be added
        // before static/default resolution can observe or initialize class
        // state; otherwise abstract declarations can arrive after an AOT
        // class was already marked initialized.  The barriers are required
        // for member defaults like Class::Defaults.Key, Class::staticVar,
        // Class::staticMethod(), and signature defaults that reference
        // globals declared in sibling script fragments.
        AOT_PHASE_TIME(1, {
            if (!runSessionPhase("AOT parent hashdecl resolution",
                    [&error](QoreAOTBinaryDeserializer& sess) {
                        return sess.resolveHashdeclParents(error);
                    })) return false;
            if (!runSessionPhase("AOT constant shell registration",
                    [&error](QoreAOTBinaryDeserializer& sess) {
                        return sess.registerConstantShellsPhase(error);
                    })) return false;
            if (!resolveTypesAndCheckInjections(runSessionPhase, error)) return false;
            if (!runSessionPhase("AOT namespace constant resolution",
                    [&error](QoreAOTBinaryDeserializer& sess) {
                        return sess.resolveNamespaceConstantsPhase(error);
                    })) return false;
            if (!runSessionPhase("AOT class constant value resolution",
                    [&error](QoreAOTBinaryDeserializer& sess) {
                        return sess.resolveClassConstantValuesPhase(error);
                    })) return false;
            // a no-op unless the shells were preloaded for a compile; run here too so the entries it
            // releases are never held past the resolution they belong to
            if (!runSessionPhase("AOT preloaded constant value materialization",
                    [](QoreAOTBinaryDeserializer& sess) {
                        return sess.materializeParseShellConstantValuesPhase();
                    })) return false;
            if (!runSessionPhase("AOT global resolution",
                    [&error](QoreAOTBinaryDeserializer& sess) {
                        return sess.resolveStaticsAndConstants(error);
                    })) return false;
            if (!sessions.empty()) {
                rebuildRootIndexesOnce();
            }
            if (!runSessionPhase("AOT function and method deserialization",
                    [&error](QoreAOTBinaryDeserializer& sess) {
                        return sess.deserializeFunctionsAndMethods(error);
                    })) return false;
            if (!sessions.empty()) {
                rebuildRootIndexesOnce();
            }
            // the types of the functions of all binaries, before any expression that can read them is read
            if (!runSessionPhase("AOT function type resolution",
                    [&error](QoreAOTBinaryDeserializer& sess) {
                        return sess.resolveLoadedFunctionTypes(error);
                    })) return false;
            if (!runSessionPhase("AOT static member resolution",
                    [&error](QoreAOTBinaryDeserializer& sess) {
                        return sess.resolveStaticMembersPhase(error);
                    })) return false;
            if (!runSessionPhase("AOT member resolution",
                    [&error](QoreAOTBinaryDeserializer& sess) {
                        return sess.resolveMembers(error);
                    })) return false;
            if (!runSessionPhase("AOT constant initial value conversion",
                    [&error](QoreAOTBinaryDeserializer& sess) {
                        return sess.convertConstantInitialValuesPhase(error);
                    })) return false;
        });
        // 2a-sml: re-propagate super-class map lists now that
        // every session has attached its direct bases.  From here on, the
        // phases that process the classes bases first process the classes
        // of all the sessions in one order (qore#7591).
        AOT_PHASE_TIME(2, {
            if (!setBatchClassOrder(error)) return false;
            if (!runClassPhase("AOT base class map rebuild", error,
                    [&error](QoreAOTBinaryDeserializer& sess) {
                        return sess.rebuildBaseClassSmlPhase(error);
                    },
                    [](QoreAOTBinaryDeserializer& sess, uint32_t i) {
                        sess.rebuildBaseClassSmlOf(i);
                        return true;
                    })) return false;
        });
        // 2a-import: copy base-class members into derived classes
        // only AFTER every session has finished resolveTypesAndMembers.
        AOT_PHASE_TIME(3, {
            if (!runClassPhase("AOT inherited member import", error,
                    [&error](QoreAOTBinaryDeserializer& sess) {
                        return sess.importInheritedMembersPhase(error);
                    },
                    [&error](QoreAOTBinaryDeserializer& sess, uint32_t i) {
                        return sess.importInheritedMembersOf(i, error);
                    })) return false;
        });
        // 2a-post: top-level globals.  Already performed before
        // function/method deserialization; keep this timing bucket reserved
        // so existing phase timing output stays stable.
        AOT_PHASE_TIME(4, {
        });
        // 2b: function and method deserialization used to live here.  It now
        // runs before resolveMembers() so member default expression trees can
        // resolve static method calls.  Keep this timing bucket reserved so
        // existing phase timing output stays stable.
        AOT_PHASE_TIME(5, {
        });
        // 2c: commit classes — 4 sub-phases interleaved across
        // sessions so a session's parseCommit walk can find
        // sibling sessions' classes prepared.
        AOT_PHASE_TIME(6, {
            if (!runClassPhase("AOT class commit prepare", error,
                    [&error](QoreAOTBinaryDeserializer& sess) {
                        return sess.commitClassesPrepare(error);
                    },
                    [](QoreAOTBinaryDeserializer& sess, uint32_t i) {
                        sess.commitClassPrepareOf(i);
                        return true;
                    })) return false;
        });
        AOT_PHASE_TIME(7, {
            if (!runClassPhase("AOT class commit", error,
                    [&error](QoreAOTBinaryDeserializer& sess) {
                        return sess.commitClassesDoCommit(error);
                    },
                    [](QoreAOTBinaryDeserializer& sess, uint32_t i) {
                        sess.commitClassDoCommitOf(i);
                        return true;
                    })) return false;
        });
        AOT_PHASE_TIME(8, {
            if (!runClassPhase("AOT abstract import", error,
                    [&error](QoreAOTBinaryDeserializer& sess) {
                        return sess.commitClassesImportAbstract(error);
                    },
                    [](QoreAOTBinaryDeserializer& sess, uint32_t i) {
                        sess.commitClassImportAbstractOf(i);
                        return true;
                    })) return false;
        });
        AOT_PHASE_TIME(9, {
            if (!runClassPhase("AOT abstract resolution", error,
                    [&error](QoreAOTBinaryDeserializer& sess) {
                        return sess.commitClassesResolveAbstract(error);
                    },
                    [](QoreAOTBinaryDeserializer& sess, uint32_t i) {
                        sess.commitClassResolveAbstractOf(i);
                        return true;
                    })) return false;
            releaseResolvedAbstractVariants();
        });
        AOT_PHASE_TIME(10, {
            if (!runSessionPhase("AOT class validation",
                    [&error](QoreAOTBinaryDeserializer& sess) {
                        return sess.commitClassesValidate(error);
                    })) return false;
        });
        // 2d: finalize — pending static-method defaults, fallback
        // sources, single cross-session index rebuild, BCA resolution.
        //
        // The per-session single-blob `finalize()` used to rebuild the
        // entire root namespace index each time; with N sessions that
        // was O(N * tree_size) — dominant in batch mode.  Split into
        // pre-index + post-index halves so a single rebuild covers the
        // whole batch.
        AOT_PHASE_TIME(11, {
            if (!runSessionPhase("AOT pre-index finalization",
                    [&error](QoreAOTBinaryDeserializer& sess) {
                        return sess.finalizePreIndex(error);
                    })) return false;
            if (!sessions.empty()) {
                rebuildRootIndexesOnce();
            }
            if (!runSessionPhase("AOT post-index finalization",
                    [&error](QoreAOTBinaryDeserializer& sess) {
                        return sess.finalizePostIndex(error);
                    })) return false;
            if (!runSessionPhase("AOT pending constant initial value conversion",
                    [&error](QoreAOTBinaryDeserializer& sess) {
                        return sess.convertPendingConstantInitialValuesPhase(error);
                    })) return false;
        });
#undef AOT_PHASE_TIME
        // once for all binaries: the work for one of them can raise the error of a declaration of another one, and the
        // first one was opened before anything of the others was resolved
        return sessions.empty()
            || sessions.front()->checkLoadParseSink(sessions.front()->wasParseSinkClean(), error);
    }

    //! Resolve sibling blobs far enough that a following source parseCommit()
    //! can commit the combined source/stub/AOT program in one normal pass.
    bool resolveForSourceParse(std::string& error) {
        auto runSessionPhase = [this, &error](const char* context, auto&& fn) -> bool {
            size_t i = 0;
            for (auto& sess : sessions) {
                if (i && !(i % 100) && qore_check_cancel(nullptr, context)) {
                    error = std::string("operation cancelled during ") + context;
                    return false;
                }
                if (!fn(*sess)) {
                    return false;
                }
                ++i;
            }
            return true;
        };

        std::unordered_map<std::string, QoreClass*> batch_class_lookup_map;
        for (auto& sess : sessions) {
            sess->appendClassesToLookupMap(batch_class_lookup_map);
        }
        for (auto& sess : sessions) {
            sess->setBatchClassLookupMap(&batch_class_lookup_map);
        }
        struct BatchClassLookupScope {
            std::vector<std::unique_ptr<QoreAOTBinaryDeserializer>>& sessions;
            ~BatchClassLookupScope() {
                for (auto& sess : sessions) {
                    sess->setBatchClassLookupMap(nullptr);
                }
            }
        } batch_class_lookup_scope{sessions};

        // Publish all preloaded shell declarations before resolving sibling
        // types and bases.  The source parser also needs this when it runs
        // before resolveForSourceParse(), so compileScriptFile() calls
        // rebuildShellIndexes() after the preload loop.
        if (!sessions.empty()) {
            rebuildRootIndexesOnce();
        }

        if (!runSessionPhase("AOT parent hashdecl resolution",
                [&error](QoreAOTBinaryDeserializer& sess) {
                    return sess.resolveHashdeclParents(error);
                })) {
            return false;
        }
        if (!runSessionPhase("AOT constant shell registration",
                [&error](QoreAOTBinaryDeserializer& sess) {
                    return sess.registerConstantShellsPhase(error);
                })) {
            return false;
        }
        if (!resolveTypesAndCheckInjections(runSessionPhase, error)) {
            return false;
        }
        if (!runSessionPhase("AOT namespace constant resolution",
                [&error](QoreAOTBinaryDeserializer& sess) {
                    return sess.resolveNamespaceConstantsPhase(error);
                })) {
            return false;
        }
        if (!runSessionPhase("AOT class constant value resolution",
                [&error](QoreAOTBinaryDeserializer& sess) {
                    return sess.resolveClassConstantValuesPhase(error);
                })) {
            return false;
        }
        if (!runSessionPhase("AOT preloaded constant value materialization",
                [](QoreAOTBinaryDeserializer& sess) {
                    return sess.materializeParseShellConstantValuesPhase();
                })) {
            return false;
        }
        if (!runSessionPhase("AOT global resolution",
                [&error](QoreAOTBinaryDeserializer& sess) {
                    return sess.resolveStaticsAndConstants(error);
                })) {
            return false;
        }
        if (!sessions.empty()) {
            rebuildRootIndexesOnce();
        }
        if (!runSessionPhase("AOT function and method deserialization",
                [&error](QoreAOTBinaryDeserializer& sess) {
                    return sess.deserializeFunctionsAndMethods(error);
                })) {
            return false;
        }
        if (!sessions.empty()) {
            rebuildRootIndexesOnce();
        }
        // the types of the functions of all binaries, before the source is committed and before any expression that
        // can read them is read
        if (!runSessionPhase("AOT function type resolution",
                [&error](QoreAOTBinaryDeserializer& sess) {
                    return sess.resolveLoadedFunctionTypes(error);
                })) {
            return false;
        }
        if (!runSessionPhase("AOT static member resolution",
                [&error](QoreAOTBinaryDeserializer& sess) {
                    return sess.resolveStaticMembersPhase(error);
                })) {
            return false;
        }
        if (!runSessionPhase("AOT member resolution",
                [&error](QoreAOTBinaryDeserializer& sess) {
                    return sess.resolveMembers(error);
                })) {
            return false;
        }
        if (!runSessionPhase("AOT constant initial value conversion",
                [&error](QoreAOTBinaryDeserializer& sess) {
                    return sess.convertConstantInitialValuesPhase(error);
                })) {
            return false;
        }
        // the phases that process the classes bases first process the classes of all the sessions in one order
        // (qore#7591)
        if (!setBatchClassOrder(error)) {
            return false;
        }
        if (!runClassPhase("AOT base class map rebuild", error,
                [&error](QoreAOTBinaryDeserializer& sess) {
                    return sess.rebuildBaseClassSmlPhase(error);
                },
                [](QoreAOTBinaryDeserializer& sess, uint32_t i) {
                    sess.rebuildBaseClassSmlOf(i);
                    return true;
                })) {
            return false;
        }
        if (!runClassPhase("AOT inherited member import", error,
                [&error](QoreAOTBinaryDeserializer& sess) {
                    return sess.importInheritedMembersPhase(error);
                },
                [&error](QoreAOTBinaryDeserializer& sess, uint32_t i) {
                    return sess.importInheritedMembersOf(i, error);
                })) {
            return false;
        }
        if (!runClassPhase("AOT class commit prepare", error,
                [&error](QoreAOTBinaryDeserializer& sess) {
                    return sess.commitClassesPrepare(error);
                },
                [](QoreAOTBinaryDeserializer& sess, uint32_t i) {
                    sess.commitClassPrepareOf(i);
                    return true;
                })) {
            return false;
        }
        if (!sessions.empty()) {
            rebuildRootIndexesOnce();
        }

        // Install BCA expression blobs before the following source parseCommit().
        // Source constants may instantiate preloaded sibling classes during
        // that commit, so their explicit base-constructor calls must already
        // be present on the pending constructor variants.
        if (!runSessionPhase("AOT BCA expression resolution",
                [&error](QoreAOTBinaryDeserializer& sess) {
                    return sess.resolveBCAExpressionsPhase(error);
                })) {
            return false;
        }
        return runSessionPhase("AOT source-parse IR fallback installation",
            [&error](QoreAOTBinaryDeserializer& sess) {
                return sess.installSourceParseIRFallbacks(error);
            });
    }

    //! Checks the class injections of every session after resolveForSourceParse() (qore#7664)
    /** For a compile that ends before finalizeAfterSourceParse(), which checks them itself: the commit of the source
        can have attached base classes that close a cycle.  A class whose reference was already released is skipped.
    */
    bool checkSourceParseClassInjections(std::string& error) {
        return checkClassInjectionCycles(error);
    }

    //! Finish AOT-only post-commit work after source parseCommit().
    bool finalizeAfterSourceParse(std::string& error) {
        // an AOT class can have a base class of the source parsed, whose own base classes are attached when the
        // source is committed: the class injections are checked again once it is, before anything else, so that
        // nothing that can fail before skips the check (qore#7664)
        if (!checkClassInjectionCycles(error)) {
            return false;
        }

        // the state after the commit of the source, whose own errors are not those of the binaries
        const bool sink_clean = sessions.empty() || sessions.front()->isParseSinkClean();

        auto runSessionPhase = [this, &error](const char* context, auto&& fn) -> bool {
            size_t i = 0;
            for (auto& sess : sessions) {
                if (i && !(i % 100) && qore_check_cancel(nullptr, context)) {
                    error = std::string("operation cancelled during ") + context;
                    return false;
                }
                if (!fn(*sess)) {
                    return false;
                }
                ++i;
            }
            return true;
        };

        std::unordered_map<std::string, QoreClass*> batch_class_lookup_map;
        for (auto& sess : sessions) {
            sess->appendClassesToLookupMap(batch_class_lookup_map);
        }
        for (auto& sess : sessions) {
            sess->setBatchClassLookupMap(&batch_class_lookup_map);
        }
        struct BatchClassLookupScope {
            std::vector<std::unique_ptr<QoreAOTBinaryDeserializer>>& sessions;
            ~BatchClassLookupScope() {
                for (auto& sess : sessions) {
                    sess->setBatchClassLookupMap(nullptr);
                }
            }
        } batch_class_lookup_scope{sessions};

        if (!runClassPhase("AOT abstract import", error,
                [&error](QoreAOTBinaryDeserializer& sess) {
                    return sess.commitClassesImportAbstract(error);
                },
                [](QoreAOTBinaryDeserializer& sess, uint32_t i) {
                    sess.commitClassImportAbstractOf(i);
                    return true;
                })) {
            return false;
        }
        if (!runClassPhase("AOT abstract resolution", error,
                [&error](QoreAOTBinaryDeserializer& sess) {
                    return sess.commitClassesResolveAbstract(error);
                },
                [](QoreAOTBinaryDeserializer& sess, uint32_t i) {
                    sess.commitClassResolveAbstractOf(i);
                    return true;
                })) {
            return false;
        }
        releaseResolvedAbstractVariants();
        if (!runSessionPhase("AOT class validation",
                [&error](QoreAOTBinaryDeserializer& sess) {
                    return sess.commitClassesValidate(error);
                })) {
            return false;
        }
        if (!runSessionPhase("AOT pre-index finalization",
                [&error](QoreAOTBinaryDeserializer& sess) {
                    return sess.finalizePreIndex(error);
                })) {
            return false;
        }
        if (!sessions.empty()) {
            rebuildRootIndexesOnce();
        }
        if (!runSessionPhase("AOT post-index finalization",
                [&error](QoreAOTBinaryDeserializer& sess) {
                    return sess.finalizePostIndex(error);
                })
                || !runSessionPhase("AOT pending constant initial value conversion",
                    [&error](QoreAOTBinaryDeserializer& sess) {
                        return sess.convertPendingConstantInitialValuesPhase(error);
                    })) {
            return false;
        }
        return sessions.empty() || sessions.front()->checkLoadParseSink(sink_clean, error);
    }

    //! Number of blobs currently in-session.
    size_t sessionCount() const { return sessions.size(); }

    //! Rebuild root namespace indexes after shell preload so source parsing can
    //! resolve sibling `.qo` declarations before the later resolution pass.
    /** Also sets the parents of the preloaded hashdecls that are preloaded themselves.  The parse makes no concrete
        form of a hashdecl, so that it always has the parent that resolveForSourceParse() sets, also one that the
        source declares.
    */
    void rebuildShellIndexes() {
        if (!sessions.empty()) {
            rebuildRootIndexesOnce();
            // what is not done here is done, or reported, by resolveForSourceParse()
            std::string ignored;
            for (auto& sess : sessions) {
                if (!sess->resolveHashdeclParents(ignored, true)) {
                    break;
                }
            }
        }
    }

    //! Access a specific session by insertion index (slice 10g).
    //! Used by the batch-register end path to pull each session's
    //! reader for per-blob registerAOTFunctionsFromSlotMaps + init
    //! execution.  Index must be < sessionCount().
    QoreAOTBinaryDeserializer& session(size_t i) { return *sessions[i]; }

private:
    //! Rebuild the target program's root namespace indexes once for
    //! the entire batch (replaces the per-session rebuild that ran in
    //! each finalize()).  Implemented in QoreAOTBinary.cpp to keep
    //! qore_program_private and qore_root_ns_private out of this header.
    void rebuildRootIndexesOnce();
};

// ---- IR Function Serialization (Phase 5) ----

//! Instruction group tag for IR function serialization
/** Identifies the instruction subclass for correct serialization/deserialization
    of subclass-specific fields. Stored as a u8 in the binary format.
*/
enum class QoreIRInstGroup : uint8_t {
    Base = 0,               //!< QoreIRInstruction — no extra fields
    Const = 1,              //!< QoreIRConstInstruction
    Branch = 2,             //!< QoreIRBranchInstruction
    BranchIf = 3,           //!< QoreIRBranchIfInstruction
    Return = 4,             //!< QoreIRReturnInstruction
    Throw = 5,              //!< QoreIRThrowInstruction
    Local = 6,              //!< QoreIRLocalInstruction
    Var = 7,                //!< QoreIRVarInstruction
    LValue = 8,             //!< QoreIRLValueInstruction
    Expr = 9,               //!< QoreIRExprInstruction
    CallDirect = 10,        //!< QoreIRCallDirectInstruction
    CallMethodDirect = 11,  //!< QoreIRCallMethodDirectInstruction
    InvokeMethodDirect = 12,//!< QoreIRInvokeMethodDirectInstruction
    CallStaticDirect = 13,  //!< QoreIRCallStaticDirectInstruction
    DotEvalMethodDirect = 14, //!< QoreIRDotEvalMethodDirectInstruction
    InvokeDotEvalMethodDirect = 15, //!< QoreIRInvokeDotEvalMethodDirectInstruction
    Invoke = 16,            //!< QoreIRInvokeInstruction
    ScopeEnter = 17,        //!< QoreIRScopeEnterInstruction
    ScopeExit = 18,         //!< QoreIRScopeExitInstruction
    LandingPad = 19,        //!< QoreIRLandingPadInstruction
    SwitchInt = 20,         //!< QoreIRSwitchIntInstruction
    SwitchString = 21,      //!< QoreIRSwitchStringInstruction
    Phi = 22,               //!< QoreIRPhiInstruction
    Guard = 23,             //!< QoreIRGuardInstruction
    ImplicitArg = 24,       //!< QoreIRImplicitArgInstruction
    HashKeyAccess = 25,     //!< QoreIRHashKeyAccessInstruction
    SelfMember = 26,        //!< QoreIRSelfMemberInstruction
    StaticVar = 27,         //!< QoreIRStaticVarInstruction
    NewObject = 28,         //!< QoreIRNewObjectInstruction
    LoadConst = 29,         //!< QoreIRLoadConstantInstruction
    CreateClosure = 30,     //!< QoreIRCreateClosureInstruction
    CreateCallRef = 31,     //!< QoreIRCreateCallRefInstruction
    CreateMethodRef = 32,   //!< QoreIRCreateMethodRefInstruction
    CreateParseRef = 33,    //!< QoreIRCreateParseRefInstruction
    NewHashDecl = 34,       //!< QoreIRNewHashDeclInstruction
    NewComplexHash = 35,    //!< QoreIRNewComplexHashInstruction
    NewComplexList = 36,    //!< QoreIRNewComplexListInstruction
    VrnConstruct = 37,      //!< QoreIRVrnConstructInstruction
    HashKeyStore = 38,      //!< QoreIRHashKeyStoreInstruction
    ListIndexStore = 39,    //!< QoreIRListIndexStoreInstruction
    FusedAddLocal = 40,     //!< QoreIRAddAssignLocalIntInstruction
    FusedIncLocal = 41,     //!< QoreIRIncrementLocalIntInstruction
    FusedBrLtLocal = 42,    //!< QoreIRBranchIfLtLocalIntInstruction
    MapHashKey = 43,        //!< QoreIRMapHashKeyInstruction
    OnBlockExit = 44,       //!< QoreIROnBlockExitInstruction
    IteratorCreate = 45,    //!< QoreIRIteratorCreateInstruction
    IteratorNext = 46,      //!< QoreIRIteratorNextInstruction
    SwitchRegexMatch = 47,  //!< QoreIRSwitchRegexMatchInstruction
    RefForeachInit = 48,    //!< QoreIRRefForeachInitInstruction
    MakeHashConstKeys = 49, //!< QoreIRMakeHashConstKeysInstruction
    SwitchCaseMatch = 50,   //!< QoreIRSwitchCaseMatchInstruction
    Context = 51,           //!< QoreIRContextInstruction
    Summarize = 52,         //!< QoreIRSummarizeInstruction
    ListIndexAccess = 53,   //!< QoreIRListIndexAccessInstruction
    NewHashDeclFromHash = 54, //!< QoreIRNewHashDeclFromHashInstruction
    HashKeyStoreDynamic = 55, //!< QoreIRHashKeyStoreDynamicInstruction
    LValuePath = 56,        //!< QoreIRLValuePathInstruction
    MakeList = 57,          //!< QoreIRMakeListInstruction
    MakeHash = 58,          //!< QoreIRMakeHashInstruction
    CallClosureDirect = 59, //!< Native closure/call-reference invocation
    Backquote = 60,         //!< QoreIRBackquoteInstruction
    Find = 61,              //!< QoreIRFindInstruction
    Background = 62,        //!< QoreIRBackgroundInstruction
    ContextRef = 63,        //!< QoreIRContextRefInstruction
    TypedBase = 64,         //!< QoreIRInstruction with element_type metadata
    NewComplexBuffer = 65,  //!< QoreIRNewComplexBufferInstruction
    Plugin = 66,            //!< QoreIRPluginInstruction
    DebugStatement = 67,    //!< QoreIRDebugStatementInstruction
    Unsupported = 0xFF,     //!< Instruction cannot be serialized
};

//! Callback for serializing AST expressions embedded in IR instructions
/** Called for each QoreValue expr/lvalue field that needs serialization.
    Must write the expression data in AOTExprKind format (u8 kind + kind-specific refs).
    @param writer binary writer
    @param expr the AST expression to serialize
    @return true on success, false if expression cannot be serialized
*/
typedef std::function<bool(QoreAOTBinaryWriter& writer, const QoreValue& expr)> AOTExprWriteFunc;

//! Callback for deserializing AST expressions embedded in IR instructions
/** Reads expression data in AOTExprKind format and reconstructs the AST expression.
    @param reader binary reader (for string pool access)
    @param ptr data pointer (advanced past the expression data)
    @param end pointer past end of valid data
    @param error receives error message on failure
    @return the reconstructed expression, or NOTHING on failure
*/
typedef std::function<QoreValue(const QoreAOTBinaryReader& reader, const uint8_t*& ptr,
    const uint8_t* end, std::string& error)> AOTExprReadFunc;

//! Serialize a QoreIRFunction to binary format
/** Writes a compact binary representation of the IR function that can be
    deserialized at runtime to reconstruct the function for IR interpreter execution.

    Binary format:
    - Function header: name, max_value_id, max_local_slot_id, num_guards, return_type, block/local counts
    - Local variable slot table: name, type_path, slot_id for each local
    - Body locals list: name, type_path for each body local
    - Blocks: for each block, name, a flag byte (bit 0: is_loop_header, bits 1-3: loop_cancel), instructions
    - Instructions: opcode, group_tag, result, operands, exception_target, group-specific fields

    @param writer binary writer (uses string pool and buffer)
    @param func the IR function to serialize
    @param writeExpr callback for serializing AST expression fields
    @return true on success, false if any instruction cannot be serialized
*/
bool serializeIRFunction(QoreAOTBinaryWriter& writer, const QoreIRFunction& func,
    const AOTExprWriteFunc& writeExpr);

//! Writes the catch-exit depths, the catch-cleanup results, the exit restorations and the exit releases of an IR
//! function, after its blocks (see QORE_AOT_CATCH_TABLES_VERSION, qore#6733, QORE_AOT_EXIT_RESTORE_VERSION, qore#7379,
//! and QORE_AOT_EXIT_RELEASE_VALUES_VERSION, qore#7930)
/** Each of the first three tables is a u32 count and (u16 block index, u16 instruction index, u32 value) entries
    sorted by position; the exit releases are a u32 count and (u16 block index, u16 instruction index, u16 value count,
    u32 value id for each value, u16 temporary count, u32 value id for each temporary of the fold's expression)
    entries sorted by position.  The index of an instruction is that of the written IR, in which a PushTempMarkPair is
    two instructions.

    @return true on success, false (with the serialization error set) if an instruction is out of the format's range
*/
bool qore_aot_write_ir_catch_tables(QoreAOTBinaryWriter& writer, const QoreIRFunction& func);

//! Reads the tables that qore_aot_write_ir_catch_tables() wrote into the IR function read (qore#6733)
/** @param ptr the data pointer, advanced past the tables
    @param end the end of the data
    @param func the function read, whose blocks and instructions are complete
    @param error receives the error message if an entry is malformed: an index beyond the blocks or the instructions
    of a block, an instruction given twice, or an exit restoration of an instruction that sets no implicit context or
    with an invalid kind

    @return true on success, false otherwise
*/
bool qore_aot_read_ir_catch_tables(const uint8_t*& ptr, const uint8_t* end, QoreIRFunction& func,
    std::string& error);

//! The handler functions written or read in the IR of a function (see QORE_AOT_SHARED_HANDLER_VERSION, #6087)
/** A handler function shared by several handlers (QoreIROnBlockExitInstruction::handler_ir) is written in full once,
    where the IR of the function and of its handlers first has it, and as the index of that copy at each other
    handler that has it; the reader shares the function in the same way.  The functions are numbered in the order in
    which their writing starts.  The IR of a function that is not a handler (a function, a closure, a background
    helper) has a table of its own.
*/
struct QoreAOTSharedHandlerTable {
    //! the index of each handler function written
    std::unordered_map<const QoreIRFunction*, uint32_t> written;
    //! the handler functions read, by index (null while one is read)
    std::vector<std::shared_ptr<QoreIRFunction>> read;

    //! Returns the table of the IR function being written or read by this thread, or null if there is none
    DLLLOCAL static QoreAOTSharedHandlerTable*& current();
    //! Set while a handler's IR function is written or read: its IR continues the table of the function containing
    //! it (see QoreAOTSharedHandlerScope)
    DLLLOCAL static bool& nested();
};

//! Gives the IR function written or read by serializeIRFunction() or deserializeIRFunction() its table of the handler
//! functions (see QoreAOTSharedHandlerTable)
class QoreAOTSharedHandlerScope {
public:
    DLLLOCAL QoreAOTSharedHandlerScope() : saved(QoreAOTSharedHandlerTable::current()) {
        if (!QoreAOTSharedHandlerTable::nested()) {
            QoreAOTSharedHandlerTable::current() = &own;
        }
        // the IR functions in this one that are not its handlers, such as closures, have tables of their own
        QoreAOTSharedHandlerTable::nested() = false;
    }

    DLLLOCAL ~QoreAOTSharedHandlerScope() {
        QoreAOTSharedHandlerTable::current() = saved;
    }

private:
    QoreAOTSharedHandlerTable own;
    QoreAOTSharedHandlerTable* saved;
};

//! Deserialize a QoreIRFunction from binary data
/** Reads binary data written by serializeIRFunction() and reconstructs a
    QoreIRFunction suitable for IR interpreter execution.

    @param reader binary reader (for string pool access)
    @param ptr data pointer (advanced past the function data on success)
    @param end pointer past end of valid data
    @param pgm the QoreProgram for namespace/type resolution
    @param readExpr callback for deserializing AST expression fields
    @param enclosing_locals optional name→LocalVar* map from the enclosing function's scope
    @param error receives error message on failure
    @return reconstructed function, or nullptr on failure
*/
std::unique_ptr<QoreIRFunction> deserializeIRFunction(
    const QoreAOTBinaryReader& reader,
    const uint8_t*& ptr,
    const uint8_t* end,
    QoreProgram* pgm,
    const AOTExprReadFunc& readExpr,
    const std::unordered_map<std::string, LocalVar*>* enclosing_locals,
    std::string& error,
    LocalVar** parent_locals_arr = nullptr,
    int num_parent_locals = 0,
    //! If non-null, after reading the IR header's body_locals section,
    //! this vector is extended with func->all_body_locals in the same
    //! order they were written.  Used by closure deserialization so that
    //! EXPR_TREE blobs in the closure body can resolve LocalVar slot
    //! indices that reference body locals (see CLOSURE_CREATE handlers
    //! in lib/QoreAOTRuntime.cpp and lib/QoreAOTExprHandlers.cpp for
    //! the matching writer-side extension in lib/QoreAOTBinary.cpp
    //! classifyAndWriteExpr's closure branch and in
    //! lib/QoreAOTExprSlotHandlers.cpp write_slot_CLOSURE_CREATE).
    std::vector<LocalVar*>* extended_closure_locals = nullptr,
    //! If true, parent_locals_arr is the function's own slot-id-indexed local
    //! table, not just a parent prefix. Used for full source-stripped debug IR.
    bool use_parent_locals_for_all_slots = false,
    //! Optional body-local table already resolved by the surrounding AOT context.
    //! Indexed in serialized body-local order.
    const std::vector<LocalVar*>* direct_body_locals = nullptr,
    //! Optional Program that owns newly created LocalVars. Namespace and type
    //! resolution still use pgm.
    QoreProgram* local_owner_pgm = nullptr,
    //! If true, reconstruct only the function header and local tables, then
    //! advance ptr to end without deserializing blocks or instructions.
    bool metadata_only = false,
    //! Optional sink used for cooperative cancellation during lazy runtime materialization.
    ExceptionSink* cancel_xsink = nullptr,
    //! Optional body-local table of the enclosing AOT context, indexed in serialized body-local order; the
    //! domain of AOTIRLocalBinding::ENCLOSING_BODY_LOCAL records (parent_locals_arr is the domain of
    //! AOTIRLocalBinding::ENCLOSING_SLOT records)
    const std::vector<LocalVar*>* enclosing_body_locals = nullptr,
    //! For a nested handler: the slot-id -> LocalVar map of the IR function containing it.  A nested
    //! handler's slots below its parent_slot_count are the containing function's slots with the same ids.
    const std::unordered_map<uint32_t, LocalVar*>* container_slot_locals = nullptr);

//! Compress metadata blob using zlib
/** Compresses the serialized metadata blob to reduce size and LLVM compilation overhead.
    The compressed data includes the original size as a 4-byte little-endian prefix.

    @param input the uncompressed metadata blob
    @param output receives the compressed data
    @param error receives error message on failure
    @return true on success, false on compression failure
*/
bool compressMetadata(const std::vector<uint8_t>& input,
    std::vector<uint8_t>& output,
    std::string& error);

//! Compress metadata using Zstandard
bool compressMetadataZstd(const std::vector<uint8_t>& input,
    std::vector<uint8_t>& output,
    std::string& error);

//! Decompress metadata blob using zlib
/** Decompresses metadata previously compressed by compressMetadata().

    @param input pointer to compressed data
    @param input_len length of compressed data
    @param output receives the decompressed metadata
    @param error receives error message on failure
    @return true on success, false on decompression failure
*/
bool decompressMetadata(const uint8_t* input, size_t input_len,
    std::vector<uint8_t>& output,
    std::string& error);

//! Decompress metadata encoded by compressMetadataZstd()
bool decompressMetadataZstd(const uint8_t* input, size_t input_len,
    std::vector<uint8_t>& output,
    std::string& error);

// ============================================================================
// Internal Expression Handler Helpers (Phase 3.2+)
// ============================================================================
// These functions are used by expression registry handlers for recursive
// serialization/deserialization of nested expressions.

//! Classify and write a QoreValue expression in AOTExprKind format
//! @param writer binary writer to write to
//! @param expr the expression to serialize
//! @param parent_locals parent function's local slot metadata
//! @param parent_globals parent function's global slot metadata
//! @param const_reverse_map reverse map for constant lookup (optional)
//! @return true if expression was successfully serialized, false otherwise
bool classifyAndWriteExpr(QoreAOTBinaryWriter& writer, const QoreValue& expr,
        const std::vector<AOTLocalSlotId>& parent_locals,
        const std::vector<AOTGlobalSlotId>& parent_globals,
        const AOTConstantReverseMap* const_reverse_map = nullptr);

//! Returns the path of a global or thread-local variable from the root namespace of the Program that declares it
/** A variable of the root namespace has only its name, and the variable of a namespace has the namespaces in it, so
    that the loader finds the variable at exactly the path (qore#10145)
    @param pgm the Program that has the variable, or nullptr for the current Program
    @return the path, or the name of the variable if the Program does not have it
*/
std::string qore_aot_get_global_var_path(const Var* var, QoreProgram* pgm = nullptr);

//! Write a GLOBAL_VARREF expression for \a global_var, matching parent_globals by exact Var* pointer identity first,
//! then falling back to a name-only slot entry or a "name:<name>" reference (qore#8291)
bool qore_aot_write_global_varref(QoreAOTBinaryWriter& writer, const Var* global_var,
        const char* fallback_name, const std::vector<AOTGlobalSlotId>& parent_globals);

//! Write the inner lvalue expression of a ParseReferenceNode, encoding any global/thread-local VarRefNewObjectNode at
//! the lvalue root as ASSIGN(GLOBAL_VARREF, constructor) and any local/closure VarRefNewObjectNode at the lvalue root
//! as LOCAL_VARREF using existing AOTExprKind tags so the variable identity is preserved across AOT serialization
//! without changing the binary format (qore#8291)
bool qore_aot_write_parse_ref_lvalue(QoreAOTBinaryWriter& writer, const QoreValue& lv_expr,
        const std::vector<AOTLocalSlotId>& parent_locals,
        const std::vector<AOTGlobalSlotId>& parent_globals,
        const AOTConstantReverseMap* const_reverse_map = nullptr);

//! Scope owner for a QoreValue root that tracks in-place root replacement (e.g., by
//! qore_aot_normalize_parse_ref_lvalue()) and discards the current root unless released (qore#8291)
struct AOTQoreValueRootGuard {
    QoreValue& root;

    explicit AOTQoreValueRootGuard(QoreValue& r) : root(r) {}

    ~AOTQoreValueRootGuard() {
        root.discard(nullptr);
    }

    AOTQoreValueRootGuard(const AOTQoreValueRootGuard&) = delete;
    AOTQoreValueRootGuard& operator=(const AOTQoreValueRootGuard&) = delete;

    void release() {
        root = QoreValue();
    }
};

//! Normalize the inner lvalue expression read for a ParseReferenceNode: mark local VarRefNode roots thread-safe and
//! reconstruct any ASSIGN(GLOBAL_VARREF, init_expr) root emitted by qore_aot_write_parse_ref_lvalue() into an
//! AOTGlobalVarRefInitNode (qore#8291)
void qore_aot_normalize_parse_ref_lvalue(QoreValue& inner);

//! Write a default-argument value payload for AOT metadata without a fallback marker
/** Writes either a direct QoreAOTValueTag payload or a VT_EXPR_NATIVE payload.
    Unsupported defaults are fatal: the function returns false and sets a
    detailed diagnostic that names the default owner and parameter.
    The caller is responsible for writing any surrounding has-default marker.
    @param writer binary writer to write to
    @param v default argument value or expression to serialize
    @param owner_kind human-readable callable kind for diagnostics
    @param owner_name callable name for diagnostics
    @param param_name parameter name for diagnostics
    @param error receives a detailed failure reason when serialization fails
    @param parent_locals optional parent local-slot metadata for closure defaults
    @param const_reverse_map optional constant reverse map override (defaults to writer.const_reverse_map)
    @return true if the payload was serialized without fallback, false otherwise
*/
bool qoreAOTWriteDefaultArgValuePayload(QoreAOTBinaryWriter& writer, const QoreValue& v,
        const char* owner_kind, const char* owner_name, const char* param_name,
        std::string* error = nullptr,
        const std::vector<AOTLocalSlotId>* parent_locals = nullptr,
        const AOTConstantReverseMap* const_reverse_map = nullptr);

//! Read one expression from inline closure/handler IR binary data
//! @param rdr binary reader for reading data
//! @param p current read pointer (advanced by reading)
//! @param e end of valid data
//! @param err set to error message on failure
//! @param pgm the Qore program for symbol resolution
//! @param locals LocalVar* array for LOCAL_VARREF resolution (may be null)
//! @param num_locals number of entries in locals
//! @param globals Var* array for GLOBAL_VARREF resolution (may be null)
//! @param num_globals number of entries in globals
//! @return reconstructed expression, or NOTHING on failure
QoreValue readOneExpr(
        const QoreAOTBinaryReader& rdr, const uint8_t*& p, const uint8_t* e,
        std::string& err, QoreProgram* pgm,
        LocalVar** locals, int num_locals,
        Var** globals, int num_globals,
        QoreProgram* local_owner_pgm = nullptr);

//! Sets the variables that the expressions in values read by QoreAOTBinaryReader::readValue() bind to, for its scope
/** The default value of a closure's parameter can be a closure that captures a variable of the code that creates the
    closure: it binds to the variables of that code's context, as the closure's own captures do (issue #5903)
*/
class QoreAOTValueLocalsHelper {
public:
    DLLLOCAL QoreAOTValueLocalsHelper(LocalVar** locals, int num_locals, Var** globals, int num_globals,
            QoreProgram* local_owner_pgm);
    DLLLOCAL ~QoreAOTValueLocalsHelper();

private:
    LocalVar** old_locals;
    int old_num_locals;
    Var** old_globals;
    int old_num_globals;
    QoreProgram* old_local_owner_pgm;
};

//! Read one top-level serialized IR instruction expression field.
//!
//! Legacy GENERIC_EVAL is allowed only at this top level when reading old AOT
//! objects: it is the no-payload sentinel for opcodes whose native IR operands
//! are sufficient and whose AST expression field was intentionally omitted.
//! New AOT output must not emit GENERIC_EVAL.
QoreValue readOneTopLevelIRExpr(
        const QoreAOTBinaryReader& rdr, const uint8_t*& p, const uint8_t* e,
        std::string& err, QoreProgram* pgm,
        LocalVar** locals, int num_locals,
        Var** globals, int num_globals,
        QoreProgram* local_owner_pgm = nullptr);

#endif
