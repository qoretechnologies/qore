/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreAOT.h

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

#ifndef _QORE_QOREAOT_H
#define _QORE_QOREAOT_H

#include <array>
#include <cassert>
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <climits>
#include <map>
#include <stdexcept>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <list>
#include <mutex>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <qore/QoreParseOptions.h>
#include "qore/intern/QoreAllocFailure.h"
#include "qore/intern/QoreAOTBinary.h"
#include "qore/intern/QoreCallTargetCheckCache.h"
#include "qore/intern/qore_aot_deps.h"
#include "qore/intern/QoreRetryableOnce.h"

class AbstractStatement;
struct QoreAOTContext;

// Phase 4 slice 11e: strip `%include` lines from a source buffer.
// In batch-compile mode every target file is listed explicitly on
// the qcc command line, so a `%include` that names a sibling target
// would re-parse declarations the batch is already committing —
// producing duplicate-symbol errors from the parser.  Replace each
// matching line with an empty line so diagnostic line numbers line
// up with the on-disk file.  Matches only at line start (optionally
// preceded by whitespace) to avoid consuming `%include` substrings
// inside string or regex literals.
inline std::string qore_aot_strip_include_directives(const std::string& src) {
    std::string out;
    out.reserve(src.size());
    size_t i = 0;
    while (i < src.size()) {
        size_t eol = src.find('\n', i);
        size_t line_end = (eol == std::string::npos) ? src.size() : eol;
        size_t ws = i;
        while (ws < line_end && (src[ws] == ' ' || src[ws] == '\t')) {
            ++ws;
        }
        bool is_include = (line_end - ws >= 8)
            && src.compare(ws, 8, "%include") == 0
            && (line_end - ws == 8 || src[ws + 8] == ' '
                || src[ws + 8] == '\t');
        if (!is_include) {
            out.append(src, i, line_end - i);
        }
        if (eol != std::string::npos) {
            out.push_back('\n');
            i = eol + 1;
        } else {
            i = line_end;
        }
    }
    return out;
}

//! Map a path for final AOT output without changing the physical source used by the compiler.
/** @param path physical source path, or nullptr for an absent location
    @return mapped path, or an empty string for nullptr
*/
std::string qore_aot_map_source_path(const char* path);

//! The longest source identity that qore_aot_script_source_id() returns, in bytes
/** The identity names a source's files in a build directory: the `.qo` and its sidecars (the longest suffix,
    `.qo.declaration-contract.stamp`, plus a temporary-file suffix, stays well under 100 bytes), and the
    `.sha256` digest of QORE_QCC_COMPILE_OBJECTS(); this leaves those names within the 255-byte limit (NAME_MAX)
    of a file name.  QORE_QCC_SOURCE_ID() in cmake/QoreMacros.cmake uses the same value.
*/
constexpr size_t QORE_AOT_SOURCE_ID_MAX = 128;

//! The number of hex digits of the SHA-256 digest in a shortened source identity (128 bits)
constexpr size_t QORE_AOT_SOURCE_ID_HASH_HEX = 32;

//! Returns the source identity of a script-context `.qo`: its file name stem and the name in its register symbols
/** The identity is the canonical path with every byte outside `[A-Za-z0-9_]` replaced by `_`.  When that is longer
    than QORE_AOT_SOURCE_ID_MAX bytes, it is `_h`, the first QORE_AOT_SOURCE_ID_HASH_HEX hex digits of the SHA-256
    digest of the canonical path, `_` and the last bytes of the replaced path that fill QORE_AOT_SOURCE_ID_MAX
    bytes, so it still ends with the source's file name.  `qcc -c --output-dir`, the batch compile in libqore and
    QORE_QCC_SOURCE_ID() in cmake/QoreMacros.cmake all name a source's objects with it, and must agree.

    The digest is computed with OpenSSL, so the library must be initialized: qore_cleanup() unloads the OpenSSL
    providers, after which a long path cannot be named.

    @param canonical_path the canonical (real) path of the source
    @param id the identity on success
    @param error the error message on failure

    @return true on success, false if the digest could not be computed (@p error is set)
*/
DLLEXPORT bool qore_aot_script_source_id(const std::string& canonical_path, std::string& id, std::string& error);

class AbstractQoreFunctionVariant;
class CaseNodeRegex;
class ExceptionSink;
class FunctionEntry;
class LocalVar;
class QoreClass;
class QoreClassCastOperatorNode;
class QoreFunction;
class LocalFunctionCallReferenceNode;
class ParseObjectMethodReferenceNode;
class QoreIRFunction;
class QoreIRLValuePathInstruction;
class QoreMethod;
class QoreMemberInfo;
class QoreClass;
class QoreNamespace;
class QoreParseListNode;
class QoreProgram;
class QoreRecursiveThreadLock;
class QoreStringNode;
class QoreTypeInfo;
class QoreValue;
struct QoreModuleInitContext;
struct QoreAOTDebugMetadata;
struct QoreAOTLazyClosureIR;
struct QoreAOTLazyFunctionIR;
class StatementBlock;
class TypedHashDecl;
class UserVariantBase;

//! Content fingerprint for a source file read by an AOT compile operation.
struct QoreAOTSourceFingerprint {
    std::string path;
    uint64_t size = 0;
    uint64_t hash = 0;
};
class Var;
class qore_class_private;

/** Materialize a lazily retained source-stripped closure IR body.
    @param lazy_ir immutable serialized IR metadata
    @param uvb closure variant receiving the reconstructed IR
    @param xsink exception sink
    @param error output for structural deserialization errors
    @return reconstructed IR, or nullptr on error
*/
std::unique_ptr<QoreIRFunction> qore_aot_materialize_lazy_closure_ir(
    const QoreAOTLazyClosureIR& lazy_ir, UserVariantBase* uvb,
    ExceptionSink* xsink, std::string& error);

/** Materialize a lazily retained source-stripped function body and its slot context.
    @param lazy_ir immutable serialized slot-map and debug-IR metadata
    @param entry_index descriptor-table entry for this function
    @param uvb function variant receiving the reconstructed IR
    @param xsink exception sink
    @param context receives the newly allocated AOT context on success
    @param error output for structural or resolution errors
    @return reconstructed IR, or nullptr on error
*/
std::unique_ptr<QoreIRFunction> qore_aot_materialize_lazy_function_ir(
    const QoreAOTLazyFunctionIR& lazy_ir, uint32_t entry_index, UserVariantBase* uvb,
    ExceptionSink* xsink, QoreAOTContext*& context, std::string& error);

/** Materialize a lazily retained native function slot context.
    @param lazy_ir immutable serialized slot-map metadata and native descriptor
    @param entry_index descriptor-table entry for this function
    @param uvb function variant receiving the reconstructed context
    @param xsink exception sink
    @param error output for structural or resolution errors
    @return newly allocated context, or nullptr on error
*/
QoreAOTContext* qore_aot_materialize_lazy_function_context(
    const QoreAOTLazyFunctionIR& lazy_ir, uint32_t entry_index, UserVariantBase* uvb,
    ExceptionSink* xsink, std::string& error);

//! Resolve an AOT-serialized function name during runtime metadata reconstruction.
/** The name is the one the compiler recorded for a function it resolved (see qore_aot_get_function_identity_name()),
    and it must resolve exactly: a name with a namespace path that does not resolve gives nullptr, never another
    function with the same name.  A call that the compiler left to another source object is resolved with
    qore_aot_resolve_deferred_source_function_entry().
*/
const FunctionEntry* qore_aot_resolve_function_entry_for_slot(QoreProgram* pgm, const char* name);

//! Resolve the function of a call that the compiler left to another source object
/** For a FUNC_CALL whose variant reference is QORE_AOT_DEFERRED_SOURCE_CALL_SLOT.  The name is the path with which
    the source manifest names the function, which a source written without a
    namespace path in a namespace can record with that namespace (OMQ::QDBG_LOG for a call of QDBG_LOG() in namespace
    OMQ), while the program that links the objects has the function elsewhere: when the exact lookup fails, the
    function is found by its name alone, as the parser finds a function called without a namespace path
*/
const FunctionEntry* qore_aot_resolve_deferred_source_function_entry(QoreProgram* pgm, const char* name);

//! Returns the name that identifies a function unambiguously in an AOT image
/** The namespace path without the leading "::" and the function name, ex: "Util::substitute_env_vars". A function in
    the root namespace gets a leading "::" ("::chr"): the bare name resolves through the root function index to the
    builtin of the same name (Qore::chr), while the "::" form names the root namespace's own function.

    @param fe the function entry that the parser resolved
*/
std::string qore_aot_get_function_identity_name(const FunctionEntry* fe);

//! Encodes a resolved function name and any explicit type arguments for qore_aot_resolve_function_ref().
std::string qore_aot_encode_function_ref(std::string name, const QoreTypeParamInstantiation* inst);

//! Returns the name that identifies the function of a function call reference in an AOT image
/** The function's name, or "::name" if the parser resolved the reference to the function of that name in the root
    namespace (see qore_aot_get_function_identity_name())
*/
std::string qore_aot_get_function_ref_name(const LocalFunctionCallReferenceNode* fcr);

//! resolves the encoded name of a function call reference ("name[\ntypeargs:N\n<type path>...]")
/** @param pgm the Program to resolve in
    @param encoded the name written by qore_aot_get_function_ref_name()
    @param containing_signature the signature of the generic function that creates the reference, if known, to
    resolve its type parameters
    @param type_args receives the explicit type arguments (empty if none)
    @return the function entry, or nullptr if the function or a type argument cannot be resolved
*/
const FunctionEntry* qore_aot_resolve_function_ref(QoreProgram* pgm, const char* encoded,
    const UserSignature* containing_signature, std::vector<const QoreTypeInfo*>& type_args);

//! makes the call reference of an encoded name (see qore_aot_resolve_function_ref()), or returns nullptr
LocalFunctionCallReferenceNode* qore_aot_make_function_ref(QoreProgram* pgm, const char* encoded,
    const UserSignature* containing_signature = nullptr);

//! Resolve a namespace function for a serialized class-qualified call after method lookup fails.
const FunctionEntry* qore_aot_resolve_function_entry_for_static_call_fallback(
    QoreProgram* pgm, const QoreClass* qc, const char* class_ref, const char* method_name);

//! Create a dynamic call_function() fallback for an unresolved serialized function call.
QoreValue qore_aot_make_deferred_function_call(QoreProgram* pgm, const char* name, QoreParseListNode* args);

//! Key for source-stripped AOT hashdecl path resolution.
/** A serialized hashdecl path can contain generic receiver type variables; the same
    path must therefore be cached separately for each active receiver type context. */
//! The key of an entry of the type and hashdecl path caches of an AOT context
/** The receiver's type is identified by its address and the serial of its class, as its address can be given to the
    type of a class created after its class was destroyed (see qore_rt_aot_path_cache_receiver_serial() in
    lib/JITRuntime.cpp)
*/
struct QoreAOTHashDeclPathCacheKey {
    std::string path;
    const QoreTypeInfo* receiver_type_info = nullptr;
    //! the instance serial of the receiver's class (qore_class_private::instance_serial), or 0 without a receiver
    uint64_t receiver_serial = 0;

    bool operator==(const QoreAOTHashDeclPathCacheKey& other) const {
        return receiver_type_info == other.receiver_type_info && receiver_serial == other.receiver_serial
            && path == other.path;
    }
};

struct QoreAOTHashDeclPathCacheKeyHash {
    size_t operator()(const QoreAOTHashDeclPathCacheKey& key) const {
        size_t path_hash = std::hash<std::string>()(key.path);
        size_t receiver_hash = std::hash<const QoreTypeInfo*>()(key.receiver_type_info)
            ^ std::hash<uint64_t>()(key.receiver_serial);
        return path_hash ^ (receiver_hash + 0x9e3779b97f4a7c15ULL + (path_hash << 6) + (path_hash >> 2));
    }
};

//! The keys of a path cache of an AOT context in the order they were added, for first-in first-out eviction
/** A ring of pointers to the keys in the map's nodes; \a next is the slot of the oldest key once the ring is full
*/
struct QoreAOTPathCacheOrder {
    std::vector<const QoreAOTHashDeclPathCacheKey*> keys;
    size_t next = 0;
};

//! Immutable object-member metadata resolved for one AOT call site.
struct QoreAOTObjectMemberDescriptor {
    const QoreMemberInfo* info = nullptr;
    const qore_class_private* member_class_ctx = nullptr;
    size_t key_hash = 0;
};

//! One immutable entry in a bounded AOT object-method dispatch cache.
struct QoreAOTMethodDispatchCacheEntry {
    static constexpr size_t MAX_ARGS = 8;

    const QoreClass* receiver_class = nullptr;
    const QoreTypeInfo* receiver_type_info = nullptr;
    const qore_class_private* class_ctx = nullptr;
    // Programs are identified by their never-reused IDs: a later Program can be allocated at a destroyed one's
    // address.  The class and type pointers above are safe as keys because the destruction of a class or hashdecl
    // increments the dispatch epoch, so no entry naming one can match after it is freed.
    qore_program_id_t caller_program_id = 0;
    qore_program_id_t object_program_id = 0;
    const QoreMethod* method = nullptr;
    const AbstractQoreFunctionVariant* variant = nullptr;
    QoreParseOptions parse_options;
    uint64_t dispatch_epoch = 0;
    std::array<const QoreTypeInfo*, MAX_ARGS> arg_types{};
    std::array<uint8_t, MAX_ARGS> arg_states{};
    uint8_t nargs = 0;
    //! the body of \a variant if a call with this key can take the body's native unary entry (#5578 step 5a-5)
    /** Set when the entry is created, for a normal method of one int (float) parameter returning int (float) with
        an argument of exactly that type, whose body is AOT code that can take a fast call, and a key whose caller
        and object Program are the method's own; nullptr otherwise.  The facts are static ones of the variant and the
        key: whether the body published its native entry, a debugger, the sandbox and the object's state are checked
        on every call (qore_rt_try_method_int_unary_v1()).  Cleared (once, by whoever exchanges it to nullptr, which
        then decrements QoreAOTMethodDispatchCache::native_scalar_entries) when the body can never take the call:
        it publishes no native entry (QoreAOTMethodDispatchCacheEntry::NativeScalarMissLimit misses), or uses self
        or argv, and when the entry is replaced in its cache.
    */
    mutable std::atomic<const UserVariantBase*> native_scalar_uvb{nullptr};
    //! the calls that found no native entry of the admitted body (see native_scalar_uvb)
    mutable std::atomic<uint32_t> native_scalar_misses{0};

