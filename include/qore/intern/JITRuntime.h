/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    JITRuntime.h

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

#ifndef _QORE_INTERN_JITRUNTIME_H
#define _QORE_INTERN_JITRUNTIME_H

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>

class ExceptionSink;
struct QoreProgramLocation;
class QoreIRFunction;
class AbstractStatement;
class FunctionEntry;
class QoreIRBackgroundInstruction;
class QoreCallTargetCheckCache;
struct QoreAOTContext;
class QoreIRLValuePathInstruction;
class QoreValue;
class QoreVarInfo;
class UserVariantBase;

struct QoreJITRuntimeSymbolInfo {
    const char* name;
    void* address;
};

//! Returns the central JIT runtime helper symbol registry.
const QoreJITRuntimeSymbolInfo* qore_jit_get_runtime_symbols(size_t& count);

//! Validates the central JIT runtime helper symbol registry.
bool qore_jit_validate_runtime_symbols(std::string& error);

enum class QoreStringCaseConsumer : int32_t {
    StartsWith,
    EndsWith,
    Contains,
    Find,
    RFind,
};

//! added to a QoreStringCaseConsumer given to qore_rt_pseudo_string_case_consume_native_noguard() for a consumer that
//! is the call of index() or rindex() that the lowering made as the call of find() or rfind(): an exception has the
//! function's frame (qore#7711)
constexpr int32_t QORE_STRING_CASE_CONSUMER_FUNCTION = 0x10;

//! The date kind check of a date<absolute>/date<relative> parameter (qore_rt_date_kind_matches()); 0: no check
enum QoreDateKindGuardFlags : uint8_t {
    QORE_DATE_KIND_GUARD_ABSOLUTE = 1, //!< the value must be an absolute date
    QORE_DATE_KIND_GUARD_RELATIVE = 2, //!< the value must be a relative date
    QORE_DATE_KIND_GUARD_OR_NOTHING = 4, //!< NOTHING is also accepted (*date<absolute>, *date<relative>)
};

// C ABI helpers called by JIT-generated code.
// All functions use extern "C" linkage so LLVM can resolve them by name.
//
// QoreValue is NaN-boxed in a uint64_t for the JIT ABI:
//   - int64_t values are encoded via QoreValue(int64) constructor
//   - double values are encoded via QoreValue(double) constructor
//   - bool values are encoded via QoreValue(bool) constructor
//   - NOTHING is encoded as 0
//
// The JIT represents QoreValue as i64 in LLVM IR.  These helpers accept
// and return raw uint64_t bit patterns that correspond to NaN-boxed QoreValues.