    //! the misses after which the admission of a body that published no native entry is cleared
    /** The body's first call publishes its entry (qore_rt_bind_method_int_unary_v1()), and the runtime calls the
        body after each miss: a body that has published none after this many calls publishes none
    */
    static constexpr uint32_t NativeScalarMissLimit = 4;
    //! true if the receiver's class has no method of the call's name and \a method is the pseudo-method that the
    //! call reaches (qore_class_private::getStableMissingMethodPseudoMethod(), qore#8144); \a variant is then nullptr
    bool pseudo = false;
    //! true if the receiver's class has no method of the call's name and no pseudo-method of it that the call reaches
    //! (a member that can hold code, methodGate() or the exception): the call is dispatched by name as before (an
    //! entry of the call site by name of an IR instruction, qore_rt_dot_eval_object_pseudo_site(), qore#8160,
    //! qore#8163); \a method and \a variant are then nullptr
    bool by_name = false;
    //! true if \a method is the method that getMethodForEval() found for the key, which the call calls as
    //! evalMethod() calls it, without the lookup (qore_class_private::evalFoundMethod(), an entry of the call site
    //! of an IR instruction, qore#8162); \a variant is then nullptr
    bool found = false;
};

//! Bounded polymorphic cache owned by one AOT call target.
struct QoreAOTMethodDispatchCache {
    static constexpr size_t SIZE = 4;
    //! the entries; written with the lock of qore_cache_stripe_lock() for this cache held, as \ref owned_entries is
    std::atomic<const QoreAOTMethodDispatchCacheEntry*> entries[SIZE];
    std::vector<std::unique_ptr<const QoreAOTMethodDispatchCacheEntry>>
        owned_entries;
    //! the entries in the slots whose admission (QoreAOTMethodDispatchCacheEntry::native_scalar_uvb) is set
    /** A hint read without the read section: a call site whose cache has none tries no native unary continuation
        (qore_rt_try_method_int_unary_v1()), so that a call that cannot take one costs the check only
    */
    std::atomic<uint32_t> native_scalar_entries{0};

    QoreAOTMethodDispatchCache() {
        for (auto& entry : entries) {
            entry.store(nullptr, std::memory_order_relaxed);
        }
    }

};

//! Pre-resolved function call target for AOT fast calls (avoids per-call dynamic_cast)
//! the binding of the arguments of a named function call, serialized before the reference to the call's target
/** written between two 0x01 bytes, which no reference starts with (so the text of the
    reference, such as the default values of a signature, is never taken for a binding):
    "argmap:<result size>:<parameter position of each argument, comma-separated>" for a call bound at parse time,
    "argnames:<count>" followed by one line per argument with its name ("" for a positional argument) for a call
    resolved at run time by parameter name; names are identifiers and contain no newline
*/
struct QoreAOTNamedCallArgs {
    std::vector<size_t> source_to_param;
    size_t result_size = 0;
    name_vec_t names;
    bool has_map = false;
    bool has_names = false;
};

class FunctionCallBase;
class QoreAOTBinaryWriter;
class QoreAOTBinaryReader;

//! Common identity of inline and slot DOT_EVAL_TARGET records. The declaration can be bound before overload selection.
struct QoreAOTDotTarget {
    std::string name;
    std::string type_args;
    QoreAOTNamedCallArgs named;
    const QoreClass* receiver = nullptr;
    const QoreMethod* method = nullptr;
    const AbstractQoreFunctionVariant* variant = nullptr;
    uint8_t flags = 0;
};

DLLLOCAL std::string qore_aot_dot_method_ref(const char* name, const QoreMethod* method,
        const AbstractQoreFunctionVariant* variant, bool pseudo);
DLLLOCAL uint8_t qore_aot_dot_target_flags(const QoreMethod* method, bool pseudo, bool name_dispatch);
DLLLOCAL void qore_aot_write_dot_target_family(QoreAOTBinaryWriter& writer, const QoreMethod* method, bool pseudo);
//! returns the method that a call bound to \a method and \a variant is written with (qore#7411)
DLLLOCAL const QoreMethod* qore_aot_dot_target_method(const QoreMethod* method,
        const AbstractQoreFunctionVariant* variant);
bool qore_aot_read_dot_target(const QoreAOTBinaryReader& reader, const uint8_t*& ptr, const uint8_t* end,
    QoreProgram* pgm, bool slot, QoreAOTDotTarget& target, std::string& error);


//! writes the names of the arguments of a named call reference call (AOTExprKind::CALLREF_CALL_NAMED): u8 count, then
//! a string ref per name; returns false if there are more than 255
DLLLOCAL bool qore_aot_write_callref_arg_names(QoreAOTBinaryWriter& writer, const name_vec_t& names);

//! reads the names written by qore_aot_write_callref_arg_names(); returns the interned names, or nullptr with \a error
//! set if the data is truncated
DLLLOCAL const name_vec_t* qore_aot_read_callref_arg_names(const QoreAOTBinaryReader& reader, const uint8_t*& ptr,
        const uint8_t* end, std::string& error);

//! returns the serialized binding of the arguments of a named call ("" for any other call)
/** @param with_map true to include the parameter positions of a call bound at parse time (an expression tree, whose
    arguments are written in source order); the arguments of a compiled call are passed at their positions
*/
DLLLOCAL std::string qore_aot_named_call_arg_prefix(const FunctionCallBase* call, bool with_map = true);

//! The AOT variant key name(type1,type2,...), using serializable parameter type paths.
std::string getVariantKey(const char* name, const AbstractQoreFunctionVariant* variant);

//! Encodes an inline constructor's class and, for named arguments, the binding and selected constructor signature.
DLLLOCAL std::string qore_aot_inline_constructor_ref(const FunctionCallBase* call, std::string class_ref,
        const char* deferred_signature = nullptr);

//! Finds the exact constructor selected by a named call when the class's variants are available.
DLLLOCAL const AbstractQoreFunctionVariant* qore_aot_find_constructor_variant(const QoreClass* qc,
        const char* signature);

//! sets the binding of the arguments of a named call read with qore_aot_parse_named_call_arg_prefix() on the call
/** a function call resolved at run time by parameter name is replaced with a RuntimeNamedFunctionCallNode

    @return -1 if the value is not a call or the binding does not match its arguments, with the reason in \a error
*/
DLLLOCAL int qore_aot_apply_named_call_args(QoreValue& call, QoreAOTNamedCallArgs& named, std::string& error);

//! removes the serialized binding of the arguments of a named function call from the start of the reference; returns
//! -1 if invalid
DLLLOCAL int qore_aot_parse_named_call_arg_prefix(std::string& ref, QoreAOTNamedCallArgs& named);

//! encodes a QoreListNode's CallArgEvalMap (if any) as an argmap prefix compatible with
//! qore_aot_parse_named_call_arg_prefix()
DLLLOCAL std::string qore_aot_list_call_arg_eval_map_prefix(const QoreValue& val);

//! applies a parsed CallArgEvalMap from qore_aot_parse_named_call_arg_prefix() to a serialized list argument
//! (converting a QoreParseListNode into a needs-eval QoreListNode when needed); returns -1 on error
DLLLOCAL int qore_aot_apply_list_call_arg_eval_map(QoreValue& arg_val, QoreAOTNamedCallArgs& named,
        std::string& error);

struct QoreAOTCallTarget {
    const QoreFunction* func = nullptr;
    const AbstractQoreFunctionVariant* variant = nullptr;
    QoreProgram* pgm = nullptr;
    const UserVariantBase* uvb = nullptr;  //!< cached user variant base for inlined fast path
    const QoreMethod* method = nullptr;    //!< for static/self method calls (pre-resolved)
    const QoreClass* qc = nullptr;         //!< for dot-eval method calls (pre-resolved)
    //! the class, method and variant of a dot-eval method call resolved at parse time, also for a call dispatched by
    //! name: the check of the call's target before its arguments are evaluated uses them (issue #5824)
    const QoreClass* check_qc = nullptr;
    const QoreMethod* check_method = nullptr;
    const AbstractQoreFunctionVariant* check_variant = nullptr;
    //! the cache of the check of the call's target before its arguments (issue #5824)
    QoreCallTargetCheckCache check_cache;
    const QoreTypeInfo* object_type_info = nullptr; //!< instantiated object type for constructor calls
    const QoreTypeInfo* receiver_type_info = nullptr; //!< parameterized receiver type for generic static calls
    const QoreTypeParamInstantiation* explicit_type_param_instantiation = nullptr;
    const char* method_name = nullptr;     //!< for dot-eval fallback (name-based dispatch)
    const char* class_path = nullptr;      //!< for lazy class resolution when registration order delays availability
    const char* variant_sig = nullptr;     //!< constructor/method signature text retained for diagnostics/lazy resolution
    const qore_class_private* class_ctx = nullptr; //!< lexical class context for self/base and constructor calls
    //! Lazily resolved immutable metadata for object member summary lowering.
    std::atomic<const QoreAOTObjectMemberDescriptor*> object_member_descriptor{
        nullptr};
    //! Lazily populated bounded cache for polymorphic object method calls.
    std::atomic<QoreAOTMethodDispatchCache*> method_dispatch_cache{nullptr};
    //! The native fast entry of a function of another module that the call reaches directly (qore#6035), resolved
    //! at the first call by qore_rt_try_get_cross_module_fast_entry(): its state is 0 before, 1 if the fast entry
    //! was found, 2 if the call keeps its runtime path
    std::atomic<const void*> cross_module_fast_entry{nullptr};
    std::atomic<uint8_t> cross_module_fast_state{0};
    bool is_pseudo = false;                //!< for dot-eval pseudo-method calls
    bool is_static_method = false;         //!< method is a static method target
    bool is_self_method = false;           //!< method target came from SelfFunctionCallNode
    bool self_ns_single = false;           //!< unqualified self call; false for explicit base/namespace call
    bool self_is_copy = false;             //!< implicit self copy() call
    bool self_is_abstract = false;         //!< abstract self call requiring virtual dispatch
    //! a named function call resolved at run time by parameter name: evaluated through its call node
    bool runtime_arg_names = false;

    ~QoreAOTCallTarget() {
        delete object_member_descriptor.load(std::memory_order_relaxed);
        delete method_dispatch_cache.load(std::memory_order_relaxed);
    }
};

//! Global builtin path entries are immutable and never replaced; contexts remember validated slots.
static constexpr size_t QORE_AOT_BUILTIN_TYPE_PATH_TABLE_SIZE = 256;

//! Concrete hashdecl paths are immutable AOT globals; their declarations belong to the context's Program.
//! Slots are published once and never replaced. Collisions use the existing bounded path cache.
struct QoreAOTConcreteHashDeclCache {
    static constexpr size_t Size = 32;
    struct Entry {
        const char* path;
        const TypedHashDecl* hd;
    };
    std::array<std::atomic<const Entry*>, Size> entries{};

    static size_t slot(const char* path) {
        uintptr_t address = reinterpret_cast<uintptr_t>(path);
        return (address ^ (address >> 4) ^ (address >> 9)) & (Size - 1);
    }

    ~QoreAOTConcreteHashDeclCache() {
        for (auto& entry : entries) {
            delete entry.load(std::memory_order_relaxed);
        }
    }
};

//! AOT context: runtime-resolved pointer tables for AOT-compiled functions.
/** At compile time, each process-specific pointer (LocalVar*, Var*, QoreValue expr)
    is assigned a numeric slot index. At runtime, the fresh AST is re-lowered in the
    same deterministic order to collect fresh pointers into these arrays. The AOT-compiled
    native code uses index-based lookups instead of embedded pointers.
*/
struct QoreAOTContext {
    //! the context has one reference, which the caller owns; it is released with release()
    QoreAOTContext();

    //! Takes a reference for a thread that runs code with the context
    DLLLOCAL void ref() {
        refs.fetch_add(1, std::memory_order_relaxed);
    }

    //! Releases a reference to \a ctx, if any; the last one deletes the context
    /** The owner of a context (a variant, top-level code, or the code that runs an initializer) has one reference, and so
        does each background thread that runs the helper of a background expression with it: the context of an
        initializer is released when the initializer has run, which such a thread can outlive
    */
    DLLLOCAL static void release(QoreAOTContext* ctx) {
        if (ctx && ctx->refs.fetch_sub(1, std::memory_order_acq_rel) == 1) {
            delete ctx;
        }
    }

    //! Records the variant that owns the context, or nullptr for top-level code and for an initializer
    /** Called once, before the context is published: no thread is started with a context without it
    */
    DLLLOCAL void setOwner(const AbstractQoreFunctionVariant* variant) {
        owner_variant = variant;
        owner_set = true;
    }

    //! the variant that owns the context, if any; see setOwner()
    const AbstractQoreFunctionVariant* owner_variant = nullptr;
    //! true once setOwner() has been called
    bool owner_set = false;

    QoreProgram* pgm = nullptr;     //!< Program owning the deserialized AOT symbols for type/name resolution
    QoreProgram* local_owner_pgm = nullptr;  //!< Optional owner for lazily deserialized LocalVars

    LocalVar** locals = nullptr;    //!< LoadLocal/StoreLocal/LoadClosure/StoreClosure/instantiate
    int num_locals = 0;
    Var** globals = nullptr;        //!< LoadGlobal/StoreGlobal/LoadThreadLocal/StoreThreadLocal
    int num_globals = 0;
    std::vector<std::string> global_names; //!< Runtime fallback names for lazily resolving globals
    std::vector<uint8_t> global_required_imports; //!< Nonzero when missing globals are required imports
    QoreForkSafeMutex global_resolution_mutex; //!< Guards lazy global slot resolution
    uint64_t* exprs = nullptr;      //!< NaN-boxed QoreValue for Invoke/Call/CallMethod/CallStatic/LValue
    int num_exprs = 0;
    //! Always 0: kept in the native function descriptor layout; see QORE_AOT_BACKGROUND_HELPER_VERSION
    int num_stmts = 0;
    CaseNodeRegex** regex_cases = nullptr;       //!< Regex case objects for SwitchRegexMatch
    int num_regex_cases = 0;
    QoreIRLValuePathInstruction** lv_path_insts = nullptr;  //!< LValuePath instruction pointers
    int num_lv_path_insts = 0;

    //! Body locals whose stack slots the standard native entry uses, in instantiation order.
    std::vector<LocalVar*> runtime_body_locals;

    //! True if all body locals are IR-only (enables skipping instantiation in fast call path)
    bool all_body_locals_ir_only = false;

    //! Runtime implicit contexts required by the compiled function.
    bool uses_argv = true;
    bool uses_self = true;

    //! the native entry of a method of one int parameter returning int that a call of the method made by the runtime
    //! takes in place of its normal body (#5578 step 5a-4): published by the normal body at its first call
    //! (qore_rt_bind_method_int_unary_v1()), in memory only (no AOT format change)
    using NativeIntUnaryMethodEntry = int64_t (*)(int64_t, QoreAOTContext*, ExceptionSink*);
    std::atomic<NativeIntUnaryMethodEntry> native_int_unary_method_entry{nullptr};
    //! the native entry of a method of one float parameter returning float, as native_int_unary_method_entry
    //! (qore_rt_bind_method_float_unary_v1())
    using NativeFloatUnaryMethodEntry = double (*)(double, QoreAOTContext*, ExceptionSink*);
    std::atomic<NativeFloatUnaryMethodEntry> native_float_unary_method_entry{nullptr};

    //! True if this context owns the regex_cases (created by buildContextFromSlotMap).
    //! False when regex_cases are borrowed pointers from the IR function (buildAOTContext).
    bool owns_regex_cases = true;

    //! Pre-resolved CallDirect targets indexed by expr slot.
    //! Populated during buildAOTContext() to avoid per-call dynamic_cast in qore_rt_call_direct_aot()
    //! Size == num_exprs; entries with func==nullptr are not CallDirect slots.
    QoreAOTCallTarget* call_targets = nullptr;

    //! Lazily resolved hashdecl paths used by source-stripped AOT typed-container helpers.
    //! The generation distinguishes TLS front-cache entries after context address reuse.
    uint64_t hashdecl_cache_generation = 0;
    //! The entries are keyed by the receiver's type and the serial of its class, which is never reused, and hold at
    //! most QORE_AOT_PATH_CACHE_MAX_ENTRIES entries; guarded by the lock of qore_cache_stripe_lock() for the context
    std::unordered_map<QoreAOTHashDeclPathCacheKey, const TypedHashDecl*, QoreAOTHashDeclPathCacheKeyHash>
        hashdecl_path_cache;
    //! The keys of hashdecl_path_cache in the order they were added, evicted first in first out once it is full
    //! (they point into the map's nodes, which do not move); guarded by the lock of qore_cache_stripe_lock() for the
    //! context
    QoreAOTPathCacheOrder hashdecl_path_cache_order;

    //! Allocated only for concrete hashdecl construction. Entries need neither TLS nor receiver epoch checks:
    //! this context owns the cache and its Program owns the declarations. No-Program contexts do not use it.
    //! Publication is guarded by the lock of qore_cache_stripe_lock() for the context; readers acquire the immutable
    //! cache/entry pointers.
    std::atomic<QoreAOTConcreteHashDeclCache*> concrete_hashdecl_cache{nullptr};

    //! Lazily resolved full type paths used by source-stripped AOT typed-container helpers.
    //! Keyed as hashdecl_path_cache; guarded by the lock of qore_cache_stripe_lock() for the context
    std::unordered_map<QoreAOTHashDeclPathCacheKey, const QoreTypeInfo*, QoreAOTHashDeclPathCacheKeyHash>
        type_path_cache;
    //! The keys of type_path_cache in the order they were added; see hashdecl_path_cache_order
    QoreAOTPathCacheOrder type_path_cache_order;

    //! Shared serialized AOT metadata used to lazily materialize debug IR.
    std::shared_ptr<const QoreAOTDebugMetadata> debug_metadata;
    //! Offset of this function's debug IR payload from its containing metadata section.
    uint32_t debug_ir_offset = 0;
    //! Serialized debug IR payload size. Zero means no lazy debug IR is available.
    uint32_t debug_ir_size = 0;
    //! True when debug_ir_offset addresses the separately compressed DEBUG_IR section.
    bool debug_ir_separate_section = false;

    //! Owned IR function kept alive for LValuePath instruction pointers.
    //! LValuePath instructions reference path data in the IR function; the function must
    //! outlive the context so that lv_path_insts[] pointers remain valid.
    std::unique_ptr<QoreIRFunction> lv_path_ir_func;

    //! Owned LValuePath instructions reconstructed from binary deserialization.
    //! The raw pointers in lv_path_insts[] point into these objects.
    std::vector<std::unique_ptr<QoreIRLValuePathInstruction>> owned_lv_path_insts;

    //! Owned StaticClassVarRefNode objects created during LValuePath deserialization.
    //! These resolve StaticVar path steps at runtime; deref'd in destructor.
    std::vector<AbstractQoreNode*> owned_static_var_refs;

    //! Owned QoreRegexSubstOperatorNode objects created for LValuePath RegexSubst
    //! binary_mut ops.  LValuePath instructions hold them via pattern_expr as
    //! non-owning QoreValue; the context owns them here and derefs them in the
    //! destructor.
    std::vector<AbstractQoreNode*> owned_regex_subst_nodes;

    //! Owned QoreTransliterationOperatorNode objects for LValuePath Transliterate
    //! binary_mut ops.  Same lifetime rules as owned_regex_subst_nodes.
    std::vector<AbstractQoreNode*> owned_transliteration_nodes;

    //! Owned string copies for call target method names from slot map deserialization.
    //! Uses std::list so that element pointers remain stable across insertions.
    std::list<std::string> owned_call_target_strings;

    //! Owned explicit type-parameter instantiations of dot-eval call targets (obj.method<T>()), which have no
    //! expression node to hold them; call_targets[].explicit_type_param_instantiation points to them.
    std::list<std::shared_ptr<const QoreTypeParamInstantiation>> owned_explicit_type_param_insts;

    //! A generated path remains immutable for this context's lifetime.  A bit avoids repeated text checks of a
    //! global builtin path entry after this context validated it.  The global entry must still be acquire-loaded
    //! and its path address checked first; entries are never replaced, so a bit cannot authorize a different entry.
    //! Atomic words allow multiple threads to validate paths in the same context without losing other bits.
    std::array<std::atomic<uint64_t>, QORE_AOT_BUILTIN_TYPE_PATH_TABLE_SIZE / 64> builtin_type_path_validated{};

    bool hasValidatedBuiltinTypePath(size_t slot) const {
        return builtin_type_path_validated[slot / 64].load(std::memory_order_relaxed) & (uint64_t{1} << (slot % 64));
    }

    void validateBuiltinTypePath(size_t slot) {
        builtin_type_path_validated[slot / 64].fetch_or(uint64_t{1} << (slot % 64), std::memory_order_relaxed);
    }

    //! The stack slots required by the standard native entry. The full table retains declaration identities
    //! for deserialization of nested closures and handlers. A context built from source can lack ownership
    //! information for its already-compiled entry, in which case the wrapper instantiates the full list.
    struct NativeBodyLocals {
        std::vector<LocalVar*> declarations;
        uint64_t (*entry)(QoreAOTContext*, ExceptionSink*) = nullptr;
        std::vector<LocalVar*> omitted;
    };
    std::unique_ptr<NativeBodyLocals> native_body_locals;

    const std::vector<LocalVar*>& getDeclaredBodyLocals() const {
        return native_body_locals ? native_body_locals->declarations : runtime_body_locals;
    }

    //! Returns true when source-stripped debug IR can be materialized lazily.
    bool hasLazyDebugIR() const {
        return debug_metadata && debug_ir_size;
    }

    //! Deserialize the stored debug IR payload for debugger execution.
    std::unique_ptr<QoreIRFunction> materializeDebugIR(const char* name, std::string& error);

    //! Allocate arrays based on slot counts
    void allocate() {
        if (num_locals > 0) {
            locals = static_cast<LocalVar**>(calloc(num_locals, sizeof(LocalVar*)));
            if (!locals) {
                throw std::bad_alloc();
            }
        }
        if (num_globals > 0) {
            globals = static_cast<Var**>(calloc(num_globals, sizeof(Var*)));
            if (!globals) {
                throw std::bad_alloc();
            }
        }
        if (num_exprs > 0) {
            exprs = static_cast<uint64_t*>(calloc(num_exprs, sizeof(uint64_t)));
            if (!exprs) {
                throw std::bad_alloc();
            }
#ifdef DEBUG
            if (qore_dbg_aot_parse_ref_alloc_fails()) {
                throw std::bad_alloc();
            }
#endif
            call_targets = new QoreAOTCallTarget[num_exprs]();
        }
        if (num_regex_cases > 0) {
            regex_cases = static_cast<CaseNodeRegex**>(calloc(num_regex_cases, sizeof(CaseNodeRegex*)));
            if (!regex_cases) {
                throw std::bad_alloc();
            }
        }
        if (num_lv_path_insts > 0) {
            lv_path_insts = static_cast<QoreIRLValuePathInstruction**>(
                calloc(num_lv_path_insts, sizeof(QoreIRLValuePathInstruction*)));
            if (!lv_path_insts) {
                throw std::bad_alloc();
            }
        }
    }

private:
    std::atomic<unsigned> refs{1};

    //! Dereferences the held expression values, then frees the arrays; private: only release() deletes a context
    ~QoreAOTContext();
};

//! Releases the reference of a QoreAOTContextHolder
struct QoreAOTContextReleaser {
    DLLLOCAL void operator()(QoreAOTContext* ctx) const {
        QoreAOTContext::release(ctx);
    }
};

//! Holds one reference to an AOT context
using QoreAOTContextHolder = std::unique_ptr<QoreAOTContext, QoreAOTContextReleaser>;

//! Compile-time slot assignment map for AOT pointer indirection.
/** Assigns monotonically increasing slot indices to each unique pointer encountered
    during IR lowering. The same source produces the same AST produces the same IR
    produces the same walk order, guaranteeing that slot indices match between compile
    time and runtime.
*/
struct AOTSlotMap {
    struct DotEvalDirectTarget {
        const QoreClass* qc = nullptr;
        const QoreMethod* method = nullptr;
        const AbstractQoreFunctionVariant* variant = nullptr;
        const char* fallback_method_name = nullptr;
        bool pseudo = false;
    };

    //! the call targets of the overrides that the code calls inline (#5578 step 5a-1), which have no expression: their
    //! slots are in the index space of the expressions, by slot
    std::map<int32_t, DotEvalDirectTarget> additional_method_targets;
    //! the slots of additional_method_targets, by variant
    std::unordered_map<const AbstractQoreFunctionVariant*, int32_t> additional_method_slots;

    std::unordered_map<const void*, int32_t> local_slots;   //!< LocalVar* -> slot index
    std::unordered_map<const void*, int32_t> global_slots;  //!< Var* -> slot index
    std::unordered_map<uint64_t, int32_t> expr_slots;       //!< NaN-boxed expr bits -> slot index
    std::unordered_map<uint64_t, std::string> expr_slot_sources; //!< Expr bits -> originating IR opcode diagnostic
    std::unordered_map<const void*, int32_t> regex_case_slots;  //!< CaseNodeRegex* -> slot index
    std::unordered_map<const void*, int32_t> lv_path_slots;  //!< QoreIRLValuePathInstruction* -> slot
    std::unordered_set<uint64_t> dot_eval_direct_bits;  //!< expr bits from DotEvalMethodDirect (classify as DOT_EVAL_TARGET)
    std::unordered_map<uint64_t, DotEvalDirectTarget> dot_eval_direct_targets; //!< expr bits -> IR-selected target
    std::unordered_set<uint64_t> static_call_pre_evaluated_bits;  //!< CallStatic* expr bits whose args are IR operands
    std::unordered_map<uint64_t, QoreAOTCallRelocationTargetKind> call_relocation_kinds; //!< expr bits -> direct call relocation target kind
    //! expr bits that the runtime evaluates whole as an AST: the expressions of find and context
    /** classified as AOTExprKind::AST_EXPR, which writes them in full as their sub-expressions are written; the
        identity of a call at their root (AOTExprKind::FUNC_CALL, for example) would lose its arguments, which no IR
        instruction evaluates for them (qore#5939)
    */
    std::unordered_set<uint64_t> ast_expr_bits;
    //! the handler functions whose slots buildAOTSlotMap() has added, with the function whose handler each is
    /** A handler function can be shared by several handlers (QoreIROnBlockExitInstruction::handler_ir, #6087); its
        slots are added once for each function that it is a handler of.
    */
    std::set<std::pair<const void*, const void*>> handler_slot_maps_built;

    //! Kinds of the slots of the map, for the diagnostic of a slot assigned while native code is generated
    enum class SlotKind {
        Local,
        Global,
        Expression,
        //! the call target of a method variant without an expression (getAdditionalMethodSlot())
        AdditionalMethod,
        LValuePath,
        RegexCase,
    };

    //! A slot assigned while native code is generated from the map (see beginCodegen())
    struct CodegenAllocation {
        SlotKind kind;
        //! the key of the slot: the expression's NaN-boxed bits, or the pointer for the other kinds
        uint64_t key;
        //! the IR opcode diagnostic given for an expression slot, if any
        std::string source;
        //! the file of the call that assigned the slot
        const char* file;
        //! the line of the call that assigned the slot
        int line;
    };

    //! The error of the first code generation from the map that assigned slots, if any
    /** It stays set when the code is generated again from the map (ex: a function lowered again without being
        outlined after its lowering failed): the slots that the failed generation assigned are in the map then, so
        the code generated again would not assign them, but the walk still does not assign them either.
    */
    std::string codegen_error;