extern "C" {

//! Check the current native stack guard for generated code entry points
int qore_rt_check_stack(ExceptionSink* xsink);
//! raises STACK-LIMIT-EXCEEDED and returns -1 if the stack of the thread cannot take \a reserve more bytes beyond its
//! stack check: the thunk of a compiled function whose frame exceeds the stack guard checks for the frame before the
//! frame is allocated (QoreIRFrameCheck, qore#6414); the entries of a compiled exit handler and of an outlined part of
//! a function check with 0, as they are no calls of user code (see qore_rt_check_stack())
int qore_rt_check_stack_reserve(ExceptionSink* xsink, int64_t reserve);

// --- Outlined function-body return token (design/aot-function-outlining.md) ---

//! Signal that the outlined helper is executing an in-region `return`;
//! called immediately before the helper's ret
void qore_rt_outline_signal_return();

//! Consume the return token right after a CallAOTHelper call; returns
//! 1 when the coordinator must re-execute the return with the helper's value
int64_t qore_rt_outline_take_return();

// --- Arithmetic helpers (for .any ops that need dynamic dispatch) ---

//! Add two QoreValues with dynamic type dispatch
uint64_t qore_rt_add_any(uint64_t left, uint64_t right, ExceptionSink* xsink);

//! Subtract two QoreValues with dynamic type dispatch
uint64_t qore_rt_sub_any(uint64_t left, uint64_t right, ExceptionSink* xsink);

//! Multiply two QoreValues with dynamic type dispatch
uint64_t qore_rt_mul_any(uint64_t left, uint64_t right, ExceptionSink* xsink);

//! Add two QoreValues with compound-assignment dynamic dispatch
uint64_t qore_rt_add_assign_any(uint64_t left, uint64_t right, ExceptionSink* xsink);
uint64_t qore_rt_add_assign_local_any(uint64_t left, uint64_t right, ExceptionSink* xsink);
uint64_t qore_rt_auto_local_add_operand(uint64_t left, uint64_t raw);
uint64_t qore_rt_auto_local_add_operand_var(uint64_t left, const LocalVar* var);
uint64_t qore_rt_auto_local_add_operand_aot(uint64_t left, QoreAOTContext* ctx, int32_t idx);
void qore_rt_drop_local_string_cache(uint64_t left, uint64_t* entry, uint64_t* current, uint64_t* previous);

//! Subtract two QoreValues with compound-assignment dynamic dispatch
uint64_t qore_rt_sub_assign_any(uint64_t left, uint64_t right, ExceptionSink* xsink);

//! Multiply two QoreValues with compound-assignment dynamic dispatch
uint64_t qore_rt_mul_assign_any(uint64_t left, uint64_t right, ExceptionSink* xsink);

uint64_t qore_rt_add_assign_any_throwing(uint64_t left, uint64_t right, ExceptionSink* xsink);
uint64_t qore_rt_add_assign_local_any_throwing(uint64_t left, uint64_t right, ExceptionSink* xsink);
uint64_t qore_rt_sub_assign_any_throwing(uint64_t left, uint64_t right, ExceptionSink* xsink);
uint64_t qore_rt_mul_assign_any_throwing(uint64_t left, uint64_t right, ExceptionSink* xsink);

//! Divide two QoreValues with dynamic type dispatch
uint64_t qore_rt_div_any(uint64_t left, uint64_t right, ExceptionSink* xsink);

//! Modulo two QoreValues with dynamic type dispatch
uint64_t qore_rt_mod_any(uint64_t left, uint64_t right, ExceptionSink* xsink);

// --- Integer division with zero check ---

//! Divide two int64_t values, raising DIVISION-BY-ZERO if divisor is 0
int64_t qore_rt_div_int(int64_t left, int64_t right, ExceptionSink* xsink);

//! Modulo two int64_t values, raising DIVISION-BY-ZERO if divisor is 0
int64_t qore_rt_mod_int(int64_t left, int64_t right, ExceptionSink* xsink);

//! Divide two doubles, raising DIVISION-BY-ZERO if divisor is 0
double qore_rt_div_float(double left, double right, ExceptionSink* xsink);

// --- Conversion helpers ---

//! Convert a QoreValue to int64_t
int64_t qore_rt_to_int(uint64_t val);
//! Convert the operand of += on an integer lvalue to int64_t: a char as its one-character string is
int64_t qore_rt_plus_equals_operand_to_int(uint64_t val);
//! Convert the operand of += on a float lvalue to double: a char as its one-character string is
double qore_rt_plus_equals_operand_to_float(uint64_t val);

//! Convert a QoreValue accepted by the timeout type to milliseconds
int64_t qore_rt_to_timeout(uint64_t val);

//! Apply *timeout conversion while preserving NOTHING
uint64_t qore_rt_coerce_optional_timeout(uint64_t val);

//! Convert a QoreValue to double
double qore_rt_to_float(uint64_t val);

//! Convert a native double to an integer exactly as QoreValue::getAsBigInt() converts a float value
int64_t qore_rt_float_to_int(double val);

//! Convert a QoreValue to bool
int64_t qore_rt_to_bool(uint64_t val);

//! Return true if a NaN-boxed QoreValue is NULL or NOTHING
int64_t qore_rt_is_null_or_nothing(uint64_t val);

// --- Refcount helpers ---

//! Returns the value of a local with IR storage as a unique container (qore#5847)
/** A hash or list that is shared is copied: the copy is returned, the value passed is not released.  The value
    itself is returned in every other case.  A container that weak references made from a variable that held it alone
    designate continuously is not copied (qore_ir_unique_container(), qore#9615).

    @param val the value of the local
    @param held 1 if the weak assignment source step follows (qore_rt_weak_assignment_source()), which releases the
    count of the weak references of the hash or list returned that this step takes; 0 if no step follows, and the
    count is released here
*/
uint64_t qore_rt_unique_container(uint64_t val, int32_t held);

//! Makes the hash or list that an AOT body local holds unique (qore#5847)
/** The unique step of a weak assignment from an AOT body local, which the program publishes to the runtime stack: a
    shared container is replaced by a copy in the variable of the slot; a value of another type is left as it is.

    @param held 1 if the weak assignment source step follows at once (qore_rt_weak_assignment_source_local_aot(), also
    after an exception raised here), which releases the count of the weak references of the hash or list that the
    local holds that this step takes; 0 if no step follows, and the count is released here
*/
void qore_rt_unique_local_aot(QoreAOTContext* ctx, int32_t idx, int32_t held, ExceptionSink* xsink);

//! Removes the value of a local variable on the runtime stack, as the remove operator on the variable (qore#7791)
uint64_t qore_rt_remove_local(LocalVar* var, ExceptionSink* xsink);
//! qore_rt_remove_local() for the local of an AOT local slot
uint64_t qore_rt_remove_local_aot(QoreAOTContext* ctx, int32_t idx, ExceptionSink* xsink);

//! Returns the operand of a weak assignment from a local with IR storage after its unique step (qore#7405)
/** The value passed is borrowed; the value returned has a reference of its own: a weak reference to a list or a hash,
    which the assignment does not keep (see qore_weak_assignment_source()), the target of a weak reference to an
    object, the operand read through a reference that the local holds, or the value itself; NOTHING if an exception
    was raised.  Follows qore_rt_unique_container() with \a held = 1 only: the count of the weak references of a hash
    or list that it took is released once the weak reference is made (qore#9615).
*/
uint64_t qore_rt_weak_assignment_source(uint64_t val, ExceptionSink* xsink);

//! qore_rt_weak_assignment_source() for the value of an AOT body local (qore#7405)
/** Follows qore_rt_unique_local_aot() with \a held = 1 only, and releases the count that it took (qore#9615)
*/
uint64_t qore_rt_weak_assignment_source_local_aot(QoreAOTContext* ctx, int32_t idx, ExceptionSink* xsink);

//! Increment reference count if value is a pointer type
void qore_rt_incref(uint64_t val);

//! Decrement reference count; may throw via xsink
void qore_rt_decref(uint64_t val, ExceptionSink* xsink);
//! Clears a replaced return's cleanup slot if it still owns the expected value and its release is observable (#7022)
void qore_rt_release_replaced_return(uint64_t* slot, uint64_t expected, uint64_t empty, ExceptionSink* xsink);
//! Drop a scalar container after a lookup unless a weak reference designates it (#9234).
void qore_rt_release_index_receiver(uint64_t* slot, uint64_t empty);
//! Releases the value of a read through a reference that the slot of its read site still holds, if its lifetime
//! cannot be observed (QoreStatementTempScope::isObservable()); an observable value stays a temporary of the
//! statement, as the AST interpreter keeps it in the statement's temp scope (qore#8702)
void qore_rt_release_unobservable_reference_read(uint64_t* slot, uint64_t val);
//! Releases the reference that a read through a reference took, kept in the slot of its read site, if the slot holds
//! the value (a call that took the value as an argument returns); the slot holds another value if the local held no
//! reference at the read, whose value is the cached value of the local
void qore_rt_release_reference_read(uint64_t* slot, uint64_t val, ExceptionSink* xsink);

//! Decrement reference count; never throws (for landing pad cleanup)
void qore_rt_decref_nothrow(uint64_t val);

// --- Exception helpers ---

//! Raise a Qore exception; err and desc are C strings
void qore_rt_throw(ExceptionSink* xsink, const char* err, const char* desc);

//! Raise a Qore exception from a NaN-boxed QoreValue (list of err, desc[, arg])
void qore_rt_throw_value(ExceptionSink* xsink, uint64_t val);

//! Check if an exception has been raised
int64_t qore_rt_has_exception(ExceptionSink* xsink);

// --- Invoke helpers ---

//! Fail-fast guard for any remaining generic expression invocation path.
//! Native IR/JIT/AOT lowering must not execute arbitrary AST expressions.
uint64_t qore_rt_invoke_expr(uint64_t expr_bits, ExceptionSink* xsink);

//! Create a QoreStringNode from a C string and return as NaN-boxed QoreValue.
uint64_t qore_rt_make_string(const char* str);

//! Create a QoreStringNode from string bytes and return as NaN-boxed QoreValue.
uint64_t qore_rt_make_string_len(const char* str, uint64_t len);

//! Creates a literal, returning NOTHING with an exception on allocation failure (qore#8958)
uint64_t qore_rt_make_string_len_v2(const char* str, uint64_t len, ExceptionSink* xsink);

//! A constant hash key of AOT code that is not ASCII text, which the image converts to the process encoding (qore#6840)
/** qcc compiles in UTF-8, while a compiled program runs in the default encoding of its process, in which the keys of
    the hashes that it makes at run time are stored: such a key is converted once, when it is first used, by
    qore_rt_aot_key().  The layout is that of the LLVM global that QoreIRToLLVM::emitHashKeyOperands() emits:
    <tt>{ptr, i64, ptr, i64, i32, i32}</tt>
*/
struct QoreAotKeySlot {
    //! the key in UTF-8, with a terminating NUL
    const char* src;
    //! the size of src in bytes
    uint64_t src_len;
    //! the key in the default encoding of the process, with a terminating NUL, once it has been converted
    const char* key;
    //! the 64-bit prehash of key (as qore_ir_precompute_string_hash() computes it)
    uint64_t hash64;
    //! the 32-bit prehash of key
    uint32_t hash32;
    //! 1 once key and the hashes are set (read with acquire semantics)
    uint32_t state;
};

//! Returns the key of the slot in the default encoding of the process, converting it on its first use (qore#6840)
/** A key that the process encoding cannot represent raises the ENCODING-CONVERSION-ERROR that the interpreted modes
    raise for the same key, at each use, and the UTF-8 bytes are returned then, which name no key of a hash in the
    process encoding; the generated code branches to its exception path before it uses them

    @return the key; never nullptr
*/
const char* qore_rt_aot_key(QoreAotKeySlot* slot, ExceptionSink* xsink);
//! As qore_rt_make_string_len() for ASCII text: the string has its ASCII prefix known (qore#6625)
uint64_t qore_rt_make_ascii_string_len(const char* str, uint64_t len);

//! Creates an ASCII literal, returning NOTHING with an exception on allocation failure (qore#8958)
uint64_t qore_rt_make_ascii_string_len_v2(const char* str, uint64_t len, ExceptionSink* xsink);

//! Execute a backquote command and return stdout as a NaN-boxed string.
uint64_t qore_rt_backquote(const char* cmd, ExceptionSink* xsink);

//! Throwing wrapper for invoke/EH paths.
uint64_t qore_rt_backquote_throwing(const char* cmd, ExceptionSink* xsink);

//! Execute a find expression from serialized sub-expression values.
uint64_t qore_rt_find(uint64_t exp_bits, uint64_t find_exp_bits, uint64_t where_bits,
    ExceptionSink* xsink);

//! Execute a find expression from serialized sub-expression values with an explicit mode.
uint64_t qore_rt_find_mode(uint64_t exp_bits, uint64_t find_exp_bits, uint64_t where_bits,
    int32_t mode, ExceptionSink* xsink);

//! Throwing wrapper for invoke/EH paths.
uint64_t qore_rt_find_throwing(uint64_t exp_bits, uint64_t find_exp_bits, uint64_t where_bits,
    ExceptionSink* xsink);

//! Throwing wrapper for mode-aware find invoke/EH paths.
uint64_t qore_rt_find_mode_throwing(uint64_t exp_bits, uint64_t find_exp_bits, uint64_t where_bits,
    int32_t mode, ExceptionSink* xsink);

//! Native AOT background obj.method(args) call with pre-evaluated receiver and args.
uint64_t qore_rt_background_dot_eval_name_call_aot(const char* method_name, uint64_t recv_bits,
    uint64_t* args, int nargs, ExceptionSink* xsink);

//! Throwing wrapper for EH paths.
uint64_t qore_rt_background_dot_eval_name_call_aot_throwing(const char* method_name,
    uint64_t recv_bits, uint64_t* args, int nargs, ExceptionSink* xsink);

//! Native AOT background Class::method(args) call with pre-evaluated args.
uint64_t qore_rt_background_static_method_name_call_aot(const char* qualified_name,
    uint64_t* args, int nargs, ExceptionSink* xsink);

//! Throwing wrapper for EH paths.
uint64_t qore_rt_background_static_method_name_call_aot_throwing(const char* qualified_name,
    uint64_t* args, int nargs, ExceptionSink* xsink);

//! Native AOT background call-reference/closure invocation with pre-evaluated args.
uint64_t qore_rt_background_call_ref_value_aot(uint64_t callee_bits, uint64_t* args,
    int nargs, ExceptionSink* xsink);

//! Throwing wrapper for EH paths.
uint64_t qore_rt_background_call_ref_value_aot_throwing(uint64_t callee_bits,
    uint64_t* args, int nargs, ExceptionSink* xsink);

//! Starts a thread running the native (JIT) helper of a background expression with its parameter values
uint64_t qore_rt_background_helper(const QoreIRBackgroundInstruction* inst,
    uint64_t (*helper_fn)(ExceptionSink*), uint64_t* values, int nvalues, ExceptionSink* xsink);

//! Throwing wrapper for EH paths.
uint64_t qore_rt_background_helper_throwing(const QoreIRBackgroundInstruction* inst,
    uint64_t (*helper_fn)(ExceptionSink*), uint64_t* values, int nvalues, ExceptionSink* xsink);

//! Starts a thread running the native (AOT) helper of a background expression with its parameter values
/** The parameters are the local variables of \a ctx with the given slots; the helper shares the context of the
    function that starts the thread.
*/
uint64_t qore_rt_background_helper_aot(QoreAOTContext* ctx,
    uint64_t (*helper_fn)(QoreAOTContext*, ExceptionSink*), const int32_t* param_slots, uint64_t* values,
    int nvalues, int uses_self, int callee, ExceptionSink* xsink);

//! Throwing wrapper for EH paths.
uint64_t qore_rt_background_helper_aot_throwing(QoreAOTContext* ctx,
    uint64_t (*helper_fn)(QoreAOTContext*, ExceptionSink*), const int32_t* param_slots, uint64_t* values,
    int nvalues, int uses_self, int callee, ExceptionSink* xsink);

//! Returns 1 if the sink holds a thread_exit, else 0; CatchException branches past the catch block when it does.
//! An exception pending with the thread_exit is caught and deleted, as TryStatement::execImpl() does when the
//! catch block does not run because the thread is exiting.
uint64_t qore_rt_catch_thread_exit(ExceptionSink* xsink);

//! Get exception info hash from ExceptionSink; returns NaN-boxed QoreValue (hash or NOTHING).
//! Also clears the exception from the sink and sets td->catchException for rethrow support.
uint64_t qore_rt_catch_exception(ExceptionSink* xsink);

//! Clean up catch scope: restore previous td->catchException and delete the caught exception.
//! Called at the end of each catch block (try.merge) and before function return from within catch.
void qore_rt_catch_end(ExceptionSink* xsink);

//! Return the current catch-scope stack depth; called at entry of functions containing catch blocks.
uint64_t qore_rt_catch_depth();

//! Pop catch scopes down to the given depth (captured at function entry via qore_rt_catch_depth()).
//! Called on exception-exit paths (error return block, unwind landing pads, deopt) so catch scopes
//! left active when an exception escapes a catch block are cleaned up and their exceptions deleted.
void qore_rt_catch_unwind(uint64_t depth, ExceptionSink* xsink);

//! Rethrow the current catch exception: copies the exception into xsink; pops no catch scope (see qore_rt_catch_end())
void qore_rt_rethrow(ExceptionSink* xsink);

// --- Deopt helpers ---

//! Atomically increment the deopt counter for a variant.
//! Called from JIT-compiled profiled guard failure paths.
//! The evalTiered path checks this counter to trigger JIT recompilation.
void qore_rt_deopt(void* deopt_counter_ptr);

// --- Guard helpers ---

//! Check if a NaN-boxed QoreValue is not NOTHING; returns 1 if not NOTHING, 0 otherwise
int64_t qore_rt_guard_not_nothing(uint64_t val);

class QoreTypeInfo;

//! Raises the error of the AST interpreter for a return statement that returns no value from code with the given
//! return type: "<return statement> expects type ..."; nothing is raised for a type that accepts no value or converts
//! it (such as softlist), whose conversion the caller makes
void qore_rt_raise_return_statement_nothing(const QoreTypeInfo* ti, ExceptionSink* xsink);

//! The AOT counterpart of qore_rt_raise_return_statement_nothing(), with the return type identified by its type path
void qore_rt_raise_return_statement_nothing_by_type_path_aot(QoreAOTContext* ctx, const char* type_path,
        ExceptionSink* xsink);

//! Raises the exception that the call @a call raises for its target @a target before it evaluates its arguments, if
//! any (QoreIROpcode::CheckCallTarget; issue #5784)
/** @param call the call
    @param target the value that the call is made on or with
    @param xsink for the exception

    @return -1 if an exception was raised, 0 if not

    @note qore_rt_check_call_target_aot() makes the check with the call expression that the AOT loader rebuilds,
    which has no source location (\c loc_builtin): it raises the exception with the thread's runtime location
    instead, which compiled code sets to the location of the call before the check (issue #5835)
*/
DLLLOCAL int qore_check_call_target(const QoreValue& call, const QoreValue& target, ExceptionSink* xsink);

//! The evaluated arguments of a call, for the check of its target after them: built only if the check raises its
//! error, which needs them (issue #5824)
struct QoreCallArgsSource {
    //! returns a new list of the arguments (with references of their own), or nullptr if there are none
    QoreListNode* (*build)(const void* ctx) = nullptr;
    const void* ctx = nullptr;
};

//! Raises the exception that a method call @a call raises when its arguments deleted its object @a target
/** The check made after the arguments of a call that can have side effects (QoreIRExprInstruction::check_after_args):
    the AST interpreter raises "cannot call <class>::<method>() on an object that has already been deleted" when it
    enters the code of the variant that the call resolves with its arguments (qore_object_private::startCall()),
    naming the class of the variant: the variant is resolved here with the arguments from @a args, as the call would
    resolve it (qore_raise_deleted_method_call_after_args()), as the call is not made (issue #5824); also for a static
    method called through the object, and for a call to a member holding a call reference, to a pseudo-method or to
    methodGate() (qore_raise_deleted_missing_method_call_after_args(), issue #6056), but not for a call through self
    of a static method without an object (s() in a method)

    @return -1 if the exception was raised, 0 if not
*/
DLLLOCAL int qore_check_call_target_after_args(const QoreValue& call, const QoreValue& target,
        const QoreCallArgsSource& args, ExceptionSink* xsink);

//! The JIT fast test of QoreIROpcode::CheckCallTarget for a method call resolved at parse time (known when the call is
//! compiled): true if the target is an object that has not been deleted, of one of the classes given or of any class
//! if @a any_class is true (see qore_object_private::isValidOfClass(), issue #5824)
bool qore_rt_call_target_is_valid_object(uint64_t target_bits, const QoreClass* qc, const QoreClass* method_qc,
    bool any_class);

//! The layout of the fields that JIT-generated code reads to test that a value is an object that has not been deleted
/** Taken from the running libqore: JIT code is generated and run in the same process.  AOT code never uses it (the AOT
    runtime identity does not cover the layout of these classes), and calls qore_rt_call_target_is_valid_object()
    instead (issue #5784).
*/
struct QoreJITObjectLayout {
    //! the byte offset of a 32-bit little-endian word of an AbstractQoreNode holding its 11-bit type
    uint32_t type_byte_offset;
    //! the position of the type in that word
    uint32_t type_shift;
    //! the byte offset of the QoreObject's private data pointer
    uint32_t priv_offset;
    //! the byte offset of the status (a 32-bit atomic int) in the private data
    uint32_t status_offset;
    //! the byte offset of the class pointer in the private data
    uint32_t class_offset;
    //! the status of a deleted object
    int32_t deleted_status;
};

//! Returns the layout of the fields that JIT code reads to test for a valid object, or nullptr if it is not known
/** The type is a bitfield: its position is found by reading nodes of several known types, and the layout is given only
    if exactly one position gives the type of each, so a change of the layout makes the JIT call the helper instead of
    reading the wrong bits.
*/
const QoreJITObjectLayout* qore_jit_object_layout();

//! The layout of the fields of nodes that the inline tests of JIT and AOT code read (qore#7850, qore#7946)
/** The private data of lists, hashes and objects is not covered by the AOT runtime identity (the digest of the
    fingerprinted sources), so AOT code never compiles these offsets in: it reads them from
    \c qore_rt_value_layout, which the libqore that runs it fills when it is initialized, and takes the runtime helper
    of the test when \c known is 0.  JIT code is generated in the process that runs it and takes the offsets of
    qore_jit_value_layout() as constants.  The fields are 32-bit, in this order, as AOT code reads them by their
    offsets in the struct.
*/
struct QoreValueLayout {
    //! 1 if the layout was found; 0 otherwise, and then no other field is set
    uint32_t known;
    //! the byte offset of a 32-bit little-endian word of an AbstractQoreNode holding its 11-bit type
    uint32_t type_byte_offset;
    //! the position of the type in that word
    uint32_t type_shift;
    //! the byte offset of the private data pointer of a QoreListNode
    uint32_t list_priv_offset;
    //! the byte offset of qore_list_private::weak_holders (a 32-bit atomic)
    uint32_t list_holders_offset;
    //! the byte offset of qore_list_private::valid (a bool)
    uint32_t list_valid_offset;
    //! the byte offset of the private data pointer of a QoreHashNode
    uint32_t hash_priv_offset;
    //! the byte offset of qore_hash_private::weak_holders (a 32-bit atomic)
    uint32_t hash_holders_offset;
    //! the byte offset of qore_hash_private::valid (a bool)
    uint32_t hash_valid_offset;
    //! the byte offset of the private data pointer of a QoreObject
    uint32_t object_priv_offset;
    //! the byte offset of the status (a 32-bit atomic int) in an object's private data
    uint32_t object_status_offset;
    //! the status of a deleted object
    int32_t deleted_status;
    //! the byte offset of qore_list_private::length (a size_t), which the inline size of a list reads
    /** AOT code of format v67 (QORE_AOT_LIST_LENGTH_OFFSET_VERSION) and later reads this field; the format number
        covers it, as a libqore of an earlier format has no such field
    */
    uint32_t list_length_offset;
    //! the byte offset of qore_list_private::entry (the address of the values), which the inline element read of a
    //! list reads
    /** AOT code of format v67 (QORE_AOT_LIST_LENGTH_OFFSET_VERSION) and later reads this field, as it does
        list_length_offset
    */
    uint32_t list_entry_offset;
};

//! The layout read by AOT code (see QoreValueLayout); filled by qore_init_value_layout()
extern "C" DLLEXPORT QoreValueLayout qore_rt_value_layout;

//! Returns the layout for JIT code, or nullptr if it is not known (see QoreValueLayout)
DLLLOCAL const QoreValueLayout* qore_jit_value_layout();


//! The AOT fast test of QoreIROpcode::CheckCallTarget, with the call identified by its expression slot: true if the
//! call is a method call resolved at parse time, and its target an object that has not been deleted of the call's class
//! or of the method's class (issue #5824)
bool qore_rt_call_target_needs_no_check_aot(QoreAOTContext* ctx, int32_t slot, uint64_t target_bits);

//! The JIT helper of QoreIROpcode::CheckCallTarget: qore_check_call_target() with the NaN-boxed call and target
void qore_rt_check_call_target(uint64_t call_bits, uint64_t target_bits, ExceptionSink* xsink);

//! The AOT counterpart of qore_rt_check_call_target(), with the call identified by its expression slot
void qore_rt_check_call_target_aot(QoreAOTContext* ctx, int32_t slot, uint64_t target_bits, ExceptionSink* xsink);

//! The JIT fast test of a CheckCallTarget of a method looked up by name: true if the cache of the call site knows
//! that the lookup finds a method for the class of the object @a target_bits, which has not been deleted, from the
//! current class context (QoreCallTargetCheckCache; issue #5824)
bool qore_rt_call_target_cache_hit(const QoreCallTargetCheckCache* cache, uint64_t target_bits);

//! true if the cache of a method call site knows that a lookup by name finds a method for the class of the object
//! @a target, which has not been deleted, from the current class context (QoreCallTargetCheckCache; issue #5824)
DLLLOCAL bool qore_call_target_cache_hit(const QoreCallTargetCheckCache* cache, const QoreValue& target);

//! qore_call_target_cache_hit() for code that always runs with the class context @a ctx and the current Program
//! @a pgm (QoreIRFunction::static_call_context), which are not read from the thread
DLLLOCAL bool qore_call_target_cache_hit_static(const QoreCallTargetCheckCache* cache, const QoreValue& target,
        const qore_class_private* ctx, const QoreProgram* pgm);

//! the kind of a value that compiled code passes to the check of a call's target after its arguments, which converts
//! it (qore_rt_check_call_target_after_args())
enum QoreCompiledCallArgKind : uint8_t {
    QORE_COMPILED_CALL_ARG_BOXED = 0,  //!< a NaN-boxed value (no reference of its own)
    QORE_COMPILED_CALL_ARG_INT = 1,    //!< an int64
    QORE_COMPILED_CALL_ARG_FLOAT = 2,  //!< the bits of a double
    QORE_COMPILED_CALL_ARG_BOOL = 3,   //!< 0 or 1
};

//! The JIT helper of a CheckCallTarget made after the arguments (QoreIRExprInstruction::check_after_args): @a args
//! are the @a nargs arguments of the call, of the kinds in @a kinds (QoreCompiledCallArgKind); @a nargs is negative
//! if the code does not know the call (a check not followed by its call, see qore_ir_call_of_target_check())
void qore_rt_check_call_target_after_args(uint64_t call_bits, uint64_t target_bits, const uint64_t* args,
    const uint8_t* kinds, int32_t nargs, ExceptionSink* xsink);

//! The AOT counterpart of qore_rt_check_call_target_after_args(), with the call identified by its expression slot
void qore_rt_check_call_target_after_args_aot(QoreAOTContext* ctx, int32_t slot, uint64_t target_bits,
    const uint64_t* args, const uint8_t* kinds, int32_t nargs, ExceptionSink* xsink);

//! Returns the current object as a NaN-boxed value (no reference), which native code reads once per function
uint64_t qore_rt_current_self_bits();

//! Checks the value of a return statement against the declared return type as the AST interpreter checks it in the
//! return statement, without changing the value (QoreIROpcode::CheckReturnValue)
void qore_rt_check_return_value(const QoreTypeInfo* ti, uint64_t value, ExceptionSink* xsink);

//! The AOT counterpart of qore_rt_check_return_value(), with the return type identified by its type path
void qore_rt_check_return_value_by_type_path_aot(QoreAOTContext* ctx, const char* type_path, uint64_t value,
        ExceptionSink* xsink);

//! Applies the declared return type to a returned value in a fast entry
/** @return the converted value, which is also stored in @p cleanup when given
*/
uint64_t qore_rt_coerce_return(const QoreTypeInfo* ti, uint64_t value, uint64_t* cleanup, ExceptionSink* xsink);

//! Applies the declared return type to a missing return value in a fast entry, as for a block without a return
//! statement
/** @param ti the declared return type
    @param loc the location of the signature of the code, which locates the error raised for a type that rejects
    NOTHING, as the caller of a standard entry does (UserVariantBase::evalIntern(), qore#7787); if null, the error
    has the runtime location
    @param cleanup if not null, receives the converted value
    @param xsink receives the error

    @return the converted value, which is also stored in @p cleanup when given
*/
uint64_t qore_rt_coerce_nothing_return(const QoreTypeInfo* ti, const QoreProgramLocation* loc, uint64_t* cleanup,
        ExceptionSink* xsink);

//! Check if a NaN-boxed QoreValue is an int; returns 1 if int, 0 otherwise
int64_t qore_rt_guard_int(uint64_t val);

//! Check if a NaN-boxed QoreValue is a float; returns 1 if float, 0 otherwise
int64_t qore_rt_guard_float(uint64_t val);

// --- Boxing helpers ---

//! Box a native int64_t into a NaN-boxed QoreValue.
//! Handles values outside the 48-bit inline range by allocating a QoreBigIntNode.
uint64_t qore_rt_box_big_int(int64_t val);

//! Box a native double into a NaN-boxed QoreValue exactly as QoreValue::set(double) does.
//! A double whose inline encoding would collide with a value tag (see
//! QoreValue::rawDoubleCollidesWithTag()) is returned as a new QoreBigFloatNode reference.
uint64_t qore_rt_box_float(double val);

// --- Local variable helpers ---
// These keep the Qore thread-local variable stack in sync for runtime helpers,
// closures, reference arguments, and dynamic calls that resolve locals via TLS.

class LocalVar;
class Var;
class ClosureVarValue;
class AbstractStatement;
class QoreTypeInfo;
class TypedHashDecl;

//! Instantiate a local variable on the Qore thread-local variable stack.
//! Must be called once per local at JIT function entry before any loads/stores.
void qore_rt_instantiate_local(LocalVar* var);

//! Assign a NaN-boxed QoreValue to a local variable on the Qore thread-local
//! variable stack.  The JIT should call this on every StoreLocal so the Qore
//! runtime stays in sync.
void qore_rt_assign_local(LocalVar* var, uint64_t value, ExceptionSink* xsink);
//! Assigns a value to a local in a weak or opaque assignment (\a mode: an AssignmentMode), checking its type first;
//! returns the value of the assignment, owned by the caller
uint64_t qore_rt_assign_local_mode(LocalVar* var, uint64_t value, int32_t mode, ExceptionSink* xsink);
//! Returns 1 if a local holds a reference on the current thread, otherwise 0 (qore#7617)
uint8_t qore_rt_local_holds_reference(const LocalVar* var);
uint8_t qore_rt_local_holds_reference_aot(QoreAOTContext* ctx, int32_t idx);
//! Assigns a value to the lvalue that a local holding a reference designates, with that lvalue's type, in an
//! assignment of the given mode (an AssignmentMode: Normal, Weak or Opaque); returns the value of the assignment,
//! owned by the caller (qore#7617)
uint64_t qore_rt_assign_local_through(LocalVar* var, uint64_t value, int32_t mode, ExceptionSink* xsink);
uint64_t qore_rt_assign_local_through_aot(QoreAOTContext* ctx, int32_t idx, uint64_t value, int32_t mode,
        ExceptionSink* xsink);
uint64_t qore_rt_assign_local_through_throwing(LocalVar* var, uint64_t value, int32_t mode, ExceptionSink* xsink);
uint64_t qore_rt_assign_local_through_aot_throwing(QoreAOTContext* ctx, int32_t idx, uint64_t value, int32_t mode,
        ExceptionSink* xsink);
uint64_t qore_rt_assign_local_foreach_through(LocalVar* var, uint64_t value, int32_t mode, ExceptionSink* xsink);
uint64_t qore_rt_assign_local_foreach_through_aot(QoreAOTContext* ctx, int32_t idx, uint64_t value, int32_t mode,
        ExceptionSink* xsink);
uint64_t qore_rt_assign_local_foreach_through_throwing(LocalVar* var, uint64_t value, int32_t mode,
        ExceptionSink* xsink);
uint64_t qore_rt_assign_local_foreach_through_aot_throwing(QoreAOTContext* ctx, int32_t idx, uint64_t value,
        int32_t mode, ExceptionSink* xsink);
void qore_rt_assign_local_throwing(LocalVar* var, uint64_t value, ExceptionSink* xsink);

//! Assign a NaN-boxed QoreValue to a local variable without type coercion.
//! Used when coercion has already been applied (e.g., via qore_rt_coerce_value).
//! This avoids double-coercion for complex-typed locals.
void qore_rt_assign_local_no_coerce(LocalVar* var, uint64_t value, ExceptionSink* xsink);
void qore_rt_assign_local_no_coerce_throwing(LocalVar* var, uint64_t value, ExceptionSink* xsink);

//! The coercion and the assignment of the store of a push to a list<int> local on the runtime stack (qore#5578)
/** The store that follows <tt>push local, value</tt> (QoreIRInstruction::list_push_local_cow) to a local declared
    \c list<int>: the coercion keeps a list of that type as it is, without the generic conversion, and the assignment
    does nothing when the variable holds the list already (the push changed it in place); any other value is coerced
    and assigned as with qore_rt_coerce_value() and qore_rt_assign_local_no_coerce_eval_weak()
*/
uint64_t qore_rt_coerce_int_list_value(const QoreTypeInfo* ti, uint64_t value, uint64_t* cleanup_ptr,
    ExceptionSink* xsink);
uint64_t qore_rt_coerce_int_list_value_aot(QoreAOTContext* ctx, int32_t local_idx, uint64_t value,
    uint64_t* cleanup_ptr, ExceptionSink* xsink);
void qore_rt_assign_int_list_local(LocalVar* var, uint64_t value, ExceptionSink* xsink);
void qore_rt_assign_int_list_local_throwing(LocalVar* var, uint64_t value, ExceptionSink* xsink);
void qore_rt_assign_int_list_local_aot(QoreAOTContext* ctx, int32_t idx, uint64_t val, ExceptionSink* xsink);
void qore_rt_assign_int_list_local_aot_throwing(QoreAOTContext* ctx, int32_t idx, uint64_t val,
    ExceptionSink* xsink);

//! Publish a compiled local alloca value to the runtime local stack before
//! executing deferred handlers.  This intentionally ignores any pre-existing
//! exception in the caller's ExceptionSink because on_error handlers run while
//! that exception is active.
void qore_rt_sync_local(LocalVar* var, uint64_t value);

//! Wrap an object/hash/list value in a weak reference for weak assignment.
//! Returns an owned value: a new weak-reference node for supported weak types,
//! or an extra reference to unsupported node values.  \a source is the operand of the assignment, which the statement
//! holds: if it is a weak reference that code that a sandbox governs made, the new one is recorded as such (qore#9599).
//! \a container gets the value that the weak reference designates, owned by the caller: for a list or a hash, the
//! container that qore_weak_source_container() gives (qore#7318); decided on and designated in one call (qore#9670).
uint64_t qore_rt_make_designated_weak_value(uint64_t value, uint64_t source, uint64_t* container, ExceptionSink* xsink);

//! Convert an object/hash/list value to the opaque representation for opaque assignment.
//! Returns an owned value: an opaque reference (which owns its target) for supported types,
//! or an extra reference to unsupported node values.
uint64_t qore_rt_make_opaque_value(uint64_t value, ExceptionSink* xsink);
uint64_t qore_rt_weak_share_copy(uint64_t value, ExceptionSink* xsink);
uint64_t qore_rt_weak_share_copy_store(uint64_t value, uint64_t held, ExceptionSink* xsink);
uint64_t qore_rt_take_store_value(uint64_t value, uint64_t* slot_a, uint64_t* slot_b);
void qore_rt_add_assign_release_operand(uint64_t value, uint64_t* slot);
uint64_t qore_rt_add_assign_stored_value(uint64_t value, uint64_t left, int32_t strip, ExceptionSink* xsink);
void qore_rt_store_keeps_container();
uint64_t qore_rt_weak_share_param(uint64_t value);
uint64_t qore_rt_own_store_value(uint64_t value, uint64_t* slot_a, uint64_t* slot_b);
uint64_t qore_rt_weak_share_borrowed_param(uint64_t value);

//! Load a NaN-boxed QoreValue from a local variable on the Qore thread-local
//! variable stack.
uint64_t qore_rt_load_local(LocalVar* var, ExceptionSink* xsink);

//! The number of the low bits of an entry of a cleanup frame table that are its tag (qore#6299)
/** An entry of a constant table of the slots of the cleanup frame of a function (QoreIRToLLVM::cleanup_frame) is
    the index of its slot in the frame shifted left by this number of bits, or'ed with its tag: 0 for a slot that
    holds a value, QORE_FRAME_ENTRY_OBJECT for the cache of an object local, QORE_FRAME_ENTRY_ITERATOR for the slot of
    an iterator.  An entry tagged with QORE_FRAME_ENTRY_LOCAL is a local on the runtime stack instead: in JIT code the
    address of its LocalVar or'ed with the tag, in AOT code its slot in the AOT context shifted like an index.
*/
constexpr unsigned QORE_FRAME_ENTRY_SHIFT = 3;
//! the tag of an entry of a cleanup frame table that is the cache of an object local, released with the real
//! reference that it has from the cache (qore_rt_object_slot_release())
constexpr uint64_t QORE_FRAME_ENTRY_OBJECT = 1;
//! the tag of an entry of a cleanup frame table that is a local on the runtime stack whose value is released
//! (qore_rt_clear_local()); with QORE_FRAME_ENTRY_OBJECT, a closure-bound variable popped from the closure stack
//! (qore_rt_pop_closure_var())
constexpr uint64_t QORE_FRAME_ENTRY_LOCAL = 2;
//! the tag of an entry of a cleanup frame table that is the slot of the iterator of a foreach statement
constexpr uint64_t QORE_FRAME_ENTRY_ITERATOR = 4;
//! the mask of the tag of an entry of a cleanup frame table
constexpr uint64_t QORE_FRAME_ENTRY_TAG = (uint64_t(1) << QORE_FRAME_ENTRY_SHIFT) - 1;

//! Runs the cleanup of the entries of a table of the slots of the cleanup frame of a function, last entry first
/** @param frame the cleanup frame of the function
    @param entries the entries (see QORE_FRAME_ENTRY_SHIFT): the value of a slot is taken from it, which is cleared,
    and released (with its real reference for QORE_FRAME_ENTRY_OBJECT), the iterator of a QORE_FRAME_ENTRY_ITERATOR
    slot likewise, and the value of a QORE_FRAME_ENTRY_LOCAL local is released
    @param count the number of entries
    @param ctx the AOT context of AOT code, whose slots QORE_FRAME_ENTRY_LOCAL entries give; null in JIT code
    @param xsink for the exceptions of the destructors of the values released
*/
void qore_rt_cleanup_run_frame(uint64_t* frame, const uint64_t* entries, int32_t count, QoreAOTContext* ctx,
        ExceptionSink* xsink);
//! Releases the values of the slots of the cleanup frame given by the entries of \a slots at the indexes in
//! \a order, in that order; each slot is cleared first (see QoreIRToLLVM::emitTempReleaseSequence())
void qore_rt_cleanup_release_frame_slots(uint64_t* frame, const uint64_t* slots, const uint32_t* order, int32_t count,
        ExceptionSink* xsink);

//! Releases the active iterators of the slots of the cleanup frame given by the entries, in their order
void qore_rt_iterator_cleanup_frame(uint64_t* frame, const uint64_t* entries, int32_t count);

//! Rotate one local reload-chain entry at a temp boundary (no-op for an empty tracker).
void qore_rt_reload_chain_rotate(uint64_t* tracker, uint64_t* deferred, ExceptionSink* xsink);

//! Clear one local reload-chain slot at a temp boundary (no-op for an empty slot).
void qore_rt_reload_chain_clear(uint64_t* slot, ExceptionSink* xsink);

//! the index of an absent slot in a table of qore_rt_reload_chain_flush()
constexpr uint32_t QORE_RELOAD_CHAIN_NO_SLOT = 0xffffffffu;

//! Flushes the reload chains of the locals of a function at a temp boundary (qore#6299)
/** @param frame the cleanup frame of the function, whose first slots are its tracker, deferred and valid-epoch
    slots
    @param table \a pairs pairs of indexes in \a frame, of a tracker and of its deferred slot, either of which can be
    QORE_RELOAD_CHAIN_NO_SLOT, then \a epochs indexes of valid-epoch slots
    @param pairs the number of pairs: each is rotated (qore_rt_reload_chain_rotate()), or its slot cleared
    (qore_rt_reload_chain_clear()) if it has one, in the order of the table
    @param epochs the number of valid-epoch slots that get the value of \a epoch, which is incremented then, so that
    the caches of their locals are stale
    @param epoch the reload epoch of the function, or null if it has none (then \a epochs is 0)
    @param xsink for the exceptions of the destructors of the values released

    The same as the inline code of a flush of a smaller function, in one call.
*/
void qore_rt_reload_chain_flush(uint64_t* frame, const uint32_t* table, int32_t pairs, int32_t epochs,
        uint64_t* epoch, ExceptionSink* xsink);

//! Clear caller-owned argument cleanup slots after callee ownership has been established.
void qore_rt_clear_arg_cleanups(uint64_t** arg_cleanups, int32_t count, ExceptionSink* xsink);

//! Releases the references that native code gave to a call in the frame of the call (issue #5882), also with an
//! exception pending
/** With an exception pending, \a value, the value of the call, is released first, as the AST interpreter releases the
    value of a return that an exception follows before the parameters (#6039), and both are released in the frame of
    the call, as the AST interpreter releases them in the callee's frame (#9689)

    @param arg_cleanups the cleanup slots of the arguments given to the call
    @param count the number of slots
    @param value the value of the call (NaN-boxed), or 0 (NOTHING) for a call with a native result or none
    @param xsink the exception sink of the call

    @return \a value, or 0 (NOTHING) if it was released because an exception is pending
*/
uint64_t qore_rt_clear_given_arg_cleanups_value(uint64_t** arg_cleanups, int32_t count, uint64_t value,
        ExceptionSink* xsink);

//! Returns the address of the thread's count of user code runs (q_user_code_runs)
/** Native code calls it once, at its entry, and reads the count there to find out if user code has run since it last
    read a top-level local that it caches (qore#9912)
*/
const uint64_t* qore_rt_user_code_runs();

//! Refresh a compiled local cache from the Qore runtime stack if its valid
//! epoch is stale.  Used by LLVM lowering to keep cache invalidation compact.
void qore_rt_reload_local_if_stale(LocalVar* var, uint64_t* cache, uint64_t* tracker,
        uint64_t* deferred, uint64_t* valid_epoch, uint64_t epoch, ExceptionSink* xsink);

//! Returns 1 if the value is a reference, 0 otherwise
uint8_t qore_rt_value_is_reference(uint64_t value);

//! Returns the argument of an `any` parameter with the complex type of a list or hash stripped (qore#6032)
/** Takes the reference of \a value and returns a reference: a container with a complex type is copied with a plain
    one, as QoreTypeInfo::acceptInputParam() does for an `any` parameter; any other value is returned as it is
*/
uint64_t qore_rt_strip_any_param(uint64_t value, ExceptionSink* xsink);

//! Takes the reference of \a value and returns a reference: a hash (\a is_list zero) or list given to a parameter of the
//! plain type hash (list) is bound as binding on the runtime stack binds it, which copies a container with a complex type
//! (also a hashdecl) with a plain one at every level of nesting; any other value is returned as it is (qore#8015)
uint64_t qore_rt_strip_plain_container_param(uint64_t value, int32_t is_list, ExceptionSink* xsink);

//! As qore_rt_strip_plain_container_param(), for an entry that borrows its argument (it holds no reference of its own to
//! it): returns NOTHING if the argument is bound as it is, otherwise the copy with a reference that the entry owns
//! (qore#8015)
uint64_t qore_rt_strip_plain_borrowed_param(uint64_t value, int32_t is_list, ExceptionSink* xsink);

#ifdef DEBUG
//! Asserts that a list or a hash given to a parameter with a declared element type by a call that does not check its
//! arguments has this type
void qore_rt_dbg_check_fast_entry_param(const QoreTypeInfo* ti, uint64_t value);
#endif

//! As qore_rt_load_local(), except that a reference held by the variable is returned itself
uint64_t qore_rt_load_local_raw(LocalVar* var, ExceptionSink* xsink);

//! Reads a value that may be a reference element through, holding the reference while it reads (qore#6662)
uint64_t qore_rt_read_access_base(uint64_t value, ExceptionSink* xsink);
//! Reads a cached value that can be a reference: the referenced value, or the value itself, with a reference
uint64_t qore_rt_read_reference_local(uint64_t value, ExceptionSink* xsink);
//! Reads the cache of an IR-only variable of a foreach loop; a value read through a reference and the list or hash of a
//! weak reference are held in \a current, whose value moves to \a previous, whose value is released, and \a held is set
uint64_t qore_rt_read_element_local_held(uint64_t val, uint64_t* current, uint64_t* previous, uint8_t* held,
    ExceptionSink* xsink);
//! Assigns a value (whose reference is taken) through the reference in the native cache of an IR-only local
void qore_rt_reference_slot_write(uint64_t ref, uint64_t value, ExceptionSink* xsink);
//! Stores an element to the native cache of the IR-only variable of a foreach loop; returns the value of the cache
uint64_t qore_rt_element_local_replace(uint64_t old_value, uint64_t value, ExceptionSink* xsink);
//! As qore_rt_element_local_replace(), for a local whose object has a real reference from its cache
uint64_t qore_rt_element_local_replace_real(uint64_t old_value, uint64_t value, ExceptionSink* xsink);
//! Releases the value that the native cache of an object local holds, with its real reference
void qore_rt_object_slot_release(uint64_t value, ExceptionSink* xsink);
//! Takes the real reference that the native cache of an object local gave the object it held, which the remove
//! operator moved out of the cache (qore#7791)
void qore_rt_object_slot_unmark(uint64_t value);
//! Marks the object of an object parameter of a fast entry with a real reference (qore#8337)
void qore_rt_object_param_mark(uint64_t value);
//! Stores a value in the native cache of an object local, marking its object with a real reference
void qore_rt_object_slot_replace(uint64_t old_value, uint64_t value, ExceptionSink* xsink);

//! As qore_rt_reload_local_if_stale(), loading the value with qore_rt_load_local_raw(); returns the reference flag
uint8_t qore_rt_reload_local_if_stale_raw(LocalVar* var, uint64_t* cache, uint64_t* tracker,
        uint64_t* deferred, uint64_t* valid_epoch, uint64_t epoch, ExceptionSink* xsink);

//! Clear a local variable's value on the Qore thread-local variable stack
//! without popping the stack entry.  This triggers destructors (via decref)
//! at block scope exit for pre-instantiated locals whose stack entry must
//! remain for the caller to clean up.
//! Uses raw stack lookup + del(xsink) — bypasses LValueHelper::assign()
//! which asserts !*xsink (unsafe when a prior destructor already set xsink).
void qore_rt_clear_local(LocalVar* var, ExceptionSink* xsink);

//! Uninstantiate a local variable from the Qore thread-local variable stack.
//! Must be called once per local at JIT function exit.
//! Accepts the LocalVar* to dispatch correctly between lvstack and cvstack
//! based on the variable's closure_use flag.
void qore_rt_uninstantiate_local(LocalVar* var, ExceptionSink* xsink);

// --- Generic opcode dispatch helpers ---
// These delegate to QoreIRInterpreter eval methods for opcodes that don't
// have dedicated native LLVM implementations.

//! Generic binary op: delegates to QoreIRInterpreter::evalBinary()
uint64_t qore_rt_binary_op(int opcode, uint64_t left, uint64_t right, ExceptionSink* xsink);

//! Generic square-bracket access with caller-selected string index semantics.
uint64_t qore_rt_list_index_dynamic(uint64_t left, uint64_t right, int32_t string_index_char, ExceptionSink* xsink);

//! Generic unary op: delegates to QoreIRInterpreter::evalUnary()
uint64_t qore_rt_unary_op(int opcode, uint64_t operand, ExceptionSink* xsink);

//! Pins the member that a direct call of a method the parser did not resolve calls (PinMemberCallTarget, qore#8419)
/** @param receiver the receiver of the call
    @param name the name of the method, a constant that the call site holds
    @param len the length of \a name in bytes
    @return an owned pinned call of the member holding code, or NOTHING when no member is pinned (borrowed no-pin
    protocol, qore#8536)
*/
uint64_t qore_rt_pin_member_call_target_len(uint64_t receiver, const char* name, size_t len, ExceptionSink* xsink);

//! Generic expression op: delegates to QoreIRInterpreter::evalExpr()
uint64_t qore_rt_expr_op(int opcode, uint64_t expr_bits, ExceptionSink* xsink);

//! Generic comparison op: delegates to QoreIRInterpreter::evalComparison()
uint64_t qore_rt_comparison_op(int opcode, uint64_t left, uint64_t right, ExceptionSink* xsink);

//! Plugin comparison (QoreIROpcode::EqPlugin...GePlugin): delegates to QoreIRInterpreter::evalPluginComparison()
//! (qore#5911)
uint64_t qore_rt_plugin_comparison_op(int opcode, uint64_t left, uint64_t right, ExceptionSink* xsink);

//! Generic ternary op: delegates to QoreIRInterpreter::evalTernary()
uint64_t qore_rt_ternary_op(int opcode, uint64_t a, uint64_t b, uint64_t c, ExceptionSink* xsink);

// --- Variable access helpers ---

//! Load from a global variable; returns NaN-boxed QoreValue
uint64_t qore_rt_load_global(Var* var, ExceptionSink* xsink);

//! Store a NaN-boxed QoreValue to a global variable
void qore_rt_store_global(Var* var, uint64_t value, ExceptionSink* xsink);
//! Assigns a value to a global or thread-local variable in a weak or opaque assignment (\a mode: an AssignmentMode),
//! checking its type first
uint64_t qore_rt_store_global_mode(Var* var, uint64_t value, int32_t mode, ExceptionSink* xsink);

//! Load from a closure variable; returns NaN-boxed QoreValue
uint64_t qore_rt_load_closure(ClosureVarValue* var, ExceptionSink* xsink);

//! Store a NaN-boxed QoreValue to a closure variable
void qore_rt_store_closure(ClosureVarValue* var, uint64_t value, ExceptionSink* xsink);

//! Add a native integer delta to a typed local through its runtime lvalue
int64_t qore_rt_add_assign_local_int(LocalVar* var, int64_t delta, ExceptionSink* xsink);

//! Increment a typed integer closure variable through its runtime LocalVar binding
int64_t qore_rt_increment_closure_int(LocalVar* var, int64_t delta, ExceptionSink* xsink);

//! Load from a thread-local variable; returns NaN-boxed QoreValue
uint64_t qore_rt_load_thread_local(Var* var, ExceptionSink* xsink);

//! Store a NaN-boxed QoreValue to a thread-local variable
void qore_rt_store_thread_local(Var* var, uint64_t value, ExceptionSink* xsink);

// --- LValue operation helpers ---

//! LValue load: evaluates lvalue expression, returns NaN-boxed value
uint64_t qore_rt_lvalue_load(uint64_t lvalue_bits, ExceptionSink* xsink);

//! LValue store: assigns value to lvalue, returns NaN-boxed result
uint64_t qore_rt_lvalue_store(uint64_t lvalue_bits, uint64_t value_bits, ExceptionSink* xsink);
uint64_t qore_rt_lvalue_store_opaque(uint64_t lvalue_bits, uint64_t value_bits, ExceptionSink* xsink);

//! LValue unary op (++, --): returns NaN-boxed result
uint64_t qore_rt_lvalue_unary(int opcode, uint64_t lvalue_bits, ExceptionSink* xsink);

//! LValue binary op (+=, -=, etc.): returns NaN-boxed result
uint64_t qore_rt_lvalue_binary(int opcode, uint64_t lvalue_bits, uint64_t value_bits, ExceptionSink* xsink);

//! LValue ternary op (splice): returns NaN-boxed result
uint64_t qore_rt_lvalue_ternary(int opcode, uint64_t lvalue_bits, uint64_t first_bits, uint64_t second_bits,
    uint64_t third_bits, ExceptionSink* xsink);

// --- Container construction helpers ---

//! MakeList: takes array of NaN-boxed values with optional parse-time type info, returns NaN-boxed list
uint64_t qore_rt_make_list(uint64_t* values, int count, const QoreTypeInfo* typeInfo, ExceptionSink* xsink);
uint64_t qore_rt_make_list_by_type_path(uint64_t* values, int count, const char* type_path, ExceptionSink* xsink);
uint64_t qore_rt_make_list_by_type_path_cached(QoreAOTContext* ctx, uint64_t* values, int count,
        const char* type_path, ExceptionSink* xsink);
uint64_t qore_rt_make_list_by_type_path_throwing(uint64_t* values, int count, const char* type_path,
        ExceptionSink* xsink);
uint64_t qore_rt_make_list_by_type_path_cached_throwing(QoreAOTContext* ctx, uint64_t* values, int count,
        const char* type_path, ExceptionSink* xsink);

//! MakeHash: takes array of key-value pairs (alternating) with optional parse-time type info, returns NaN-boxed hash
uint64_t qore_rt_make_hash(uint64_t* kv_pairs, int count, const QoreTypeInfo* typeInfo, ExceptionSink* xsink);
uint64_t qore_rt_make_hash_by_type_path(uint64_t* kv_pairs, int count, const char* type_path, ExceptionSink* xsink);
uint64_t qore_rt_make_hash_by_type_path_cached(QoreAOTContext* ctx, uint64_t* kv_pairs, int count,
        const char* type_path, ExceptionSink* xsink);
uint64_t qore_rt_make_hash_by_type_path_throwing(uint64_t* kv_pairs, int count, const char* type_path,
        ExceptionSink* xsink);
uint64_t qore_rt_make_hash_by_type_path_cached_throwing(QoreAOTContext* ctx, uint64_t* kv_pairs, int count,
        const char* type_path, ExceptionSink* xsink);

//! MakeHashConstKeys: takes array of const keys and NaN-boxed values with optional parse-time type info, returns NaN-boxed hash
uint64_t qore_rt_make_hash_const_keys(const char** keys, uint64_t* vals, int count, const QoreTypeInfo* typeInfo, ExceptionSink* xsink);
uint64_t qore_rt_make_hash_const_keys_by_type_path(const char** keys, uint64_t* vals, int count,
        const char* type_path, ExceptionSink* xsink);
uint64_t qore_rt_make_hash_const_keys_by_type_path_cached(QoreAOTContext* ctx, const char** keys,
        uint64_t* vals, int count, const char* type_path, ExceptionSink* xsink);
uint64_t qore_rt_make_hash_const_keys_by_type_path_throwing(const char** keys, uint64_t* vals, int count,
        const char* type_path, ExceptionSink* xsink);
uint64_t qore_rt_make_hash_const_keys_by_type_path_cached_throwing(QoreAOTContext* ctx, const char** keys,
        uint64_t* vals, int count, const char* type_path, ExceptionSink* xsink);
uint64_t qore_rt_make_hash_const_keys_unique(const char** keys, uint64_t* vals, int count,
        const QoreTypeInfo* typeInfo, ExceptionSink* xsink);
uint64_t qore_rt_make_hash_const_keys_unique_by_type_path(const char** keys, uint64_t* vals, int count,
        const char* type_path, ExceptionSink* xsink);
uint64_t qore_rt_make_hash_const_keys_unique_by_type_path_cached(QoreAOTContext* ctx, const char** keys,
        uint64_t* vals, int count, const char* type_path, ExceptionSink* xsink);
uint64_t qore_rt_make_hash_const_keys_unique_by_type_path_cached_throwing(QoreAOTContext* ctx,
        const char** keys, uint64_t* vals, int count, const char* type_path, ExceptionSink* xsink);
uint64_t qore_rt_make_hash_const_keys_2_unique(const char* key0, uint64_t val0,
    const char* key1, uint64_t val1, ExceptionSink* xsink);
uint64_t qore_rt_make_hash_const_keys_2_unique_throwing(const char* key0, uint64_t val0,
    const char* key1, uint64_t val1, ExceptionSink* xsink);
uint64_t qore_rt_make_hash_const_keys_3_unique(const char* key0, uint64_t val0,
    const char* key1, uint64_t val1, const char* key2, uint64_t val2,
    ExceptionSink* xsink);
uint64_t qore_rt_make_hash_const_keys_3_unique_throwing(const char* key0,
    uint64_t val0, const char* key1, uint64_t val1, const char* key2,
    uint64_t val2, ExceptionSink* xsink);
//! Build a proven heterogeneous two-key literal whose inferred value type is auto.
uint64_t qore_rt_make_hash_const_keys_2_unique_auto(const char* key0,
    uint64_t val0, const char* key1, uint64_t val1, ExceptionSink* xsink);
uint64_t qore_rt_make_hash_const_keys_2_unique_auto_throwing(const char* key0,
    uint64_t val0, const char* key1, uint64_t val1, ExceptionSink* xsink);
//! Build a three-key literal with an explicitly preserved auto value type.
uint64_t qore_rt_make_hash_const_keys_3_unique_auto(const char* key0,
    uint64_t val0, const char* key1, uint64_t val1, const char* key2,
    uint64_t val2, ExceptionSink* xsink);
uint64_t qore_rt_make_hash_const_keys_3_unique_auto_throwing(const char* key0,
    uint64_t val0, const char* key1, uint64_t val1, const char* key2,
    uint64_t val2, ExceptionSink* xsink);

//! Convert an assigned native integer to a referenced string without boxing it first.
uint64_t qore_rt_int_to_string(int64_t value);

//! Formats a native integer, returning NOTHING with an exception on allocation failure (qore#8958)
uint64_t qore_rt_int_to_string_v2(int64_t value, ExceptionSink* xsink);

//! Converts a boxed value to a string, returning NOTHING with an exception on allocation failure (qore#8958)
uint64_t qore_rt_to_string_v2(uint64_t val_bits, ExceptionSink* xsink);

//! Return the byte and character length of an integer's decimal string form.
int64_t qore_rt_int_to_string_measure(int64_t value);

//! Measure a concatenation without materializing the result when all parts have
//! the same encoding. @p characters selects character length instead of bytes.
int64_t qore_rt_string_concat_multi_measure(uint64_t* args, int nargs,
        int32_t characters, ExceptionSink* xsink);

//! Concatenate strings and apply an encoding-aware predicate or search while
//! retaining the intermediate string inside the helper.
int64_t qore_rt_string_concat_multi_search(uint64_t* args, int nargs,
        uint64_t pattern, int32_t operation, int64_t offset,
        ExceptionSink* xsink);

//! Concatenate strings, optionally apply substr() and case conversion, and
//! execute an encoding-aware predicate or search without boxed intermediates.
int64_t qore_rt_string_concat_multi_pipeline_search(uint64_t* args, int nargs,
        int64_t start, int64_t length, int32_t has_substr,
        int32_t has_length, uint64_t pattern, int32_t operation,
        int64_t offset, int32_t transform, ExceptionSink* xsink);

//! Return true when an assigned boxed string equals a constant hash key.
int32_t qore_rt_string_equals_cstr(uint64_t value, const char* key);

//! Native boolean typed string equality and inequality.
int64_t qore_rt_string_eq_typed_native(uint64_t left, uint64_t right,
    ExceptionSink* xsink);
int64_t qore_rt_string_ne_typed_native(uint64_t left, uint64_t right,
    ExceptionSink* xsink);

//! Encoding-aware typed string ordering with boxed and native boolean results.
uint64_t qore_rt_string_lt_typed_soft(uint64_t left, uint64_t right,
    ExceptionSink* xsink);
uint64_t qore_rt_string_le_typed_soft(uint64_t left, uint64_t right,
    ExceptionSink* xsink);
uint64_t qore_rt_string_gt_typed_soft(uint64_t left, uint64_t right,
    ExceptionSink* xsink);
uint64_t qore_rt_string_ge_typed_soft(uint64_t left, uint64_t right,
    ExceptionSink* xsink);
int64_t qore_rt_string_lt_typed_soft_native(uint64_t left, uint64_t right,
    ExceptionSink* xsink);
int64_t qore_rt_string_le_typed_soft_native(uint64_t left, uint64_t right,
    ExceptionSink* xsink);
int64_t qore_rt_string_gt_typed_soft_native(uint64_t left, uint64_t right,
    ExceptionSink* xsink);
int64_t qore_rt_string_ge_typed_soft_native(uint64_t left, uint64_t right,
    ExceptionSink* xsink);
uint64_t qore_rt_string_cmp_typed_soft(uint64_t left, uint64_t right,
    ExceptionSink* xsink);
//! Looks up the case of a switch on a string value whose cases are ASCII strings without null bytes
/** compared as QoreSwitchStringValue compares them, which raises no exception
    @param case_strings the cases, \a num_cases null-terminated strings
    @param case_lens the lengths of the cases in bytes
    @return the index of the first case that the value equals, or -1 if the value is not a string or matches no case
*/
int32_t qore_rt_switch_string_lookup_v2(uint64_t switch_val_bits, const char** case_strings,
    const uint64_t* case_lens, int32_t num_cases);
//! Transform an assigned string and look up an ASCII switch case without retaining the result.
/** @param case_lens the lengths of the cases in bytes
    @return the index of the first case that the transformed value equals, or -1 if it matches no case or the
    transformation raised an exception
*/
int32_t qore_rt_switch_string_case_lookup_noguard_v2(uint64_t value,
    const char** case_strings, const uint64_t* case_lens, int32_t num_cases, int32_t upper,
    ExceptionSink* xsink);

//! Compare an assigned string after case conversion without retaining the result.
int64_t qore_rt_string_case_equal_native_noguard(uint64_t value,
    uint64_t other, int32_t upper, int32_t transform_left,
    ExceptionSink* xsink);
//! Order an assigned string after case conversion without retaining the result.
int64_t qore_rt_string_case_compare_native_noguard(uint64_t value,
    uint64_t other, int32_t upper, int32_t transform_left,
    ExceptionSink* xsink);

//! Execute a proven two-key hash-to-hash remap without a Qore call frame. Non-hash
//! inputs use the original AOT call slot so parameter binding remains authoritative.
uint64_t qore_rt_fixed_hash_remap2_aot(QoreAOTContext* ctx, int32_t slot, uint64_t value,
        const char* input_key1, uint64_t input_hash1_64, uint32_t input_hash1_32,
        const char* output_key1, const char* input_key2, uint64_t input_hash2_64,
        uint32_t input_hash2_32, const char* output_key2, const char* type_path,
        ExceptionSink* xsink);
uint64_t qore_rt_fixed_hash_remap2_aot_throwing(QoreAOTContext* ctx, int32_t slot,
        uint64_t value, const char* input_key1, uint64_t input_hash1_64,
        uint32_t input_hash1_32, const char* output_key1, const char* input_key2,
        uint64_t input_hash2_64, uint32_t input_hash2_32, const char* output_key2,
        const char* type_path, ExceptionSink* xsink);

//! Create an empty list with an optional element type; nullptr means auto.
uint64_t qore_rt_create_empty_list_typed(const QoreTypeInfo* element_type, ExceptionSink* xsink);

//! AOT-safe variant of qore_rt_create_empty_list_typed() using a serialized element type path.
uint64_t qore_rt_create_empty_list_by_type_path(const char* element_type_path, ExceptionSink* xsink);

//! Push to a list with an optional element type used when auto-vivifying from NOTHING.
uint64_t qore_rt_list_push_typed(uint64_t list_bits, uint64_t val_bits, const QoreTypeInfo* element_type,
        ExceptionSink* xsink);
uint64_t qore_rt_list_push_typed_throwing(uint64_t list_bits, uint64_t val_bits, const QoreTypeInfo* element_type,
        ExceptionSink* xsink);

//! AOT-safe list push variant using a serialized element type path.
uint64_t qore_rt_list_push_by_type_path(uint64_t list_bits, uint64_t val_bits, const char* element_type_path,
        ExceptionSink* xsink);
uint64_t qore_rt_list_push_by_type_path_throwing(uint64_t list_bits, uint64_t val_bits,
        const char* element_type_path, ExceptionSink* xsink);

//! Push to a proven assigned list and return the same borrowed list value.
uint64_t qore_rt_list_push_in_place(uint64_t list_bits, uint64_t val_bits, ExceptionSink* xsink);
uint64_t qore_rt_list_push_in_place_throwing(uint64_t list_bits, uint64_t val_bits, ExceptionSink* xsink);

//! Push an exact native scalar to a fresh assigned list without repeated type validation.
//! The compiler must prove that the list is valid, exclusively owned, and has the matching element type.
uint64_t qore_rt_list_push_float_in_place_unchecked(uint64_t list_bits, double value);

//! Pushes a native float into a fresh list, returning NOTHING on allocation failure (qore#8958)
uint64_t qore_rt_list_push_float_in_place_unchecked_v2(uint64_t list_bits,
        double value, ExceptionSink* xsink);
uint64_t qore_rt_list_push_bool_in_place_unchecked(uint64_t list_bits, int64_t value);

//! Pushes a native bool into a fresh list, returning NOTHING on allocation failure (qore#8958)
uint64_t qore_rt_list_push_bool_in_place_unchecked_v2(uint64_t list_bits,
        int64_t value, ExceptionSink* xsink);

//! Append an exact native integer to a proven fresh, assigned list<int>.
/** @param list_bits borrowed list; the compiler proves exclusive ownership and exact element type
    @param value full-width signed integer, not NaN-boxed bits
    @return the unchanged borrowed list bits; the list owns the appended value
    @note This does not replace copy-on-write or type checks for unproven lists.  AOT native code references it weakly
    (see design/module-api-version.md).
*/
uint64_t qore_rt_list_push_int_in_place_unchecked_v1(uint64_t list_bits, int64_t value);

//! Pushes a native int into a fresh list, returning NOTHING on allocation failure (qore#8958)
uint64_t qore_rt_list_push_int_in_place_unchecked_v2(uint64_t list_bits,
        int64_t value, ExceptionSink* xsink);

// --- Statement execution helpers ---

//! Execute a statement (foreach, on_block_exit, context, etc.)
//! Returns NaN-boxed result (NOTHING for void statements)
uint64_t qore_rt_exec_statement(int opcode, const AbstractStatement* stmt, ExceptionSink* xsink);

//! Signal thread exit via ExceptionSink
void qore_rt_thread_exit(ExceptionSink* xsink);

// --- On-block-exit handler helpers ---
// These manage deferred on_error/on_exit/on_success handlers for JIT-compiled
// functions.  Each JIT function saves the handler count at entry and executes
// (in LIFO order) any handlers registered during its execution at return time.

class StatementBlock;

//! Register an on_block_exit handler with a natively compiled LLVM function.
//! type: OBE_Unconditional=0, OBE_Success=1, OBE_Error=2
//! compiled_fn is the native function pointer; handler_func provides all_body_locals
//! for pre-instantiation/uninstantiation of handler locals.
//! Raises STACK-LIMIT-EXCEEDED if the stack left is not enough for the handler, which is registered in any case
//! (see qore_exit_block_check_stack()); xsink: nullptr if the registration does not check the stack
void qore_rt_push_compiled_handler(int type, uint64_t (*compiled_fn)(ExceptionSink*),
        const QoreIRFunction* handler_func, ExceptionSink* xsink);

//! Get current handler count (called at function entry to save base).
int64_t qore_rt_get_on_block_exit_count();

//! Execute on_block_exit handlers registered since saved_count, in LIFO order.
//! Removes executed handlers from the stack.
void qore_rt_exec_on_block_exit(int64_t saved_count, ExceptionSink* xsink);

//! Runs the handlers as qore_rt_exec_on_block_exit() does; the values that a handler run while an exception or a
//! thread_exit is pending hands over (QoreIROpcode::HandlerReturn) replace the value of the return that the unwind
//! interrupted and are kept in \a hold (#5992, #6074)
/** @param saved_count the number of handlers registered before the block
    @param xsink the exception sink of the function
    @param hold the function's hold slot
    @param replace copies of the values of the function's returns (or of the try block's returns of the try statement
    of the function that catches the exception), which the first hand-over releases, or nullptr
    @param n_replace the number of values in \a replace

    @return 1 if a value was handed over: the caller then clears the slots of the values of \a replace, which were
    released
*/
int8_t qore_rt_exec_on_block_exit_hold(int64_t saved_count, ExceptionSink* xsink, uint64_t* hold,
    uint64_t* replace, int64_t n_replace);

//! Runs the handlers of a block of a handler body as qore_rt_exec_on_block_exit() does; the values that they hand over
//! go to the function that the handler runs for (#6074)
void qore_rt_exec_on_block_exit_forward(int64_t saved_count, ExceptionSink* xsink);

//! Runs the handlers registered since saved_count in the block cleanups of a return statement past the inline cap of
//! the lowering (QoreIRScopeExitInstruction::hand_over_return, #6137)
/** The values that their returns hand over replace the value in \a hold, releasing the value before, and set
    \a handed to 1; the first releases the values of the \a n_replace slots of \a replace (the value of the return)

    @return 1 if a value was handed over in this call: the caller then clears the slots of the values of \a replace
*/
int8_t qore_rt_exec_on_block_exit_return_hold(int64_t saved_count, ExceptionSink* xsink, uint64_t* hold,
    int8_t* handed, uint64_t* replace, int64_t n_replace);

//! Returns the value in \a hold if \a handed is set, clearing both, or a reference of its own to the borrowed value
//! \a value_bits otherwise (QoreIROpcode::TakeHandedOverReturn, #6137)
uint64_t qore_rt_take_handed_over_return(uint64_t* hold, int8_t* handed, uint64_t value_bits);

//! Returns the count of the values handed over to the function that the innermost handler run of the current thread
//! hands its values to, or 0 (#6552)
int64_t qore_rt_handler_run_hand_over_count();

//! Releases the value in \a hold if \a handed is set, clearing both (QoreIROpcode::ReleaseHandedOverReturn, #6137)
void qore_rt_release_handed_over_return(uint64_t* hold, int8_t* handed, ExceptionSink* xsink);

//! Hands the value of a return statement of a handler run out of line to the function that it runs for
//! (QoreIROpcode::HandlerReturn, #6074)
/** \a value_bits is borrowed; ignored unless the handler runs while an exception or a thread_exit is pending, or in
    the block cleanups of a return past the inline cap; see QoreHandlerRunContext
*/
void qore_rt_handler_return(uint64_t value_bits, ExceptionSink* xsink);

//! Sets the parse options that the top-level code runs with from here on (QoreIROpcode::SetCodeParseOptions,
//! qore#6293)
/** The options are given as four 32-bit words, from the lowest; see set_toplevel_code_parse_options()
*/
void qore_rt_set_code_parse_options(int64_t w0, int64_t w1, int64_t w2, int64_t w3);

//! Sets the parse options that the code of a function, method or closure runs with from here on
//! (QoreIROpcode::SetCodeParseOptions)
/** The options are given as four 32-bit words, from the lowest; see set_function_parse_options()
*/
void qore_rt_set_function_parse_options(int64_t w0, int64_t w1, int64_t w2, int64_t w3);

//! Discard (without firing) on_block_exit handlers registered since saved_count,
//! truncating the thread-local handler stack back to that mark.  Used by the JIT
//! deopt path before re-executing via the AST interpreter.
void qore_rt_discard_on_block_exit(int64_t saved_count);

//! Starts the code of an exit block that native code runs as part of its function
/** Drops the exit blocks registered after the first \a keep ones of the thread, without running them, and records that
    one runs, until the entries after \a keep are dropped again, at the next exit block or at any end of the scope
*/
DLLEXPORT void qore_rt_start_inline_exit_block(int64_t keep);

struct QoreAOTContext;

//! Register an on_block_exit handler of AOT-compiled code: its body is a native function sharing the AOT context of
//! the function that registers it
/** Does not check the stack: called for a handler with OnBlockExitStatement::checksStack() \c false
*/
void qore_rt_push_compiled_handler_aot(QoreAOTContext* ctx, int type,
        uint64_t (*aot_fn)(QoreAOTContext*, ExceptionSink*));

//! Registers a handler as qore_rt_push_compiled_handler_aot() does, and raises STACK-LIMIT-EXCEEDED if the stack left
//! is not enough for it (see qore_exit_block_check_stack())
void qore_rt_register_exit_block_aot(QoreAOTContext* ctx, int type,
        uint64_t (*aot_fn)(QoreAOTContext*, ExceptionSink*), ExceptionSink* xsink);

//! Pushes the call stack frame of a call that native code makes directly to a native entry of user code
/** @param storage storage of the size and alignment given by qore_rt_native_call_frame_size() and
    qore_rt_native_call_frame_align() in the caller's native frame
    @param thread_data the current thread's data, which the caller gets once when it is entered
    (QoreNativeEntrySlots::thread_data)
    @param call_name the name of the frame: the callee's UserVariantBase::getCallName(), which lives as long as the
    native code
    @param statements the callee's statement block

    The frame's location is the caller's current location; qore_rt_pop_native_call_frame() pops the frame when the
    call returns, with or without an exception, and restores the caller's runtime location.
*/
void qore_rt_push_native_call_frame(void* storage, void* thread_data, const std::string* call_name,
        const StatementBlock* statements);

//! Pushes the call stack frame of a direct native call located at the call
/** As qore_rt_push_native_call_frame(); the frame's location is \a call_loc, the location of the call that the JIT
    code makes, which lives as long as the code, so that the caller sets no call site for the frame (see
    QoreIRToLLVM::placeCallSite())
*/
void qore_rt_push_native_call_frame_at(void* storage, void* thread_data, const std::string* call_name,
        const StatementBlock* statements, const QoreProgramLocation* call_loc);

//! Pushes the call stack frame of a call that AOT-compiled code makes directly to a native entry of user code
/** As qore_rt_push_native_call_frame(); the callee is the call target of the call's expression slot in the caller's
    context.

    @param ctx the caller's AOT context
    @param target_slot the expression slot of the call, whose call target is the callee
    @param call_loc the location of the call, which the caller's image holds, or nullptr for the caller's current
    location
*/
void qore_rt_push_native_call_frame_aot(void* storage, void* thread_data, QoreAOTContext* ctx, int32_t target_slot,
        const QoreProgramLocation* call_loc);

//! Pushes the frame of a call of user code that AOT-compiled code runs inline, as a summary of the callee's body
/** As qore_rt_push_native_call_frame_aot(); the runtime location is then the location of the callee's body, which
    the callee's image holds (UserVariantBase::getAOTBodyLocation()), until the frame is popped.
*/
void qore_rt_push_native_inline_call_frame_aot(void* storage, void* thread_data, QoreAOTContext* ctx,
        int32_t target_slot, const QoreProgramLocation* call_loc);

//! The thread's runtime location slots and data that native code gets once when a function is entered
/** Native code accesses the fields by index (QoreIRToLLVM::lowerFunction()), so the order is fixed. */
struct QoreNativeEntrySlots {
    void* thread_data;                       //!< for qore_rt_push_native_call_frame() and friends
    const QoreProgramLocation** loc_ptr;     //!< the thread's runtime location
    const AbstractStatement** stmt_ptr;      //!< the thread's runtime statement
};

//! Fills the thread's runtime location slots and data for a native function being entered
void qore_rt_get_native_entry_slots(QoreNativeEntrySlots* slots);

//! Checks a typed AOT entry and initializes its location slots using the same thread data.
/** Returns -1 on stack exhaustion, 1 to enter the debugger body, or 0 to execute native code. */
int qore_rt_enter_aot_fast_function(ExceptionSink* xsink, QoreNativeEntrySlots* slots);

//! Pushes the call stack frame of a call that AOT-compiled code makes directly to a callee it names
/** As qore_rt_push_native_call_frame_aot(), for a call without a call target, such as a call of a known call
    reference: the frame's name is \a call_name, interned on the first call of the site and cached in
    \a call_name_cache, a global of the module initialized to nullptr; \a callee_loc is the location of the
    callee's body if the code runs the callee inline (see qore_rt_push_native_inline_call_frame_aot()), or nullptr.
*/
void qore_rt_push_native_call_frame_aot_named(void* storage, void* thread_data, const char* call_name,
        std::atomic<const std::string*>* call_name_cache, const QoreProgramLocation* call_loc,
        const QoreProgramLocation* callee_loc);

//! Pushes the call stack frame of a closure call that AOT-compiled code makes directly to the closure's native entry
/** As qore_rt_push_native_call_frame(); the frame is named as an AST call of a closure names it and is located at the
    caller's runtime location.  The closure must be one that the calling code makes itself: the frame's code has the
    owner of the caller's.  Pop it with qore_rt_pop_native_call_frame().
*/
void qore_rt_push_native_closure_call_frame(void* storage);



//! Pops the call stack frame pushed by qore_rt_push_native_call_frame() in the same storage
void qore_rt_pop_native_call_frame(void* storage);

//! Switches to the object and class context of a plain function for a direct call of its fast entry from native code
/** The function then runs without an object and a class, as a call of the function does, until
    qore_rt_pop_native_function_context_v1() restores the caller's context; the storage has the size and alignment
    given by qore_rt_native_function_context_size() and qore_rt_native_function_context_align().

    @param thread_data the current thread's data, which the caller got when it was entered
    (qore_rt_get_native_entry_slots())
*/
void qore_rt_push_native_function_context_v1(void* storage, void* thread_data);

//! Switches to the context of a static method for a direct call of its fast entry from native code (qore#5697)
/** The method then runs in the context of its class (without an object), as a call of the method does, until
    qore_rt_pop_native_function_context_v1() restores the caller's context; the storage is that of
    qore_rt_push_native_function_context_v1()

    @param thread_data the current thread's data, which the caller got when it was entered
    (qore_rt_get_native_entry_slots())
    @param cls the class of the method (a const qore_class_private*)
*/
void qore_rt_push_native_static_method_context_v1(void* storage, void* thread_data, const void* cls);

//! Restores the context replaced by qore_rt_push_native_function_context_v1()
void qore_rt_pop_native_function_context_v1(void* storage);

//! Enters the declaring class and receiver of a local owning method call. A refusal leaves the caller intact.
int qore_rt_try_enter_native_method_v1(void* storage, QoreAOTContext* ctx, int32_t slot,
    const void* expected_entry, uint64_t receiver, ExceptionSink* xsink);
//! JIT: enters the object and class context of a method whose fast entry JIT code calls on a receiver of exactly the
//! class \a qc; returns 0, leaving the caller intact, for a receiver that the runtime call must take (qore#8154)
int qore_rt_try_enter_native_method_jit_v1(void* storage, uint64_t receiver, const QoreClass* qc,
    const AbstractQoreFunctionVariant* variant, ExceptionSink* xsink);
//! JIT: as qore_rt_try_enter_native_method_jit_v1() for a call of a method of the current object (m() in a method of the
//! same object) whose target cannot be overridden: the receiver is the current object, of any class (qore#8168)
int qore_rt_try_enter_native_method_self_jit_v1(void* storage, const QoreClass* qc,
    const AbstractQoreFunctionVariant* variant, ExceptionSink* xsink);
void qore_rt_leave_native_method_v1(void* storage);
//! Storage reserved by callers of the v1 method entry in their native frame.
constexpr size_t QORE_RT_NATIVE_METHOD_STATE_SIZE = 320;
constexpr size_t QORE_RT_NATIVE_METHOD_STATE_ALIGN = 16;

//! AOT slot-indexed variant of qore_rt_sync_local().
void qore_rt_sync_local_aot(QoreAOTContext* ctx, int32_t idx, uint64_t value);

//! Begin an exact parent slot cache for deferred handler IR executed by a
//! native/JIT/AOT parent.  Returns an opaque guard consumed by
//! qore_rt_end_native_ir_slot_cache().
void* qore_rt_begin_native_ir_slot_cache(int32_t count);

//! Populate one native/JIT parent slot cache entry from a raw LocalVar*.
void qore_rt_set_native_ir_slot_cache_value(void* guard, int32_t ir_slot, LocalVar* var, uint64_t value);

//! Populate one native/AOT parent slot cache entry from an AOT local slot.
void qore_rt_set_native_ir_slot_cache_value_aot(QoreAOTContext* ctx, void* guard,
        int32_t ir_slot, int32_t local_slot, uint64_t value);

//! End a native parent slot cache and publish any handler write-backs to TLS.
void qore_rt_end_native_ir_slot_cache(void* guard, ExceptionSink* xsink);

// --- Guard type helper ---

//! Check if value matches the given type; returns 1 if match, 0 otherwise
int64_t qore_rt_guard_type(uint64_t val, const QoreTypeInfo* type_info);

// --- Date construction helper ---

//! Create a DateTimeNode from epoch microseconds and relative flag; returns NaN-boxed
uint64_t qore_rt_make_date(int64_t date_microseconds, int64_t is_relative);

//! Create a DateTimeNode from complete date constant metadata; returns NaN-boxed
uint64_t qore_rt_make_date_checked(int64_t date_microseconds, int64_t is_relative, const char* zone_name,
        int64_t rel_years, int64_t rel_months, int64_t rel_days, int64_t rel_hours,
        int64_t rel_minutes, int64_t rel_seconds, int64_t rel_us, QoreAOTContext* ctx, ExceptionSink* xsink);

// --- Enum construction helper ---

//! Create a TAG_ENUM QoreValue from a QoreEnumMember pointer; returns NaN-boxed
uint64_t qore_rt_make_enum(int64_t member_ptr);

// --- Constant loading helper ---

class RuntimeConstantRefNode;

//! Load a runtime constant value; returns NaN-boxed QoreValue
uint64_t qore_rt_load_constant(const RuntimeConstantRefNode* node, ExceptionSink* xsink);

//! Load a runtime constant or direct constant value via AOT context slot
uint64_t qore_rt_load_constant_aot(QoreAOTContext* ctx, int32_t idx, ExceptionSink* xsink);

//! Load a member from the current runtime object; returns NaN-boxed QoreValue.
uint64_t qore_rt_load_self_member(const char* member_name, ExceptionSink* xsink);

//! Load the member of self that a getter whose return type requires a value returns; no value is given to the return
//! type as the getter's return statement gives it, which raises its error for a type that does not accept it, with the
//! return type identified by its type path
uint64_t qore_rt_load_self_getter_typed_aot(QoreAOTContext* ctx, const char* member_name,
        const char* return_type_path, ExceptionSink* xsink);

//! Converts the member value that the summary of a getter of self whose return type accepts no value loaded: a
//! destroyed object or a freed container is converted as the getter's return statement converts it (qore#9601)
uint64_t qore_rt_getter_return_value_aot(QoreAOTContext* ctx, const char* type_path, uint64_t value,
        ExceptionSink* xsink);

//! Native int, float and bool variants of qore_rt_load_self_getter_typed_aot()
int64_t qore_rt_load_self_getter_int_typed_aot(QoreAOTContext* ctx, const char* member_name,
        const char* return_type_path, ExceptionSink* xsink);
double qore_rt_load_self_getter_float_typed_aot(QoreAOTContext* ctx, const char* member_name,
        const char* return_type_path, ExceptionSink* xsink);
int64_t qore_rt_load_self_getter_bool_typed_aot(QoreAOTContext* ctx, const char* member_name,
        const char* return_type_path, ExceptionSink* xsink);

//! Load a member for use as a method-call base; preserves raw weak-reference results.
uint64_t qore_rt_load_self_member_for_call(const char* member_name, ExceptionSink* xsink);

//! Returns the restriction epoch that the calling code gets, as SandboxManager::getRestrictionEpoch() does (qore#7856)
/** JIT and AOT code calls it in place of the static method (see qore_ir_is_restriction_epoch_call() in
    lib/QoreIRToLLVM.cpp): a plain call with a native result, which raises nothing; 0 for restricted code
*/
int64_t qore_rt_restriction_epoch();

//! The cache of one LoadSelfMember site of JIT or AOT code: the class-side resolution of the member (qore#7856)
/** The layout is that of the zero-initialized LLVM global that QoreIRToLLVM::emitLoadSelfMember() emits for the
    site: <tt>[QORE_SELF_MEMBER_SITE_CACHE_WORDS x i64]</tt>, in the image's writable data, so it needs no slot in the
    AOT context and no change of the AOT image format.  Each entry is published with a sequence lock: \c seq is odd
    while a thread writes the entry, and a reader that sees it change ignores the entry.  An entry is identified by
    the instance serial of the object's class and of the class context (qore_class_private::getInstanceSerial()),
    which no other class ever has, so an entry never matches a class created later at the address of a destroyed
    one, nor the class of another Program that uses the same image; an empty entry has class serial 0, which no
    class has.  See qore_rt_load_self_member_cached().
*/
struct QoreSelfMemberSiteCache {
    static constexpr unsigned Entries = 4;
    struct Entry {
        //! the sequence lock of the entry: odd while it is written
        uint64_t seq;
        //! the instance serial of the object's class; 0 for an empty entry
        uint64_t class_serial;
        //! the instance serial of the class context; 0 for none
        uint64_t ctx_serial;
        //! the class context of the member's data (qore_class_private::runtimeGetMemberContext()), or nullptr
        const void* member_class_ctx;
        //! the hash of the member name in the key map of the object's data
        uint64_t key_hash;
    };
    Entry entries[Entries];
    //! the entry that a fill replaces when all are taken
    uint64_t next;
};

//! the size of a QoreSelfMemberSiteCache in 64-bit words
constexpr unsigned QORE_SELF_MEMBER_SITE_CACHE_WORDS = sizeof(QoreSelfMemberSiteCache) / sizeof(uint64_t);
static_assert(sizeof(QoreSelfMemberSiteCache) % sizeof(uint64_t) == 0, "the site cache is a whole number of words");
static_assert(alignof(QoreSelfMemberSiteCache) == alignof(uint64_t), "the site cache is aligned as an i64 array");

//! As qore_rt_load_self_member(), with the class-side resolution of the member cached in the site's cache
/** The value read and the exceptions raised are those of qore_rt_load_self_member(): a hit skips the member gate test
    (an entry is only made for a member that the object's class declares, which the gate never reads), the
    resolution of the member's class context and the hashing of its name; the access of the object's data (the
    accessor member test, the read lock, the deleted object check and the lookup) is made as before.  A miss, or a
    member that cannot be cached, takes the path of qore_rt_load_self_member().
*/
uint64_t qore_rt_load_self_member_cached(const char* member_name, QoreSelfMemberSiteCache* cache,
        ExceptionSink* xsink);

//! qore_rt_load_self_member_cached() and qore_rt_getter_return_value_aot() in one call, for the summary of a getter of
//! self whose return type accepts no value
uint64_t qore_rt_load_self_getter_cached_aot(QoreAOTContext* ctx, const char* member_name,
        QoreSelfMemberSiteCache* cache, const char* type_path, ExceptionSink* xsink);

//! A hard comparison (\c === or, with \a negate, \c !==) of the value of \a other_bits with a member of self that
//! the code reads only for it: qore_rt_load_self_member_cached() and the comparison in one call (qore#8233)
/** The member is read and raises as qore_rt_load_self_member_cached() reads it, at the place of the comparison, which
    follows the read with nothing between them (QoreIRToLLVM::findComparedMemberReads()); the value is compared under
    the object's read lock without a reference when it is identical to \a other_bits
    (qore_object_private::compareMemberBitsResolvedPrehashed()), else with \a other_bits as the left operand of
    QoreValue::isEqualHard(), as the native code of a hard comparison compares them.

    @return the boxed boolean result, or no value if an exception was raised
*/
uint64_t qore_rt_self_member_cached_hard_eq(const char* member_name, QoreSelfMemberSiteCache* cache,
        uint64_t other_bits, int32_t negate, ExceptionSink* xsink);

//! As qore_rt_load_self_member_for_call(), with the site cache of qore_rt_load_self_member_cached()
uint64_t qore_rt_load_self_member_for_call_cached(const char* member_name, QoreSelfMemberSiteCache* cache,
        ExceptionSink* xsink);

//! Load a static class variable by class path and variable name; returns NaN-boxed QoreValue
uint64_t qore_rt_load_static_var(QoreVarInfo* vi, const char* var_name, ExceptionSink* xsink);
uint64_t qore_rt_load_static_var_for_call(QoreVarInfo* vi, const char* var_name, ExceptionSink* xsink);
uint64_t qore_rt_load_static_var_throwing(QoreVarInfo* vi, const char* var_name, ExceptionSink* xsink);
uint64_t qore_rt_load_static_var_for_call_throwing(QoreVarInfo* vi, const char* var_name,
        ExceptionSink* xsink);
uint64_t qore_rt_load_static_var_by_path(const char* class_path, const char* var_name, ExceptionSink* xsink);
uint64_t qore_rt_load_static_var_by_path_for_call(const char* class_path, const char* var_name,
        ExceptionSink* xsink);
uint64_t qore_rt_load_static_var_by_path_throwing(const char* class_path, const char* var_name,
        ExceptionSink* xsink);
uint64_t qore_rt_load_static_var_by_path_for_call_throwing(const char* class_path, const char* var_name,
        ExceptionSink* xsink);
uint64_t qore_rt_load_static_var_by_path_aot(QoreAOTContext* ctx, const char* class_path,
        const char* var_name, ExceptionSink* xsink);
uint64_t qore_rt_load_static_var_by_path_for_call_aot(QoreAOTContext* ctx, const char* class_path,
        const char* var_name, ExceptionSink* xsink);
uint64_t qore_rt_load_static_var_by_path_aot_throwing(QoreAOTContext* ctx, const char* class_path,
        const char* var_name, ExceptionSink* xsink);
uint64_t qore_rt_load_static_var_by_path_for_call_aot_throwing(QoreAOTContext* ctx, const char* class_path,
        const char* var_name, ExceptionSink* xsink);

// --- Closure creation helper ---

class QoreClosureParseNode;

//! Create a closure/lambda; returns NaN-boxed QoreValue
uint64_t qore_rt_create_closure(const QoreClosureParseNode* cn, ExceptionSink* xsink);

//! Create a closure/lambda via AOT context slot
uint64_t qore_rt_create_closure_aot(QoreAOTContext* ctx, int32_t idx, ExceptionSink* xsink);

//! Call a single-use noncapturing closure without materializing a runtime closure node.
uint64_t qore_rt_call_immediate_closure(const QoreClosureParseNode* cn,
        uint64_t* args, int nargs, ExceptionSink* xsink);
uint64_t qore_rt_call_immediate_closure_consume_args(const QoreClosureParseNode* cn,
        uint64_t* args, uint64_t** arg_cleanups, int nargs, ExceptionSink* xsink);
uint64_t qore_rt_call_immediate_closure_aot(QoreAOTContext* ctx, int32_t idx,
        uint64_t* args, int nargs, ExceptionSink* xsink);
uint64_t qore_rt_call_immediate_closure_aot_consume_args(QoreAOTContext* ctx,
        int32_t idx, uint64_t* args, uint64_t** arg_cleanups, int nargs,
        ExceptionSink* xsink);

// --- Reference creation helpers ---

class ParseReferenceNode;

//! Create a call reference (function/static method); returns NaN-boxed QoreValue
uint64_t qore_rt_create_call_ref(uint64_t expr_bits, ExceptionSink* xsink);

//! Create a class-qualified method call reference from serialized AOT metadata.
/** The class is resolved in the Program the code was loaded into (\a ctx), as the parser resolves it for the same
    source; \a ctx is null for JIT code
*/
uint64_t qore_rt_create_static_method_call_ref_aot(QoreAOTContext* ctx, const char* class_path, const char* method_name,
    ExceptionSink* xsink);
uint64_t qore_rt_create_static_method_call_ref_aot_throwing(QoreAOTContext* ctx, const char* class_path, const char* method_name,
    ExceptionSink* xsink);

//! Create a resolved local method call reference from serialized AOT metadata.
uint64_t qore_rt_create_local_method_call_ref_aot(QoreAOTContext* ctx, const char* class_path, const char* method_name,
    ExceptionSink* xsink);
uint64_t qore_rt_create_local_method_call_ref_aot_throwing(QoreAOTContext* ctx, const char* class_path, const char* method_name,
    ExceptionSink* xsink);

//! Create a function call reference from serialized AOT metadata.
/** The function is resolved in the Program the code was loaded into (\a ctx), as the parser resolves it for the same
    source
*/
uint64_t qore_rt_create_function_call_ref_aot(QoreAOTContext* ctx, const char* function_name,
    ExceptionSink* xsink);
uint64_t qore_rt_create_function_call_ref_aot_throwing(QoreAOTContext* ctx, const char* function_name,
    ExceptionSink* xsink);

//! Create a method reference; returns NaN-boxed QoreValue
uint64_t qore_rt_create_method_ref(uint64_t expr_bits, ExceptionSink* xsink);

//! Create a self method reference by method name; returns NaN-boxed QoreValue
uint64_t qore_rt_create_self_method_ref_aot(const char* method_name, ExceptionSink* xsink);
uint64_t qore_rt_create_self_method_ref_aot_throwing(const char* method_name, ExceptionSink* xsink);

//! Create an object method reference from an evaluated object expression; returns NaN-boxed QoreValue
uint64_t qore_rt_create_object_method_ref_aot(uint64_t object_bits, const char* method_name,
    ExceptionSink* xsink);
uint64_t qore_rt_create_object_method_ref_aot_throwing(uint64_t object_bits, const char* method_name,
    ExceptionSink* xsink);

class ParseObjectMethodReferenceNode;
//! Create a reference to a method of the object that the object expression of the node gave, which the caller
//! evaluated; the expression is evaluated once, as in the AST interpreter; returns NaN-boxed QoreValue
uint64_t qore_rt_create_object_method_ref(const ParseObjectMethodReferenceNode* node, uint64_t object_bits,
    ExceptionSink* xsink);
uint64_t qore_rt_create_object_method_ref_throwing(const ParseObjectMethodReferenceNode* node, uint64_t object_bits,
    ExceptionSink* xsink);

//! Create a parse reference (\var); returns NaN-boxed QoreValue
uint64_t qore_rt_create_parse_ref(const ParseReferenceNode* node, ExceptionSink* xsink);
uint64_t qore_rt_create_parse_ref_resolved_hash_key(const ParseReferenceNode* node, uint64_t key_bits,
    ExceptionSink* xsink);

//! Create a parse reference via AOT context slot
uint64_t qore_rt_create_parse_ref_aot(QoreAOTContext* ctx, int32_t idx, ExceptionSink* xsink);
uint64_t qore_rt_create_parse_ref_aot_resolved_hash_key(QoreAOTContext* ctx, int32_t idx, uint64_t key_bits,
    ExceptionSink* xsink);

//! Create a local-variable parse reference via an AOT local slot.
uint64_t qore_rt_create_local_ref_aot(QoreAOTContext* ctx, int32_t local_slot, ExceptionSink* xsink);

//! Create a self-member hash parse reference via AOT metadata.
uint64_t qore_rt_create_member_hash_ref_aot(const char* member_name, uint64_t key_bits,
    const char* ref_type_path, ExceptionSink* xsink);

// --- Typed container construction helpers ---

class NewHashDeclNode;
class NewComplexHashNode;
class NewComplexListNode;
class NewComplexBufferNode;

//! Create a new hashdecl instance; returns NaN-boxed QoreValue
uint64_t qore_rt_new_hash_decl(const NewHashDeclNode* node, ExceptionSink* xsink);

//! Create a new hashdecl instance via AOT context slot
uint64_t qore_rt_new_hash_decl_aot(QoreAOTContext* ctx, int32_t idx, ExceptionSink* xsink);

//! Create a new typed hash; returns NaN-boxed QoreValue
uint64_t qore_rt_new_complex_hash(const NewComplexHashNode* node, ExceptionSink* xsink);

//! Create a new typed hash via AOT context slot
uint64_t qore_rt_new_complex_hash_aot(QoreAOTContext* ctx, int32_t idx, ExceptionSink* xsink);

//! Create a new typed list; returns NaN-boxed QoreValue
uint64_t qore_rt_new_complex_list(const NewComplexListNode* node, ExceptionSink* xsink);

//! Create a new typed list via AOT context slot
uint64_t qore_rt_new_complex_list_aot(QoreAOTContext* ctx, int32_t idx, ExceptionSink* xsink);

//! Create a new typed buffer; returns NaN-boxed QoreValue
uint64_t qore_rt_new_complex_buffer(const NewComplexBufferNode* node, ExceptionSink* xsink);

//! Create a new typed buffer via AOT context slot
uint64_t qore_rt_new_complex_buffer_aot(QoreAOTContext* ctx, int32_t idx, ExceptionSink* xsink);

//! Create a new typed hash from an already-evaluated hash initializer
static constexpr int32_t QORE_RT_HASHDECL_RUNTIME_CHECK = 1;
static constexpr int32_t QORE_RT_HASHDECL_REUSE_TEMPORARY = 2;
static constexpr int32_t QORE_RT_HASHDECL_VALUES_PRECHECKED = 4;
static constexpr int32_t QORE_RT_HASHDECL_LAYOUT_PRECHECKED = 8;

uint64_t qore_rt_new_hash_decl_from_hash(const TypedHashDecl* hd, uint64_t hash_bits, int32_t runtime_check,
        ExceptionSink* xsink);
uint64_t qore_rt_new_hash_decl_from_hash_by_path_cached(QoreAOTContext* ctx, const char* hd_path,
    uint64_t hash_bits, int32_t runtime_check, ExceptionSink* xsink);
#ifdef DEBUG
//! Returns the number of the lookups of the current thread that its AOT path front caches did not answer (debug
//! builds only; for tests, qore#8150)
DLLEXPORT uint64_t qore_rt_dbg_front_cache_misses();
#endif

//! Create a typed hash from a compile-time-proven concrete AOT hashdecl path.
uint64_t qore_rt_new_hash_decl_from_hash_by_concrete_path_cached(QoreAOTContext* ctx, const char* hd_path,
    uint64_t hash_bits, int32_t runtime_check, ExceptionSink* xsink);
uint64_t qore_rt_new_complex_hash_from_hash(const QoreTypeInfo* typeInfo, uint64_t hash_bits, ExceptionSink* xsink);
//! Construct a typed hash when IR proof shows every initializer value already satisfies the target type.
uint64_t qore_rt_new_complex_hash_from_hash_prechecked(const QoreTypeInfo* typeInfo,
    uint64_t hash_bits, ExceptionSink* xsink);
uint64_t qore_rt_new_complex_hash_from_hash_by_type_path(const char* type_path, uint64_t hash_bits,
    ExceptionSink* xsink);
uint64_t qore_rt_new_complex_hash_from_hash_by_type_path_cached(QoreAOTContext* ctx,
    const char* type_path, uint64_t hash_bits, ExceptionSink* xsink);
uint64_t qore_rt_new_complex_hash_from_hash_by_type_path_cached_prechecked(QoreAOTContext* ctx,
    const char* type_path, uint64_t hash_bits, ExceptionSink* xsink);

//! Create a new typed list from an already-evaluated constructor value
uint64_t qore_rt_new_complex_list_from_value(const QoreTypeInfo* typeInfo, uint64_t value_bits, ExceptionSink* xsink);
//! the flags of qore_rt_new_complex_from_value_consume(): a typed hash (else a list)
#define QORE_RT_COMPLEX_INIT_HASH        (1 << 0)
//! the flags of qore_rt_new_complex_from_value_consume(): the hash initializer's values have the value type
#define QORE_RT_COMPLEX_INIT_PRECHECKED  (1 << 1)
uint64_t qore_rt_new_complex_from_value_consume(const QoreTypeInfo* typeInfo, uint64_t value_bits, uint64_t* cleanup,
    int32_t flags, ExceptionSink* xsink);
uint64_t qore_rt_new_complex_from_value_consume_by_type_path_cached(QoreAOTContext* ctx, const char* type_path,
    uint64_t value_bits, uint64_t* cleanup, int32_t flags, ExceptionSink* xsink);
uint64_t qore_rt_new_complex_list_from_value_by_type_path(const char* type_path, uint64_t value_bits,
    ExceptionSink* xsink);

//! Create a new typed buffer from an already-evaluated constructor value
uint64_t qore_rt_new_complex_buffer_from_value(const QoreTypeInfo* typeInfo, uint64_t value_bits,
    ExceptionSink* xsink);
uint64_t qore_rt_new_complex_buffer_from_value_by_type_path(const char* type_path, uint64_t value_bits,
    ExceptionSink* xsink);
uint64_t qore_rt_new_complex_buffer_from_value_kind(const QoreTypeInfo* typeInfo, uint64_t value_bits,
    int32_t init_kind, ExceptionSink* xsink);
uint64_t qore_rt_new_complex_buffer_from_value_kind_by_type_path(const char* type_path, uint64_t value_bits,
    int32_t init_kind, ExceptionSink* xsink);

class VarRefNewObjectNode;

//! Construct value for VarRefNewObjectNode (non-object types: hashdecl/complex hash/list)
uint64_t qore_rt_vrn_construct(const VarRefNewObjectNode* vrn, ExceptionSink* xsink);

// --- Hash building helper ---

//! Set a key-value pair in a hash (for hash map loops)
void qore_rt_hash_set_key_value(uint64_t hash_bits, uint64_t key_bits, uint64_t value_bits,
    ExceptionSink* xsink);
//! Reserves storage in a newly constructed hash for a nonnegative capacity hint.
void qore_rt_hash_reserve(uint64_t hash_bits, int64_t capacity);

//! Reserves capacity in a new hash, raising an exception on failure (qore#8958)
void qore_rt_hash_reserve_v2(uint64_t hash_bits, int64_t capacity, ExceptionSink* xsink);

// --- Reverse iterator creation helper ---

//! Create a reverse iterator from a list/iterable (for foldr); returns opaque iterator pointer
void* qore_rt_iterator_create_reverse(uint64_t iterable_bits, ExceptionSink* xsink);

//! The type state of a streaming source, before its iterator can be exhausted (qore#10175)
int64_t qore_rt_iterator_element_type(void* iterator);

//! Create an iterator with `iterate` source semantics; returns opaque iterator pointer
void* qore_rt_iterator_create_iterate(uint64_t iterable_bits, ExceptionSink* xsink);
void* qore_rt_iterator_create_iterate_throwing(uint64_t iterable_bits, ExceptionSink* xsink);

//! Create the iterator of a foreach statement over keys, a slice or a list of indices, or of map or select
/** See QoreIROpcode::IteratorCreateSource.

    @param kind the QoreIRIteratorSourceKind
    @param flags the QoreIRListSelectorFlag flags of a list of indices, or the QoreIRIteratorValueFlag flags of a
    value
    @return the opaque iterator pointer, or nullptr if there is nothing to iterate or an exception was raised
*/
void* qore_rt_iterator_create_source(uint64_t operand_bits, int64_t kind, int64_t flags, uint64_t first_bits,
    uint64_t second_bits, ExceptionSink* xsink);
void* qore_rt_iterator_create_source_throwing(uint64_t operand_bits, int64_t kind, int64_t flags,
    uint64_t first_bits, uint64_t second_bits, ExceptionSink* xsink);

//! Evaluate `iterate <source>` as an AbstractIterator object.
uint64_t qore_rt_iterate_value(uint64_t source_bits, ExceptionSink* xsink);
uint64_t qore_rt_iterate_value_throwing(uint64_t source_bits, ExceptionSink* xsink);

// --- Iterator cleanup helper ---

//! Clean up an active iterator on non-normal function exit (return/throw inside foreach body)
void qore_rt_iterator_cleanup(void* iter_ptr);

// --- Reference foreach helpers ---

//! Initialize reference foreach state from a ParseReferenceNode expression.
//! Returns an opaque state pointer (as uint64_t), or 0 on error.
uint64_t qore_rt_ref_foreach_init(uint64_t parse_ref_bits, ExceptionSink* xsink);

//! Get the iteration count for a reference foreach state.
int64_t qore_rt_ref_foreach_size(uint64_t state_ptr);

//! Get the element at the given index from the reference foreach state.
uint64_t qore_rt_ref_foreach_get_entry(uint64_t state_ptr, int64_t index, ExceptionSink* xsink);

//! Record the modified loop variable value after body execution.
void qore_rt_ref_foreach_record(uint64_t state_ptr, uint64_t value_bits, ExceptionSink* xsink);

//! Finalize: optionally fill remaining elements (on break), write back to reference, and clean up.
void qore_rt_ref_foreach_finalize(uint64_t state_ptr, int64_t fill_remaining, ExceptionSink* xsink);

//! Clean up reference foreach state without write-back (exception/early-exit paths).
void qore_rt_ref_foreach_cleanup(uint64_t state_ptr, ExceptionSink* xsink);

// --- Native `context` statement helpers ---

//! Create a Context frame from the data expression + optional where/sort filters.
//! Pushes onto the thread-local context stack.  Returns Context* as uint64_t,
//! or 0 on failure (xsink is set; no destroy needed).
uint64_t qore_rt_context_init(const char* name, uint64_t exp_bits, uint64_t where_bits,
    uint64_t sort_bits, int sort_type, ExceptionSink* xsink);

//! Throwing wrapper (invoke-based EH path).  Calls qore_rt_context_init and
//! throws QoreJITException on xsink-set failure so the LLVM invoke landingpad
//! fires.
uint64_t qore_rt_context_init_throwing(const char* name, uint64_t exp_bits, uint64_t where_bits,
    uint64_t sort_bits, int sort_type, ExceptionSink* xsink);

//! Evaluate `%field` / `context:field` against the thread-local context stack.
uint64_t qore_rt_context_ref_at(const char* key, int32_t stack_offset, ExceptionSink* xsink);

//! Throwing wrapper for context references.
uint64_t qore_rt_context_ref_at_throwing(const char* key, int32_t stack_offset,
    ExceptionSink* xsink);

//! Evaluate `%%` and return a new hash for the current context row.
uint64_t qore_rt_context_row(ExceptionSink* xsink);

//! Throwing wrapper for context row references.
uint64_t qore_rt_context_row_throwing(ExceptionSink* xsink);

//! Get the iteration count (max_pos) from a Context state handle.  Nothrow.
int64_t qore_rt_context_max_pos(uint64_t state_ptr);

//! Set the current row position on a Context state handle.  Nothrow.
void qore_rt_context_set_pos(uint64_t state_ptr, int64_t index);

//! Pop + free a Context frame.  Safe on null / already-destroyed.  Nothrow
//! (pending xsink on entry is preserved; the hash deref may enqueue a further
//! exception but won't overwrite a pre-existing one).
void qore_rt_context_destroy(uint64_t state_ptr, ExceptionSink* xsink);

// --- Specialized access helpers (Phase 5b optimizations) ---

//! Look up a key in a hash value; returns NaN-boxed result (with ref).
//! Falls back to NOTHING if value is not a hash or key doesn't exist.
uint64_t qore_rt_hash_key_access(uint64_t hash_val, const char* key, ExceptionSink* xsink);

//! Look up a key for use as a method-call base; preserves raw weak-reference results.
uint64_t qore_rt_hash_key_access_for_call(uint64_t hash_val, const char* key, ExceptionSink* xsink);

//! Constant-key hash lookup using hashes calculated by IR/AOT lowering.
uint64_t qore_rt_hash_key_access_prehashed(uint64_t hash_val, const char* key,
        uint64_t hash64, uint32_t hash32, ExceptionSink* xsink);
uint64_t qore_rt_hash_key_access_for_call_prehashed(uint64_t hash_val, const char* key,
        uint64_t hash64, uint32_t hash32, ExceptionSink* xsink);

//! Constant-key access when the operand is proven to be an assigned hash.
uint64_t qore_rt_hash_key_access_hash(uint64_t hash_val, const char* key, ExceptionSink* xsink);
uint64_t qore_rt_hash_key_access_hash_prehashed(uint64_t hash_val, const char* key,
        uint64_t hash64, uint32_t hash32, ExceptionSink* xsink);

//! Constant-key access on an explicit hash type that may still be NOTHING.
/** This form and the one for a proven hash above test the kind of the value: NOTHING gives NOTHING, and a value that is
    not a hash is read as by qore_rt_hash_key_access(): a member of an object or of the value of a reference, NOTHING for
    a value without members.
*/
uint64_t qore_rt_hash_key_access_hash_guarded(uint64_t hash_val, const char* key, ExceptionSink* xsink);
uint64_t qore_rt_hash_key_access_hash_guarded_prehashed(uint64_t hash_val, const char* key,
        uint64_t hash64, uint32_t hash32, ExceptionSink* xsink);

//! Access a direct hashdecl member by its declared ordinal. Both forms accept NOTHING, read a value that is not a
//! hash as qore_rt_hash_key_access() does, and fall back to key lookup if the layout changed.
uint64_t qore_rt_hashdecl_member_access_slot(uint64_t hash_val, const char* key,
        int32_t slot, ExceptionSink* xsink);
uint64_t qore_rt_hashdecl_member_access_slot_guarded(uint64_t hash_val,
        const char* key, int32_t slot, ExceptionSink* xsink);

//! As qore_rt_hashdecl_member_access_slot(), for a value that the code only compares: no reference (qore#8233)
/** The value is borrowed from the hash, which the code holds until the comparison (a local that nothing between the
    read and the comparison can write: see QoreIRToLLVM::findComparedMemberReads()); the member's declared type admits
    no list or hash, so the value is never a weak reference to one, and a weak reference to an object reads as its
    object, which the weak reference keeps allocated.  The member found by its slot is identified by its key's length
    and bytes (\a key_len); a hash whose layout changed (a key removed and added again) is read by key.  Both
    forms accept any value, and give no value for one that is not a hash, also for an object, whose member would need a
    reference.  A value of a hash that a weak reference designates, which another thread can change meanwhile, is kept
    with a reference in \a holder, a slot of the frame for this read, whose old value is released; \a held is then
    set, as by qore_rt_list_get_value_noref_held() (qore#9670).
*/
uint64_t qore_rt_hashdecl_member_peek_slot(uint64_t hash_val, const char* key, uint32_t key_len, int32_t slot,
        uint64_t* holder, uint8_t* held, ExceptionSink* xsink);
uint64_t qore_rt_hashdecl_member_peek_slot_guarded(uint64_t hash_val, const char* key, uint32_t key_len,
        int32_t slot, uint64_t* holder, uint8_t* held, ExceptionSink* xsink);

//! Test the truth value of a constant hash key without materializing an owned
//! lookup result. All variants give false for NOTHING, and test the member that qore_rt_hash_key_access() gives for
//! another value that is not a hash.
int64_t qore_rt_hash_key_truthy(uint64_t hash_val, const char* key, ExceptionSink* xsink);
int64_t qore_rt_hash_key_truthy_prehashed(uint64_t hash_val, const char* key,
        uint64_t hash64, uint32_t hash32, ExceptionSink* xsink);
int64_t qore_rt_hash_key_truthy_guarded(uint64_t hash_val, const char* key,
        ExceptionSink* xsink);
int64_t qore_rt_hash_key_truthy_guarded_prehashed(uint64_t hash_val, const char* key,
        uint64_t hash64, uint32_t hash32, ExceptionSink* xsink);

//! Look up a key known to have an int value; returns NOTHING if unavailable.
uint64_t qore_rt_hash_key_access_int(uint64_t hash_val, const char* key);
uint64_t qore_rt_hash_key_access_int_prehashed(uint64_t hash_val, const char* key,
        uint64_t hash64, uint32_t hash32);
int64_t qore_rt_hash_key_int_compare_prehashed(uint64_t hash_val,
        const char* key, uint64_t hash64, uint32_t hash32, int64_t expected,
        int32_t not_equal);

//! Compare an optional typed list projection without materializing a QoreValue.
int64_t qore_rt_list_index_int_compare(uint64_t list_val, int64_t index,
        int64_t expected, int32_t not_equal);

//! Resolve several known integer keys from one hash evaluation. Returns 1 only
//! when every key exists and writes native integer values to `results`.
int64_t qore_rt_hash_keys_int_prehashed(uint64_t hash_val,
        const char* const* keys, const uint64_t* hashes64,
        const uint32_t* hashes32, int64_t* results, uint32_t count);

//! Resolve several known float keys from one hash evaluation. Returns 1 only
//! when every key exists and writes native float values to `results`.
int64_t qore_rt_hash_keys_float_prehashed(uint64_t hash_val,
        const char* const* keys, const uint64_t* hashes64,
        const uint32_t* hashes32, double* results, uint32_t count);

//! Resolve and measure known string keys from one hash evaluation. `modes`
//! contains 0 for byte size and 1 for character length.
int64_t qore_rt_hash_keys_string_measure_prehashed(uint64_t hash_val,
        const char* const* keys, const uint64_t* hashes64,
        const uint32_t* hashes32, const uint8_t* modes,
        int64_t* results, uint32_t count);

//! Resolve known string keys from one hash evaluation and return owned values.
int64_t qore_rt_hash_keys_string_prehashed(uint64_t hash_val,
        const char* const* keys, const uint64_t* hashes64,
        const uint32_t* hashes32, uint64_t* results, uint32_t count);

//! Resolve known string keys from one hash evaluation and return borrowed values.
int64_t qore_rt_hash_keys_string_borrowed_prehashed(uint64_t hash_val,
        const char* const* keys, const uint64_t* hashes64,
        const uint32_t* hashes32, uint64_t* results, uint32_t count);

//! Select list hash elements whose constant-key value converts to an integer > 0.
uint64_t qore_rt_select_hash_key_positive_int(uint64_t list_val, const char* key,
        ExceptionSink* xsink);
uint64_t qore_rt_select_hash_key_positive_int_prehashed(uint64_t list_val,
        const char* key, uint64_t hash64, uint32_t hash32, ExceptionSink* xsink);

//! Returns 1 if a functional operator (map, select) iterates the value
/** This is a list or an AbstractIterator object, or a weak reference to one; any other value, including a buffer and an
    object of another class, is a single value, as with the AST interpreter
*/
int64_t qore_rt_is_collection_type(uint64_t val);

//! Returns 1 if map and select iterate a slice that is their source and give a list
/** As qore_rt_is_collection_type(), but also for a buffer
*/
int64_t qore_rt_is_collection_slice(uint64_t val);

//! Map a hash member while retaining the common runtime element type.
/** @param list_val borrowed NaN-boxed input list
    @param key hash member name
    @param xsink receives invalid-member or cancellation errors
    @return an owned NaN-boxed result list, or NOTHING for non-list input or errors
*/
uint64_t qore_rt_map_hash_key_value(uint64_t list_val, const char* key, ExceptionSink* xsink);

//! Map a hash member as qore_rt_map_hash_key_value() does, with values of a declared type
/** @param list_val borrowed NaN-boxed input list
    @param key hash member name
    @param typed_val borrowed NaN-boxed list with the declared element type of the result; it is only read: each value
    is checked, and converted, as a value of this list, as the AST interpreter's map does, and the result has the type
    of this list if its values have no common type or if there are none
    @param xsink receives invalid-member, type or cancellation errors
    @return an owned NaN-boxed result list, or NOTHING for non-list input or errors
*/
uint64_t qore_rt_map_hash_key_value_checked(uint64_t list_val, const char* key, uint64_t typed_val,
        ExceptionSink* xsink);

//! Map a member of hashes whose declared value type is exactly int, with the check of the limits of sandboxed code every
//! 100 elements
/** @param list_val borrowed NaN-boxed input list; no element can be a hash with a hashdecl
    @param key hash member name
    @param xsink receives the errors of the check and of a destructor that the read through a weak reference runs
    @return an owned NaN-boxed result list, with NOTHING for each key without a value and the common type of its values,
    or \c list<*int> if there are none; NOTHING for non-list input or errors
*/
uint64_t qore_rt_map_hash_key_int_checked(uint64_t list_val, const char* key, ExceptionSink* xsink);

//! Map a hash member with an int value plus \a offset or times \a scale over a typed hash list, with the check of the
//! limits of sandboxed code every 100 elements
uint64_t qore_rt_map_hash_key_offset_int_checked(uint64_t list_val, const char* key, int64_t offset,
        ExceptionSink* xsink);
uint64_t qore_rt_map_hash_key_scale_int_checked(uint64_t list_val, const char* key, int64_t scale,
        ExceptionSink* xsink);

//! Map `hash-key + integer` over a typed hash list while preserving dynamic addition semantics.
uint64_t qore_rt_map_hash_key_offset_any(uint64_t list_val, const char* key,
        int64_t offset, ExceptionSink* xsink);
uint64_t qore_rt_map_hash_key_offset_any_prehashed(uint64_t list_val, const char* key,
        uint64_t hash64, uint32_t hash32, int64_t offset, ExceptionSink* xsink);

//! Build a hash from two constant keys projected from each input hash.
//! map {$1.k1: $1.k2}, l as the AST interpreter evaluates it; see QoreIROpcode::HashMapTwoKeys
uint64_t qore_rt_hash_map_two_keys(uint64_t list_val, const char* key1, const char* key2, ExceptionSink* xsink);

uint64_t qore_rt_hash_map_two_keys_prehashed(uint64_t list_val, const char* key1,
        uint64_t key1_hash64, uint32_t key1_hash32, const char* key2,
        uint64_t key2_hash64, uint32_t key2_hash32, ExceptionSink* xsink);

//! Index into a list value; returns NaN-boxed result (with ref).
//! Returns NOTHING if value is not a list or index is out of bounds.
uint64_t qore_rt_list_index_access(uint64_t list_val, int64_t index, ExceptionSink* xsink);
uint64_t qore_rt_list_index_access_compat(uint64_t list_val, int64_t index, int32_t string_index_char,
        ExceptionSink* xsink);

//! Extract the value assigned to one LHS entry in a list assignment.
uint64_t qore_rt_list_assignment_value(uint64_t value, int64_t index, ExceptionSink* xsink);
uint64_t qore_rt_list_assignment_value_throwing(uint64_t value, int64_t index, ExceptionSink* xsink);

//! Concatenate two string values; returns NaN-boxed new string (with ref).
//! Falls back to qore_rt_add_any if either operand is not a string.
uint64_t qore_rt_string_concat(uint64_t left, uint64_t right, ExceptionSink* xsink);

//! Fold an exact list<string> with a constant separator; returns a referenced string or NOTHING.
uint64_t qore_rt_foldl_string_join_checked(uint64_t list_val, uint64_t separator_val,
        ExceptionSink* xsink);

//! Reverse-fold an exact list<string> with a constant separator.
uint64_t qore_rt_foldr_string_join_checked(uint64_t list_val, uint64_t separator_val,
        ExceptionSink* xsink);

//! Join an assigned exact list<string> using the separator's encoding.
uint64_t qore_rt_list_string_join_checked(uint64_t separator, uint64_t list,
        ExceptionSink* xsink);

//! Join the result of a typed identity map, rejecting unassigned list entries.
uint64_t qore_rt_list_string_join_identity_map_checked(uint64_t separator, uint64_t list,
        ExceptionSink* xsink);

//! qore_rt_list_string_join_checked() and qore_rt_list_string_join_identity_map_checked() for a call of join(): an
//! exception has the frame of join() (qore#7731)
uint64_t qore_fast_join_list(uint64_t separator, uint64_t list, ExceptionSink* xsink);
uint64_t qore_fast_join_list_identity_map(uint64_t separator, uint64_t list, ExceptionSink* xsink);

//! Start and extend an accumulator owned exclusively by fused string-join IR.
uint64_t qore_rt_string_join_start(uint64_t first, uint64_t separator, uint64_t value,
        ExceptionSink* xsink);
uint64_t qore_rt_string_join_append(uint64_t accumulator, uint64_t separator, uint64_t value,
        ExceptionSink* xsink);

//! Start, extend and finish the join of a fused <list>::join() of a map (see the definition).
uint64_t qore_rt_string_method_join_start(uint64_t first, uint64_t separator, uint64_t value,
        ExceptionSink* xsink);

//! Format an exact list<int> with fixed %d metadata and join it in one pass.
uint64_t qore_rt_list_int_sprintf_join(uint64_t separator, uint64_t list, uint64_t literal,
        int64_t metadata, ExceptionSink* xsink);

//! Format one boxed integer according to compiler-validated fixed %d metadata.
uint64_t qore_rt_sprintf_int_fixed(uint64_t literal, uint64_t value, int64_t metadata);

//! Formats an integer, returning NOTHING with an exception on allocation failure (qore#8958)
uint64_t qore_rt_sprintf_int_fixed_v2(uint64_t literal, uint64_t value, int64_t metadata, ExceptionSink* xsink);

//! Append a string value in place when the left string has one owner, or copy it otherwise.
uint64_t qore_rt_string_append_cow(uint64_t left, uint64_t right, ExceptionSink* xsink);

//! Append through an owned local slot after checking for runtime aliases.
uint64_t qore_rt_string_append_local_cow(uint64_t* owner, uint64_t* cache,
        uint64_t right, ExceptionSink* xsink);

//! Append to a compiler-proven uniquely owned string and return the borrowed left value.
uint64_t qore_rt_string_append_in_place(uint64_t left, uint64_t right, ExceptionSink* xsink);

// --- Optimized list iteration helpers (higher-order optimization) ---

//! Get list size; returns 0 if value is not a list.
int64_t qore_rt_list_size(uint64_t list_val);

//! Get int element at index; returns 0 if not a list or index out of bounds.
int64_t qore_rt_list_get_int(uint64_t list_val, int64_t index);

//! Get float element at index; returns 0.0 if not a list or index out of bounds.
double qore_rt_list_get_float(uint64_t list_val, int64_t index);

//! Get an int element when the compiler has proven list type and index bounds.
int64_t qore_rt_list_get_int_unchecked(uint64_t list_val, int64_t index);

//! Get a float element when the compiler has proven list type and index bounds.
double qore_rt_list_get_float_unchecked(uint64_t list_val, int64_t index);

//! Get the immutable entry array when the compiler has proven list type and loop stability.
const uint64_t* qore_rt_list_get_data_unchecked(uint64_t list_val);

//! Returns the list that a loop reads through the address of its values: \a list_val, or, for a list that a weak
//! reference designates, which another thread can change in place, a copy of it, made with the lock of the changes
//! through weak references held and kept in \a slot (which releases the copy of an earlier run of the loop); raises
//! MEMORY-ALLOCATION-ERROR and returns NOTHING (a list of size 0, so that the loop reads no entry) if the copy cannot
//! be allocated
uint64_t qore_rt_list_loop_source(uint64_t list_val, uint64_t* slot, ExceptionSink* xsink);

//! Raise the type error of the assignment to the variable of a typed foreach loop if the element has another type.
/** @param value_kind the type of the loop: 0 int, 1 float, 2 bool, 3 string
*/
void qore_rt_check_typed_foreach_element(int32_t value_kind, uint64_t value, ExceptionSink* xsink);

//! Get the mutable entry array for a fresh fixed-size list owned by generated code.
uint64_t* qore_rt_list_get_mutable_data_unchecked(uint64_t list_val);

//! Finalize the logical length of a fresh list after direct scalar stores.
void qore_rt_list_set_length_unchecked(uint64_t list_val, int64_t length);

//! Set a key of the result hash of a hash map operator and fold the type of the value into the common value type
/** Sets the key as qore_rt_hash_set_key_value() sets it; the state is 0 before the first value; \a index is the
    index of the source element; returns the new state.  See QoreIROpcode::HashSetKeyValueFold.
*/
int64_t qore_rt_hash_set_key_value_fold(uint64_t hash_bits, uint64_t key_bits, uint64_t value_bits, int64_t state,
        int64_t index, ExceptionSink* xsink);

//! Throwing form of qore_rt_hash_set_key_value_fold() for native code that unwinds with QoreJITException
int64_t qore_rt_hash_set_key_value_fold_throwing(uint64_t hash_bits, uint64_t key_bits, uint64_t value_bits,
        int64_t state, int64_t index, ExceptionSink* xsink);

//! Set the type of the result list of a map or map/select operator from the common value type state.
/** When the values had a common type, the list gets list<common type>; otherwise it gets the type of a list
    created with \a element_type (QoreListNode::QoreListNode(const QoreTypeInfo*)); the values of a list that was not
    built with this type are checked and converted first, which can raise an exception.  See
    QoreIROpcode::ListSetCommonType.
*/
void qore_rt_list_set_common_type(uint64_t list_val, int64_t state, const QoreTypeInfo* element_type,
        ExceptionSink* xsink);

//! AOT form of qore_rt_list_set_common_type(); \a has_element_type = 0 for no element type
void qore_rt_list_set_common_type_by_type_path(uint64_t list_val, int64_t state, const char* element_type_path,
        int32_t has_element_type, ExceptionSink* xsink);

//! Set the type of the result hash of a hash map operator from the common value type state.
void qore_rt_hash_set_common_type(uint64_t hash_val, int64_t state);

//! Set the type of a result list from its values; see QoreIROpcode::ListSetScannedType.
/** The values are checked and converted as by qore_rt_list_set_common_type() */
void qore_rt_list_set_scanned_type(uint64_t list_val, const QoreTypeInfo* element_type, ExceptionSink* xsink);

//! AOT form of qore_rt_list_set_scanned_type(); \a has_element_type = 0 for no element type
void qore_rt_list_set_scanned_type_by_type_path(uint64_t list_val, const char* element_type_path,
        int32_t has_element_type, ExceptionSink* xsink);

//! Append a value to the result list of a map or map/select operator as QoreListNode::push() appends it, and fold
//! its type into the common value type state
/** The value is converted to the element type of the list, which can raise an exception; \a value_val is not
    consumed; the state is 0 before the first value; returns the new state.  See QoreIROpcode::ListAppendElement.
*/
int64_t qore_rt_list_append_element(uint64_t list_val, uint64_t value_val, int64_t state, ExceptionSink* xsink);

//! Checks for cancellation when \a count is a positive multiple of 100, with the label of the QoreIRCancelPoint
//! \a point; with a positive drop \a limit, the count is the number skipped below the limit and the number after
//! the skipped ones otherwise; returns 1 if an exception was raised.  See QoreIROpcode::CheckCancelEvery.
int64_t qore_rt_check_cancel_every(int64_t count, int64_t point, int64_t limit, ExceptionSink* xsink);

//! The two words that the inline cancellation poll of native code reads where a loop statement starts an iteration
/** While both are 0, no cancellation, sandbox limit or program interrupt is pending for the thread, and
    qore_check_cancel() would return false; any other value makes the poll call qore_rt_check_cancel_poll(), which
    makes the check.  Native code reads both with 32-bit atomic loads (see "Inline polls of native code" in
    design/cooperative-cancellation.md); the addresses stay valid for the rest of the native invocation that got them
    on the thread that got them.
*/
struct QoreCancelPollWords {
    //! the cancellation request bits of the thread (ThreadEntry::cancel_requested), or a word that is never 0
    const std::atomic<unsigned>* thread_bits;
    //! the number of sandbox managers with an interrupt requested (qore_sandbox_interrupt_count)
    const std::atomic<int>* interrupt_count;
};

//! The cancellation check of a loop statement's iteration in native code, when its inline poll found a word set
/** Checks as qore_check_cancel() does, with \a operation as the label, and stores the words that the poll of the
    calling native invocation reads from now on in \a words (see QoreCancelPollWords); an exception is raised in
    \a xsink.
*/
void qore_rt_check_cancel_poll(ExceptionSink* xsink, const char* operation, QoreCancelPollWords* words);

//! Checks the limits of sandboxed code between the elements of an operator (qore_check_element_limits())
/** The check is made if \a count, the number of elements taken, is a positive multiple of 100

    @return the number of elements until the next multiple of 100, from 1 to 100; \a count can be negative
*/
int64_t qore_rt_check_element_limits(ExceptionSink* xsink, const char* operation, int64_t count);

//! Raises RANGE-ERROR if \a bound_val, the QoreIRRangeBound \a which of a range operator, is NOTHING; returns 1 if
//! an exception was raised.  See QoreIROpcode::CheckRangeBound.
int64_t qore_rt_check_range_bound(uint64_t bound_val, int64_t which, ExceptionSink* xsink);

//! Applies the \a count selector values \a selector_vals of a step of a list of selectors with ranges to the
//! sequence \a seq_val: with QoreIRListSelectorFlag::Begin it makes the result for the sequence and adds what they
//! select to it, otherwise it adds what they select to \a result_val, which it changes in place; see
//! QoreIROpcode::ListSelectorStep.  Returns the result of a Begin step, which the caller owns, and 0 otherwise.
uint64_t qore_rt_list_selector_step(uint64_t result_val, uint64_t seq_val, int64_t flags,
        const uint64_t* selector_vals, int32_t count, ExceptionSink* xsink);

//! Creates the iterator of a list of selectors with ranges for the sequence \a seq_bits; see
//! QoreIROpcode::IteratorCreateSelectors
void* qore_rt_iterator_create_selectors(uint64_t seq_bits, int64_t flags, int64_t count, ExceptionSink* xsink);

//! Returns the index of the selector that the iterator of a list of selectors needs next, or -1; see
//! QoreIROpcode::SelectorIteratorPending
int64_t qore_rt_selector_iterator_pending(void* iter_ptr);

//! Gives the next value of the iterator of a list of selectors in \a out_value; returns 1 if it has none now, without
//! deleting the iterator; see QoreIROpcode::IteratorNextSelectors
int64_t qore_rt_selector_iterator_next(void* iter_ptr, uint64_t* out_value, ExceptionSink* xsink);

//! Gives the iterator of a list of selectors the value of its next selector; returns 1 if an exception was raised.
//! See QoreIROpcode::SelectorIteratorFeed.
int64_t qore_rt_selector_iterator_feed(void* iter_ptr, int64_t flags, uint64_t first_bits, uint64_t second_bits,
        ExceptionSink* xsink);

//! The cursor of the selector-segment loop of native code (QoreIRListSelectorFlag::Segment; qore#5711)
enum QoreRtSelectorSegmentCursor : int {
    //! the next index
    QORE_RT_SEGMENT_INDEX = 0,
    //! the number of indices left of the current selector
    QORE_RT_SEGMENT_COUNT = 1,
    //! the step from one index to the next: 1 or -1
    QORE_RT_SEGMENT_STEP = 2,
    //! the size of the list
    QORE_RT_SEGMENT_SIZE = 3,
    //! the values of the list (const uint64_t*)
    QORE_RT_SEGMENT_DATA = 4,
    //! the number of elements of the cursor
    QORE_RT_SEGMENT_CURSOR_SIZE = 5,
};

//! Sets the cursor of the selector-segment loop to the indices of the next selector of a list of selectors over the
//! list \a seq_bits, as the iterator of the list of selectors computes them when it is given the selector; returns 1
//! if an exception was raised (RANGE-ERROR for a bound of a range that is NOTHING); see QoreIROpcode::SelectorIteratorFeed
int64_t qore_rt_selector_segment_feed(uint64_t seq_bits, int64_t flags, uint64_t first_bits, uint64_t second_bits,
        int64_t* cursor, ExceptionSink* xsink);

//! Sets the exceptions of \a xsink aside and returns their handle; see QoreIROpcode::ExceptionSuspend
void* qore_rt_exception_suspend(ExceptionSink* xsink);

//! Raises again the exceptions set aside by qore_rt_exception_suspend() before those raised since, and frees the
//! handle; see QoreIROpcode::ExceptionResume
void qore_rt_exception_resume(void* handle, ExceptionSink* xsink);

//! Throwing form of qore_rt_list_append_element() for native code that unwinds with QoreJITException
int64_t qore_rt_list_append_element_throwing(uint64_t list_val, uint64_t value_val, int64_t state,
        ExceptionSink* xsink);

//! Set the type of the result list of a select operator from its values or else the value type of its source.
void qore_rt_list_set_scanned_type_from_source(uint64_t list_val, uint64_t source_val, ExceptionSink* xsink);

//! As qore_rt_list_set_scanned_type_from_source(), for a source with \a flags, the QoreIRListSourceFlag flags
void qore_rt_list_set_scanned_type_from_source_flags(uint64_t list_val, uint64_t source_val, int64_t flags,
        ExceptionSink* xsink);

//! Get any element at index; returns NaN-boxed QoreValue (with +1 ref).
//! Returns NOTHING if not a list or index out of bounds.
uint64_t qore_rt_list_get_value(uint64_t list_val, int64_t index, ExceptionSink* xsink);

//! Return a list element borrowed from the source list without incrementing its reference count.
/** The list or hash of a weak reference is borrowed too: code that keeps the value uses
    qore_rt_list_get_value_noref_held()
*/
uint64_t qore_rt_list_get_value_noref(uint64_t list_val, int64_t index, ExceptionSink* xsink);

//! As qore_rt_list_get_value_noref(); the list or hash of a weak reference is held by the read
/** It is stored with a reference of its own in \a slot (a new empty one if it is released, as the interpreters read
    it), whose value is released, and \a held is set.  Any other element leaves both as they are.
*/
uint64_t qore_rt_list_get_value_noref_held(uint64_t list_val, int64_t index, uint64_t* slot, uint8_t* held,
        ExceptionSink* xsink);

//! Append a value of a list declared as \c list<string>; the type of the list follows a value of another type
void qore_rt_list_append_exact(uint64_t list_bits, uint64_t value_bits);

//! Appends an exact string, returning -1 on allocation failure and 0 on success (qore#8958)
int32_t qore_rt_list_append_exact_v2(uint64_t list_bits, uint64_t value_bits,
        ExceptionSink* xsink);

//! Create a list with pre-allocated capacity; returns NaN-boxed QoreListNode*.
uint64_t qore_rt_create_sized_list(int64_t capacity, ExceptionSink* xsink);
uint64_t qore_rt_create_sized_list_typed(int64_t capacity, const QoreTypeInfo* element_type, ExceptionSink* xsink);
uint64_t qore_rt_create_sized_list_by_type_path(int64_t capacity, const char* element_type_path,
        ExceptionSink* xsink);
//! Create an exact typed list at its final size for direct scalar map output stores.
uint64_t qore_rt_create_fixed_list_typed(int64_t size, const QoreTypeInfo* element_type,
        ExceptionSink* xsink);
uint64_t qore_rt_create_fixed_list_by_type_path(int64_t size, const char* element_type_path,
        ExceptionSink* xsink);

//! Set int element in list at index (for pre-sized typed map output). No bounds check.
void qore_rt_list_set_int(uint64_t list_bits, int64_t index, int64_t value);

//! Set float element in list at index (for pre-sized typed map output). No bounds check.
void qore_rt_list_set_float(uint64_t list_bits, int64_t index, double value);

//! Set any element in list at index (for pre-sized typed map output). No bounds check.
//! Takes ownership of the reference (no additional ref needed).
void qore_rt_list_set_value(uint64_t list_bits, int64_t index, uint64_t value_bits);

//! Checked variant preserving typed list assignment and exception semantics.
//! Takes ownership of the value reference.
void qore_rt_list_set_value_checked(uint64_t list_bits, int64_t index, uint64_t value_bits,
        ExceptionSink* xsink);
void qore_rt_list_set_value_checked_throwing(uint64_t list_bits, int64_t index,
        uint64_t value_bits, ExceptionSink* xsink);

//! Increment reference count for heap-allocated values; no-op for inline values.
uint64_t qore_rt_refself(uint64_t bits);

//! Get runtime class pointer from an object value; returns 0 if not an object.
uint64_t qore_rt_get_object_class(uint64_t obj_bits);

//! Fast closure/callref call with 0 arguments — bypasses QoreListNode + dynamic_cast
uint64_t qore_rt_call_closure_0(uint64_t ref_bits, ExceptionSink* xsink);

//! Fast closure/callref call with 1 argument — bypasses QoreListNode + dynamic_cast
uint64_t qore_rt_call_closure_1(uint64_t ref_bits, uint64_t arg0_bits, ExceptionSink* xsink);

//! Fast closure/callref call with N arguments — bypasses QoreListNode + dynamic_cast
uint64_t qore_rt_call_closure_fast(uint64_t ref_bits, uint64_t* args, int nargs, ExceptionSink* xsink);

//! Fast closure/callref call with N arguments, consuming caller-owned argument cleanup refs.
uint64_t qore_rt_call_closure_fast_consume_args(uint64_t ref_bits, uint64_t* args,
        uint64_t** arg_cleanups, int nargs, ExceptionSink* xsink);

// --- AOT context-based helpers (Phase 7b) ---
// These variants take QoreAOTContext* and a slot index instead of raw pointers.
// At runtime, they resolve ctx->array[idx] and delegate to the existing helpers.

struct QoreAOTContext;

//! Load from a local variable via AOT context slot
uint64_t qore_rt_load_local_aot(QoreAOTContext* ctx, int32_t idx, ExceptionSink* xsink);

//! AOT variant of qore_rt_reload_local_if_stale().
void qore_rt_reload_local_if_stale_aot(QoreAOTContext* ctx, int32_t idx, uint64_t* cache,
        uint64_t* tracker, uint64_t* deferred, uint64_t* valid_epoch, uint64_t epoch,
        ExceptionSink* xsink);

//! AOT variant of qore_rt_load_local_raw()
uint64_t qore_rt_load_local_raw_aot(QoreAOTContext* ctx, int32_t idx, ExceptionSink* xsink);

//! AOT variant of qore_rt_reload_local_if_stale_raw()
uint8_t qore_rt_reload_local_if_stale_raw_aot(QoreAOTContext* ctx, int32_t idx, uint64_t* cache,
        uint64_t* tracker, uint64_t* deferred, uint64_t* valid_epoch, uint64_t epoch, ExceptionSink* xsink);

// --- the table-driven code that runs pending handlers (qore#6110) ---

//! A local of a function with on_block_exit handlers, as the helpers that run its pending handlers see it
/** Native code has a constant array of these (a record for each local that a site that runs handlers publishes or
    reloads), and a site passes the array with the function's cleanup frame and a constant table of the indexes of the
    records that it covers.  Without them, the code of each site grew with the number of locals of the function.  The
    storage of the local is given by the indexes of its slots in the cleanup frame (qore#6299), so that nothing is
    written to describe it when the function is entered.
*/
struct QoreObeLocal {
    //! the variable in JIT code; null in AOT code
    LocalVar* var;
    //! the slot of the local in AOT code
    int32_t slot;
    //! the native cache of the local
    uint32_t cache;
    //! the reload tracker of the local, if it has one
    uint32_t tracker;
    //! the value that the cache held before the last reload, if the local has the slot
    uint32_t deferred;
    //! the epoch of the last reload of the cache, if the local has it
    uint32_t valid_epoch;
    //! the reference flag of the local (a byte), if it has one
    uint32_t ref_flag;
    //! the value of the entry-time load that the local owns, if it does
    uint32_t entry_owner;
    uint32_t reserved;
};

//! the index of the slot of a field of a QoreObeLocal that the local does not have
constexpr uint32_t QORE_OBE_NO_SLOT = 0xffffffffu;

//! the entry of a table of qore_rt_obe_publish() or qore_rt_obe_reload() that has the cache reloaded first/marked fresh
constexpr uint32_t QORE_OBE_TABLE_FRESH = 0x80000000u;
//! the mask of the index of the record in an entry of a table
constexpr uint32_t QORE_OBE_TABLE_INDEX = 0x3fffffffu;

//! Publishes the locals of the table to the runtime local stack before the handlers run (qore#6110)
/** For each entry: a local with QORE_OBE_TABLE_FRESH is reloaded if its cache is stale
    (qore_rt_reload_local_if_stale()), then its cache is published (qore_rt_sync_local()), as the inline code of
    each site does.  \a frame is the function's cleanup frame, whose slots the records give, \a epoch the
    function's reload epoch, \a ctx the AOT context (null in JIT code).
*/
void qore_rt_obe_publish(uint64_t* frame, const QoreObeLocal* locals, const uint32_t* table, int32_t count,
        const uint64_t* epoch, QoreAOTContext* ctx, ExceptionSink* xsink);

//! Reloads the locals of the table from the runtime local stack after the handlers ran
/** As the inline reload of a local (QoreIRToLLVM::reloadLocalFromRuntime()): the cache and the tracker get the value,
    the deferred slot the tracker's old value, whose old content is released; an entry with QORE_OBE_TABLE_FRESH marks
    the cache fresh for \a epoch.
*/
void qore_rt_obe_reload(uint64_t* frame, const QoreObeLocal* locals, const uint32_t* table, int32_t count,
        const uint64_t* epoch, QoreAOTContext* ctx, ExceptionSink* xsink);

//! Releases the reload storage of the locals of the table before handlers run out of line (qore#5942)
/** For each entry in the order of the table: the entry-time load that the local owns, its deferred value and its
    tracker, each set to NOTHING and released
*/
void qore_rt_obe_release(uint64_t* frame, const QoreObeLocal* locals, const uint32_t* table, int32_t count,
        ExceptionSink* xsink);

//! Reloads the locals that qore_rt_obe_release() released, after the handlers ran
/** The value is loaded from the runtime local stack into the cache and into the tracker, or into the entry owner if
    the local has no tracker, and the cache is marked fresh for an entry with QORE_OBE_TABLE_FRESH.
*/
void qore_rt_obe_reload_released(uint64_t* frame, const QoreObeLocal* locals, const uint32_t* table, int32_t count,
        const uint64_t* epoch, QoreAOTContext* ctx, ExceptionSink* xsink);

//! Assign to a local variable via AOT context slot
void qore_rt_assign_local_aot(QoreAOTContext* ctx, int32_t idx, uint64_t val, ExceptionSink* xsink);
void qore_rt_assign_local_aot_throwing(QoreAOTContext* ctx, int32_t idx, uint64_t val, ExceptionSink* xsink);
//! Returns the variable of an AOT local slot
LocalVar* qore_rt_aot_local_var(QoreAOTContext* ctx, int32_t idx);

// the store of the value of a member of self to a local of the identical exact type: unchanged, or coerced if the
// member holds a destroyed object or a freed container (qore#7856, qore#9601)
uint64_t qore_rt_exact_member_store_value(const QoreTypeInfo* ti, uint64_t value, uint64_t* cleanup_ptr,
        ExceptionSink* xsink);
uint64_t qore_rt_exact_member_store_value_aot(QoreAOTContext* ctx, int32_t local_idx, uint64_t value,
        uint64_t* cleanup_ptr, ExceptionSink* xsink);
// the coercion of the value of a weak assignment to a local (qore#7237; see qore_weak_assignment_conversion())
uint64_t qore_rt_coerce_value_weak(const QoreTypeInfo* ti, uint64_t value, uint64_t* cleanup_ptr,
        ExceptionSink* xsink);
uint64_t qore_rt_coerce_value_weak_throwing(const QoreTypeInfo* ti, uint64_t value, uint64_t* cleanup_ptr,
        ExceptionSink* xsink);
uint64_t qore_rt_coerce_value_weak_aot(QoreAOTContext* ctx, int32_t local_idx, uint64_t value,
        uint64_t* cleanup_ptr, ExceptionSink* xsink);
uint64_t qore_rt_coerce_value_weak_aot_throwing(QoreAOTContext* ctx, int32_t local_idx, uint64_t value,
        uint64_t* cleanup_ptr, ExceptionSink* xsink);
// the coercion of the value of an opaque assignment to a local, as of a weak one (qore#7619)
uint64_t qore_rt_coerce_value_opaque(const QoreTypeInfo* ti, uint64_t value, uint64_t* cleanup_ptr,
        ExceptionSink* xsink);
uint64_t qore_rt_coerce_value_opaque_throwing(const QoreTypeInfo* ti, uint64_t value, uint64_t* cleanup_ptr,
        ExceptionSink* xsink);
uint64_t qore_rt_coerce_value_opaque_aot(QoreAOTContext* ctx, int32_t local_idx, uint64_t value,
        uint64_t* cleanup_ptr, ExceptionSink* xsink);
uint64_t qore_rt_coerce_value_opaque_aot_throwing(QoreAOTContext* ctx, int32_t local_idx, uint64_t value,
        uint64_t* cleanup_ptr, ExceptionSink* xsink);

// the store helpers of the assignment of an element to the variable of a foreach loop (see JITRuntime.cpp)
uint64_t qore_rt_coerce_value_foreach(const QoreTypeInfo* ti, uint64_t value, uint64_t* cleanup_ptr,
        ExceptionSink* xsink);
uint64_t qore_rt_coerce_value_foreach_throwing(const QoreTypeInfo* ti, uint64_t value, uint64_t* cleanup_ptr,
        ExceptionSink* xsink);
uint64_t qore_rt_coerce_value_foreach_aot(QoreAOTContext* ctx, int32_t local_idx, uint64_t value,
        uint64_t* cleanup_ptr, ExceptionSink* xsink);
uint64_t qore_rt_coerce_value_foreach_aot_throwing(QoreAOTContext* ctx, int32_t local_idx, uint64_t value,
        uint64_t* cleanup_ptr, ExceptionSink* xsink);
uint64_t qore_rt_coerce_value_foreach_by_type_path_aot(QoreAOTContext* ctx, const char* type_path, uint64_t value,
        uint64_t* cleanup_ptr, ExceptionSink* xsink);
uint64_t qore_rt_coerce_value_foreach_by_type_path_aot_throwing(QoreAOTContext* ctx, const char* type_path,
        uint64_t value, uint64_t* cleanup_ptr, ExceptionSink* xsink);
void qore_rt_assign_local_foreach(LocalVar* var, uint64_t value, ExceptionSink* xsink);
void qore_rt_assign_local_foreach_eval_weak(LocalVar* var, uint64_t value, ExceptionSink* xsink);
void qore_rt_assign_local_foreach_throwing(LocalVar* var, uint64_t value, ExceptionSink* xsink);
void qore_rt_assign_local_foreach_eval_weak_throwing(LocalVar* var, uint64_t value, ExceptionSink* xsink);
void qore_rt_assign_local_foreach_aot(QoreAOTContext* ctx, int32_t idx, uint64_t val, ExceptionSink* xsink);
void qore_rt_assign_local_foreach_eval_weak_aot(QoreAOTContext* ctx, int32_t idx, uint64_t val, ExceptionSink* xsink);
void qore_rt_assign_local_foreach_aot_throwing(QoreAOTContext* ctx, int32_t idx, uint64_t val, ExceptionSink* xsink);
void qore_rt_assign_local_foreach_eval_weak_aot_throwing(QoreAOTContext* ctx, int32_t idx, uint64_t val,
        ExceptionSink* xsink);
void qore_rt_store_closure_foreach_aot(QoreAOTContext* ctx, int32_t idx, uint64_t val, ExceptionSink* xsink);
void qore_rt_store_closure_foreach_eval_weak_aot(QoreAOTContext* ctx, int32_t idx, uint64_t val, ExceptionSink* xsink);
void qore_rt_store_closure_foreach_aot_throwing(QoreAOTContext* ctx, int32_t idx, uint64_t val, ExceptionSink* xsink);
void qore_rt_store_closure_foreach_eval_weak_aot_throwing(QoreAOTContext* ctx, int32_t idx, uint64_t val,
        ExceptionSink* xsink);

//! Assign to a local variable via AOT context slot without type coercion.
//! Used when coercion has already been applied.
void qore_rt_assign_local_no_coerce_aot(QoreAOTContext* ctx, int32_t idx, uint64_t val, ExceptionSink* xsink);
void qore_rt_assign_local_no_coerce_aot_throwing(QoreAOTContext* ctx, int32_t idx, uint64_t val,
        ExceptionSink* xsink);

//! Instantiate a local variable via AOT context slot
void qore_rt_instantiate_local_aot(QoreAOTContext* ctx, int32_t idx);

//! Clear a local variable's value via AOT context slot (block scope exit)
void qore_rt_clear_local_aot(QoreAOTContext* ctx, int32_t idx, ExceptionSink* xsink);

//! Uninstantiate a local variable via AOT context slot (clear only, no pop)
void qore_rt_uninstantiate_local_aot(QoreAOTContext* ctx, int32_t idx, ExceptionSink* xsink);

//! Pop a closure-use variable from the cvstack via AOT context slot
//! Unlike qore_rt_uninstantiate_local_aot (which only clears), this properly pops
//! the ClosureVarValue from the thread-local closure variable stack.
//! Used for closure-use vars that are NOT pre-instantiated by evalTiered.
void qore_rt_pop_closure_var_aot(QoreAOTContext* ctx, int32_t idx, ExceptionSink* xsink);

//! Pops a local that a direct AOT fast entry pushed on the runtime stack at its entry
/** A direct fast entry bypasses the runtime frame wrapper (execJITWithDeopt()), which pushes and pops the body locals
    of a function that need runtime storage, so it pushes them itself (QoreIRToLLVM::emitLocalInstantiation()) and
    must pop them when it returns; qore_rt_uninstantiate_local_aot() only clears the value, as the wrapper pops it
*/
void qore_rt_pop_local_aot(QoreAOTContext* ctx, int32_t idx, ExceptionSink* xsink);

//! Pops a closure-use local from the cvstack only if it is on the current frame's cvstack
/** The JIT counterpart of qore_rt_pop_closure_var_aot(); see that function for the rationale.
    A closure-use local that evalTiered does not pre-instantiate reaches the cvstack only when
    the code that instantiates it actually runs, while UninstantiateLocal is emitted at every
    scope exit, so an unconditional pop on a path that never instantiated the variable removes
    an entry belonging to an enclosing frame.
*/
void qore_rt_pop_closure_var(LocalVar* var, ExceptionSink* xsink);

//! Loads a weak-assigned local, preserving the borrow instead of taking a strong reference
/** \a owned_out is set to 1 only when the local did not hold a weak reference and an owning value
    had to be returned, in which case the caller must dereference it.
*/
uint64_t qore_rt_load_local_weak(LocalVar* var, int8_t* owned_out, ExceptionSink* xsink);

//! Loads a weak-assigned local that is the receiver of a method call, keeping the object of a weak reference
/** \a owned_out is set to 2 when the object of a weak reference was given a reference, which
    qore_rt_end_weak_receiver_call() releases when the call returns, and to 1 as qore_rt_load_local_weak() sets it
*/
uint64_t qore_rt_load_local_weak_receiver(LocalVar* var, int8_t* owned_out, ExceptionSink* xsink);

//! Loads a weak-assigned local that is the receiver of a call with arguments
/** As qore_rt_load_local_weak_receiver(); \a owned_out is also set to 2 for a list, hash, string or other value that
    the local holds itself, which an argument could release by an assignment of the local
*/
uint64_t qore_rt_load_local_weak_receiver_args(LocalVar* var, int8_t* owned_out, ExceptionSink* xsink);

//! Loads a weak-assigned local for a use that owns the value read
/** \a owned_out is set to 1 when the value is returned with a reference of its own, which the caller releases: a
    value that the local holds itself or through a reference; the object of a weak reference is borrowed as
    qore_rt_load_local_weak() borrows it
*/
uint64_t qore_rt_load_local_weak_owned(LocalVar* var, int8_t* owned_out, ExceptionSink* xsink);

//! Loads a weak-assigned local for a use that owns the value read through an AOT context slot
/** @see qore_rt_load_local_weak_owned()
*/
uint64_t qore_rt_load_local_weak_owned_aot(QoreAOTContext* ctx, int32_t idx, int8_t* owned_out,
        ExceptionSink* xsink);

//! Loads a weak-assigned local that is the receiver of a method call through an AOT context slot
/** @see qore_rt_load_local_weak_receiver()
*/
uint64_t qore_rt_load_local_weak_receiver_aot(QoreAOTContext* ctx, int32_t idx, int8_t* owned_out,
        ExceptionSink* xsink);

//! Loads a weak-assigned local that is the receiver of a call with arguments through an AOT context slot
/** @see qore_rt_load_local_weak_receiver_args()
*/
uint64_t qore_rt_load_local_weak_receiver_args_aot(QoreAOTContext* ctx, int32_t idx, int8_t* owned_out,
        ExceptionSink* xsink);

//! Releases the receiver kept by qore_rt_load_local_weak_receiver() when its call returns
void qore_rt_end_weak_receiver_call(uint64_t* slot, int8_t* owned_flag, ExceptionSink* xsink);

//! Returns the value that the cleanup slot of a load of a weak-assigned local holds (qore#9249)
/** @param val the value that qore_rt_load_local_weak() returned
    @param owned_flag the flag that qore_rt_load_local_weak() set

    @return \a val if the load owns it; for the object of a weak reference, which the load borrows, a new weak
    reference to it, which keeps the object's memory, not the object, until the slot is released, so that a later
    operand that clears the variable and the last strong reference does not free the object that the load gives;
    NOTHING otherwise
*/
uint64_t qore_rt_weak_load_cleanup_value(uint64_t val, const int8_t* owned_flag);

//! Reads the variable of a foreach loop that is the receiver of a method call from its cache
/** As qore_rt_read_element_local(), except that the object of a weak reference is given a reference, stored in
    \a slot, and \a owned_out set to 2, which qore_rt_end_weak_receiver_call() releases when the call returns
    (qore#6594); a reference is read as qore_rt_read_element_local_held() reads it if \a current is not null
*/
uint64_t qore_rt_read_element_local_receiver(uint64_t val, uint64_t* slot, int8_t* owned_out, uint64_t* current,
        uint64_t* previous, uint8_t* held, ExceptionSink* xsink);

//! Loads a weak-assigned local through an AOT context slot, preserving the borrow
/** @see qore_rt_load_local_weak()
*/
uint64_t qore_rt_load_local_weak_aot(QoreAOTContext* ctx, int32_t idx, int8_t* owned_out,
        ExceptionSink* xsink);

//! Load from a global variable via AOT context slot
uint64_t qore_rt_load_global_aot(QoreAOTContext* ctx, int32_t idx, ExceptionSink* xsink);

//! Load an integer global without boxing; assigned receives 1, 0 for NOTHING, or -1 for fallback
int64_t qore_rt_load_global_int_aot(QoreAOTContext* ctx, int32_t idx,
        int32_t* assigned, ExceptionSink* xsink);

//! Store to a global variable via AOT context slot
void qore_rt_store_global_aot(QoreAOTContext* ctx, int32_t idx, uint64_t val, ExceptionSink* xsink);
uint64_t qore_rt_store_global_mode_aot(QoreAOTContext* ctx, int32_t idx, uint64_t val, int32_t mode,
    ExceptionSink* xsink);

//! Load from a thread-local variable via AOT context slot
uint64_t qore_rt_load_thread_local_aot(QoreAOTContext* ctx, int32_t idx, ExceptionSink* xsink);

//! Store to a thread-local variable via AOT context slot
void qore_rt_store_thread_local_aot(QoreAOTContext* ctx, int32_t idx, uint64_t val, ExceptionSink* xsink);

//! Load from a closure variable via AOT context slot (uses locals array)
uint64_t qore_rt_load_closure_aot(QoreAOTContext* ctx, int32_t idx, ExceptionSink* xsink);

//! Store to a closure variable via AOT context slot (uses locals array)
void qore_rt_store_closure_aot(QoreAOTContext* ctx, int32_t idx, uint64_t val, ExceptionSink* xsink);
uint64_t qore_rt_store_closure_mode_aot(QoreAOTContext* ctx, int32_t idx, uint64_t val, int32_t mode,
    ExceptionSink* xsink);
//! Weak or opaque store to a local via an AOT local slot, which can assign through a reference that the local holds;
//! see qore_rt_assign_local_mode() (qore#7164)
uint64_t qore_rt_assign_local_mode_aot(QoreAOTContext* ctx, int32_t idx, uint64_t val, int32_t mode,
    ExceptionSink* xsink);

//! Add a native integer delta to a typed local via an AOT local slot
int64_t qore_rt_add_assign_local_int_aot(QoreAOTContext* ctx, int32_t idx,
        int64_t delta, ExceptionSink* xsink);

//! Increment a typed integer closure variable via an AOT local slot
int64_t qore_rt_increment_closure_int_aot(QoreAOTContext* ctx, int32_t idx,
        int64_t delta, ExceptionSink* xsink);

//! Invoke an expression via AOT context slot
uint64_t qore_rt_invoke_expr_aot(QoreAOTContext* ctx, int32_t idx, ExceptionSink* xsink);

//! Return the raw QoreValue bits of an expression slot without evaluating
//! the node.  Used where the caller needs the AST pointer itself (e.g.
//! AOT-lowered `RefForeachInit` needs the `ParseReferenceNode*` to hand
//! to `qore_rt_ref_foreach_init`, which calls `evalToRef` internally).
uint64_t qore_rt_get_expr_bits_aot(QoreAOTContext* ctx, int32_t idx);

//! Construct value for VarRefNewObjectNode via AOT context slot (construct-only, no assignment)
uint64_t qore_rt_vrn_construct_aot(QoreAOTContext* ctx, int32_t idx, ExceptionSink* xsink);

//! LValue load via AOT context slot
uint64_t qore_rt_lvalue_load_aot(QoreAOTContext* ctx, int32_t idx, ExceptionSink* xsink);

//! LValue store via AOT context slot
uint64_t qore_rt_lvalue_store_aot(QoreAOTContext* ctx, int32_t idx, uint64_t val, ExceptionSink* xsink);
uint64_t qore_rt_lvalue_store_opaque_aot(QoreAOTContext* ctx, int32_t idx, uint64_t val, ExceptionSink* xsink);

//! LValue unary op via AOT context slot
uint64_t qore_rt_lvalue_unary_aot(int op, QoreAOTContext* ctx, int32_t idx, ExceptionSink* xsink);

//! LValue binary op via AOT context slot
uint64_t qore_rt_lvalue_binary_aot(int op, QoreAOTContext* ctx, int32_t idx, uint64_t val, ExceptionSink* xsink);

//! LValue ternary op (splice) via AOT context slot
uint64_t qore_rt_lvalue_ternary_aot(int op, QoreAOTContext* ctx, int32_t idx, uint64_t first, uint64_t second,
    uint64_t third, ExceptionSink* xsink);

//! LValuePath runtime helpers — navigate structured lvalue path and execute operation
uint64_t qore_rt_self_member_assign(const char* member_name, uint64_t rhs_bits,
    int32_t mode_raw, ExceptionSink* xsink);
//! Makes a weak or opaque assignment to a member of self; returns the converted value (qore#7122)
uint64_t qore_rt_self_member_assign_mode(const char* member_name, uint64_t rhs_bits,
    int32_t mode_raw, ExceptionSink* xsink);
uint64_t qore_rt_self_member_compound(const char* member_name, int32_t compound_op,
    uint64_t rhs_bits, ExceptionSink* xsink);
//! Applies ++ or -- (\a unary_op, an LVUnaryOp) to a member of the current object; \a ref_rv is 0 if the value of a
//! post operation is not used, so that the old value of a number is not copied
uint64_t qore_rt_self_member_update(const char* member_name, int32_t unary_op, int32_t ref_rv,
    ExceptionSink* xsink);
uint64_t qore_rt_lv_path_assign(QoreIRLValuePathInstruction* inst, uint64_t* dyn_vals,
    uint64_t rhs_bits, ExceptionSink* xsink);
//! Makes a weak or opaque assignment to an lvalue path; returns the converted value (qore#7122)
uint64_t qore_rt_lv_path_assign_mode(QoreIRLValuePathInstruction* inst, uint64_t* dyn_vals,
    uint64_t rhs_bits, ExceptionSink* xsink);
uint64_t qore_rt_lv_path_assign_consume(QoreIRLValuePathInstruction* inst, uint64_t* dyn_vals,
    uint64_t rhs_bits, int32_t flags, ExceptionSink* xsink);
uint64_t qore_rt_self_member_assign_consume(const char* member_name, uint64_t rhs_bits,
    int32_t mode_raw, int32_t flags, ExceptionSink* xsink);
uint64_t qore_rt_lv_path_compound(QoreIRLValuePathInstruction* inst, uint64_t* dyn_vals,
    uint64_t rhs_bits, ExceptionSink* xsink);
uint64_t qore_rt_lv_path_compound_consume(QoreIRLValuePathInstruction* inst, uint64_t* dyn_vals,
    uint64_t rhs_bits, ExceptionSink* xsink);
//! Applies += or -= to an element of a list<int> local with a native index (qore#5578)
/** For an instruction of qore_ir_is_int_list_compound_shape() whose local is declared \c list<int>.  An inline integer
    element of a list that only the variable holds is changed in place; any other case is made by the generic path, as
    qore_rt_lv_path_compound() (or qore_rt_lv_path_compound_consume() with \a consume_rhs) makes it.

    @param inst the lvalue path instruction
    @param index the index of the element: the value of the path's dynamic index operand, or its constant index
    @param rhs_bits the operand
    @param consume_rhs nonzero if the reference to the operand passes to this function in every case
    @param xsink for exceptions

    @return the value of the element after the operation (an owned reference), NOTHING on exception
*/
uint64_t qore_rt_lv_path_int_list_compound(QoreIRLValuePathInstruction* inst, int64_t index, uint64_t rhs_bits,
    int32_t consume_rhs, ExceptionSink* xsink);
uint64_t qore_rt_self_member_compound_consume(const char* member_name, int32_t compound_op,
    uint64_t rhs_bits, ExceptionSink* xsink);
uint64_t qore_rt_lv_path_unary(QoreIRLValuePathInstruction* inst, uint64_t* dyn_vals,
    ExceptionSink* xsink);
uint64_t qore_rt_lv_path_binary_mut(QoreIRLValuePathInstruction* inst, uint64_t* dyn_vals,
    uint64_t rhs_bits, ExceptionSink* xsink);
uint64_t qore_rt_lv_path_binary_mut_consume(QoreIRLValuePathInstruction* inst, uint64_t* dyn_vals,
    uint64_t rhs_bits, ExceptionSink* xsink);
uint64_t qore_rt_lv_path_ternary(QoreIRLValuePathInstruction* inst, uint64_t* dyn_vals,
    uint64_t a_bits, uint64_t b_bits, uint64_t c_bits, ExceptionSink* xsink);
uint64_t qore_rt_lv_path_assign_aot(QoreAOTContext* ctx, int32_t slot, uint64_t* dyn_vals,
    uint64_t rhs_bits, ExceptionSink* xsink);
uint64_t qore_rt_lv_path_assign_mode_aot(QoreAOTContext* ctx, int32_t slot, uint64_t* dyn_vals,
    uint64_t rhs_bits, ExceptionSink* xsink);
uint64_t qore_rt_lv_path_assign_consume_aot(QoreAOTContext* ctx, int32_t slot, uint64_t* dyn_vals,
    uint64_t rhs_bits, int32_t flags, ExceptionSink* xsink);
uint64_t qore_rt_lv_path_compound_aot(QoreAOTContext* ctx, int32_t slot, uint64_t* dyn_vals,
    uint64_t rhs_bits, ExceptionSink* xsink);
uint64_t qore_rt_lv_path_compound_consume_aot(QoreAOTContext* ctx, int32_t slot, uint64_t* dyn_vals,
    uint64_t rhs_bits, ExceptionSink* xsink);
//! The AOT counterpart of qore_rt_lv_path_int_list_compound(); the instruction is the path of \a slot
uint64_t qore_rt_lv_path_int_list_compound_aot(QoreAOTContext* ctx, int32_t slot, int64_t index, uint64_t rhs_bits,
    int32_t consume_rhs, ExceptionSink* xsink);
uint64_t qore_rt_lv_path_unary_aot(QoreAOTContext* ctx, int32_t slot, uint64_t* dyn_vals,
    ExceptionSink* xsink);
uint64_t qore_rt_lv_path_binary_mut_aot(QoreAOTContext* ctx, int32_t slot, uint64_t* dyn_vals,
    uint64_t rhs_bits, ExceptionSink* xsink);
uint64_t qore_rt_lv_path_binary_mut_consume_aot(QoreAOTContext* ctx, int32_t slot, uint64_t* dyn_vals,
    uint64_t rhs_bits, ExceptionSink* xsink);
uint64_t qore_rt_lv_path_ternary_aot(QoreAOTContext* ctx, int32_t slot, uint64_t* dyn_vals,
    uint64_t a_bits, uint64_t b_bits, uint64_t c_bits, ExceptionSink* xsink);

//! Invoke a DotEval expression with a pre-evaluated base value.
//! expr_bits is the NaN-boxed expression node (QoreDotEvalOperatorNode).
//! base_bits is the NaN-boxed pre-evaluated base QoreValue.
//! Returns the NaN-boxed result; sets xsink on exception.
uint64_t qore_rt_dot_eval_with_base(uint64_t expr_bits, uint64_t base_bits, ExceptionSink* xsink);

//! AOT variant: resolve expression from context slot, then delegate to qore_rt_dot_eval_with_base
uint64_t qore_rt_dot_eval_with_base_aot(QoreAOTContext* ctx, int32_t slot, uint64_t base_bits,
    ExceptionSink* xsink);

//! Invoke a call-type expression with pre-evaluated arguments.
//! expr_bits is the NaN-boxed expression node (FunctionCallNode, SelfFunctionCallNode,
//! StaticMethodCallNode, or CallReferenceCallNode).
//! args is an array of nargs NaN-boxed QoreValues.
//! Returns the NaN-boxed result; sets xsink on exception.
uint64_t qore_rt_call_with_args(uint64_t expr_bits, uint64_t* args, int nargs, ExceptionSink* xsink);
//! as qore_rt_call_with_args(), giving the references of the temporary arguments (arg_cleanups) to the callee
uint64_t qore_rt_call_with_args_consume_args(uint64_t expr_bits, uint64_t* args, uint64_t** arg_cleanups, int nargs,
    ExceptionSink* xsink);

//! Loads the value of a parameter that takes its argument over for the cache of its normal entry and releases the
//! reference of its runtime variable, which leaves the cache with the only reference that the call gave (#5958)
uint64_t qore_rt_take_param(LocalVar* var, ExceptionSink* xsink);
//! AOT variant of qore_rt_take_param()
uint64_t qore_rt_take_param_aot(QoreAOTContext* ctx, int32_t idx, ExceptionSink* xsink);
//! Loads the value of a parameter of no reference type for the call of the fast entry of a standard entry that calls
//! it (qore#8304): a reference that the variable holds is returned as the reference and kept, as
//! qore_rt_load_local_raw() returns it; any other value is moved out of the variable, as qore_rt_take_param() moves it
uint64_t qore_rt_take_param_raw(LocalVar* var, ExceptionSink* xsink);
//! AOT variant of qore_rt_take_param_raw()
uint64_t qore_rt_take_param_raw_aot(QoreAOTContext* ctx, int32_t idx, ExceptionSink* xsink);

//! AOT variant: resolve expression from context slot, then delegate to qore_rt_call_with_args
uint64_t qore_rt_call_with_args_aot(QoreAOTContext* ctx, int32_t slot, uint64_t* args, int nargs,
    ExceptionSink* xsink);

//! AOT variant that also clears consumed caller temp cleanup slots after
//! callee parameter references have been established.
uint64_t qore_rt_call_with_args_aot_consume_args(QoreAOTContext* ctx, int32_t slot,
    uint64_t* args, uint64_t** arg_cleanups, int nargs, ExceptionSink* xsink);

//! AOT fast direct call: resolve FunctionCallNode from context slot, extract function/variant/pgm,
//! then call qore_rt_call_fast() for fast function dispatch.
uint64_t qore_rt_call_direct_aot(QoreAOTContext* ctx, int32_t slot, uint64_t* args, int nargs,
    ExceptionSink* xsink);

//! Resolve the callee AOT context for a pre-resolved direct function call slot.
QoreAOTContext* qore_rt_get_aot_call_target_context(QoreAOTContext* ctx, int32_t slot,
    ExceptionSink* xsink);

//! Try to resolve the callee AOT context for a pre-resolved direct call slot.
//! Returns nullptr without raising when the target does not have cached AOT.
QoreAOTContext* qore_rt_try_get_aot_call_target_context(QoreAOTContext* ctx, int32_t slot);

//! The size of the buffer in a native frame that holds the state of a call of a function of another module
constexpr size_t QORE_RT_CROSS_MODULE_CALL_STATE_SIZE = 1024;
//! The alignment of that buffer
constexpr size_t QORE_RT_CROSS_MODULE_CALL_STATE_ALIGN = 16;

//! Resolves the native fast entry of a function of another AOT module for a direct call slot (qore#6035)
/** @param ctx the caller's AOT context
    @param slot the call slot
    @param fast_symbol the symbol of the fast entry that the call was compiled for (its ABI contract)
    @param fast_fn set to the fast entry, or nullptr

    @return the callee's AOT context, with \a fast_fn set, if the call can be made natively; nullptr (without an
    exception) if the call takes its runtime path: the callee has no registered fast entry with that symbol (a module
    rebuilt with another ABI or loaded from source), runs in another Program than its own, or is generic
*/
QoreAOTContext* qore_rt_try_get_cross_module_fast_entry(QoreAOTContext* ctx, int32_t slot,
    const char* fast_symbol, const void** fast_fn);

//! Calls a reference to an AOT function or an AOT closure through its call-reference entry (qore#5578)
/** The helpers qore_rt_call_ref_<r>_<a>_v1() take no argument (\c 0) or one argument of a native kind (\c int,
    \c float or \c bool, the latter as 0 or 1) and give a native value (\c int, \c float, \c bool as 0 or 1) or a
    NaN-boxed value (\c value, which the caller owns).  qore_rt_call_ref_boxed_v1() takes NaN-boxed arguments, which
    stay the caller's, and gives a NaN-boxed value.

    The call is made only if the value is a plain reference to a user function or a plain closure whose variant has a
    call-reference entry (UserVariantBase::getAOTCallRefEntry()) taking parameters of the kinds of the arguments and
    returning a value of the kind of the result (any kind for a NaN-boxed result), and the checks of every call through
    a reference without the generic call path pass (qore_rt_admit_function_reference() for a function, the checks of
    qore_rt_call_ref_closure_t() for a closure, which also reads its captured values); the callee runs in the caller's
    Program or in a module's, which the helper enters as for a direct call of another module's function; the helper
    then pushes the frame of the call, calls the entry with the AOT context of the variant in the callee's Program,
    pops the frame and returns 1, with an exception in \a xsink if the callee raised one.

    @return 1 if the call was made (or refused with an exception, as the generic call path refuses it), with its value
    in \a result; 0 if nothing was done (\a result is not written), and the caller makes the call through the generic
    call path (qore_rt_call_closure_fast()); 2 (the helpers with a native result only) if the call was made through an
    entry that returns a NaN-boxed value, which the caller owns and converts, in the bits of \a result (NOTHING if the
    callee raised an exception)
*/
int qore_rt_call_ref_int_0_v1(uint64_t ref_bits, int64_t* result, ExceptionSink* xsink);
int qore_rt_call_ref_int_int_v1(uint64_t ref_bits, int64_t a0, int64_t* result, ExceptionSink* xsink);
int qore_rt_call_ref_int_float_v1(uint64_t ref_bits, double a0, int64_t* result, ExceptionSink* xsink);
int qore_rt_call_ref_int_bool_v1(uint64_t ref_bits, int64_t a0, int64_t* result, ExceptionSink* xsink);
int qore_rt_call_ref_float_0_v1(uint64_t ref_bits, double* result, ExceptionSink* xsink);
int qore_rt_call_ref_float_int_v1(uint64_t ref_bits, int64_t a0, double* result, ExceptionSink* xsink);
int qore_rt_call_ref_float_float_v1(uint64_t ref_bits, double a0, double* result, ExceptionSink* xsink);
int qore_rt_call_ref_float_bool_v1(uint64_t ref_bits, int64_t a0, double* result, ExceptionSink* xsink);
int qore_rt_call_ref_bool_0_v1(uint64_t ref_bits, int64_t* result, ExceptionSink* xsink);
int qore_rt_call_ref_bool_int_v1(uint64_t ref_bits, int64_t a0, int64_t* result, ExceptionSink* xsink);
int qore_rt_call_ref_bool_float_v1(uint64_t ref_bits, double a0, int64_t* result, ExceptionSink* xsink);
int qore_rt_call_ref_bool_bool_v1(uint64_t ref_bits, int64_t a0, int64_t* result, ExceptionSink* xsink);
int qore_rt_call_ref_value_0_v1(uint64_t ref_bits, uint64_t* result, ExceptionSink* xsink);
int qore_rt_call_ref_value_int_v1(uint64_t ref_bits, int64_t a0, uint64_t* result, ExceptionSink* xsink);
int qore_rt_call_ref_value_float_v1(uint64_t ref_bits, double a0, uint64_t* result, ExceptionSink* xsink);
int qore_rt_call_ref_value_bool_v1(uint64_t ref_bits, int64_t a0, uint64_t* result, ExceptionSink* xsink);
//! qore_rt_call_ref_<r>_<a>_v1() for NaN-boxed arguments and result
int qore_rt_call_ref_boxed_v1(uint64_t ref_bits, const uint64_t* args, int nargs, uint64_t* result,
    ExceptionSink* xsink);
//! qore_rt_call_ref_boxed_v1() for a call that gives the cleanup slots of the temporaries among its arguments
/** The entry borrows them; they are released in the frame of the call once it returns, unless an exception is pending
    (the caller releases them then, after the value); a refused call releases them; if nothing was done (0), they are
    untouched, for the generic call path (qore_rt_call_closure_fast_consume_args()); the same for a closure
*/
int qore_rt_call_ref_boxed_given_v1(uint64_t ref_bits, const uint64_t* args, uint64_t** arg_cleanups, int nargs,
    uint64_t* result, ExceptionSink* xsink);

//! Enters the Program of the callee of a native call of another module's function (qore#6035)
/** Builds the call's state in \a state_buf (QORE_RT_CROSS_MODULE_CALL_STATE_SIZE bytes): the Program that runs the
    function, its entry, and the runtime parse options of its module's code, as qore_rt_call_direct_aot() sets them;
    qore_rt_leave_cross_module_call() must be called with the buffer in any case.

    @return 0 if the call can be made, -1 if an exception was raised in \a xsink (the call is then not made)
*/
int qore_rt_enter_cross_module_call(QoreAOTContext* ctx, int32_t slot, void* state_buf, ExceptionSink* xsink);

//! Leaves the Program entered by qore_rt_enter_cross_module_call() and destroys the state in \a state_buf
void qore_rt_leave_cross_module_call(void* state_buf);

//! Returns true when an assigned object is valid and needs no provenance guard.
//! Used only to guard receiver-independent AOT fast entries; tagged receivers use guarded dispatch.
int qore_rt_object_is_valid(uint64_t value);
//! Returns true when a value passes the date kind check @a flags (QoreDateKindGuardFlags) of a date<absolute> or
//! date<relative> parameter; never raises.  Guards the native fast entry of a call with a date argument (#5730).
int qore_rt_date_kind_matches(uint64_t value, int32_t flags);
//! Returns 0 for a deleted object or a list or hash freed under a weak reference, which is no value for a type
//! (qore#7760), else 1
int qore_rt_value_is_live(uint64_t value);
//! Returns 1 if a value is a list or hash that a new holder takes as a copy of its own (qore_weak_shared()), else 0
//! (qore#7946)
int qore_rt_value_is_weak_shared(uint64_t value);
//! as qore_rt_value_is_weak_shared(), for a list or hash that must not change while it is read (qore#9670)
int qore_rt_value_needs_view_copy(uint64_t value);
//! Raises OBJECT-ALREADY-DELETED unless the method-call receiver is valid.
void qore_rt_check_valid_object_call_receiver(uint64_t value,
        ExceptionSink* xsink);
//! Returns true when a valid, untagged object has the exact class stored in an AOT call-target slot.
int qore_rt_object_has_exact_aot_target_class(QoreAOTContext* ctx, int32_t slot,
        uint64_t value);
//! Returns true when an untagged object has the exact class stored in an AOT call-target slot.
//! Unlike qore_rt_object_has_exact_aot_target_class(), this does not check object validity.
int qore_rt_object_has_exact_aot_target_class_only(QoreAOTContext* ctx, int32_t slot,
        uint64_t value);

//! Returns non-zero if a receiver of a method call is of exactly the class of an override that AOT code calls inline
/** The guard of an override branch of AOT code (#5578 step 5a-1): the call's target, \a base_slot, is a method whose
    overrides that the compilation selected (BatchCalleeInfo::scalar_overrides) have call targets of their own,
    \a target_slot.  The receiver must be an object of exactly the override's class, with a class ID other than the
    base class's (a copy of a class with the same ID keeps the method resolved at parse time), that a call can enter
    (qore_object_private::checkFastCallEntry(): not being destroyed or deleted), without sandbox provenance, and of
    the context's Program, in which the override's body runs (its variant's Program and the source Program of its
    class).  Raises nothing: a receiver that fails takes the ordinary call of the slot, which raises what the AST
    interpreter would.  Weak in generated code, which checks it for null (no AOT format version needed).

    @param ctx the AOT context that owns both slots
    @param base_slot the slot of the call's target
    @param target_slot the slot of the override's call target
    @param value the receiver, borrowed

    @return non-zero if the override's body can be called inline for the receiver
*/
int qore_rt_object_has_exact_aot_override_v1(QoreAOTContext* ctx, int32_t base_slot, int32_t target_slot,
        uint64_t value);

//! Returns the class of an override that AOT code calls inline, if its call target admits it (#5578 step 5a-3)
/** The part of qore_rt_object_has_exact_aot_override_v1() that does not depend on the receiver, so that AOT code
    fetches it once per invocation of the function: the override's class, with a class ID other than the base class's,
    whose method runs in the context's Program (its variant's Program and its class's source Program, which a deletion
    of that Program started during the invocation does not change for the calls that the invocation makes, as for a
    call that was entered before it).  Weak in generated code.

    @return the override's class, or nullptr if the override is not admitted
*/
const QoreClass* qore_rt_get_aot_override_class_v1(QoreAOTContext* ctx, int32_t base_slot, int32_t target_slot);

//! Returns the class of the receiver of a call whose overrides AOT code calls inline, if a call can enter it
/** The part of qore_rt_object_has_exact_aot_override_v1() that depends on the receiver, checked at every call and
    shared by the override branches of the call (#5578 step 5a-3): an object that a call can enter
    (qore_object_private::checkFastCallEntry()), without sandbox provenance, of the context's Program.  Weak in
    generated code.

    @return the receiver's class, or nullptr; it is compared only with a class that
    qore_rt_get_aot_override_class_v1() returned
*/
const QoreClass* qore_rt_get_live_aot_override_receiver_class_v1(QoreAOTContext* ctx, uint64_t value);

//! Returns the address of the status of an object, which AOT code reads at each call of a retained receiver
/** For a receiver that the function holds for the whole invocation (#5578 step 5a-2): the code compares the status
    with OS_OK (0) at each call, as qore_object_private::checkFastCallEntry() does first, and takes the receiver
    class helper for any other status.  Weak in generated code.

    @return the address of the object's status (a 32-bit integer read atomically), or nullptr if the value is not an
    object
*/
const void* qore_rt_get_object_status_view_v1(uint64_t value);

//! Publishes the native entry of a method of one int parameter returning int in the context of its normal body
/** Called by the normal body of an eligible method at its first call (#5578 step 5a-4); a call of the method that the
    runtime makes (the method dispatch of AOT code, try_dispatch_method_fast_t()) then calls the entry in place of the
    body.  Idempotent and thread-safe; weak in generated code.

    @param ctx the context of the method's normal body
    @param entry the native entry of the same body: (int argument, context, exception sink) -> int
*/
void qore_rt_bind_method_int_unary_v1(QoreAOTContext* ctx, int64_t (*entry)(int64_t, QoreAOTContext*, ExceptionSink*));

//! Publishes the native entry of a method of one float parameter returning float in the context of its normal body
/** As qore_rt_bind_method_int_unary_v1() (#5578 step 5a-4).

    @param ctx the context of the method's normal body
    @param entry the native entry of the same body: (float argument, context, exception sink) -> float
*/
void qore_rt_bind_method_float_unary_v1(QoreAOTContext* ctx, double (*entry)(double, QoreAOTContext*, ExceptionSink*));

//! Calls a method of one int parameter returning int through its native entry for a call that AOT code dispatches by
//! name, if the call's dispatch cache admits it (#5578 step 5a-5)
/** Weak in AOT code: a runtime without it makes the call through qore_rt_dot_eval_method_direct_aot().

    @param caller_ctx the caller's AOT context
    @param slot the expression slot of the call
    @param base_bits the receiver
    @param arg the argument
    @param result the result of the call, if it is made
    @param call_loc the location of the call, which the caller's image holds
    @param xsink the exception of the call, if it is made

    @return 0 if the call is not made, with no effect (the caller makes it through
    qore_rt_dot_eval_method_direct_aot()); 1 if it was made
*/
int qore_rt_try_method_int_unary_v1(QoreAOTContext* caller_ctx, int32_t slot, uint64_t base_bits, int64_t arg,
        int64_t* result, const QoreProgramLocation* call_loc, ExceptionSink* xsink);

//! As qore_rt_try_method_int_unary_v1(), for a method of one float parameter returning float
int qore_rt_try_method_float_unary_v1(QoreAOTContext* caller_ctx, int32_t slot, uint64_t base_bits, double arg,
        double* result, const QoreProgramLocation* call_loc, ExceptionSink* xsink);

//! AOT fast direct call with consumed caller temp cleanup slots.
uint64_t qore_rt_call_direct_aot_consume_args(QoreAOTContext* ctx, int32_t slot,
    uint64_t* args, uint64_t** arg_cleanups, int nargs, ExceptionSink* xsink);

//! Direct function call — resolved at parse time, bypasses dynamic_cast chain and AST node copy.
//! Calls QoreFunction::evalFunctionTmpArgs() directly.
uint64_t qore_rt_call_function_direct(const QoreFunction* func, const AbstractQoreFunctionVariant* variant,
    QoreProgram* pgm, uint64_t* args, int nargs, ExceptionSink* xsink);

//! qore_rt_call_function_direct() for a call of 1 to LIST_PAD arguments, which the JIT emits when it knows the number:
//! the call takes one of the thread's spare argument lists without testing it (qore#8056)
uint64_t qore_rt_call_function_direct_small(const QoreFunction* func, const AbstractQoreFunctionVariant* variant,
    QoreProgram* pgm, uint64_t* args, int nargs, ExceptionSink* xsink);

//! Calls a resolved function after prepending a pseudo-call base to its pre-evaluated arguments.
//! Used when a synthetic global-function optimization must fall back to the original call semantics.
uint64_t qore_rt_call_function_with_base(const QoreFunction* func,
    const AbstractQoreFunctionVariant* variant, QoreProgram* pgm,
    uint64_t base_bits, uint64_t* args, uint64_t** arg_cleanups, int nargs,
    ExceptionSink* xsink);

//! AOT variant of qore_rt_call_function_with_base(): resolves the function from an expression slot.
uint64_t qore_rt_call_function_with_base_aot(QoreAOTContext* ctx, int32_t slot,
    uint64_t base_bits, uint64_t* args, uint64_t** arg_cleanups, int nargs,
    ExceptionSink* xsink);

//! Direct function call with explicit generic type arguments.
uint64_t qore_rt_call_function_direct_with_inst(const QoreFunction* func,
    const AbstractQoreFunctionVariant* variant, QoreProgram* pgm, uint64_t* args,
    int nargs, const QoreTypeParamInstantiation* explicit_type_param_instantiation,
    ExceptionSink* xsink);

//! Fast function call — bypasses QoreListNode construction, CodeEvaluationHelper,
//! and the entire dispatch chain. Directly instantiates parameters from NaN-boxed args,
//! instantiates body locals, and calls the cached JIT/AOT function.
//! Same signature as qore_rt_call_function_direct so the same LLVM call site can
//! be used. Falls back to qore_rt_call_function_direct() if the callee is not JIT-compiled.
//! Returns NaN-boxed result; sets xsink on exception.
uint64_t qore_rt_call_fast(const QoreFunction* func, const AbstractQoreFunctionVariant* variant,
    QoreProgram* pgm, uint64_t* args, int nargs, ExceptionSink* xsink);

//! qore_rt_call_fast() for a call that gives the references of its temporary arguments to the call
/** @param arg_cleanups the caller's cleanup slots of the arguments whose references it gives to the call (null for an
    argument whose reference it keeps), which are released once the parameters took references of their own, so that
    the last reference of a temporary argument is released in the callee's frame (issue #5882)
*/
uint64_t qore_rt_call_fast_consume_args(const QoreFunction* func, const AbstractQoreFunctionVariant* variant,
    QoreProgram* pgm, uint64_t* args, uint64_t** arg_cleanups, int nargs, ExceptionSink* xsink);

//! Constructor call with pre-evaluated NaN-boxed args.  Used by IR interpreter
//! and AOT LLVM codegen to avoid AST fallback — each constructor arg is
//! computed as a separate IR operand and passed as a NaN-boxed value.  execConstructor
//! and CodeEvaluationHelper handle default args and type coercion.
uint64_t qore_rt_new_object_nb(const QoreClass* qc,
    const AbstractQoreFunctionVariant* variant, const QoreTypeInfo* object_type_info,
    uint64_t* args, int nargs, ExceptionSink* xsink);

//! Constructor call variant that consumes caller-owned temporary argument cleanup slots
//! after the constructor argument list has taken any required references.
uint64_t qore_rt_new_object_nb_consume_args(const QoreClass* qc,
    const AbstractQoreFunctionVariant* variant, const QoreTypeInfo* object_type_info,
    uint64_t* args, uint64_t** arg_cleanups, int nargs, ExceptionSink* xsink);

//! AOT variant of qore_rt_new_object_nb: loads qc/variant from the AOT context's
//! call_targets slot (populated at module load time from serialized class_path
//! + variant_sig).  Avoids baking stale class pointers into AOT native code.
uint64_t qore_rt_new_object_nb_aot(QoreAOTContext* ctx, int32_t slot,
    uint64_t* args, int nargs, ExceptionSink* xsink);

//! AOT constructor call variant that consumes caller-owned temporary argument cleanup slots.
uint64_t qore_rt_new_object_nb_aot_consume_args(QoreAOTContext* ctx,
    int32_t slot, uint64_t* args, uint64_t** arg_cleanups, int nargs,
    ExceptionSink* xsink);

//! Direct method call for devirtualized calls (final classes) — builds QoreListNode
//! and calls qore_method_private::eval().
uint64_t qore_rt_call_method_direct(const QoreMethod* method, uint64_t* args, int nargs,
    ExceptionSink* xsink);

//! Direct method call variant that consumes caller-owned temporary argument cleanup slots
//! after the callee has taken any required references.
uint64_t qore_rt_call_method_direct_consume_args(const QoreMethod* method, uint64_t* args,
    uint64_t** arg_cleanups, int nargs, ExceptionSink* xsink);

//! Fast method call — bypasses QoreListNode construction for devirtualized method calls.
//! Directly instantiates parameters from NaN-boxed args and calls the cached JIT/AOT function.
//! Same signature as qore_rt_call_method_direct plus variant pointer.
//! Falls back to qore_rt_call_method_direct() if the callee is not JIT-compiled.
uint64_t qore_rt_call_method_fast(const QoreMethod* method, const AbstractQoreFunctionVariant* variant,
    uint64_t* args, int nargs, ExceptionSink* xsink);

//! Fast method call variant that consumes caller-owned temporary argument cleanup slots.
uint64_t qore_rt_call_method_fast_consume_args(const QoreMethod* method,
    const AbstractQoreFunctionVariant* variant, uint64_t* args, uint64_t** arg_cleanups,
    int nargs, ExceptionSink* xsink);

//! Fast function call with explicit target function pointer — used for multi-function LLVM
//! module compilation where the callee's native code address is known at compile time.
//! Same parameter setup as qore_rt_call_fast(), but calls the provided function pointer
//! directly instead of going through execCachedFunction(). Falls back to
//! qore_rt_call_function_direct() if the variant is not a user variant.
uint64_t qore_rt_call_fast_with_target(uint64_t (*target_fn)(ExceptionSink*),
    const AbstractQoreFunctionVariant* variant, uint64_t* args, int nargs, ExceptionSink* xsink);

//! Binds the reference parameters of a call of a reference parameter fast entry on the runtime stack (issue #7271)
/** @param ref_args the arguments of the parameters of a reference type, in the order of the parameters

    @return 1 if bound; 0 if an argument does not match its parameter (nothing bound, no exception: the call is made
    through the generic call path); -1 if an exception was raised (nothing bound)
*/
int qore_rt_bind_fast_entry_ref_params(const AbstractQoreFunctionVariant* variant, const uint64_t* ref_args,
    ExceptionSink* xsink);

//! Releases the reference parameters that qore_rt_bind_fast_entry_ref_params() bound (issue #7271)
void qore_rt_unbind_fast_entry_ref_params(const AbstractQoreFunctionVariant* variant, ExceptionSink* xsink);

//! qore_rt_bind_fast_entry_ref_params() for AOT code: the callee is the pre-resolved target of the call's slot
int qore_rt_bind_fast_entry_ref_params_aot(QoreAOTContext* ctx, int32_t slot, const uint64_t* ref_args,
    ExceptionSink* xsink);

//! qore_rt_unbind_fast_entry_ref_params() for AOT code
void qore_rt_unbind_fast_entry_ref_params_aot(QoreAOTContext* ctx, int32_t slot, ExceptionSink* xsink);

//! Regex op with pre-evaluated operand: evaluates regex match/extract using the given operand
//! instead of re-evaluating the AST subject expression.
//! opcode identifies the regex operation (RegexMatchAny, RegexMatchBool, RegexNMatchBool,
//! RegexExtractAny, RegexExtractList).
//! expr_bits is the NaN-boxed regex operator expression node.
//! operand_bits is the NaN-boxed pre-evaluated subject value.
//! Returns the NaN-boxed result; sets xsink on exception.
uint64_t qore_rt_regex_op_with_operand(int32_t opcode, uint64_t expr_bits, uint64_t operand_bits,
    ExceptionSink* xsink);

//! AOT variant: resolve expression from context slot, then delegate to qore_rt_regex_op_with_operand
uint64_t qore_rt_regex_op_with_operand_aot(QoreAOTContext* ctx, int32_t opcode, int32_t slot,
    uint64_t operand_bits, ExceptionSink* xsink);

//! Direct dot-eval method call with pre-evaluated base and arguments.
//! Handles object dispatch, class mismatch fallback, weak refs, and non-object pseudo dispatch.
//! base_bits is NaN-boxed base expression, args/nargs are pre-evaluated method arguments.
//! method/qc/variant are parse-time resolved pointers.
uint64_t qore_rt_dot_eval_method_direct(uint64_t base_bits, const QoreMethod* method, const QoreClass* qc,
    const AbstractQoreFunctionVariant* variant, uint64_t* args, int nargs, ExceptionSink* xsink);

//! Direct dot-eval method call with explicit generic method type arguments.
uint64_t qore_rt_dot_eval_method_direct_with_inst(uint64_t base_bits, const QoreMethod* method,
    const QoreClass* qc, const AbstractQoreFunctionVariant* variant, uint64_t* args, int nargs,
    const QoreTypeParamInstantiation* explicit_type_param_instantiation, ExceptionSink* xsink);

//! Direct dot-eval method call that consumes caller-owned temporary argument cleanup slots.
uint64_t qore_rt_dot_eval_method_direct_consume_args(uint64_t base_bits, const QoreMethod* method,
    const QoreClass* qc, const AbstractQoreFunctionVariant* variant, uint64_t* args,
    uint64_t** arg_cleanups, int nargs, ExceptionSink* xsink);

//! Direct dot-eval method call with explicit type arguments that consumes caller-owned cleanup slots.
uint64_t qore_rt_dot_eval_method_direct_with_inst_consume_args(uint64_t base_bits, const QoreMethod* method,
    const QoreClass* qc, const AbstractQoreFunctionVariant* variant, uint64_t* args,
    uint64_t** arg_cleanups, int nargs, const QoreTypeParamInstantiation* explicit_type_param_instantiation,
    ExceptionSink* xsink);

//! Direct dot-eval pseudo-method call with pre-evaluated base and arguments.
//! Dispatches to qore_class_private::evalPseudoMethod() with QoreListNode built from args.
uint64_t qore_rt_dot_eval_pseudo_method_direct(uint64_t base_bits, const QoreMethod* method, const QoreClass* qc,
    const AbstractQoreFunctionVariant* variant, uint64_t* args, int nargs, ExceptionSink* xsink);

//! Direct dot-eval pseudo-method call with explicit generic type arguments for object/name fallback.
uint64_t qore_rt_dot_eval_pseudo_method_direct_with_inst(uint64_t base_bits, const QoreMethod* method,
    const QoreClass* qc, const AbstractQoreFunctionVariant* variant, uint64_t* args, int nargs,
    const QoreTypeParamInstantiation* explicit_type_param_instantiation, ExceptionSink* xsink);

//! Direct dot-eval pseudo-method call that consumes caller-owned temporary argument cleanup slots.
uint64_t qore_rt_dot_eval_pseudo_method_direct_consume_args(uint64_t base_bits, const QoreMethod* method,
    const QoreClass* qc, const AbstractQoreFunctionVariant* variant, uint64_t* args,
    uint64_t** arg_cleanups, int nargs, ExceptionSink* xsink);

//! Direct dot-eval pseudo-method call with explicit type arguments that consumes cleanup slots.
uint64_t qore_rt_dot_eval_pseudo_method_direct_with_inst_consume_args(uint64_t base_bits,
    const QoreMethod* method, const QoreClass* qc, const AbstractQoreFunctionVariant* variant,
    uint64_t* args, uint64_t** arg_cleanups, int nargs,
    const QoreTypeParamInstantiation* explicit_type_param_instantiation, ExceptionSink* xsink);

//! Guarded fast path for no-arg <list>::empty() and <list>::val() pseudo-methods.
//! Fast path handles list and NOTHING; all other values fall back to generic pseudo dispatch.
uint64_t qore_rt_pseudo_list_bool_guarded(uint64_t base_bits, const QoreMethod* method, const QoreClass* qc,
    const AbstractQoreFunctionVariant* variant, int32_t invert_empty, ExceptionSink* xsink);

//! Guarded fast path for no-arg <list>::first() and <list>::last() pseudo-methods.
//! Fast path handles list; all other values fall back to generic pseudo dispatch.
uint64_t qore_rt_pseudo_list_value_guarded(uint64_t base_bits, const QoreMethod* method, const QoreClass* qc,
    const AbstractQoreFunctionVariant* variant, int32_t last, ExceptionSink* xsink);

//! No-guard size helpers for bases proven to be assigned lists or binaries.
int64_t qore_rt_pseudo_list_size_native_noguard(uint64_t base_bits);
int64_t qore_rt_pseudo_binary_size_native_noguard(uint64_t base_bits);

//! No-guard <list>::first()/last() for bases proven to be assigned lists.
uint64_t qore_rt_pseudo_list_value_noguard(uint64_t base_bits, int32_t last);

//! Fast no-guard pseudo-methods: <string>::startsWith()/endsWith()/contains() for assigned string operands.
uint64_t qore_rt_pseudo_string_predicate_noguard(uint64_t val_bits, uint64_t arg_bits, int32_t predicate,
    ExceptionSink* xsink);

//! Native scalar variant of qore_rt_pseudo_string_predicate_noguard().
int64_t qore_rt_pseudo_string_predicate_native_noguard(uint64_t val_bits, uint64_t arg_bits,
    int32_t predicate, ExceptionSink* xsink);

//! Fast no-guard pseudo-method: <string>::find() for assigned string base and substring operands.
uint64_t qore_rt_pseudo_string_find_noguard(uint64_t val_bits, uint64_t substring_bits, int64_t offset,
    ExceptionSink* xsink);

//! Native scalar variant of qore_rt_pseudo_string_find_noguard().
int64_t qore_rt_pseudo_string_find_native_noguard(uint64_t val_bits, uint64_t substring_bits,
    int64_t offset, ExceptionSink* xsink);

//! Fast no-guard pseudo-method: <string>::rfind() for assigned string base and substring operands.
uint64_t qore_rt_pseudo_string_rfind_noguard(uint64_t val_bits, uint64_t substring_bits, int64_t offset,
    ExceptionSink* xsink);

//! Native scalar variant of qore_rt_pseudo_string_rfind_noguard().
int64_t qore_rt_pseudo_string_rfind_native_noguard(uint64_t val_bits, uint64_t substring_bits,
    int64_t offset, ExceptionSink* xsink);

//! Native scalar <string>::size()/strlen() for bases proven to be assigned strings.
int64_t qore_rt_pseudo_string_size_native_noguard(uint64_t val_bits);

//! Native scalar <string>::length() for bases proven to be assigned strings.
int64_t qore_rt_pseudo_string_length_native_noguard(uint64_t val_bits);

//! Fast no-guard pseudo-method: <string>::substr() for assigned string base and int operands.
uint64_t qore_rt_pseudo_string_substr_noguard(uint64_t val_bits, int64_t start, int64_t length,
    int32_t has_length, ExceptionSink* xsink);

//! Fast no-guard pseudo-method: <string>::lwr() for assigned string bases.
uint64_t qore_rt_pseudo_string_lwr_noguard(uint64_t val_bits, ExceptionSink* xsink);

//! Fast no-guard pseudo-method: <string>::upr() for assigned string bases.
uint64_t qore_rt_pseudo_string_upr_noguard(uint64_t val_bits, ExceptionSink* xsink);

//! The fast path of tolower() for an argument proven to be an assigned string; an exception has the frame of tolower()
uint64_t qore_fast_tolower_string(uint64_t val_bits, ExceptionSink* xsink);

//! The fast path of toupper() for an argument proven to be an assigned string; an exception has the frame of toupper()
uint64_t qore_fast_toupper_string(uint64_t val_bits, ExceptionSink* xsink);

//! Fast no-guard pseudo-method: <string>::length() for assigned string bases; raises INVALID-ENCODING for text that is
//! not valid in its encoding, in the frame of <string>::length()
uint64_t qore_rt_pseudo_string_length_xsink_noguard(uint64_t val_bits, ExceptionSink* xsink);

//! The fast path of substr() for a string argument proven to be assigned; an exception has the frame of substr()
uint64_t qore_fast_substr_string(uint64_t val_bits, int64_t start, int64_t length, int32_t has_length,
    ExceptionSink* xsink);

//! The fast path of index() for assigned string arguments; an exception has the frame of index()
uint64_t qore_fast_index_string(uint64_t val_bits, uint64_t substring_bits, int64_t offset, ExceptionSink* xsink);

//! The fast path of rindex() for assigned string arguments; an exception has the frame of rindex()
uint64_t qore_fast_rindex_string(uint64_t val_bits, uint64_t substring_bits, int64_t offset, ExceptionSink* xsink);

//! Measure an assigned string after lower/upper-case conversion without retaining the result.
int64_t qore_rt_pseudo_string_case_measure_native_noguard(uint64_t val_bits,
    int32_t upper, int32_t characters, ExceptionSink* xsink);

//! Consume an assigned string after lower/upper-case conversion without retaining the result.
int64_t qore_rt_pseudo_string_case_consume_native_noguard(uint64_t val_bits,
    uint64_t arg_bits, int64_t offset, int32_t upper,
    QoreStringCaseConsumer consumer, ExceptionSink* xsink);

//! Fast no-guard pseudo-method: <string>::toInt() for assigned string bases.
uint64_t qore_rt_pseudo_string_to_int_noguard(uint64_t val_bits, ExceptionSink* xsink);

//! Fast pseudo-method helper: type()/typename() returns the runtime type name.
uint64_t qore_rt_pseudo_type(uint64_t val_bits);

//! Returns the name of the type, returning NOTHING with an exception on allocation failure (qore#8958)
uint64_t qore_rt_pseudo_type_v2(uint64_t val_bits, ExceptionSink* xsink);

//! Fast pseudo-method helper: <value>::toNumber().
uint64_t qore_rt_pseudo_toNumber(uint64_t val_bits);

//! Converts the value to a number, returning NOTHING with an exception on allocation failure (qore#8958)
uint64_t qore_rt_pseudo_toNumber_v2(uint64_t val_bits, ExceptionSink* xsink);

//! Name-based dot-eval method call that consumes caller-owned temporary argument cleanup slots.
uint64_t qore_rt_dot_eval_method_by_name_consume_args(uint64_t base_bits, const char* method_name,
    uint64_t* args, uint64_t** arg_cleanups, int nargs, ExceptionSink* xsink);

//! Name-based dot-eval method call with explicit generic method type arguments.
uint64_t qore_rt_dot_eval_method_by_name_with_inst(uint64_t base_bits, const char* method_name,
    uint64_t* args, int nargs, const QoreTypeParamInstantiation* explicit_type_param_instantiation,
    ExceptionSink* xsink);

//! Name-based dot-eval method call with explicit type arguments that consumes cleanup slots.
uint64_t qore_rt_dot_eval_method_by_name_with_inst_consume_args(uint64_t base_bits, const char* method_name,
    uint64_t* args, uint64_t** arg_cleanups, int nargs,
    const QoreTypeParamInstantiation* explicit_type_param_instantiation, ExceptionSink* xsink);

//! AOT variant of qore_rt_dot_eval_method_direct: resolves method/qc/variant from context slot.
uint64_t qore_rt_dot_eval_method_direct_aot(QoreAOTContext* ctx, int32_t slot, uint64_t base_bits,
    uint64_t* args, int nargs, ExceptionSink* xsink);

//! AOT dot-eval path for an assigned object receiver; falls back if the runtime tag differs.
uint64_t qore_rt_dot_eval_object_method_direct_aot(QoreAOTContext* ctx, int32_t slot,
    uint64_t base_bits, uint64_t* args, int nargs, ExceptionSink* xsink);

//! Load an exact final-class getter member, falling back to normal method dispatch when guarded checks fail.
uint64_t qore_rt_load_object_getter_aot(QoreAOTContext* ctx, int32_t slot,
    uint64_t base_bits, const char* member_name, ExceptionSink* xsink);

//! Getter variant carrying the compile-time declared-return NOTHING contract: no value is given to the return type
//! identified by \a return_type_path as the getter's return statement gives it (see the definition)
uint64_t qore_rt_load_object_getter_checked_aot(QoreAOTContext* ctx, int32_t slot,
    uint64_t base_bits, const char* member_name, int32_t rejects_nothing, const char* return_type_path,
    ExceptionSink* xsink);

//! Native scalar variants of exact-class object getter lowering; no value is given to the return type as by
//! qore_rt_load_object_getter_checked_aot()
int64_t qore_rt_load_object_getter_int_aot(QoreAOTContext* ctx, int32_t slot,
    uint64_t base_bits, const char* member_name, const char* return_type_path, ExceptionSink* xsink);
double qore_rt_load_object_getter_float_aot(QoreAOTContext* ctx, int32_t slot,
    uint64_t base_bits, const char* member_name, const char* return_type_path, ExceptionSink* xsink);
int64_t qore_rt_load_object_getter_bool_aot(QoreAOTContext* ctx, int32_t slot,
    uint64_t base_bits, const char* member_name, const char* return_type_path, ExceptionSink* xsink);

//! Assign an exact-class object member from one argument and return its resulting value; no value is given to the
//! return type as by qore_rt_load_object_getter_checked_aot()
uint64_t qore_rt_object_member_set_get_aot(QoreAOTContext* ctx, int32_t slot,
        uint64_t base_bits, uint64_t* args, int nargs, const char* member_name,
        int32_t value_param, int32_t rejects_nothing, const char* return_type_path, ExceptionSink* xsink);

//! Native scalar variants of exact-class object member assignment-return lowering.
int64_t qore_rt_object_member_set_get_int_aot(QoreAOTContext* ctx,
        int32_t slot, uint64_t base_bits, uint64_t* args, int nargs,
        const char* member_name, int32_t value_param, const char* return_type_path, ExceptionSink* xsink);
double qore_rt_object_member_set_get_float_aot(QoreAOTContext* ctx,
        int32_t slot, uint64_t base_bits, uint64_t* args, int nargs,
        const char* member_name, int32_t value_param, const char* return_type_path, ExceptionSink* xsink);
int64_t qore_rt_object_member_set_get_bool_aot(QoreAOTContext* ctx,
        int32_t slot, uint64_t base_bits, uint64_t* args, int nargs,
        const char* member_name, int32_t value_param, const char* return_type_path, ExceptionSink* xsink);

//! Apply a compound operation to an exact-class object member and return its resulting value; no value is given to
//! the return type as by qore_rt_load_object_getter_checked_aot()
uint64_t qore_rt_object_member_compound_get_aot(QoreAOTContext* ctx,
        int32_t slot, uint64_t base_bits, uint64_t* args, int nargs,
        const char* member_name, int32_t value_param, int32_t compound_op,
        int32_t rejects_nothing, const char* return_type_path, ExceptionSink* xsink);

//! AOT variant that consumes caller-owned temporary argument cleanup slots.
uint64_t qore_rt_dot_eval_method_direct_aot_consume_args(QoreAOTContext* ctx, int32_t slot,
    uint64_t base_bits, uint64_t* args, uint64_t** arg_cleanups, int nargs, ExceptionSink* xsink);

//! AOT variant of qore_rt_dot_eval_pseudo_method_direct: resolves from context slot.
uint64_t qore_rt_dot_eval_pseudo_method_direct_aot(QoreAOTContext* ctx, int32_t slot, uint64_t base_bits,
    uint64_t* args, int nargs, ExceptionSink* xsink);

//! AOT pseudo-method variant that consumes caller-owned temporary argument cleanup slots.
uint64_t qore_rt_dot_eval_pseudo_method_direct_aot_consume_args(QoreAOTContext* ctx, int32_t slot,
    uint64_t base_bits, uint64_t* args, uint64_t** arg_cleanups, int nargs, ExceptionSink* xsink);

//! AOT guarded fast path for no-arg <list>::empty() and <list>::val() pseudo-methods.
uint64_t qore_rt_pseudo_list_bool_guarded_aot(QoreAOTContext* ctx, int32_t slot, uint64_t base_bits,
    int32_t invert_empty, ExceptionSink* xsink);

//! AOT guarded fast path for no-arg <list>::first() and <list>::last() pseudo-methods.
uint64_t qore_rt_pseudo_list_value_guarded_aot(QoreAOTContext* ctx, int32_t slot, uint64_t base_bits,
    int32_t last, ExceptionSink* xsink);

//! AOT call of the canonical <string>::split(string) variant with its defaults (lib/QoreAOTStringRuntime.cpp)
/** @param ctx the AOT context of the caller
    @param slot the slot of the call, whose prelinked target is the canonical variant
    @param base_bits the receiver, borrowed
    @param separator_bits the separator, borrowed
    @param arg_cleanups the cleanup slots of the caller's temporary arguments, or nullptr; the caller clears them
    after the call
    @param xsink for exceptions

    @return the list of the fields (an owned reference), or NOTHING if an exception was raised

    A string receiver and separator (also a short string or a string enum member) are split as the builtin splits
    them, in the builtin's frame, without an argument list; any other operand, and a call while a Program has a
    debugger or with QORE_AOT_DISABLE_PRELINKED_CALLS set, takes the ordinary call
    (qore_rt_dot_eval_pseudo_method_direct_aot_consume_args()), which takes the argument over
*/
uint64_t qore_rt_pseudo_string_split_guarded_aot(QoreAOTContext* ctx, int32_t slot, uint64_t base_bits,
    uint64_t separator_bits, uint64_t** arg_cleanups, ExceptionSink* xsink);

//! AOT call of the canonical trim(string, *string) variant with one argument (lib/QoreAOTStringRuntime.cpp)
/** @param ctx the AOT context of the caller
    @param slot the slot of the call, whose prelinked target is the canonical variant
    @param value_bits the argument, borrowed
    @param arg_cleanups the cleanup slots of the caller's temporary arguments, or nullptr; the caller clears them
    after the call
    @param xsink for exceptions

    @return the trimmed copy of the string (an owned reference), or NOTHING if an exception was raised

    A string argument (also a short string or a string enum member) is trimmed as the builtin trims it, in the
    builtin's frame, without an argument list, if the call's Program is the thread's current Program; any other
    argument or Program, and a call while a Program has a debugger or with QORE_AOT_DISABLE_PRELINKED_CALLS set,
    takes the ordinary call
    (qore_rt_call_direct_aot_consume_args()), which takes the argument over
*/
uint64_t qore_rt_string_trim_guarded_aot(QoreAOTContext* ctx, int32_t slot, uint64_t value_bits,
    uint64_t** arg_cleanups, ExceptionSink* xsink);

//! Direct static method call with pre-evaluated arguments — builds QoreListNode.
//! Calls qore_method_private::eval() with nullptr for self.
uint64_t qore_rt_call_static_method_direct(const QoreMethod* method,
    const AbstractQoreFunctionVariant* variant, uint64_t* args, int nargs, ExceptionSink* xsink);

//! Direct static method call with concrete receiver and method type arguments.
uint64_t qore_rt_call_static_method_direct_with_inst(const QoreMethod* method,
    const AbstractQoreFunctionVariant* variant, uint64_t* args, int nargs,
    const QoreTypeInfo* receiver_type_info,
    const QoreTypeParamInstantiation* explicit_type_param_instantiation,
    ExceptionSink* xsink);

//! qore_rt_call_static_method_direct() for a call that gives the references of its temporary arguments to the call
//! (see qore_rt_call_fast_consume_args())
uint64_t qore_rt_call_static_method_direct_consume_args(const QoreMethod* method,
    const AbstractQoreFunctionVariant* variant, uint64_t* args, uint64_t** arg_cleanups, int nargs,
    ExceptionSink* xsink);

//! qore_rt_call_static_method_direct_with_inst() for a call that gives the references of its temporary arguments to
//! the call (see qore_rt_call_fast_consume_args()); \a arg_cleanups can be null
uint64_t qore_rt_call_static_method_direct_with_inst_consume_args(const QoreMethod* method,
    const AbstractQoreFunctionVariant* variant, uint64_t* args, uint64_t** arg_cleanups, int nargs,
    const QoreTypeInfo* receiver_type_info,
    const QoreTypeParamInstantiation* explicit_type_param_instantiation,
    ExceptionSink* xsink);

//! AOT variant of qore_rt_call_static_method_direct: resolves method from context slot.
uint64_t qore_rt_call_static_method_direct_aot(QoreAOTContext* ctx, int32_t slot, uint64_t* args,
    int nargs, ExceptionSink* xsink);

//! AOT static method call with consumed caller temp cleanup slots.
uint64_t qore_rt_call_static_method_direct_aot_consume_args(QoreAOTContext* ctx, int32_t slot,
    uint64_t* args, uint64_t** arg_cleanups, int nargs, ExceptionSink* xsink);

//! AOT direct method call with consumed caller temp cleanup slots.
uint64_t qore_rt_call_method_direct_aot_consume_args(QoreAOTContext* ctx, int32_t slot,
    uint64_t* args, uint64_t** arg_cleanups, int nargs, ExceptionSink* xsink);

//! AOT fast method call with consumed caller temp cleanup slots.
uint64_t qore_rt_call_method_fast_aot_consume_args(QoreAOTContext* ctx, int32_t slot,
    uint64_t* args, uint64_t** arg_cleanups, int nargs, ExceptionSink* xsink);

//! Cast operation with pre-evaluated inner value.
//! cast_expr_bits is the NaN-boxed cast operator AST node (QoreCastOperatorNode*).
//! inner_bits is the NaN-boxed pre-evaluated inner value to cast.
//! Returns the NaN-boxed cast result; sets xsink on RUNTIME-CAST-ERROR.
uint64_t qore_rt_cast_with_inner(uint64_t cast_expr_bits, uint64_t inner_bits, ExceptionSink* xsink);

//! AOT variant: resolve cast expression from context slot, then delegate to qore_rt_cast_with_inner
uint64_t qore_rt_cast_with_inner_aot(QoreAOTContext* ctx, int32_t slot, uint64_t inner_bits,
    ExceptionSink* xsink);

//! Cast using a serialized type path, resolving names against the current runtime program.
uint64_t qore_rt_cast_by_type_path(uint64_t inner_bits, const char* type_path, int64_t or_nothing,
    ExceptionSink* xsink);

//! AOT variant: resolve the type path against the AOT context's owning program.
uint64_t qore_rt_cast_by_type_path_aot(QoreAOTContext* ctx, uint64_t inner_bits, const char* type_path,
    int64_t or_nothing, ExceptionSink* xsink);

uint64_t qore_rt_cast_by_type_path_throwing(uint64_t inner_bits, const char* type_path, int64_t or_nothing,
    ExceptionSink* xsink);
uint64_t qore_rt_cast_by_type_path_aot_throwing(QoreAOTContext* ctx, uint64_t inner_bits,
    const char* type_path, int64_t or_nothing, ExceptionSink* xsink);

//! AOT variant for a type path with type parameters (generic code), which are substituted with their types in the
//! current call; the code generator emits it for such a path, so that other casts make no check for them (qore#5661)
uint64_t qore_rt_cast_by_generic_type_path_aot(QoreAOTContext* ctx, uint64_t inner_bits, const char* type_path,
    int64_t or_nothing, ExceptionSink* xsink);
uint64_t qore_rt_cast_by_generic_type_path_aot_throwing(QoreAOTContext* ctx, uint64_t inner_bits,
    const char* type_path, int64_t or_nothing, ExceptionSink* xsink);

//! AOT variant for the type path of a class with type arguments, also with type parameters
/** The type is resolved once and then read from the caches of the context, except for a path with a type parameter of a
    function or method, which is resolved for each cast
*/
uint64_t qore_rt_cast_by_class_type_path_aot(QoreAOTContext* ctx, uint64_t inner_bits, const char* type_path,
    int64_t or_nothing, ExceptionSink* xsink);
uint64_t qore_rt_cast_by_class_type_path_aot_throwing(QoreAOTContext* ctx, uint64_t inner_bits,
    const char* type_path, int64_t or_nothing, ExceptionSink* xsink);

//! Switch case match: calls CaseNode::matches() which unwraps TAG_ENUM before isEqualHard()
//! \param case_node_ptr pointer to the CaseNode (cast to void* for C ABI)
//! \param switch_val_bits NaN-boxed switch value
//! \param xsink exception sink
//! \returns NaN-boxed bool result
uint64_t qore_rt_switch_case_match(const void* case_node_ptr, uint64_t switch_val_bits,
    ExceptionSink* xsink);

//! Get pointer to TLS slot cache variable for threading parent scope to exception-path handlers
//! Phase 2, Fix 2a: Used by QoreIRInterpreter to set/restore the current IR frame's slot cache
//! Returns address of thread-local pointer (cast to void** for C ABI compatibility)
void** qore_rt_get_ir_slot_cache_ptr();

//! Get pointer to the TLS dirty bitmap associated with a native IR slot cache.
//! Returns address of thread-local pointer (cast to void** for C ABI compatibility).
void** qore_rt_get_ir_slot_cache_dirty_ptr();

//! Call a closure/call reference with 0 arguments
uint64_t qore_rt_call_closure_0(uint64_t ref_bits, ExceptionSink* xsink);

//! Call a closure/call reference with 1 argument
uint64_t qore_rt_call_closure_1(uint64_t ref_bits, uint64_t arg0_bits, ExceptionSink* xsink);

//! Call a closure/call reference with N arguments (fast path, pre-evaluated args)
uint64_t qore_rt_call_closure_fast(uint64_t ref_bits, uint64_t* args, int nargs, ExceptionSink* xsink);

//! Call a closure/call reference with N arguments and consume caller-owned argument cleanup refs.
uint64_t qore_rt_call_closure_fast_consume_args(uint64_t ref_bits, uint64_t* args,
        uint64_t** arg_cleanups, int nargs, ExceptionSink* xsink);

} // extern "C"