    //! Starts native code generation from the map; calls nest
    /** Every slot that native code uses must be assigned by the slot map walk (buildAOTSlotMap()), as a
        metadata-only compile (ex: \c qcc \c -m \c --from-objects) writes the slot tables of the code of separately
        compiled objects from the walk alone, without generating the code again.  A slot assigned while code is
        generated would be missing there, and the code of the object would use an index that the tables of the
        linked module do not have, so each one is recorded and the compile fails (see endCodegen()).
    */
    void beginCodegen() {
        ++codegen_depth;
    }

    //! Ends native code generation started with beginCodegen()
    /** @return the slots assigned since the outermost beginCodegen(), if this call ends it; the list is cleared
    */
    std::vector<CodegenAllocation> endCodegen() {
        assert(codegen_depth > 0);
        std::vector<CodegenAllocation> rv;
        if (!--codegen_depth) {
            rv.swap(codegen_allocations);
        }
        return rv;
    }

    //! Returns true if this is the outermost native code generation from the map (see beginCodegen())
    bool inOutermostCodegen() const {
        return codegen_depth == 1;
    }

    //! Returns the slots assigned since the outermost beginCodegen() so far
    const std::vector<CodegenAllocation>& getCodegenAllocations() const {
        return codegen_allocations;
    }

    //! Returns a description of the slots assigned while native code was generated, for a compile error
    DLLLOCAL static std::string describeCodegenAllocations(const std::vector<CodegenAllocation>& allocations);

    //! Check if a slot already exists for a LocalVar*
    bool hasLocalSlot(const void* local) const {
        return local_slots.find(local) != local_slots.end();
    }

    //! Get or assign a slot for a LocalVar*
    int32_t getLocalSlot(const void* local, const char* file = __builtin_FILE(), int line = __builtin_LINE()) {
        auto it = local_slots.find(local);
        if (it != local_slots.end()) {
            return it->second;
        }
        noteCodegenAllocation(SlotKind::Local, reinterpret_cast<uintptr_t>(local), std::string(), file, line);
        int32_t slot = 0;
        for (const auto& i : local_slots) {
            slot = std::max(slot, i.second + 1);
        }
        local_slots[local] = slot;
        return slot;
    }

    //! Get or assign a slot for a Var* (global or thread-local)
    int32_t getGlobalSlot(const void* var, const char* file = __builtin_FILE(), int line = __builtin_LINE()) {
        auto it = global_slots.find(var);
        if (it != global_slots.end()) {
            return it->second;
        }
        noteCodegenAllocation(SlotKind::Global, reinterpret_cast<uintptr_t>(var), std::string(), file, line);
        int32_t slot = static_cast<int32_t>(global_slots.size());
        global_slots[var] = slot;
        return slot;
    }

    //! Get or assign a slot for an expression (NaN-boxed QoreValue bits)
    int32_t getExprSlot(uint64_t expr_bits, const std::string& source = std::string(),
            const char* file = __builtin_FILE(), int line = __builtin_LINE()) {
        if (!source.empty() && expr_slot_sources.find(expr_bits) == expr_slot_sources.end()) {
            expr_slot_sources[expr_bits] = source;
        }
        auto it = expr_slots.find(expr_bits);
        if (it != expr_slots.end()) {
            return it->second;
        }
        noteCodegenAllocation(SlotKind::Expression, expr_bits, source, file, line);
        int32_t slot = allocateExprSlot();
        expr_slots[expr_bits] = slot;
        return slot;
    }

    //! Returns the slot of the call target of a method variant that has no expression, assigning it if needed
    /** The call target of an override that the code calls inline (#5578 step 5a-1): its slot is in the index space of
        the expressions and is serialized as a DOT_EVAL_TARGET record (see extractAOTSlotIdentities())

        @param target the class, method and variant of the call target

        @return the slot

        @throw std::length_error if the slot table would exceed the size of the context
    */
    int32_t getAdditionalMethodSlot(const DotEvalDirectTarget& target, const char* file = __builtin_FILE(),
            int line = __builtin_LINE()) {
        assert(target.qc && target.method && target.variant && !target.pseudo);
        auto it = additional_method_slots.find(target.variant);
        if (it != additional_method_slots.end()) {
            return it->second;
        }
        noteCodegenAllocation(SlotKind::AdditionalMethod, reinterpret_cast<uintptr_t>(target.variant), std::string(),
            file, line);
        int32_t slot = allocateExprSlot();
        additional_method_targets.emplace(slot, target);
        additional_method_slots.emplace(target.variant, slot);
        return slot;
    }

    //! Returns the size of the expression and call target tables, including the slots without expressions
    int32_t getNumExprSlots() const {
        return next_expr_slot;
    }

    //! Get or assign a slot for a QoreIRLValuePathInstruction*
    int32_t getLVPathSlot(const void* inst, const char* file = __builtin_FILE(), int line = __builtin_LINE()) {
        auto it = lv_path_slots.find(inst);
        if (it != lv_path_slots.end()) {
            return it->second;
        }
        noteCodegenAllocation(SlotKind::LValuePath, reinterpret_cast<uintptr_t>(inst), std::string(), file, line);
        int32_t slot = static_cast<int32_t>(lv_path_slots.size());
        lv_path_slots[inst] = slot;
        return slot;
    }

    //! Get or assign a slot for a CaseNodeRegex* (SwitchRegexMatch)
    int32_t getRegexCaseSlot(const void* regex_case, const char* file = __builtin_FILE(),
            int line = __builtin_LINE()) {
        auto it = regex_case_slots.find(regex_case);
        if (it != regex_case_slots.end()) {
            return it->second;
        }
        noteCodegenAllocation(SlotKind::RegexCase, reinterpret_cast<uintptr_t>(regex_case), std::string(), file,
            line);
        int32_t slot = static_cast<int32_t>(regex_case_slots.size());
        regex_case_slots[regex_case] = slot;
        return slot;
    }

private:
    //! the nesting depth of beginCodegen()
    int codegen_depth = 0;
    //! the slots assigned while native code was generated
    std::vector<CodegenAllocation> codegen_allocations;
    //! the next slot of the expression index space (getExprSlot(), getAdditionalMethodSlot())
    int32_t next_expr_slot = 0;

    //! Records a slot assigned while native code is generated
    void noteCodegenAllocation(SlotKind kind, uint64_t key, const std::string& source, const char* file, int line) {
        if (codegen_depth) {
            codegen_allocations.push_back(CodegenAllocation{kind, key, source, file, line});
        }
    }

    //! returns the next slot of the expression index space
    /** @throw std::length_error if the slot table would exceed the size of the context
    */
    int32_t allocateExprSlot() {
        if (next_expr_slot == INT32_MAX) {
            throw std::length_error("AOT expression slot table exceeds the context size limit");
        }
        return next_expr_slot++;
    }
};

//! AOT function pointer type: takes QoreAOTContext* and ExceptionSink*
using AotFunctionPtr = uint64_t (*)(QoreAOTContext*, ExceptionSink*);

//! Descriptor for a pre-compiled AOT function
struct QoreAOTFunc {
    const char* name;                           //!< unique function identifier (from IR lowering)
    AotFunctionPtr fn_ptr;                      //!< pre-compiled native code pointer (ctx, xsink)
    int num_locals;                             //!< number of local variable slots
    int num_globals;                            //!< number of global variable slots
    int num_exprs;                              //!< number of expression slots
    int num_stmts;                              //!< number of statement slots (OnBlockExit)
    int num_regex_cases = 0;                    //!< number of regex case slots (SwitchRegexMatch)
    //! the location of the function's body, held by the image; nullptr if unknown (see
    //! UserVariantBase::getAOTBodyLocation())
    const QoreProgramLocation* body_loc = nullptr;
};

//! QoreAOTFunc::num_regex_cases keeps its ABI-sized i32 while carrying context metadata.
constexpr uint32_t QORE_AOT_FUNC_NO_ARGV_CONTEXT = 1U << 30;
constexpr uint32_t QORE_AOT_FUNC_NO_SELF_CONTEXT = 1U << 31;
constexpr uint32_t QORE_AOT_FUNC_HAS_CLOSURE_CONTEXT = 1U << 29;
constexpr uint32_t QORE_AOT_FUNC_REGEX_COUNT_MASK = (1U << 29) - 1;

inline int qore_aot_func_num_regex_cases(const QoreAOTFunc& func) {
    return static_cast<int>(static_cast<uint32_t>(func.num_regex_cases)
        & QORE_AOT_FUNC_REGEX_COUNT_MASK);
}

inline bool qore_aot_func_uses_argv(const QoreAOTFunc& func) {
    return !(static_cast<uint32_t>(func.num_regex_cases) & QORE_AOT_FUNC_NO_ARGV_CONTEXT);
}

inline bool qore_aot_func_uses_self(const QoreAOTFunc& func) {
    return !(static_cast<uint32_t>(func.num_regex_cases) & QORE_AOT_FUNC_NO_SELF_CONTEXT);
}

inline bool qore_aot_func_has_closure_context(const QoreAOTFunc& func) {
    return static_cast<uint32_t>(func.num_regex_cases) & QORE_AOT_FUNC_HAS_CLOSURE_CONTEXT;
}

//! The C ABI entry point of the generated main() of executables compiled by the first qcc versions
/** Refuses the executable: it was compiled before the AOT runtime identity check of executables (issue #6898), so its
    native code was generated for a different Qore library (see qore_aot_run_v4())

    @param label label for the source (e.g. script filename)
    @return 2
*/
extern "C" int qore_aot_run(
    int argc, char** argv,
    const char* source, int source_len,
    const char* label,
    int64_t parse_options,
    const QoreAOTFunc* functions, int num_functions
);

//! The C ABI entry point of the generated main() of executables compiled before the 128-bit parse options
/** Refuses the executable: it was compiled before the AOT runtime identity check of executables (issue #6898), so its
    native code was generated for a different Qore library (see qore_aot_run_v4())

    @param label label for the source (e.g. script filename)
    @return 2
*/
extern "C" int qore_aot_run_v2(
    int argc, char** argv,
    const uint8_t* metadata, int metadata_len,
    const char* label,
    int64_t parse_options,
    const QoreAOTFunc* functions, int num_functions
);

//! Module metadata extracted from .qm source
struct QoreAOTModuleInfo {
    std::string name;           //!< module feature name
    std::string version;        //!< version string
    std::string desc;           //!< description
    std::string author;         //!< author
    std::string url;            //!< URL (optional)
    std::string license;        //!< license string (optional, default "MIT")
    std::vector<std::string> dependencies;  //!< list of required modules (from %requires directives)
    //! list of optional child modules (from %try-child-module directives)
    std::vector<std::string> child_modules;
};

//! C ABI entry point called by AOT-compiled modules from their generated qore_module_init()
/** Parses the embedded source to build the module namespace tree, registers pre-compiled
    function pointers, and returns nullptr on success or an error string on failure.
*/
extern "C" QoreStringNode* qore_aot_module_init(
    const char* source, int source_len,
    const char* label,
    int64_t parse_options,
    const char* mod_name,
    const QoreAOTFunc* functions, int num_functions
);

//! C ABI entry point called by source-stripped AOT modules from their generated qore_module_init()
/** Deserializes binary metadata instead of re-parsing source.
*/
extern "C" QoreStringNode* qore_aot_module_init_v2(
    const uint8_t* metadata, int metadata_len,
    const char* label,
    int64_t parse_options,
    const char* mod_name,
    const QoreAOTFunc* functions, int num_functions
);

//! The C ABI entry point of the generated main() of executables compiled before the AOT runtime identity check
/** Refuses the executable: such an executable records a different AOT runtime identity than this runtime, whose
    sources include this entry point (issue #6898; see qore_aot_run_v4())

    @param label label for the source (e.g. script filename)
    @return 2
*/
extern "C" int qore_aot_run_v3(
    int argc, char** argv,
    const uint8_t* metadata, int metadata_len,
    const char* label,
    int64_t parse_options_lo, int64_t parse_options_hi,
    const QoreAOTFunc* functions, int num_functions
);

//! C ABI entry point called by qcc-compiled executables from their generated main()
/** Checks the AOT runtime identity that the executable was compiled for before anything else: an executable compiled
    by a qcc whose libqore has another identity is refused with an \c AOT-RUNTIME-MISMATCH error on stderr naming both
    identities and exit code 2, before the runtime is initialized and before anything of its image is read or any of
    its native code runs, as an AOT module is refused when it is loaded (issue #6898; see
    design/aot-object-files-and-module-artifacts.md "AOT Module Runtime Identity").  Otherwise it deserializes the
    binary metadata to reconstruct the namespace tree, builds AOT contexts from slot maps, and runs the program.

    The generated main() references this function weakly: run with a libqore that predates it, main() reports the
    mismatch itself.

    @param argc command-line argument count
    @param argv command-line argument vector
    @param identity the AOT runtime identity of the libqore of the qcc that compiled the executable
    @param metadata serialized binary metadata blob
    @param metadata_len length of metadata blob in bytes
    @param label label for the source (e.g. script filename)
    @param parse_options_lo the low 64 bits of the parse options used during original compilation
    @param parse_options_hi the high 64 bits of the parse options used during original compilation
    @param functions array of pre-compiled function descriptors
    @param num_functions number of entries in functions array
    @return exit code (0 = success)
*/
extern "C" DLLEXPORT int qore_aot_run_v4(
    int argc, char** argv,
    const char* identity,
    const uint8_t* metadata, int metadata_len,
    const char* label,
    int64_t parse_options_lo, int64_t parse_options_hi,
    const QoreAOTFunc* functions, int num_functions
);

//! Registers a script object (a script-context \c .qo) into a Program; called by the native code of the object
/** Like qore_aot_script_register(), but checks the AOT runtime identity that the object was compiled for first: an
    object compiled by a qcc whose libqore has another identity is refused with an \c AOT-RUNTIME-MISMATCH error on
    stderr before anything of it is read or registered, and an active batch of the Program then fails in
    qore_aot_script_end_batch() before anything of the batch runs (issue #6898)

    @param identity the AOT runtime identity of the libqore of the qcc that compiled the object

    @return 0 on success, 14 if the object was refused, another non-zero value on another failure
*/
extern "C" DLLEXPORT int qore_aot_script_register_v2(const char* identity, QoreProgram* tpgm,
        const uint8_t* metadata, int metadata_len, const char* label, const QoreAOTFunc* functions,
        int num_functions);

//! Registers the native code of a script object whose declarations an aggregate object registered
/** The identity is checked as by qore_aot_script_register_v2()

    @param identity the AOT runtime identity of the libqore of the qcc that compiled the object

    @return 0 on success, 14 if the object was refused, another non-zero value on another failure
*/
extern "C" DLLEXPORT int qore_aot_script_register_native_v2(const char* identity, QoreProgram* tpgm,
        const uint8_t* metadata, int metadata_len, const char* label, const QoreAOTFunc* functions,
        int num_functions);

//! C ABI entry point called by source-stripped AOT modules from their generated qore_module_init() (v3 - full 128-bit parse_options)
/** Like qore_aot_module_init_v2, but accepts full 128-bit parse options as two int64_t values.
*/
extern "C" QoreStringNode* qore_aot_module_init_v3(
    const uint8_t* metadata, int metadata_len,
    const char* label,
    int64_t parse_options_lo, int64_t parse_options_hi,
    const char* mod_name,
    const QoreAOTFunc* functions, int num_functions
);

//! A native fast entry of a function of an AOT module, in the table that the module registers (qore#6035)
/** The layout is the one that qcc generates (generateModuleABIV2()).
*/
struct QoreAOTFastEntry {
    //! the function's standard native entry, which its variant holds (UserVariantBase::getCachedAOTFunction())
    AotFunctionPtr fn;
    //! the function's native fast entry
    const void* fast_fn;
    //! the symbol of the fast entry, which encodes its ABI contract (finalizeAOTBatchFastEntrySymbols())
    const char* fast_symbol;
};

//! Registers the metadata and the native fast entries of an AOT module; called by its generated init function
/** The fast entries let the code of another module call the module's functions natively
    (qore_rt_try_get_cross_module_fast_entry()), and the metadata lets a module compiled against this one find their
    ABI (qore_aot_get_module_metadata()).  The arrays are the module's own data, which stays valid until the module
    unregisters them with qore_aot_unregister_module_fast_entries_v1().
*/
extern "C" void qore_aot_register_module_fast_entries_v1(const char* mod_name, const uint8_t* metadata,
    int32_t metadata_len, const QoreAOTFastEntry* entries, int32_t num_entries);

//! Removes the registration of qore_aot_register_module_fast_entries_v1(); called by the module's delete function
extern "C" void qore_aot_unregister_module_fast_entries_v1(const char* mod_name, const QoreAOTFastEntry* entries,
    int32_t num_entries);

//! The highest number of parameters of a function with a call-reference entry (QoreAOTCallRefEntry)
//! The highest number of parameters and captured values together of a closure with a call-reference entry
constexpr unsigned QORE_AOT_CALLREF_MAX_PARAMS = 15;

//! The highest number of captured values of a closure with a call-reference entry (as many as
//! qore_ir_get_readonly_scalar_closure_captures() admits)
constexpr unsigned QORE_AOT_CALLREF_MAX_CAPTURES = 4;

//! The native entry of an AOT function that a call through a reference to it can take (qore#5578)
/** The entry takes the arguments in an array of raw slots, one for each parameter, in the kind of the parameter
    (BatchCalleeParamKind): the bits of an int, a float or a bool (0 or 1) or a borrowed NaN-boxed value, and returns its
    value in the same raw form, in the kind of its return (BatchCalleeReturnKind).  qcc generates it as an adapter that
    calls the function's native fast entry, which reads nothing of its own AOT context (a context-independent fast
    entry), with the AOT context of the callee's Program; see QoreIRToLLVM::emitAOTCallRefEntries().

    The entry of a closure (QoreAOTCallRefEntry::ncaptures) takes the values of the variables that the closure captures
    after its arguments, one slot for each, in the order of QoreAOTCallRefEntry::capture_names, each in the native kind
    of its variable: the adapter calls the closure's native fast entry
    (<tt>\<closure\>_direct_fast(params..., captures..., ctx, xsink)</tt>), which takes them as parameters.
*/
using QoreAOTCallRefFn = uint64_t (*)(const uint64_t* raw_args, QoreAOTContext* callee_ctx, ExceptionSink* xsink);

//! Encodes the signature of a call-reference entry: the return kind in the low two bits, then two bits for each
//! parameter kind, the first parameter's first (the code of qore#5578: ret | arg << 2); for a closure, the kinds of
//! its captured values follow those of its parameters
constexpr uint32_t qore_aot_callref_sig_code(uint8_t ret_kind, const uint8_t* kinds, unsigned nparams) {
    uint32_t code = ret_kind & 3;
    for (unsigned i = 0; i < nparams; ++i) {
        code |= static_cast<uint32_t>(kinds[i] & 3) << (2 + 2 * i);
    }
    return code;
}

//! A call-reference entry of an AOT function in the table that its image registers (qore#5578)
/** The layout is the one that qcc generates (QoreIRToLLVM::emitAOTCallRefEntries()); an image gives its table to
    qore_aot_register_callref_entries_v2().  A change of the layout needs registration functions of a new version, as
    the image's constructor function registers its table before the reader checks the image's format.
*/
struct QoreAOTCallRefEntry {
    //! the function's standard native entry, which its variant holds (UserVariantBase::getCachedAOTFunction())
    AotFunctionPtr fn;
    //! the call-reference entry
    QoreAOTCallRefFn cref_fn;
    //! the signature: qore_aot_callref_sig_code() of the return kind and the parameter kinds
    uint32_t sig_code;
    //! the number of parameters; with ncaptures, at most QORE_AOT_CALLREF_MAX_PARAMS
    uint8_t nparams;
    //! the kind of each parameter (BatchCalleeParamKind), then of each captured value of a closure
    uint8_t kinds[QORE_AOT_CALLREF_MAX_PARAMS];
    //! the number of captured values that the entry of a closure takes after its arguments (0 for a function), at
    //! most QORE_AOT_CALLREF_MAX_CAPTURES
    /** Each is a native int, float or bool (the closure captures read-only variables of those exact types only, see
        qore_ir_get_readonly_scalar_closure_captures()), and the closure's body makes no call (qore#5578 A2: the
        runtime reads them when the call is made, see qore_rt_call_ref_closure_t())
    */
    uint8_t ncaptures;
    //! the names of the captured variables in the order of the entry's slots, or nullptr if it takes none
    /** The order of a closure's captured variables at run time (the declaration order of the variables of the code
        that the image loaded) is not the one that the compiler saw, so the runtime maps them by name (unique among
        the variables that a closure captures: an inner declaration hides an outer one)
    */
    const char* const* capture_names;

    //! returns the kind of the value that the entry returns (BatchCalleeReturnKind)
    DLLLOCAL uint8_t retKind() const {
        return sig_code & 3;
    }
};

//! Registers the call-reference entries of an AOT image; called by a constructor function of the image when it is
//! loaded (qore#5578)
/** The entries are found by the standard native entry of their function (qore_aot_find_callref_entry()), which
    publishes the entry on the function's variant (UserVariantBase::getAOTCallRefEntry()).  The array is the image's own
    data: it stays valid until a destructor function of the image unregisters it with
    qore_aot_unregister_callref_entries_v2() when the image is unloaded.  Malformed entries are ignored.

    The records have the layout of QoreAOTCallRefEntry with the captured values of closures (48 bytes, qore#5578 A2);
    the 40-byte records (without them) of the images of qcc of qore#5578 A1b are given to
    qore_aot_register_callref_entries_v1(), which registers nothing.
*/
extern "C" DLLEXPORT void qore_aot_register_callref_entries_v2(const QoreAOTCallRefEntry* entries,
    int32_t num_entries);

//! Removes the registration of qore_aot_register_callref_entries_v2(); called by a destructor function of the image
//! when it is unloaded
extern "C" DLLEXPORT void qore_aot_unregister_callref_entries_v2(const QoreAOTCallRefEntry* entries,
    int32_t num_entries);

//! Does nothing: the registration function of the call-reference entries of the images of qcc of qore#5578 A1b
/** The constructor function of such an image calls it when the image is loaded, before Qore checks the image (its AOT
    runtime identity and format) and refuses it, with a table of 40-byte records (QoreAOTCallRefEntry without
    \c ncaptures and \c capture_names).  The table is not read: read as an array of QoreAOTCallRefEntry, its
    records would be misaligned and read beyond its end, and the bytes after a record's kinds and the next record's
    standard entry would be taken as the number and the names of captured values.  Nothing is registered, so a call
    through a reference to a function of such an image would take the generic call path.  Images with the 48-byte
    records register through qore_aot_register_callref_entries_v2().

    @param entries the image's table of 40-byte records, which is not read
    @param num_entries the number of records
*/
extern "C" DLLEXPORT void qore_aot_register_callref_entries_v1(const void* entries, int32_t num_entries);

//! Does nothing: the unregistration function of the call-reference entries of the images of qcc of qore#5578 A1b
/** The destructor function of such an image calls it with the table that its constructor function gave to
    qore_aot_register_callref_entries_v1(), which registered nothing; the table is not read.

    @param entries the image's table of 40-byte records, which is not read
    @param num_entries the number of records
*/
extern "C" DLLEXPORT void qore_aot_unregister_callref_entries_v1(const void* entries, int32_t num_entries);

//! Returns the call-reference entry of the function whose standard native entry is \a fn, or nullptr (qore#5578)
/** @param generation set to the generation of the registrations that the lookup saw, which a variant compares with
    qore_aot_callref_registration_generation() to know whether a lookup that found nothing must be made again
*/
DLLLOCAL const QoreAOTCallRefEntry* qore_aot_find_callref_entry(AotFunctionPtr fn, uint32_t& generation);

//! Returns the generation of the registrations of call-reference entries, which every registration increments
DLLLOCAL uint32_t qore_aot_callref_registration_generation();

//! Returns the native fast entry of the function whose standard native entry is \a fn, or nullptr
/** @param fn the standard native entry of the function
    @param fast_symbol the symbol of the fast entry that the caller was compiled for; a fast entry with another symbol
    (another ABI contract) is not returned
*/
DLLLOCAL const void* qore_aot_find_cross_module_fast_entry(AotFunctionPtr fn, const char* fast_symbol);

//! Gets the metadata of a loaded AOT module that registered it; returns false if it did not
DLLLOCAL bool qore_aot_get_module_metadata(const char* mod_name, const uint8_t*& metadata, int32_t& metadata_len);

//! Returns the mark of the fast-entry registrations of the module loads that this thread is making (qore#6035)
/** A module's init registers its fast entries (qore_aot_register_module_fast_entries_v1()) before its load is
    complete; they are published by qore_aot_commit_pending_fast_entries() when it is, or dropped by
    qore_aot_discard_pending_fast_entries() when it fails, as the image is then unloaded without its delete function.
*/
DLLLOCAL size_t qore_aot_pending_fast_entries_mark();
//! Publishes the registrations made since \a mark
DLLLOCAL void qore_aot_commit_pending_fast_entries(size_t mark);
//! Drops the registrations made since \a mark
DLLLOCAL void qore_aot_discard_pending_fast_entries(size_t mark);

//! Publishes the fast-entry registrations of a module load when the load completes, or drops them (qore#6035)
class QoreAOTPendingFastEntriesHelper {
public:
    DLLLOCAL QoreAOTPendingFastEntriesHelper() : mark(qore_aot_pending_fast_entries_mark()) {
    }

    DLLLOCAL ~QoreAOTPendingFastEntriesHelper() {
        if (!committed) {
            qore_aot_discard_pending_fast_entries(mark);
        }
    }

    //! the load is complete
    DLLLOCAL void commit() {
        qore_aot_commit_pending_fast_entries(mark);
        committed = true;
    }

private:
    size_t mark;
    bool committed = false;
};

//! Captures the module loader path before entering the generated AOT module init implementation.
extern "C" void qore_aot_set_module_init_context_path(QoreModuleInitContext* ctx);

//! Clears the captured module loader path after generated AOT module init returns.
extern "C" void qore_aot_clear_module_init_context_path();

//! Legacy C ABI entry point called by AOT-compiled modules from their generated qore_module_ns_init()
extern "C" void qore_aot_module_ns_init(QoreNamespace* root_ns, QoreNamespace* qore_ns);

//! C ABI entry point called by AOT-compiled modules from their generated qore_module_ns_init() adapter
/** Accepts the module manager ExceptionSink so AOT namespace initialization failures
    are reported as module-load errors instead of being reduced to diagnostics.
*/
extern "C" void qore_aot_module_ns_init_v2(QoreNamespace* root_ns, QoreNamespace* qore_ns,
    ExceptionSink* xsink);

#ifdef DEBUG
//! fork unit test: the AOT module initializations claimed by other threads are released in a child process
/** @return the exit status of the child process: 0 if the checks passed
*/
DLLLOCAL int qore_aot_ut_fork_module_state(QoreProgram* pgm);

//! fork unit test: the lazy constant initialization lock in a child process
/** @return 0 if the checks passed
*/
DLLLOCAL int qore_aot_ut_fork_lazy_constant_lock();
#endif

//! C ABI entry point called by AOT-compiled modules from their generated qore_module_delete()
extern "C" void qore_aot_module_delete();

struct QoreModuleInfo;

//! C ABI helper to populate a QoreModuleInfo from flat C parameters
/** Called by the generated module descriptor function to fill in the module info struct.
    @param mod_info pointer to the QoreModuleInfo to populate
    @param name module feature name
    @param version version string
    @param desc description
    @param author author string
    @param url URL (may be nullptr)
    @param license_str license string (may be nullptr)
    @param api_major API major version
    @param api_minor API minor version
    @param license license enum value (qore_license_t cast to int)
    @param init_fn module init callback
    @param ns_init_fn namespace init callback
    @param del_fn module delete callback
    @param deps array of dependency name strings (may be nullptr if num_deps == 0)
    @param num_deps number of entries in deps array
*/
extern "C" void qore_aot_fill_module_desc(QoreModuleInfo* mod_info,
        const char* name, const char* version, const char* desc,
        const char* author, const char* url, const char* license_str,
        int api_major, int api_minor, int license,
        void* init_fn, void* ns_init_fn, void* del_fn,
        const char** deps, int num_deps);