class LocalFunctionCallReferenceNode;

//! A call through a reference to a user function whose IR the IR interpreter may run as a direct call (qore#9524)
/** Set by qore_rt_try_call_function_reference_ir() for a call that the runtime's fast call of a function reference
    admitted (see qore_rt_try_call_function_reference_t() in JITRuntime.cpp)
*/
struct QoreIRFunctionRefInlineCall {
    //! the reference
    const LocalFunctionCallReferenceNode* ref = nullptr;
    //! the explicit Program of the call (the reference's Program, which is the caller's), or nullptr
    QoreProgram* ref_pgm = nullptr;
    //! the function called
    const QoreFunction* func = nullptr;
    //! the function's single variant
    const AbstractQoreFunctionVariant* variant = nullptr;
    //! the user variant of \a variant, of the caller's Program, with IR and no native code
    const UserVariantBase* uvb = nullptr;
};

//! the outcome of qore_rt_try_call_function_reference_ir()
enum class QoreIRFunctionRefCallOutcome {
    //! nothing was done (QORE_DISABLE_IR_FUNCREF_INLINE): the caller makes the call as without that function
    //! (qore_rt_call_closure_fast() etc.)
    Miss,
    //! the call was made (or refused with an exception) as qore_rt_call_closure_fast() makes it: by the runtime's fast
    //! call of a function reference, or, if that declined it, by the generic call path; with its value in the result
    Called,
    //! the call is admitted and not made: the caller runs it as a direct call of the function in the caller's Program,
    //! or calls qore_rt_call_admitted_function_reference_ir()
    Admitted,
};