//! The AOT runtime identity of this libqore build
/** A digest of the libqore sources that define the contract between AOT-generated code and the runtime (the source
    entries of the qcc format fingerprint); generated at build time by cmake/QoreWriteAOTRuntimeIdentity.cmake and
    defined in lib/qore_aot_runtime_identity.cpp.  qcc records it in every AOT module it compiles, and the module
    loader refuses an AOT module that records a different identity.

    @see design/aot-object-files-and-module-artifacts.md "AOT Module Runtime Identity"
*/
extern "C" DLLEXPORT const char* qore_aot_runtime_identity;

//! Returns the AOT runtime identity that qcc records in the modules it compiles
/** This is \c qore_aot_runtime_identity unless the \c QORE_AOT_TEST_RUNTIME_IDENTITY environment variable is set,
    which only tests use to compile a module for a different runtime.  Exported for qcc, which checks the objects
    that it links into a module with it.
*/
DLLEXPORT std::string qore_aot_get_compile_runtime_identity();

//! The builtin API identity of this libqore build (qore#7183)
/** A digest of the API metadata of libqore's qpp files: the names, parents, functional domains, code flags and
    signatures of its builtin classes, methods and functions, and its builtin constants, hashdecls and enums, without
    their documentation; generated at build time by cmake/QoreWriteBuiltinApiIdentity.cmake and defined in
    lib/qore_aot_runtime_identity.cpp.  qcc records it in the module metadata record of every AOT module it compiles
    (QoreAOTModuleFileInfo::builtin_api_identity), as the module's code can have such metadata built in, and the
    module loader takes a module that records a different identity for out of date: it loads the module's source
    instead, or refuses the module.  Unlike the AOT runtime identity, a change to the code of libqore does not change
    it, so the AOT modules are rebuilt only when the builtin API that they were compiled against changes.

    @see design/aot-object-files-and-module-artifacts.md "AOT Module Builtin API Identity"
*/
extern "C" DLLEXPORT const char* qore_builtin_api_identity;

//! Returns the builtin API identity that qcc records in the modules it compiles
/** This is \c qore_builtin_api_identity unless the \c QORE_AOT_TEST_BUILTIN_API_IDENTITY environment variable is set,
    which only tests use to compile a module against different builtin API metadata (qore#7183).
*/
DLLLOCAL std::string qore_aot_get_compile_builtin_api_identity();

//! C ABI helper recording the AOT runtime identity that an AOT module was compiled for
/** Called by the generated module descriptor function after qore_aot_fill_module_desc() in every AOT module with
    descriptor revision 2 or later (see QORE_AOT_MODULE_ABI_VERSION).

    @param mod_info pointer to the QoreModuleInfo to populate
    @param identity the AOT runtime identity of the libqore that compiled the module
*/
extern "C" void qore_aot_fill_module_runtime_identity(QoreModuleInfo* mod_info, const char* identity);

//! Marker and masks encoding the AOT ABI in the existing descriptor API-minor argument.
/** Runtimes that predate the AOT ABI revision see the tagged value as an unsupported module API.  Generated
    descriptors reference qore_aot_fill_module_runtime_identity() weakly and only call it when it resolves, so a
    runtime that predates descriptor revision 2 refuses a revision 2 module with its own ABI revision error. */
constexpr unsigned QORE_AOT_MODULE_ABI_API_MINOR_MARKER = 0x51410000U;
constexpr unsigned QORE_AOT_MODULE_ABI_API_MINOR_MARKER_MASK = 0xffff0000U;
constexpr unsigned QORE_AOT_MODULE_ABI_VERSION_MASK = 0x0000ff00U;
constexpr unsigned QORE_AOT_MODULE_API_MINOR_MASK = 0x000000ffU;

//! C ABI helper to convert a QoreStringNode* init error to an exception
/** Called by the init adapter when the AOT init implementation returns a non-null error.
    @param xsink exception sink to raise the error in
    @param err the error string node (takes ownership)
*/
extern "C" void qore_aot_raise_init_error(ExceptionSink* xsink, QoreStringNode* err);

//! C ABI bridge for `.qo`-linked statically-compiled AOT modules.
/** Invoked by the per-module `qore_MOD_register(QoreProgram*)` entry point that
    `qcc -c` emits into each `.qo`, and by `qore_qoa_register_all()` of a `.qoa`.  Decodes
    the module's metadata record (\a record, \a record_len; see QoreAOTModuleFileInfo), which
    qcc links with the module as it has no metadata section, and delegates to
    `QoreModuleManager::registerAOTStaticModuleIntern`; any exception raised by the underlying
    load is reported to stderr via `xsink.handleExceptions()` — there is no return
    value to signal failure yet.  The plain C function-pointer type is used instead
    of `qore_binary_module_desc_t` to keep IR emission straightforward.
*/
extern "C" void qore_aot_register_into_program_v2(QoreProgram* tpgm,
        void (*desc_fn)(QoreModuleInfo&), const char* path, const uint8_t* record, uint64_t record_len);

//! Returns true if \a name is registered as an AOT user module (a source Qore
//! module compiled to .qmod binary form).  AOT user modules must be tracked in
//! userFeatureList rather than the builtin featureList so that importSystemApi()
//! and child-program inheritance don't incorrectly mark the module as already
//! loaded (which would cause %requires in child programs to be silently skipped
//! without re-merging the module's user-public symbols).
DLLLOCAL bool qore_is_aot_user_module(const char* name);

//! Returns the QoreProgram owning \a name if registered as an AOT user module, nullptr otherwise.
/** Used by reexport() to detect self-reexport (where the dep being reexported is the
    module that owns the target pgm) for AOT user modules, mirroring the QoreUserModule
    getProgram() check for source user modules.
*/
DLLLOCAL QoreProgram* qore_aot_get_module_pgm(const char* name);

//! Runs deferred initialization for an AOT user module in its private module Program without exporting its namespace.
/** This provides source-module-equivalent initialization for optional child modules loaded with no target Program.
    Returns 0 on success and -1 on error.
 */
DLLLOCAL int qore_aot_initialize_module(const char* name, ExceptionSink& xsink);

//! Reports a resolved module owner during member emission or isolated preload when tracing is enabled.
DLLLOCAL void qore_aot_trace_member_owner(const char* module, const char* kind, const char* source = nullptr);

//! Encodes a class reference for AOT metadata.
/** Module-originated classes include the owning module name so runtime
    resolution can fall back to the module-private program when the class was
    not imported into the target program (for example private helper classes
    referenced by public module methods).
 */
DLLLOCAL std::string qore_aot_encode_class_ref(const QoreClass* qc, bool pseudo = false);

//! Returns true while the code of a per-file object (\c qcc \c -c) is generated in this thread
/** The object is linked into a module by a metadata-only compile (\c qcc \c -m \c --from-objects), which writes the
    slot tables of its code from the slot map walk alone, so its code imports no override (#5578 step 5a-1), whose
    call target slot only the code generation assigns (AOTSlotMap::getAdditionalMethodSlot())
*/
DLLLOCAL bool qore_aot_compiling_per_file_object();

//! Marks the code generated in this thread as that of a per-file object for its lifetime; see
//! qore_aot_compiling_per_file_object()
class QoreAOTPerFileObjectGuard {
public:
    //! Marks the code generated in this thread as that of a per-file object if \a per_file is true
    DLLLOCAL explicit QoreAOTPerFileObjectGuard(bool per_file);

    //! Restores the previous state
    DLLLOCAL ~QoreAOTPerFileObjectGuard();

    QoreAOTPerFileObjectGuard(const QoreAOTPerFileObjectGuard&) = delete;
    QoreAOTPerFileObjectGuard& operator=(const QoreAOTPerFileObjectGuard&) = delete;

private:
    bool prev;
};

//! Returns the newline that ends the class reference at the start of @a ref, or nullptr if there is none
/** A class reference of qore_aot_encode_class_ref() has no newline but the one after the module of a module class
    ("@qore-module:<module>\n<path>"), while the text that follows it in a method variant reference (the signature
    text, with the default values of the parameters) can have newlines (qore#6026)
*/
DLLLOCAL const char* qore_aot_find_class_ref_end(const char* ref);

//! finds the method of a class that an AOT image names, whatever its access
/** The compiler checked the access when it resolved the method: an image is loaded without the class context of the
    code that calls it, in which QoreClass::findMethod() and QoreClass::findStaticMethod() do not find a
    private:internal method of the class, such as one that a closure in a method of a final class calls through self,
    which the compiler resolves itself (qore#5975); the class's own context finds it, a normal method before a static
    one

    @param qc the class
    @param method_name the name of the method

    @return the method, or nullptr if the class has none of that name
*/
DLLLOCAL const QoreMethod* qore_aot_find_named_method(const QoreClass* qc, const char* method_name);

//! Returns the class of a module's Program that a module-qualified class reference names, or nullptr (qore#7858)
/** @param qc the class that the consumer's Program has at the reference's path, if any
    @param module_qc the class that the module's Program has at the path, if any
    @param module the name of the module that the reference names

    @return \a module_qc if it is the consumer's class (the same private data, also with another wrapper) or has the
    module's tag; nullptr if it is another class
*/
DLLLOCAL const QoreClass* qore_aot_select_module_class(const QoreClass* qc, const QoreClass* module_qc,
        const char* module);

//! Returns the serialized target of a cast to a class
/** It is the class reference, or "object" without a class.  For a type with type arguments the
    path of the type comes first: "@cast-type:<type path>\n<class reference>"; neither part of a type path has a newline
*/
DLLLOCAL std::string qore_aot_encode_class_cast(const QoreClassCastOperatorNode& node);

//! Splits the serialized target of a cast to a class
/** @param target the string from qore_aot_encode_class_cast()
    @param type_path set to the type path, or to an empty string if there is none

    @return the class reference, a part of \a target
*/
DLLLOCAL const char* qore_aot_split_class_cast(const char* target, std::string& type_path);

//! Resolves a class reference emitted by qore_aot_encode_class_ref().
DLLLOCAL const QoreClass* qore_aot_resolve_class_ref(QoreProgram* pgm,
        const char* class_ref, bool pseudo = false);

//! Returns the name of an object method reference as an AOT image stores it, with the method resolved when parsing
/** For a normal method of a parent class resolved for the receiver's declared class, which a reference to the method
    of an object of that class refers to, as a call does (qore#6680), the name is given with both classes, as
    "\x02<declared class reference>\x01<method class reference>\x01<method name>"; for the target of a call
    x{"name"}(...) (qore#9710, ParseObjectMethodReferenceNode::isBraceCall()), it is "\x03<method name>", and for a
    reference \\x{"name"}() (ParseObjectMethodReferenceNode::isBraceReference()) "\x04<method name>", or
    "\x05<method name>" for an expression of a declared hash type (isDeclaredHashBraceReference()), which only
    qore_aot_make_object_method_ref() and the native code's function read; otherwise it is the method name.
    Native code passes it to qore_rt_create_object_method_ref_aot(), and the serialized expressions of an image (such
    as default argument values and member initializers) store it; qore_aot_decode_object_method_ref() reads it.
*/
DLLLOCAL std::string qore_aot_object_method_ref_name(const ParseObjectMethodReferenceNode* omr);

//! Decodes a name of qore_aot_object_method_ref_name()
/** @param pgm the Program whose classes the class references are resolved in
    @param ref the name as stored
    @param method_name set to the method name in \a ref
    @param declared_class set to the declared class of the receiver, or nullptr if \a ref gives none or it cannot be
    resolved
    @param method set to the method resolved when parsing (the method class's own normal method of the name, also
    while the class is being loaded), or nullptr if \a ref gives none or it cannot be resolved

    @return true if \a ref is valid (also when the classes cannot be resolved), false if it is malformed
*/
DLLLOCAL bool qore_aot_decode_object_method_ref(QoreProgram* pgm, const char* ref, const char*& method_name,
        const QoreClass*& declared_class, const QoreMethod*& method);

//! Creates an object method reference node of an expression read from an AOT image
/** @param pgm the Program whose classes the class references are resolved in
    @param target the object expression, whose reference is taken over
    @param ref the name as stored (see qore_aot_object_method_ref_name())

    @return the node, with the declared class and the method resolved when parsing restored if \a ref gives them, or
    nullptr if \a ref is malformed (then \a target is released)
*/
DLLLOCAL ParseObjectMethodReferenceNode* qore_aot_make_object_method_ref(QoreProgram* pgm, QoreValue target,
        const char* ref);

//! Finds a method of a class or of its parent classes that may not be committed yet, without an access check
/** A method reference in an expression that is read while a module's classes are being loaded, such as the initial
    value of a static member, names a method whose variants are not committed yet, and is read with no class context:
    the runtime lookups (QoreClass::findStaticMethod(), QoreClass::findMethod()) see no committed method then, and
    would refuse a private one.  The reference was resolved, with its access, when the module was compiled.

    @param qc the class
    @param name the method's name
    @param is_static true for a static method, false for a normal one
*/
DLLLOCAL const QoreMethod* qore_aot_find_loading_method(const QoreClass* qc, const char* name, bool is_static);

//! Encodes the method of a static method call reference for AOT metadata
/** The method's name, followed by a newline and the class reference of the class that declares the method when that
    is not the class that the reference names (@a scope_qc), so that the method that the compiler resolved is loaded:
    a lookup of the name in the named class finds the first parent class that has a method of the name, which can be
    another one than the compiler resolved with the access of the code that makes the reference (qore#6679)

    @param method the method of the reference
    @param scope_qc the class that the reference names
*/
DLLLOCAL std::string qore_aot_encode_static_method_ref_target(const QoreMethod* method, const QoreClass* scope_qc);