//! Makes a call of the IR interpreter through a reference to a user function as qore_rt_call_closure_fast() makes it,
//! except that an admitted call of a function of the caller's Program that has IR and no native code is left to the
//! caller (qore#9524)
/** The stack check of qore_rt_call_closure_fast(), then the runtime's fast call of a function reference
    (qore_rt_try_call_function_reference_t()) with its admission unchanged: each outcome of the admission is handled as
    there, except the one above, which is QoreIRFunctionRefCallOutcome::Admitted, with the call in \a call; a call that
    the fast call declines is made by the generic call path of qore_rt_call_closure_fast() here, so that the caller
    makes none of the checks again.  QORE_DISABLE_IR_FUNCREF_INLINE makes every call a miss, which leaves no trace.

    @param node a reference to a function (NT_FUNCREF)
    @param result the value of a call that was made (QoreIRFunctionRefCallOutcome::Called)
*/
DLLLOCAL QoreIRFunctionRefCallOutcome qore_rt_try_call_function_reference_ir(const AbstractQoreNode* node,
        uint64_t* args, int nargs, QoreIRFunctionRefInlineCall& call, uint64_t& result, ExceptionSink* xsink);

//! Makes a call admitted by qore_rt_try_call_function_reference_ir() as the runtime's fast call of a function
//! reference makes an admitted call (qore_rt_call_fast() with the reference's Program)
DLLLOCAL uint64_t qore_rt_call_admitted_function_reference_ir(const QoreIRFunctionRefInlineCall& call,
        uint64_t* args, int nargs, ExceptionSink* xsink);

//! Returns the current object, as a call through self takes it (QoreIROpcode::CheckCallTarget with no operand)
/** C++ linkage: it returns a C++ type, and only the runtime calls it; native code calls qore_rt_current_self_bits()
*/
DLLLOCAL QoreValue qore_rt_current_self_value();

//! The kinds of qore_rt_builtin_conversion_checked(): string(), int() and float()
enum : int {
    QORE_RT_BUILTIN_CONVERSION_STRING = 0,
    QORE_RT_BUILTIN_CONVERSION_INT = 1,
    QORE_RT_BUILTIN_CONVERSION_FLOAT = 2,
};

//! string(), int() or float() of a value that the builtin may not accept (QoreIROpcode::ToStringChecked etc.)
/** Sets \a rv to the conversion of a value that the builtin accepts; any other value raises the error of the builtin
    call (RUNTIME-OVERLOAD-ERROR), as with the AST interpreter (issue #5660)

    @return 0 if the value is not accepted and the error was raised, 1 with the result in \a rv, 2 with the result in
    \a rv if it holds a reference that the caller must release: a string, and an int above 48 bits, a negative NaN or a
    double in the tag-collision range (about -2.2e307 to -8.7e307), which a node holds (issue #6211)
*/
DLLLOCAL int qore_rt_builtin_conversion_checked(int kind, QoreValue val, QoreValue& rv, ExceptionSink* xsink);