//! Resolves the method of a static method call reference encoded by qore_aot_encode_static_method_ref_target()
/** @param pgm the Program the image is loaded into
    @param scope_qc the class that the reference names
    @param target the encoded method
    @param have_class set to true if @a target names the class that declares the method, in which case the method is
    found only in that class, which must be @a scope_qc or one of its parent classes, and nullptr is returned if it is
    not found there; set to false if it does not, in which case nullptr is returned and the caller looks the name up
    as for a reference written before the class was recorded

    @return the method, or nullptr
*/
DLLLOCAL const QoreMethod* qore_aot_resolve_static_method_ref_target(QoreProgram* pgm, const QoreClass* scope_qc,
        const char* target, bool& have_class);

//! Returns the method name of a static method call reference encoded by qore_aot_encode_static_method_ref_target()
DLLLOCAL std::string qore_aot_static_method_ref_target_name(const char* target);

//! Clears namespace/global/static data for all registered AOT user modules.
/** AOT user modules are loaded as binary modules, so they are skipped by
    QoreModuleManager::delUser().  This helper lets shutdown clear their global
    objects before any user-module programs are destroyed, mirroring source
    user-module teardown.
 */
DLLLOCAL void qore_aot_clear_all_module_namespace_data(ExceptionSink& xsink);

//! Runs the del closures of all registered AOT user modules, in the order in which source modules run theirs
/** Called at shutdown before any module data is cleared, with the del callbacks of the source user modules, while
    the Programs and the data of all modules still exist (see QoreModuleManager::delUser(), issue #5164): a closure
    can use the static variables and the code of its own module and of the modules that it requires.  A module whose
    closure has run is not run again when the module is deleted (qore_aot_module_delete()).  A module that requires
    another module has its closure run first.
 */
DLLLOCAL void qore_aot_run_all_module_del_closures();

//! Breaks the cycles held up by opaque references that the Programs of all registered AOT user modules own
/** Called at shutdown while the Programs of all modules still exist, so that the destructors of the objects
    released run while the Programs of their classes exist; see QoreModuleManager::delUser()
 */
DLLLOCAL void qore_aot_clear_all_module_opaque_targets(ExceptionSink& xsink);

//! Gets the modules that the registered AOT user module \a name requires; returns false if it is not one
DLLLOCAL bool qore_aot_get_module_dependencies(const char* name, std::vector<std::string>& deps);

//! Gets the direct requirements and the reexports of the registered AOT user module \a name
/** @param name the module's feature name
    @param required receives the modules that the directives of the module's source required directly, in their
    order: \c %%requires, \c %%requires(reexport) and the \c %%try-module requests that succeeded when it was compiled
    @param reexported receives the modules that its \c %%requires(reexport) directives reexport

    @return false if \a name is not a registered AOT user module (the lists are then unchanged)
 */
DLLLOCAL bool qore_aot_get_module_requirements(const char* name, std::vector<std::string>& required,
    std::vector<std::string>& reexported);

//! Returns true if a registered AOT user module other than \a name requires the module \a name
/** Used at shutdown to delete an AOT user module only after the AOT user modules that require it
 */
DLLLOCAL bool qore_aot_module_has_dependent(const char* name);

//! AOT compiler class — compiles a parsed QoreProgram to a standalone executable
class QoreAOT {
public:
    //! Set source-path maps for final executables and whole-module compilation on this thread.
    /** Parsing and dependency collection retain physical paths. Only emitted path fields are mapped;
        source text and user string values are unchanged. Incremental fragments require physical source
        identities and must be compiled without these maps. An empty list restores ordinary emission.
        @param maps ordered OLD/NEW prefixes; the last matching prefix wins
    */
    static void setFilePrefixMaps(const std::vector<std::pair<std::string, std::string>>& maps);

    //! Set additional warning mask bits enabled for AOT module and source parses.
    /** Bits set here are OR'd into the warning mask used by QoreAOT compilation entry points
        (e.g. QP_WARN_MODULES | mask for module compilation).
        @param mask bitmask of QP_WARN_* flags
    */
    static void setExtraWarningMask(int mask);

    //! True if the last compile on this thread failed loading or resolving the objects it preloaded
    /** A compile with library paths resolves what it does not compile from `.qo` objects, and a failure
        there concerns the preload set the caller chose rather than the sources compiled: a parse of the
        whole group, which preloads nothing, cannot fail that way.  qcc reports it with an exit status of
        its own so that a build scheduler can fall back to such a parse instead of giving up.
    */
    static bool lastCompileFailedInPreload();

    //! Compiler driver flags that make a native link target the platform version libqore was built for
    /** On macOS a link that names no deployment target gets the compiler driver's default, which follows the
        SDK and can be older than the one libqore was built for: CMake builds for the host's macOS version when
        the SDK is newer than the host.  The linker then warns that the output is built for an older macOS than
        libqore, on every executable and module qcc links.  The flag names the version the compiler reported
        while building libqore itself.

        A \c MACOSX_DEPLOYMENT_TARGET in the environment is an explicit choice the compiler driver already
        honors, so nothing is returned then.  Other platforms need no flag.

        @return the flags, without surrounding spaces, or an empty string
    */
    static std::string getLinkTargetFlags();

    //! Return the target triple AOT code is compiled for when no target is given
    /** This is LLVM's default (host) triple, except on macOS, where the OS version is the version the native links
        target (see getLinkTargetFlags()): an explicit \c MACOSX_DEPLOYMENT_TARGET, or else the version libqore was
        built for.  The host triple names the Darwin kernel version, which LLVM maps to a macOS version that can be
        newer than that, and an object file built for a newer macOS than its link makes the linker warn on every
        link.

        @return the target triple, e.g. \c "arm64-apple-macosx26.6"
    */
    static std::string getDefaultTargetTriple();

    //! Return the configured runtime-library search-path policy for native AOT links
    /** @return true unless the CMake-generated link configuration disables RPATH
        @note CMAKE_SKIP_RPATH and CMAKE_SKIP_INSTALL_RPATH disable it for package builds.
    */
    static bool shouldEmitLinkRPath();

    //! Compile a parsed program to a standalone executable
    /** The binary uses serialized metadata.
        @param pgm parsed QoreProgram (must have been parsed successfully)
        @param source_text original source text
        @param source_len length of source text
        @param label source label (filename)
        @param output_path path for the output executable
        @param parse_options parse options to embed
        @param error error message on failure
        @param opt_level LLVM optimization level 0-3 (default: 2)
        @param target_triple target triple for cross-compilation (nullptr = native)
        @param static_link statically link libqore (requires libqore_static.a)
        @param include_source embed source text in metadata
        @return true on success, false on failure
    */
    static bool compile(QoreProgram* pgm,
                       const char* source_text, int source_len,
                       const char* label,
                       const std::string& output_path,
                       const QoreParseOptions& parse_options,
                       std::string& error,
                       int opt_level = 2,
                       const char* target_triple = nullptr,
                       bool static_link = false,
                       bool include_source = false);

    //! Compile a .qm user module to a .qmod binary module
    /** The binary uses serialized metadata.
        @param source_text original module source text
        @param source_len length of source text
        @param label source label (filename)
        @param output_path path for the output .qmod binary module
        @param parse_options parse options to embed
        @param error error message on failure
        @param opt_level LLVM optimization level 0-3 (default: 2)
        @param target_triple target triple for cross-compilation (nullptr = native)
        @param include_source embed source text in metadata
        @return true on success, false on failure
    */
    static bool compileModule(const char* source_text, int source_len,
                              const char* label,
                              const std::string& output_path,
                              const QoreParseOptions& parse_options,
                              std::string& error,
                              int opt_level = 2,
                              const char* target_triple = nullptr,
                              bool include_source = false);

    //! Same as compileModule but with the `compile_only` knob to
    //! emit a `.qo` (ELF relocatable) instead of a `.qmod` shared object.
    /** Distinct overload (not a default arg) so the original mangled symbol
        stays intact for ABI compatibility with already-installed binaries
        that link against libqore (notably /usr/bin/qore built with
        BIND_NOW).
     */
    static bool compileModule(const char* source_text, int source_len,
                              const char* label,
                              const std::string& output_path,
                              const QoreParseOptions& parse_options,
                              std::string& error,
                              int opt_level,
                              const char* target_triple,
                              bool include_source,
                              bool compile_only);

    //! Compile a split (separated) .qm user module directory to a .qmod binary module
    /** Supports modules where code is spread across multiple files:
        - A main .qm file: {dir}/{basename}.qm
        - Multiple .qc and .ql component files (auto-discovered)

        The binary uses serialized metadata (no embedded source).

        @param dir_path path to the module directory
        @param output_path path for the output .qmod binary module
        @param parse_options parse options to embed
        @param error error message on failure
        @param opt_level LLVM optimization level 0-3 (default: 2)
        @param target_triple target triple for cross-compilation (nullptr = native)
        @param include_source embed source text in metadata
        @return true on success, false on failure
    */
    static bool compileSeparatedModule(const char* dir_path,
                                       const std::string& output_path,
                                       const QoreParseOptions& parse_options,
                                       std::string& error,
                                       int opt_level = 2,
                                       const char* target_triple = nullptr,
                                       bool include_source = false);

    //! Same as compileSeparatedModule with the `compile_only` knob.
    //! See the compileModule overload for ABI-compat rationale.
    static bool compileSeparatedModule(const char* dir_path,
                                       const std::string& output_path,
                                       const QoreParseOptions& parse_options,
                                       std::string& error,
                                       int opt_level,
                                       const char* target_triple,
                                       bool include_source,
                                       bool compile_only);

    //! Aggregate a set of per-file `.qo` files into a
    //! single `.qmod` without re-running LLVM codegen on already-compiled
    //! function bodies.
    /**
        The aggregator re-parses the source directory (fast — no codegen),
        walks the namespace tree to rebuild the full-module metadata, and
        emits a "glue" translation unit whose compiled-function entries
        are bare external declarations.  Those declarations resolve at
        link time against the actual bodies defined in the input `.qo`
        files (each previously built by `qcc -c --context=DIR FILE`).

        The result is the same functional `.qmod` that
        `qcc -m DIR` would produce, but the expensive LLVM emission
        happens once per per-file `.qo` (parallelizable via `make -j`)
        rather than once in a single serial `qcc -m` run.

        @param dir_path source directory for the split module (same
                        convention as `compileSeparatedModule`)
        @param object_paths list of `.qo` files produced by
                        `qcc -c --context=DIR` covering the
                        module's `.qm` + each `.qc`/`.ql`
        @param output_path path for the output `.qmod`
        @param parse_options parse options to seed the compile program
        @param error error message on failure
        @param opt_level LLVM optimization level 0-3 (default: 2)
        @param target_triple target triple for cross-compilation
                        (nullptr = native)
        @param include_source embed source text in metadata
        @return true on success, false on failure
    */
    static bool compileModuleFromObjects(const char* dir_path,
                                         const std::vector<std::string>& object_paths,
                                         const std::string& output_path,
                                         const QoreParseOptions& parse_options,
                                         std::string& error,
                                         int opt_level = 2,
                                         const char* target_triple = nullptr,
                                         bool include_source = false);

    //! Batch-compile a list of Qore application
    //! sources into one `.qo` per file, sharing a single parse cycle.
    /**
        Eliminates the O(N²) sibling-preload overhead of calling
        `compileScriptFile` N times (each invocation would re-parse
        every sibling `.qo`'s metadata).  Instead:

        1. Parse every source in @p target_files into a single
           QoreProgram (one `parsePending` per file, one
           `parseCommit`).  Cross-file references resolve through
           the standard parser name-walk — no `.qo` preload needed.
        2. For each source: compile its contributions with the
           per-file filter (`compile_file`), emit fragment
           + register symbols, write one collision-free `.qo` per target
           under `OUTPUT_DIR`.

        Functional output is identical to N separate
        `compileScriptFile` calls, just much faster at scale.  Batch
        output names and register symbols are derived from canonical source
        paths so same-basename sources cannot overwrite each other.  A
        qctl-shape build (24 files) does 1 parse instead of 24 with
        576 metadata preload ops.

        @param target_files absolute or relative paths of source
                files to compile together
        @param output_dir directory for output `.qo` files
                (created if missing; one collision-free `.qo` per target)
        @param parse_options parse options to seed the compile program
        @param error error message on failure
        @param opt_level LLVM optimization level 0-3 (default: 2)
        @param target_triple target triple for cross-compilation
                (nullptr = native)
        @param include_source embed source text in metadata
        @param require_modules modules to require while parsing the batch
        @param stub_files source files that provide declarations only
        @param parse_defines parse-time defines to apply to every target
        @param parse_option_flags parse-option flag names to apply to every target
        @param compiled_count_out optional output for the total number of
                emitted Qore code variants
        @param report_artifacts true to report each `.qo` as a user-visible
                qcc artifact; false when the objects are temporary
        @param depfile_dir optional directory for one Make depfile per output
                `.qo`; each depfile is named `<output-basename>.d`
        @param depfile_targets_are_stamps use `<output>.stamp` as each depfile
                target instead of the `.qo` itself
        @param script_aggregate_output optional aggregate object to emit from
                the same committed program before parallel per-file lowering
        @param script_aggregate_symbol aggregate registration symbol; required
                when @p script_aggregate_output is set
        @param script_aggregate_native_registers emit per-file native-register
                calls from the optional aggregate
        @param script_aggregate_compiled_count_out optional aggregate variant
                count output
        @param source_fingerprints optional output containing the canonical
                path, size, and hash of each target source buffer parsed by
                this operation
        @return true on success, false on failure
    */
    static bool compileScriptFilesBatch(
            const std::vector<std::string>& target_files,
            const std::string& output_dir,
            const QoreParseOptions& parse_options,
            std::string& error,
            int opt_level = 2,
            const char* target_triple = nullptr,
            bool include_source = false,
            const std::vector<std::string>& require_modules = {},
            const std::vector<std::string>& stub_files = {},
            const std::vector<std::string>& parse_defines = {},
            const std::vector<std::string>& parse_option_flags = {},
            int* compiled_count_out = nullptr,
            bool report_artifacts = true,
            const std::string* depfile_dir = nullptr,
            bool depfile_targets_are_stamps = false,
            const std::string* script_aggregate_output = nullptr,
            const std::string* script_aggregate_symbol = nullptr,
            bool script_aggregate_native_registers = false,
            int* script_aggregate_compiled_count_out = nullptr,
            std::vector<QoreAOTSourceFingerprint>* source_fingerprints = nullptr,
            const std::vector<std::string>& library_paths = {},
            const QoreAOTSourceSymbolManifest* source_symbols = nullptr);