//! Returns true if the builtin conversion of the given kind accepts a value of the given type
/** string(softstring), int(*softint) and float(softfloat) accept a string, an int, a float, a number, a boolean, a
    date, a char and NOTHING; int() also accepts NULL
*/
static inline bool qore_rt_builtin_conversion_accepts(int kind, qore_type_t t) {
    switch (t) {
        case NT_STRING:
        case NT_INT:
        case NT_FLOAT:
        case NT_NUMBER:
        case NT_BOOLEAN:
        case NT_DATE:
        case NT_CHAR:
        case NT_NOTHING:
            return true;
        case NT_NULL:
            return kind == QORE_RT_BUILTIN_CONVERSION_INT;
        default:
            return false;
    }
}

//! Calls the builtin conversion with a value that the checked conversion does not convert itself
/** For a value that the builtin does not accept, the call raises its error (RUNTIME-OVERLOAD-ERROR); for any other,
    the builtin's result is returned, so a type that a checked conversion does not handle costs speed, never
    correctness

    @return true with the result in \a rv, false if the builtin raised an exception
*/
DLLLOCAL bool qore_rt_builtin_conversion_call(int kind, QoreValue val, QoreValue& rv, ExceptionSink* xsink);

//! Calls the single-argument builtin function with the given qualified name (ex: \c "Qore::length") with a value
/** The builtin resolves its variant with the value, as the AST interpreter does, so a value that no variant accepts
    raises the error of the AST interpreter (RUNTIME-OVERLOAD-ERROR); the fast paths of the builtins in the compiled
    modes call it for the values that they do not handle themselves

    @return true with the result in \a rv, false if the call raised an exception
*/
DLLLOCAL bool qore_rt_builtin_function_call(const char* qualified_name, QoreValue val, QoreValue& rv,
        ExceptionSink* xsink);

//! Returns true if the function entry is a builtin function of the Qore namespace and has no user variants
/** The compiled modes take the fast path of a builtin (ex: length()) only for a call that this function is called by;
    a user or module function with the same name is called normally
*/
DLLLOCAL bool qore_rt_is_qore_builtin_function(const FunctionEntry* fe);

extern "C" {
DLLEXPORT uint64_t qore_rt_to_string_checked(uint64_t val_bits, ExceptionSink* xsink);
DLLEXPORT int64_t qore_rt_to_int_checked(uint64_t val_bits, ExceptionSink* xsink);
DLLEXPORT double qore_rt_to_float_checked(uint64_t val_bits, ExceptionSink* xsink);
DLLEXPORT uint64_t qore_rt_to_string_checked_throwing(uint64_t val_bits, ExceptionSink* xsink);
DLLEXPORT int64_t qore_rt_to_int_checked_throwing(uint64_t val_bits, ExceptionSink* xsink);
DLLEXPORT double qore_rt_to_float_checked_throwing(uint64_t val_bits, ExceptionSink* xsink);
}

//! Returns the number of exit blocks that native code runs on the thread as part of its functions
/** See qore_rt_start_inline_exit_block(); those that run in calls of their own are counted by
    @ref QoreExitBlockRunning
*/
DLLLOCAL unsigned qore_native_exit_blocks_running();

//! Returns the size of the storage of a call stack frame for qore_rt_push_native_call_frame()
DLLLOCAL size_t qore_rt_native_call_frame_size();
//! Returns the alignment of the storage of a call stack frame for qore_rt_push_native_call_frame()
DLLLOCAL size_t qore_rt_native_call_frame_align();
//! Returns the size of the storage of the context for qore_rt_push_native_function_context_v1()
DLLLOCAL size_t qore_rt_native_function_context_size();
//! Returns the alignment of the storage of the context for qore_rt_push_native_function_context_v1()
DLLLOCAL size_t qore_rt_native_function_context_align();

#endif