    //! True when a script aggregate carries declarations only and lowers no Qore code bodies.
    /**
        A native-register aggregate delegates every executable body, slot map, init
        descriptor, statement location, and debug IR to its linked per-source `.qo`
        objects, so lowering the whole program in the aggregate would only create unused
        external declarations. Embedding source keeps the aggregate self-describing and
        therefore requires the full lowering pass.

        Callers use this to report what such an artifact actually emitted; its
        code-variant count is necessarily zero, which on its own reads as a failed build.

        @param register_native_inputs the aggregate calls each per-file
                `*_script_native_register` symbol
        @param include_source source text is embedded in the aggregate metadata
        @return true when the aggregate emits declarations only
    */
    DLLLOCAL static bool scriptAggregateIsDeclarationOnly(bool register_native_inputs,
            bool include_source) {
        return register_native_inputs && !include_source;
    }

    //! Compile aggregate script metadata for a list of already-compiled
    //! script-context `.qo` objects.
    /**
        Parses @p target_files with the same script-context options used by
        `compileScriptFilesBatch`, then emits one relocatable object at
        @p output_path containing:

        - one aggregate AOT metadata blob for all target-file declarations;
        - no aggregate native function table; per-file `.qo` objects keep
          ownership of their native bodies and matching slot maps;
        - an exported `init_<aggregate_symbol>_qo(QoreProgram*)` register
          function that calls `qore_aot_script_register()` once.
          When @p register_native_inputs is true, the same entry point then
          calls each linked per-file object's native-only register entry so
          native bodies are bound from their own slot maps without
          re-deserializing per-file declarations.

        The aggregate object is linked alongside the per-file `.qo` objects.
        Runtime startup sees one declaration metadata deserialization session
        plus the per-file native registration sessions. This avoids pairing
        aggregate slot maps with per-file native bodies compiled from a
        different slot layout.

        @param target_files source files represented by the linked `.qo` set
        @param output_path path for the aggregate relocatable object
        @param aggregate_symbol C-identifier tail used in
                `init_<aggregate_symbol>_qo`
        @param parse_options parse options to seed the compile program
        @param error error message on failure
        @param opt_level LLVM optimization level 0-3 (default: 2)
        @param target_triple target triple for cross-compilation
                (nullptr = native)
        @param include_source embed source text in metadata
        @param require_modules modules to require while parsing the aggregate
        @param stub_files source files that provide declarations only
        @param parse_defines parse-time defines to apply to every target
        @param parse_option_flags parse-option flag names to apply to every target
        @param compiled_count_out optional output for the total number of
                emitted Qore code variants
        @param register_native_inputs emit calls to each per-file
                `*_script_native_register` symbol after aggregate metadata
                registration
        @param parsed_program optional already committed program containing
                @p target_files; avoids reparsing when called from batch mode
        @return true on success, false on failure
    */
    static bool compileScriptAggregate(
            const std::vector<std::string>& target_files,
            const std::string& output_path,
            const std::string& aggregate_symbol,
            const QoreParseOptions& parse_options,
            std::string& error,
            int opt_level = 2,
            const char* target_triple = nullptr,
            bool include_source = false,
            const std::vector<std::string>& require_modules = {},
            const std::vector<std::string>& stub_files = {},
            const std::vector<std::string>& parse_defines = {},
            const std::vector<std::string>& parse_option_flags = {},
            int* compiled_count_out = nullptr,
            bool register_native_inputs = false,
            QoreProgram* parsed_program = nullptr);

    //! Compile an object-driven script register aggregate for existing `.qo` inputs.
    /**
        Emits one relocatable object at @p output_path containing an exported
        `init_<aggregate_symbol>_qo(QoreProgram*)` function.  The function calls
        each symbol in @p register_symbols in order.  The generated object is
        linked alongside the input `.qo` files, so the native linker validates
        that every per-file register symbol exists.

        This is the first object/index-driven `--link-qo` aggregation form: it
        avoids reparsing original sources and keeps the per-file metadata
        registration semantics unchanged.

        @param register_symbols exported `*_script_register` symbols to call
        @param output_path path for the aggregate relocatable object
        @param aggregate_symbol C-identifier tail used in
                `init_<aggregate_symbol>_qo`
        @param error error message on failure
        @param opt_level LLVM optimization level 0-3
        @param target_triple target triple for cross-compilation
                (nullptr = native)
        @return true on success, false on failure
    */
    static bool compileScriptRegisterAggregate(
            const std::vector<std::string>& register_symbols,
            const std::string& output_path,
            const std::string& aggregate_symbol,
            std::string& error,
            int opt_level = 2,
            const char* target_triple = nullptr);

    //! Compile one file of a Qore application to a
    //! `.qo` in script-context mode (no module wrapper, no `.qm`).
    /**
        Enables a C/C++-style build model for multi-file Qore
        applications (e.g. Qorus's qctl):

        ```
        qcc -c -LBUILD_DIR -o foo.qo foo.qr
        ```

        Sibling `.qo` files discovered under each `-L` directory are
        preloaded via `QoreAOTBinaryMultiDeserializer` so that
        cross-file type references in @p target_file (inheritance,
        member access, typed expressions) resolve at parse time.
        Parse context is otherwise plain script context — no
        PO_IN_MODULE, no module-context helper, no `.qm` required.
        Use `.qr` for modern script/application sources; `.q` keeps legacy
        defaults unless the source contains an explicit `%modern` directive.

        The output `.qo` carries:
        - compiled LLVM native code for items declared in @p target_file;
        - a fragment metadata blob describing just those items
          (object-file format, ExternalLinkage so script-object preload in
          downstream compiles can read it from the ELF symbol table);
        - fragment accessor symbols.

        @param target_file absolute path of the source file to compile
        @param library_paths directories scanned for sibling `.qo`s
                        to preload before parsing (C's `-L` semantic)
        @param output_path path for the output `.qo`
        @param parse_options parse options to seed the compile program
                        (PO_NEW_STYLE | PO_STRICT_ARGS | PO_REQUIRE_TYPES
                        suggested; `.qr` sources and `%modern` directives
                        will OR-merge additional bits)
        @param error error message on failure
        @param opt_level LLVM optimization level 0-3 (default: 2)
        @param target_triple target triple for cross-compilation
                        (nullptr = native)
        @param include_source embed source text in metadata
        @param require_modules modules to require before parsing
        @param stub_files source files that provide declarations only
        @param parse_defines parse-time defines to apply to the target
        @param source_symbols build-group source symbols that should be
                        deferred instead of binding same-name loaded symbols
        @param source_fingerprints optional output containing the canonical
                        path, size, and hash of the target source buffer parsed
                        by this operation
        @return true on success, false on failure
    */
    static bool compileScriptFile(const char* target_file,
                                  const std::vector<std::string>& library_paths,
                                  const std::string& output_path,
                                  const QoreParseOptions& parse_options,
                                  std::string& error,
                                  int opt_level = 2,
                                  const char* target_triple = nullptr,
                                  bool include_source = false,
                                  const std::vector<std::string>& require_modules = {},
                                  const std::vector<std::string>& stub_files = {},
                                  const std::vector<std::string>& parse_defines = {},
                                  std::vector<std::string>* parsed_files = nullptr,
                                  const QoreAOTSourceSymbolManifest* source_symbols = nullptr,
                                  std::vector<QoreAOTSourceFingerprint>* source_fingerprints = nullptr);

    //! Package a set of per-file `.qo` files into a
    //! `.qoa` static archive with a single `qore_qoa_register_all()`
    //! entry point, suitable for static linkage into a C++ host
    //! (e.g. qorus-core).
    /**
        Runs the same metadata-only aggregation as
        `compileModuleFromObjects` but emits the glue `.o` with
        `generateModuleABIV2(compile_only=true)` — prefixed
        module-info globals, the module descriptor, and
        `qore_MOD_register` — AND additionally exports a
        `qore_qoa_register_all(QoreProgram*)` symbol that delegates to
        `qore_aot_register_into_program_v2()` with each module's metadata record.

        The glue `.o` and every input `.qo` are bundled into a single
        `ar rcs` archive at `output_path`.  A C++ host links the
        resulting `.qoa` alongside `-lqore` and calls
        `qore_qoa_register_all(pgm)` once to register the module's
        contents into a `QoreProgram`.

        The prefixed globals keep multiple independent `.qo` files
        within the archive from colliding on module-info symbols
        (archive-registration convention).  The archive ABI exposes a
        single `qore_qoa_register_all` symbol; hosts that link multiple
        archives need unique wrapper symbols at the host integration
        layer.

        @param dir_path source directory for the split module (same
                        convention as `compileModuleFromObjects`)
        @param object_paths list of `.qo` files covering the module's
                        `.qm` + each `.qc`/`.ql`
        @param output_path path for the output `.qoa`
        @param parse_options parse options to seed the compile program
        @param error error message on failure
        @param opt_level LLVM optimization level 0-3 (default: 2)
        @param target_triple target triple for cross-compilation
                        (nullptr = native)
        @param include_source embed source text in metadata
        @return true on success, false on failure
    */
    static bool archiveModuleFromObjects(const char* dir_path,
                                         const std::vector<std::string>& object_paths,
                                         const std::string& output_path,
                                         const QoreParseOptions& parse_options,
                                         std::string& error,
                                         int opt_level = 2,
                                         const char* target_triple = nullptr,
                                         bool include_source = false);

    //! Compile one file of a split module to a `.qo`.
    /** The full split-module directory @a dir_path is parsed so
        cross-file type references resolve, but only items whose AST
        declaration location matches @a target_file are lowered to
        native code and emitted in the resulting object.

        @a target_file is classified as either primary (its basename
        equals `MOD.qm`, where `MOD` is the directory basename) or
        secondary (any `.qc`/`.ql`/`.q` sibling).  The primary `.qo`
        carries module-info globals, the module descriptor and the
        public `qore_MOD_register` entry point; secondary `.qo`s
        carry just the compiled code (no metadata blob, no module-info
        globals, no register function) so that multiple per-file
        objects can be relocated together into one binary without
        symbol collisions.

        Per-file metadata fragments support link-time aggregation into a
        `.qmod` or `.qoa` and runtime composition across secondary `.qo`s.

        @param dir_path path to the owning module directory
        @param target_file absolute path of the single file to compile
        @param output_path path for the output `.qo`
        @param parse_options parse options to seed the compile program
        @param error error message on failure
        @param opt_level LLVM optimization level 0-3 (default: 2)
        @param target_triple target triple for cross-compilation (nullptr = native)
        @param include_source embed source text in metadata
        @return true on success, false on failure
    */
    static bool compileSeparatedModuleFile(const char* dir_path,
                                           const char* target_file,
                                           const std::string& output_path,
                                           const QoreParseOptions& parse_options,
                                           std::string& error,
                                           int opt_level = 2,
                                           const char* target_triple = nullptr,
                                           bool include_source = false);

    //! Print supported LLVM target architectures to stdout
    static void printSupportedTargets();
};

//! Build an AOTSlotMap by walking an IR function's instructions in deterministic order.
/** Assigns slot indices to each unique LocalVar*, Var*, and expression QoreValue.
    @param func the IR function to walk
    @param slots output slot map
*/
//! @param seed_ir_local_slots true to give the function's locals their IR slot ids; false for the helper of a
//! background expression, which shares the slot table of the function containing it
void buildAOTSlotMap(const QoreIRFunction& func, AOTSlotMap& slots, bool seed_ir_local_slots = true);

//! Adds the slots of IR whose code only a compile that generates code walks, failing if it needs slots of its own
/** A metadata-only compile (ex: \c qcc \c -m \c --from-objects) does not walk such IR (ex: the separately lowered IR
    of a generic fast entry), so the slots that its code uses must be those that the walks of every compile mode
    assign (see AOTSlotMap::beginCodegen()).

    @param func the IR function to walk
    @param slots the slot map, which the walks of every compile mode have built
    @param error set to the description of the slots that the IR needs that \a slots did not have

    @return true if \a slots had every slot of \a func, false if not
*/
DLLLOCAL bool buildAOTCodegenOnlySlotMap(const QoreIRFunction& func, AOTSlotMap& slots, std::string& error);

//! Build a QoreAOTContext by walking a freshly-lowered IR function in the same order.
/** The fresh IR must have been produced from the same source as the compile-time IR,
    guaranteeing the same walk order and slot index correspondence.
    @param func the freshly-lowered IR function
    @param slots the slot map from compile time (used only for validation)
    @return heap-allocated context (caller takes ownership), or nullptr on mismatch
*/
QoreAOTContext* buildAOTContext(const QoreIRFunction& func, int num_locals, int num_globals, int num_exprs, int num_stmts, int num_regex_cases);

class AbstractStatement;
class StatementBlock;

//! Serialize a QoreValue expression tree to a binary blob using the EXPR_TREE format.
/** Used by AOT binary serialization to persist BCA (Base Class Constructor Argument) expressions.
    @param v the expression value to serialize
    @param slots the slot map for resolving local/global variable references
    @param out receives the serialized binary blob
    @param debug if true, print debug info for unsupported node types
    @return true if successful, false if the tree contains unsupported nodes
*/
bool serializeExprTreeToBlob(QoreValue v, const AOTSlotMap& slots, std::vector<uint8_t>& out, bool debug = false, const AOTConstantReverseMap* const_reverse_map = nullptr);

//! Deserialize a binary EXPR_TREE blob back into a QoreValue expression tree.
/** Used by AOT binary deserialization to reconstruct BCA (Base Class Constructor Argument) expressions.
    @param data pointer to the blob data
    @param size size of the blob data
    @param pgm the QoreProgram for namespace resolution
    @param locals array of LocalVar* pointers for local var slot resolution
    @param num_locals number of locals in the array
    @return the deserialized QoreValue, or QoreValue() on failure
*/
QoreValue deserializeExprTreeFromBlob(const uint8_t* data, uint32_t size, QoreProgram* pgm,
        LocalVar** locals, int num_locals);

#endif
