/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreJIT.h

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

#ifndef _QORE_QOREJIT_H
#define _QORE_QOREJIT_H

#include <functional>
#include <pthread.h>
#include <memory>
#include <mutex>
#include <string>
#include <vector>
#include <atomic>
#include <unordered_map>
#include <unordered_set>
#include <cstdint>

#include "qore/intern/QoreTypeOwner.h"

// defined in QoreTypeInfo.h; CodeUnit holds one by std::unique_ptr, so the header does not need its definition (the
// destructor of CodeUnit is defined in QoreJIT.cpp)
class QoreTypeRefSet;
#include <thread>
#include <queue>
#include <condition_variable>

#include <qore/QoreValue.h>
#include <qore/Restrictions.h>
#include "qore/intern/qore_aot_deps.h"
#include "qore/intern/QoreForkHandlers.h"

class ExceptionSink;
class LocalVar;
class QoreIRFunction;
class AbstractQoreFunctionVariant;
class UserVariantBase;
class UserSignature;
class QoreProgram;
class QoreTypeInfo;
class StatementBlock;
class QoreStackLocation;
struct QoreTypeParamInstantiation;

#include <llvm/ExecutionEngine/Orc/LLJIT.h>
#include <llvm/Support/thread.h>

//! Stack size for threads that run LLVM compilation
/** LLVM's analyses recurse over the IR without a depth bound; ScalarEvolution in particular
    recurses once per chained affine add-recurrence through
    createSCEVIter() -> createNodeForPHI() -> createAddRecFromPHI() -> createSimpleAffineAddRec(),
    so a thread running the optimizer needs a large stack.  std::thread cannot request one and
    takes the platform default: the 8MB RLIMIT_STACK on glibc, but a fixed 128KB on musl.  128KB
    is not enough to analyze a large function, so background JIT compilation died with SIGSEGV
    inside LLVM on alpine while the identical code was fine on glibc.  Every thread qore starts
    itself already gets 8MB (STACK_SIZE in thread.cpp); LLVM compilation threads must not be the
    exception.
*/
constexpr unsigned QORE_LLVM_COMPILE_STACK_SIZE = 8 * 1024 * 1024;

//! Runs a process-wide initialization exactly once, for any number of threads
/** The first caller runs the initialization with the lock held; every other caller waits for it on the lock, and no
    caller returns before the initialization has completed.  If the initialization throws, nothing is recorded, the
    lock is released, and the exception propagates; the next caller runs it again.

    It is a mutex and a flag rather than std::call_once() or a function-local static: a child process created with
    fork() while another thread ran the initialization would wait forever for the once flag (musl, macOS), whereas
    the fork handler of the process-wide instance's mutex makes fork() wait for the initialization to finish.
*/
class QoreOnceInit {
public:
    //! the initialization
    using init_t = void (*)();

    DLLLOCAL QoreOnceInit(init_t init) : init(init) {
        assert(init);
    }

    //! Runs the initialization unless a caller has completed it; returns when it has completed
    DLLLOCAL void ensure() {
        if (done.load(std::memory_order_acquire)) {
            return;
        }
        ensureSlow();
    }

    //! Returns true if the initialization has completed
    DLLLOCAL bool isDone() const {
        return done.load(std::memory_order_acquire);
    }

    //! Returns the number of times the initialization has completed: 0 before, then always 1
    DLLLOCAL unsigned getRunCount() const {
        return run_count.load(std::memory_order_acquire);
    }

    //! Returns the mutex, for the fork handler of a process-wide instance
    DLLLOCAL std::mutex& getMutex() {
        return m;
    }

#ifdef DEBUG
    //! a test hook: called by a caller that found another caller running the initialization, before it waits for it
    std::atomic<void (*)(QoreOnceInit&)> contended_hook{nullptr};
#endif

    QoreOnceInit(const QoreOnceInit&) = delete;
    QoreOnceInit& operator=(const QoreOnceInit&) = delete;

private:
    std::mutex m;
    init_t init;
    std::atomic<bool> done{false};
    std::atomic<unsigned> run_count{0};

    DLLLOCAL void ensureSlow();
};

//! Registers every LLVM target, target MC layer, asm printer and asm parser, once for the process
/** Every use of LLVM in the library calls this first: the JIT (also on its background compile thread) and every AOT
    compilation and target listing.  LLVM's registration functions are not thread-safe: "Clients are responsible for
    ensuring that registration doesn't occur while another thread is attempting to access the registry. Typically
    this is done by initializing all targets at program startup." (llvm/MC/TargetRegistry.h,
    TargetRegistry::RegisterTarget()).  RegisterTarget() checks whether the target is registered and then links it
    at the head of the registry's list without a lock, so two threads registering the same target at once could link
    it to itself, and every later TargetRegistry::lookupTarget() looped forever (qcc compiling a module while the
    JIT's background thread initialized itself).

    All targets are registered in this one initialization and never later, so no registration can happen while
    another thread reads the registry; a cross-compilation target needs no registration of its own.
*/
DLLLOCAL void qore_llvm_initialize_targets();

//! Returns the process-wide LLVM target initialization; for tests
DLLLOCAL QoreOnceInit& qore_llvm_target_init();

//! Starts a thread with a stack large enough for LLVM compilation
/** @note llvm::thread calls the callable directly rather than with INVOKE semantics, so bind any
    member function in a lambda instead of passing a pointer-to-member.
*/
template <typename Function, typename... Args>
DLLLOCAL llvm::thread q_start_llvm_compile_thread(Function&& f, Args&&... args) {
    return llvm::thread(std::optional<unsigned>(QORE_LLVM_COMPILE_STACK_SIZE),
        std::forward<Function>(f), std::forward<Args>(args)...);
}

//! A thread with a stack large enough for LLVM compilation that reports a failure to start
/** llvm::thread calls report_fatal_error() when the thread cannot be created, which aborts the process: the tiered
    JIT starts its background compiler when a function first becomes hot, which can be when the process has no more
    threads (ex: examples/test/qore/threads/max-threads-count.qtest in a container with a pids limit), and a program
    that was running correctly in the IR tier died with "LLVM ERROR: pthread_create failed".  This thread reports
    the error instead, and the caller keeps running the code where it is.
*/
class QoreLlvmCompileThread {
public:
    DLLLOCAL QoreLlvmCompileThread() = default;

    DLLLOCAL ~QoreLlvmCompileThread() {
        assert(!started);
    }

    //! Starts the thread
    /** @return 0 for success, or the error number of pthread_create() or pthread_attr_setstacksize()
    */
    DLLLOCAL int start(std::function<void()> f);

    //! Returns true if the thread was started and has not been joined
    DLLLOCAL bool joinable() const {
        return started;
    }

    //! Waits for the thread to exit
    DLLLOCAL void join();

    //! Forgets the thread in a child process created with fork(), where it does not exist
    DLLLOCAL void abandonAfterFork() {
        started = false;
    }


private:
    pthread_t tid;
    bool started = false;
    std::function<void()> fn;

    DLLLOCAL static void* run(void* arg);

    QoreLlvmCompileThread(const QoreLlvmCompileThread&) = delete;
    QoreLlvmCompileThread& operator=(const QoreLlvmCompileThread&) = delete;
};

//! JIT-compiled function signature: takes ExceptionSink*, returns NaN-boxed QoreValue as uint64_t
using JitFunctionPtr = uint64_t (*)(ExceptionSink*);

//! Check and clear the thread-local JIT deopt flag.
//! Returns true if a JIT guard failure requested deopt to AST, or while a debugger has native frames to report (issue
//! #6602): the code that native code returns into then calls qore_jit_take_guard_deopt() and
//! qore_jit_debug_frame_return()
//! Called by evalTiered() after JIT execution returns.
DLLLOCAL bool qore_jit_deopt_requested();

//! Returns true if a JIT guard failure requested deopt to AST, and clears the request; out of line and cold
/** Called after qore_jit_deopt_requested() returned true, which it also does while a debugger has native frames to
    report
*/
DLLLOCAL bool qore_jit_take_guard_deopt();

//! raises AOT-BODY-ERROR for a call of a variant loaded from an AOT image whose native code requested a deoptimization
/** the variant has no statements that the AST interpreter could run in place of its native code, so the call cannot
    complete (qore#9381)
*/
DLLLOCAL void qore_raise_aot_no_deopt_body(const char* name, ExceptionSink* xsink);

//! raises AOT-BODY-ERROR for a call of a variant loaded from an AOT image whose native body was not bound to it
/** a parsed body always has statements (also an empty one), so a variant without native code, IR and statements has
    nothing to run, and a call that ran nothing would return as if the code had run (qore#9307, qore#9381)
*/
DLLLOCAL void qore_raise_aot_unbound_body(const char* name, ExceptionSink* xsink);

//! Makes the function exit event of a native frame that returns, if it was running when a debugger attached
/** Called by the C++ code that native code returns into after qore_jit_deopt_requested() returned true, while the
    frame is the top of the call stack (issue #6602); the debugger gets a copy of the result \a val and cannot change
    it.  Out of line and cold.

    @param uvb the variant whose native code returned
    @param val the result of the native code
    @param deopt true if the call was deoptimized: the AST interpreter made the exit event

    A frame that ends with an exception makes its exit event with no value at the next event of the debugger in the
    thread, as the AST and IR interpreters make it when the exception leaves the frame
*/
DLLLOCAL void qore_jit_debug_frame_return(const UserVariantBase* uvb, const QoreValue& val, bool deopt,
        ExceptionSink* xsink);

//! Clears the deopt request, keeping the check of the native returns for the native frames that are still running
/** For code that runs native code that has no exit event of its own (top-level code, background helpers)

    @return true if a JIT guard failure requested deopt to AST
*/
DLLLOCAL bool qore_jit_clear_deopt_request();

//! Requests the check of the native returns of the thread (qore_jit_deopt_requested()) for a debugger that attached
DLLLOCAL void qore_jit_request_debug_frame_return();

//! Returns the thread's count of the frames of all Programs that were running when a debugger attached and have not
//! made their exit events yet; the native returns keep being checked while it is not zero
/** The count is changed through the pointer, also when the data of a Program in the thread is deleted in another
    thread
*/
DLLLOCAL std::atomic<int>* qore_jit_debug_frame_count();

//! Returns the block of a call stack location of native code (a native entry or a direct native call), else nullptr
/** @param tag if true, the location is tagged as running when a debugger attached (see qore_rt_native_frame_tagged())
*/
DLLLOCAL const StatementBlock* qore_rt_native_frame_block(const QoreStackLocation* loc, bool tag);

//! Returns true if a call stack location of native code is the one tagged by qore_rt_native_frame_block()
/** A frame pushed later at the same address is not tagged
*/
DLLLOCAL bool qore_rt_native_frame_tagged(const QoreStackLocation* loc);

//! Info about a batch callee for LLVM lowering (Approach B: direct LLVM arg passing).
//! Used by QoreIRToLLVM to decide how to emit CallDirect instructions.
enum class BatchCalleeParamKind : uint8_t {
    Boxed = 0,
    NativeInt = 1,
    NativeFloat = 2,
    NativeBool = 3,
};

enum class BatchCalleeReturnKind : uint8_t {
    Boxed = 0,
    NativeInt = 1,
    NativeFloat = 2,
    NativeBool = 3,
};

//! Exact runtime kind of a proven assigned boxed return value.
//!
//! This enum is serialized in AOT symbol indexes; append new values only.
enum class BatchCalleeBoxedReturnKind : uint8_t {
    Unknown = 0,
    String = 1,
    List = 2,
    Hash = 3,
    Binary = 4,
    Date = 5,
    Object = 6,
    Number = 7,
};

enum class AOTScalarLeafKind : uint8_t {
    None = 0,
    IntBinary = 1,
    FloatBinary = 2,
    IntAffine = 3,
    IntSelectLhsIfTrue = 4,
    IntSelectRhsIfTrue = 5,
    IntAffineSelect = 6,
};

struct AOTScalarLeafInfo {
    AOTScalarLeafKind kind = AOTScalarLeafKind::None;
    uint16_t opcode = 0;
    int8_t lhs_param = -1;
    int8_t rhs_param = -1;
    int64_t lhs_int = 0;
    int64_t rhs_int = 0;
    double lhs_float = 0.0;
    double rhs_float = 0.0;
    int64_t true_scale = 0;
    int64_t true_offset = 0;
    int64_t false_scale = 0;
    int64_t false_offset = 0;
};

enum class AOTIntExpressionNodeKind : uint8_t {
    Param = 1,
    Constant = 2,
    Add = 3,
    Sub = 4,
    Mul = 5,
    And = 6,
    Or = 7,
    Xor = 8,
    Eq = 9,
    Ne = 10,
    Lt = 11,
    Le = 12,
    Gt = 13,
    Ge = 14,
    Select = 15,
    ListSize = 16,
    StringSize = 17,
    StringLength = 18,
    StringStartsWith = 19,
    StringEndsWith = 20,
    StringContains = 21,
    StringFind = 22,
    StringRFind = 23,
    Div = 24,
    Mod = 25,
    Shl = 26,
    Shr = 27,
    Neg = 28,
    HashKeyInt = 29,
    HashKeyStringSize = 30,
    HashKeyStringLength = 31,
};

constexpr size_t QORE_AOT_INT_EXPRESSION_MAX_NODES = 64;

//! One topologically ordered node in a bounded pure native-integer or boolean expression.
struct AOTIntExpressionNodeInfo {
    AOTIntExpressionNodeKind kind = AOTIntExpressionNodeKind::Constant;
    uint8_t lhs = UINT8_MAX;
    uint8_t rhs = UINT8_MAX;
    uint8_t third = UINT8_MAX;
    int8_t param = -1;
    int64_t constant = 0;
    std::string key;
};

//! Bounded pure native-integer or boolean expression; the last node is the result.
struct AOTIntExpressionInfo {
    std::vector<AOTIntExpressionNodeInfo> nodes;

    explicit operator bool() const {
        return !nodes.empty();
    }
};

enum class AOTFloatExpressionNodeKind : uint8_t {
    Param = 1,
    Constant = 2,
    Add = 3,
    Sub = 4,
    Mul = 5,
    Div = 6,
    Neg = 7,
    BoolParam = 8,
    //! Select a float value; lhs is the condition, rhs the true value, and param the false value.
    Select = 9,
    HashKeyFloat = 10,
};

constexpr size_t QORE_AOT_FLOAT_EXPRESSION_MAX_NODES = 64;

//! One topologically ordered node in a bounded pure native-float expression.
struct AOTFloatExpressionNodeInfo {
    AOTFloatExpressionNodeKind kind = AOTFloatExpressionNodeKind::Constant;
    uint8_t lhs = UINT8_MAX;
    uint8_t rhs = UINT8_MAX;
    int8_t param = -1;
    double constant = 0.0;
    std::string key;
};

//! Bounded pure native-float expression; the last node is the result.
struct AOTFloatExpressionInfo {
    std::vector<AOTFloatExpressionNodeInfo> nodes;

    explicit operator bool() const {
        return !nodes.empty();
    }
};

struct AOTFixedHashRemapInfo {
    std::vector<std::string> input_keys;
    std::vector<std::string> output_keys;
    const QoreTypeInfo* result_type_info = nullptr;

    explicit operator bool() const {
        return input_keys.size() == 2 && output_keys.size() == 2;
    }
};

enum class AOTStringOpKind : uint8_t {
    None = 0,
    Size = 1,
    Length = 2,
    StartsWith = 3,
    EndsWith = 4,
    Contains = 5,
    Find = 6,
    RFind = 7,
    Substr = 8,
    Concat = 9,
    Concat3 = 10,
    IntToString = 11,
};

struct AOTStringOpInfo {
    AOTStringOpKind kind = AOTStringOpKind::None;
    int8_t base_param = -1;
    int8_t arg0_param = -1;
    int8_t arg1_param = -1;

    explicit operator bool() const {
        return kind != AOTStringOpKind::None;
    }
};

enum class AOTStringExpressionNodeKind : uint8_t {
    StringParam = 1,
    IntParam = 2,
    StringConstant = 3,
    IntConstant = 4,
    IntToString = 5,
    Concat = 6,
    Substr = 7,
    HashKeyString = 8,
};

constexpr size_t QORE_AOT_STRING_EXPRESSION_MAX_NODES = 64;

//! One topologically ordered node in a bounded typed string expression.
struct AOTStringExpressionNodeInfo {
    AOTStringExpressionNodeKind kind = AOTStringExpressionNodeKind::StringConstant;
    uint8_t lhs = UINT8_MAX;
    uint8_t rhs = UINT8_MAX;
    uint8_t third = UINT8_MAX;
    int8_t param = -1;
    int64_t int_constant = 0;
    std::string string_constant;
};

//! Bounded typed string expression; the last node is the result.
struct AOTStringExpressionInfo {
    std::vector<AOTStringExpressionNodeInfo> nodes;

    explicit operator bool() const {
        return !nodes.empty();
    }
};

enum class AOTCollectionOpKind : uint8_t {
    None = 0,
    ListSize = 1,
    ListIndex = 2,
    HashKeyInt = 3,
    HashKeyBoxed = 4,
};

struct AOTCollectionOpInfo {
    AOTCollectionOpKind kind = AOTCollectionOpKind::None;
    int8_t base_param = -1;
    int8_t index_param = -1;
    bool string_index_char = false;
    std::string key;

    explicit operator bool() const {
        return kind != AOTCollectionOpKind::None;
    }
};

enum class AOTAggregateReturnKind : uint8_t {
    None = 0,
    FixedList = 1,
    FixedHash = 2,
};

enum class AOTAggregateReturnValueKind : uint8_t {
    Parameter = 0,
    IntConstant = 1,
    FloatConstant = 2,
    BoolConstant = 3,
    Unknown = 4,
    IntParamAddConstant = 5,
    FloatParamAddConstant = 6,
    IntParamSelect = 7,
    FloatParamSelect = 8,
    BoolParamSelect = 9,
    IntParamBinary = 10,
    IntParamMulConstant = 11,
    BoolIntParamCompare = 12,
};

struct AOTAggregateReturnValueInfo {
    AOTAggregateReturnValueKind kind =
        AOTAggregateReturnValueKind::Unknown;
    int8_t param = -1;
    int64_t int_value = 0;
    double float_value = 0.0;
};

struct AOTAggregateReturnSelectInfo {
    uint8_t value_index = 0;
    int8_t condition_param = -1;
    AOTAggregateReturnValueInfo true_value;
    AOTAggregateReturnValueInfo false_value;
};

//! Fresh fixed aggregate whose values are native parameters, scalar constants,
//! bounded parameter expressions, or unknown when only the side-effect-free
//! aggregate shape is summarized.
struct AOTAggregateReturnInfo {
    AOTAggregateReturnKind kind = AOTAggregateReturnKind::None;
    std::vector<int8_t> value_params;
    std::vector<AOTAggregateReturnValueKind> value_kinds;
    std::vector<int64_t> value_ints;
    std::vector<double> value_floats;
    std::vector<std::string> keys;
    int8_t shape_condition_param = -1;
    uint8_t shape_true_size = 0;
    uint8_t shape_false_size = 0;
    std::vector<AOTAggregateReturnSelectInfo> value_selects;

    explicit operator bool() const {
        return kind != AOTAggregateReturnKind::None;
    }

    bool hasConditionalShape() const {
        return shape_condition_param >= 0;
    }
};

enum class AOTComposedIntSourceKind : uint8_t {
    None = 0,
    ListSize = 1,
    StringSize = 2,
    StringLength = 3,
};

//! Bounded affine composition of one typed size/length source and one int parameter.
struct AOTComposedIntInfo {
    AOTComposedIntSourceKind source_kind = AOTComposedIntSourceKind::None;
    int8_t base_param = -1;
    int8_t value_param = -1;
    int64_t source_scale = 0;
    int64_t value_scale = 0;
    int64_t offset = 0;

    explicit operator bool() const {
        return source_kind != AOTComposedIntSourceKind::None;
    }
};

//! Bounded affine expression over one native int argument and one captured int lvalue.
struct AOTContextIntInfo {
    int8_t value_param = -1;
    int32_t local_slot = -1;
    int64_t value_scale = 0;
    int64_t context_scale = 0;
    int64_t offset = 0;

    explicit operator bool() const {
        return local_slot >= 0;
    }
};

//! Bounded affine expression over one native int argument and one global int lvalue.
struct AOTGlobalIntInfo {
    int8_t value_param = -1;
    int32_t global_slot = -1;
    int64_t value_scale = 0;
    int64_t global_scale = 0;
    int64_t offset = 0;

    explicit operator bool() const {
        return global_slot >= 0;
    }
};

struct BatchCalleeInfo {
    std::string name;                    //!< Standard entry function name
    std::string call_ref_path;           //!< Canonical Qore function path for exact call-reference dispatch
    QoreProgram* pgm = nullptr;          //!< Owning Program of the callee variant (qore#8246)
    bool single_variant_function = false; //!< True when call_ref_path names exactly one function variant
    bool approach_b_eligible = false;    //!< True if fast entry exists
    //! True if the callee has a reference parameter fast entry (issue #7271)
    /** A callee that has no fast entry (approach_b_eligible is false) only because parameters of a reference type are
        not private to its body has a fast entry named fast_name that takes its other parameters as arguments and
        reads and writes its reference parameters through the runtime stack, as its normal entry does: a call binds
        them there first (qore_rt_bind_fast_entry_ref_params()) and releases them once the fast entry has returned
        (qore_rt_unbind_fast_entry_ref_params()).  The fast entry takes an argument for every parameter, which it
        ignores for a reference parameter.  Only the calls that bind the reference parameters call it: every other
        use of a fast entry checks approach_b_eligible.
    */
    bool ref_fast_entry = false;
    bool generic_specialized_fast_entry = false; //!< Fast entry is valid only for specialization_key
    bool local_method_takes_args = false; //!< A locally lowered method with a parameter that takes its argument over
    bool guarded_method_entry = false; //!< Local owning entry that requires the declaring method context
    //! Final static same-Program owning method whose body cannot observe the method context when its arguments
    //! are proven destructor-free at the call site (qore#7043)
    bool context_unobservable_owning_static = false;
    bool implicit_self_method = false;   //!< Fast entry reuses the caller's self/class context
    bool receiver_context_fast_entry = false; //!< Exact-class dot calls install the receiver and use the method's AOT context
    bool context_independent_fast_entry = false; //!< True if fast entry does not require its own AOT context
    //! True if the body of the JIT fast entry does not observe the object and class context it runs in, so that a
    //! direct native call need not switch to the callee's (QoreIRToLLVM::nativeCallNeedsFunctionContext())
    bool context_free_body = false;
    bool may_invalidate_external_caches = true; //!< Callee can mutate caller-visible runtime state
    bool may_modify_runtime_locals = true; //!< Callee can change unknown caller-visible runtime local slots
    std::vector<const void*> modified_runtime_locals; //!< Exact modified locals when effects are known
    bool never_returns_nothing = false; //!< Every normal return has an assigned non-NOTHING value
    //! The declared return type rejects NOTHING, so a return statement that returns none raises an error; set with
    //! a summary whose value can be NOTHING (collection_op)
    bool return_rejects_nothing = false;
    BatchCalleeReturnKind return_kind = BatchCalleeReturnKind::Boxed; //!< Fast-entry return ABI
    BatchCalleeBoxedReturnKind boxed_return_kind = BatchCalleeBoxedReturnKind::Unknown;
        //!< Exact body-proven boxed runtime kind
    std::string fast_name;               //!< Fast entry function name (if eligible)
    std::string fast_contract_hash;      //!< Native fast-call ABI/effect contract hash
    bool preloaded_fast_entry = false;   //!< fast_name came from an immutable sibling artifact
    //! The callee is a function of another AOT module (qore#6035): its fast entry is called through the pointer that
    //! the module registered (qore_rt_try_get_cross_module_fast_entry(), which falls back to the runtime call path),
    //! in the module's Program; only the fast-entry ABI is taken from the module's symbol index, never a body
    //! summary or effect fact, which the module, a separate image, can change without this one being rebuilt
    bool cross_module = false;
    //! The body contract fields (hash and dependency rows) came from a sibling artifact's symbol index; they
    //! describe that artifact as it was built and are never recomputed from this compilation's state
    bool preloaded_body_contract = false;
    std::string specialization_key;      //!< Concrete generic receiver/type-argument tuple
    const QoreTypeInfo* specialization_receiver_type_info = nullptr; //!< Parse-owned concrete receiver
    const QoreTypeParamInstantiation* specialization_type_param_instantiation = nullptr; //!< Parse-owned concrete args
    unsigned num_params = 0;             //!< Number of parameters
    std::vector<BatchCalleeParamKind> param_kinds; //!< Fast-entry parameter ABI kinds
    std::vector<uint8_t> param_rejects_nothing; //!< True for params that cannot accept NOTHING
    //! The values that each param's type takes as no value and that its argument is checked for before the fast
    //! entry is called (QoreFastEntryDeadValueCheck flags, qore#7760): a deleted object for a type that can take an
    //! object, a class type too (qore#7779), a list or hash freed under a weak reference for a type that can take one
    //! (@ref auto and an untyped param keep both); computed from the signature, not stored in an AOT binary: empty if
    //! not known, when every argument that can be such a value is checked
    std::vector<uint8_t> param_dead_value_checks;
    std::vector<uint8_t> param_noescape; //!< Boxed params that can remain borrowed for the call
    std::vector<uint8_t> param_may_modify; //!< Params rebound or mutated inside the callee
    std::vector<const LocalVar*> capture_locals; //!< Read-only scalar captures passed to fast entries
    std::vector<BatchCalleeParamKind> capture_kinds; //!< Native capture ABI kinds
    AOTScalarLeafInfo scalar_leaf;       //!< Importable pure scalar body summary
    AOTIntExpressionInfo int_expression; //!< Importable bounded pure native-int/bool expression
    AOTFloatExpressionInfo float_expression; //!< Importable bounded pure native-float expression
    //! the public overrides of a unary int or float method that AOT code calls inline behind a guard of the receiver's
    //! class (at most 3, each with a pure body summary in this compilation; #5578 step 5a-1, see
    //! collectAOTScalarOverrides())
    std::vector<const AbstractQoreFunctionVariant*> scalar_overrides;
    AOTFixedHashRemapInfo fixed_hash_remap; //!< Importable two-key hash remap body
    AOTStringOpInfo string_op;            //!< Importable encoding-aware string operation
    AOTStringExpressionInfo string_expression; //!< Importable bounded typed string expression
    AOTCollectionOpInfo collection_op;    //!< Importable typed collection operation
    AOTAggregateReturnInfo aggregate_return; //!< Importable fresh fixed aggregate result
    int8_t forwarded_return_param = -1;   //!< Pure direct return parameter in the generic declared ABI
    int8_t boxed_return_param = -1;       //!< Direct boxed return parameter, or -1
    AOTComposedIntInfo composed_int;       //!< Importable bounded size/length expression
    AOTContextIntInfo context_int;         //!< Importable affine captured-int expression
    AOTGlobalIntInfo global_int;           //!< Importable affine global-int expression
    std::string object_getter_member;     //!< Exact final-object getter member name
    std::vector<std::string> object_constructor_members; //!< Members assigned from constructor parameters
    std::vector<int8_t> object_constructor_params; //!< Constructor parameter for each assigned member
    std::string object_set_get_member;    //!< Exact guarded object member assignment-return name
    int8_t object_set_get_param = -1;     //!< Parameter assigned by object_set_get_member
    std::string object_compound_get_member; //!< Exact guarded object member compound-return name
    int8_t object_compound_get_param = -1;  //!< RHS parameter for object_compound_get_member
    uint8_t object_compound_get_op = 0;      //!< LVCompoundOp value
    //! Source files whose lowered bodies contributed to this entry's imported
    //! summary or fast-entry contract. Entries are sorted and duplicate-free.
    std::vector<std::string> body_dependency_files;
    std::string body_contract_qore_path;
    std::string body_contract_source_file;
    std::string body_contract_hash;
    std::vector<QoreAOTBodyContractDependency> body_contract_dependencies;
    //! The location of the body (qore_ir_get_body_location()) of a function of the same compilation, which AOT code
    //! that a call of it without a call target (QoreIRToLLVM::emitPushAotInlineCallFrame()) runs inline at; no line
    //! if unknown, as for an imported function, whose body location the runtime takes from its own image
    std::string body_loc_file;
    int32_t body_loc_start_line = 0;
    int32_t body_loc_end_line = 0;

    bool hasImportableBodySummary() const {
        return scalar_leaf.kind != AOTScalarLeafKind::None
            || static_cast<bool>(int_expression)
            || static_cast<bool>(float_expression)
            || static_cast<bool>(fixed_hash_remap)
            || static_cast<bool>(string_op)
            || static_cast<bool>(string_expression)
            || static_cast<bool>(collection_op)
            || static_cast<bool>(aggregate_return)
            || forwarded_return_param >= 0 || boxed_return_param >= 0
            || static_cast<bool>(composed_int)
            || static_cast<bool>(context_int)
            || static_cast<bool>(global_int)
            || !object_getter_member.empty()
            || !object_constructor_members.empty()
            || !object_set_get_member.empty()
            || !object_compound_get_member.empty();
    }

    bool hasBodyEffectContract() const {
        return !may_invalidate_external_caches
            || !may_modify_runtime_locals
            || !modified_runtime_locals.empty()
            || never_returns_nothing
            || boxed_return_kind != BatchCalleeBoxedReturnKind::Unknown
            || std::find(param_noescape.begin(), param_noescape.end(), 1)
                != param_noescape.end()
            || std::find(param_may_modify.begin(), param_may_modify.end(), 0)
                != param_may_modify.end();
    }

    bool hasBodyContract() const {
        return approach_b_eligible || hasImportableBodySummary()
            || hasBodyEffectContract();
    }
};

//! Returns the location of the body of a function: the location of its first return statement, or of its first
//! located instruction if it has none, which is where a summary of the body runs; nullptr if it has none or the
//! compilation is cancelled
DLLLOCAL const QoreProgramLocation* qore_ir_get_body_location(const QoreIRFunction& func);

//! Returns true if the body of a function does not observe the object and class context it runs in
/** The analysis of AOT context-independent fast entries (only scalar operations on its private locals), for a body
    that makes no calls
*/
DLLLOCAL bool qore_ir_body_is_context_free(const AbstractQoreFunctionVariant* variant, const QoreIRFunction& ir_func);

//! Returns true if a native entry of a closure body can take the values of the variables it captures as parameters
/** \a captures are the read-only scalar captured variables of the closure
    (qore_ir_get_readonly_scalar_closure_captures()), which the caller reads when it makes the call, instead of the
    closure's code, which reads each at its use.  That is the same only if nothing that the body runs can write one of
    them or order the call against another thread: the body is free of its context with the captured variables as
    its own (qore_ir_body_is_context_free(): only scalar operations on its private locals), so it runs no other code.
    A body that makes a call (a function that writes a top-level local that the closure captures, a closure that
    writes a local of its owner) reads the variables at their use (qore#9688).  JIT batch closures (the native closure
    call) and the call-reference entries of AOT closures (with qore_aot_closure_body_admits_entry_captures()) use it.
*/
DLLLOCAL bool qore_ir_closure_body_takes_captures_by_value(const AbstractQoreFunctionVariant* variant,
        const QoreIRFunction& ir_func, const std::vector<const LocalVar*>& captures);

//! Returns true if the body of a function runs without an object and a class in every call path: a plain function
//! that is not a closure
DLLLOCAL bool qore_ir_function_runs_without_context(const QoreIRFunction& ir_func);

//! Marks the batch callees whose fast-entry bodies do not observe the object and class context they run in
/** Sets BatchCalleeInfo::context_free_body for each callee with a fast entry (approach_b_eligible) whose body the
    analysis of AOT context-independent fast entries proves free of the caller's context: only scalar operations on
    its private locals and direct calls to other such callees (see QoreIRToLLVM::nativeCallNeedsFunctionContext()).
*/
DLLLOCAL void qore_ir_resolve_context_free_fast_entries(
        const std::vector<std::pair<const AbstractQoreFunctionVariant*, const QoreIRFunction*>>& functions,
        std::unordered_map<const AbstractQoreFunctionVariant*, BatchCalleeInfo>& batch_callees);

//! Populate conservative interprocedural summaries for a batch of lowered
//! functions. The function pointers remain owned by the caller.
DLLLOCAL bool qore_ir_resolve_batch_function_summaries(
        const std::vector<std::pair<const AbstractQoreFunctionVariant*,
            const QoreIRFunction*>>& functions,
        std::unordered_map<const AbstractQoreFunctionVariant*,
            BatchCalleeInfo>& batch_callees,
        bool collect_body_dependency_provenance = false, bool preserve_debug_calls = false);

//! Fuse exact fixed aggregate return projections in an owned compilation IR.
DLLLOCAL size_t qore_ir_fuse_batch_aggregate_return_projections(
        QoreIRFunction& func,
        const std::unordered_map<const AbstractQoreFunctionVariant*,
            BatchCalleeInfo>& batch_callees);

//! Derive fast-entry parameter ABI kinds from lowered IR local metadata.
DLLLOCAL std::vector<BatchCalleeParamKind> qore_ir_get_fast_entry_param_kinds(
        const QoreIRFunction& ir_func, const UserSignature* sig);

//! Return true when a parameter can remain private to a direct fast entry.
//! Unused parameters qualify even though they have no LoadLocal/StoreLocal
//! instruction and therefore are not present in ir_only_locals.
DLLLOCAL bool qore_ir_fast_entry_param_is_private(
        const QoreIRFunction& ir_func, const LocalVar* local);

//! Return true when a parameter is one that the callers of a reference parameter fast entry bind on the runtime stack
//! (BatchCalleeInfo::ref_fast_entry): a parameter of a reference type that no closure captures, which the body
//! reads and writes through the runtime stack (issue #7271)
DLLLOCAL bool qore_ir_fast_entry_param_is_runtime_reference(const LocalVar* local);

//! Clears the NOTHING checks of the arguments of the parameters of a reference parameter fast entry that its callers
//! bind on the runtime stack: the binding checks them as the fast call paths do (issue #7271)
DLLLOCAL void qore_ir_clear_runtime_reference_param_nothing_checks(const AbstractQoreFunctionVariant* variant,
        BatchCalleeInfo& info);

//! Derive a stable typed call ABI from exact declared parameter types.  Unlike
//! fast-entry kinds, these kinds do not depend on one lowered body and can be
//! reconstructed independently by an AOT closure caller and its dispatcher.
DLLLOCAL std::vector<BatchCalleeParamKind> qore_ir_get_signature_param_kinds(
        const UserSignature* sig);

//! Return the native ABI kind for an exact, non-optional scalar local.
DLLLOCAL BatchCalleeParamKind qore_ir_get_scalar_local_kind(const LocalVar* local);

//! Derive fast-entry parameter NOTHING rejection metadata from the signature.
//! The result is always complete: a 0 element means that the parameter takes NOTHING (qore#9787).
DLLLOCAL std::vector<uint8_t> qore_ir_get_fast_entry_param_rejects_nothing(
        const UserSignature* sig, const QoreIRFunction* ir_func = nullptr);

//! The values that a fast-entry param's type takes as no value (BatchCalleeInfo::param_dead_value_checks)
enum QoreFastEntryDeadValueCheck : uint8_t {
    QFE_DEAD_OBJECT = 1 << 0,     //!< a deleted object
    QFE_FREED_CONTAINER = 1 << 1, //!< a list or hash freed under a weak reference
};

//! Derive the values that the params of a fast entry take as no value (BatchCalleeInfo::param_dead_value_checks)
DLLLOCAL std::vector<uint8_t> qore_ir_get_fast_entry_param_dead_value_checks(
        const UserSignature* sig, const QoreIRFunction* ir_func = nullptr);

//! Derive the fast-entry return ABI from the exact declared return type and
//! assigned-state summary.  A native ABI is never selected for a return that
//! can be NOTHING.
DLLLOCAL BatchCalleeReturnKind qore_ir_get_fast_entry_return_kind(
        const AbstractQoreFunctionVariant* variant, bool never_returns_nothing,
        const QoreIRFunction* ir_func = nullptr);

//! Decides the compile cost budget for functions of the given sizes, in LLVM instructions (qore#8296)
/** The decision of the JIT for a module whose defined functions have these sizes (see
    QoreJIT::getMaxJITLLVMInstructions()): returns true if they may be compiled natively with \a budget (0: no limit)
    at \a opt_level; \a effective is set to their effective size (the smallest size of one function whose cost is at
    least theirs) and \a in_range to true, or \a in_range to false if no budget admits them.  For the tests
    (dbg_jit_budget_check())
*/
DLLLOCAL bool qore_jit_budget_check_sizes(const std::vector<uint64_t>& sizes, int opt_level, uint64_t budget,
    uint64_t& effective, bool& in_range);

//! Estimates the size of \a func compiled whole that the JIT's size budget is checked on (qore#10101)
/** Estimates from the Qore IR alone, before LLVM lowering, the effective size that
    QoreJIT::getMaxJITLLVMInstructions() compares against: real lowered LLVM instructions plus any excess
    exit-cleanup PHI operands (QoreIRToLLVM::ExitPhiInputsAttr).  Used by jit_split_candidate() to split clearly
    over-budget functions on their first promotion without a wasted whole-function lowering attempt; a function whose
    estimate does not exceed the budget is still checked after lowering as before.  The estimate is meant to be low, but
    it is no bound: a small function can be smaller than its estimate, so it must not refuse a compile.
*/
DLLLOCAL size_t qore_jit_estimate_llvm_size(const QoreIRFunction& func);

//! A call-reference adapter defined by a batch module (qore#5725): the fields of a QoreJITCallRefEntry but its
//! standard entry, which QoreJIT::publishCallRefEntry() gives it
struct QoreJITCallRefAdapter {
    //! the adapter (QoreJITCallRefEntry::fn_t)
    void* fn = nullptr;
    //! the number of parameters
    uint8_t nparams = 0;
    //! the kind of the value that the adapter returns (BatchCalleeReturnKind)
    uint8_t ret_kind = 0;
    //! see QoreJITCallRefEntry::context_free_body
    bool context_free_body = false;
    //! see QoreJITCallRefEntry::refuses_given_args
    bool refuses_given_args = false;
    //! see QoreJITCallRefEntry::real_ref_params
    uint16_t real_ref_params = 0;
    //! the kind of each parameter (BatchCalleeParamKind)
    uint8_t kinds[15] = {};
};

class QoreJIT {
public:
    enum class DeoptPolicy {
        FallbackToInterpreter,
        DisableJit,
    };

    //! The phases of the in-progress background compile; see waitForBgCompileQueue(QoreProgram*)
    enum class BgCompilePhase {
        //! lowers the Qore IR to LLVM IR, reading the IR, types and callees of the Programs: teardown waits
        Lowering,
        //! optimizes the self-contained LLVM module, generates and emits its code: teardown detaches the compile
        Llvm,
        //! publishes the result to the variants (no LLVM code runs): teardown waits
        Installing,
        //! a teardown detached the compile in the LLVM phase: its result is discarded when that phase ends
        Detached,
    };

    //! The points where a test can stop the background compile thread (debug builds only; see dbgHoldBgCompile())
    enum class BgCompileHoldPoint {
        //! at the start of the lowering phase, before any Program data is read
        Lowering,
        //! at the start of the LLVM phase, before the module is optimized
        Llvm,
        //! at the end of the LLVM phase, after the code was generated and looked up, before the result is published
        //! or discarded
        Commit,
        //! in the installing phase, before the result is published to the variants
        Install,
        //! at the end of a compile, before the compile in progress is cleared (finishBgCompileWork(), qore#7831)
        Finish,
        //! at the end of a compile, after the compile in progress is cleared: the compile thread still holds the
        //! compile lock, and the work is still counted as active, so that the compiler is not idle (qore#8653)
        Done,
        //! the number of hold points: not a hold point; it stays last (the sizes of the tables indexed by a hold point)
        Count,
    };

    //! Returns the process-wide JIT
    /** It is created by init() when the library is initialized
    */
    static QoreJIT& instance();

    //! Creates the process-wide JIT; called once when the library is initialized
    /** It is created then, with no other thread running, so that its fork handlers (see QoreForkHandlers.h) are
        registered while no lock is held; it creates no LLVM objects before the first compilation
    */
    static void init();

    bool isEnabled() const;
    bool initialize(std::string& error);
    bool canJit(int64 parse_options, std::string& reason) const;

    //! Compile an IR function to native code and cache the result.
    //! Returns true on success; on failure, sets error message.
    bool compileFunction(const QoreIRFunction& func, std::string& error,
            void* deopt_counter = nullptr);

    //! Batch-compile a root function and its direct callees into a shared LLVM module.
    //! This enables LLVM cross-function inlining and optimization.
    //! The callee_map maps variant → (IR function, deopt counter) for each callee.
    //! Returns true on success; on failure, sets error message.
    struct BatchCallee {
        const QoreIRFunction* ir_func;
        void* deopt_counter;
        const AbstractQoreFunctionVariant* variant;
        QoreProgram* pgm = nullptr;          //!< Owning Program of the callee variant (qore#8246)
        bool approach_b_eligible = false;    //!< True if callee can use direct LLVM arg passing
        unsigned num_params = 0;             //!< Number of parameters (for fast entry signature)
        bool batch_only = false;              //!< Do not publish or promote this internal callee
        std::vector<const LocalVar*> capture_locals; //!< Explicit read-only closure captures
        //! True if the callee can have a reference parameter fast entry (see BatchCalleeInfo::ref_fast_entry)
        bool ref_fast_entry = false;
    };
    bool compileFunctionBatch(const QoreIRFunction& root_func, std::string& error,
            void* root_deopt_counter,
            const std::vector<BatchCallee>& callees);

    //! Look up a previously compiled function by name.
    //! Returns nullptr if not found.
    JitFunctionPtr lookupFunction(const std::string& name) const;

    //! Compile and execute, falling back to IR interpreter on failure.
    /** @param pgm the Program that the function runs in, the current Program of the thread, which the IR interpreter
        runs it with
    */
    bool executeWithFallback(const QoreIRFunction& func, QoreValue& return_value, ExceptionSink* xsink,
            std::string& error, QoreProgram* pgm,
            const std::unordered_set<const LocalVar*>* pre_instantiated = nullptr);
    //! Permanently stop and drain the background compiler without releasing executable code.
    /** Shutdown callbacks can still execute hot Qore functions after compilation must stop.  This
        phase makes queued IR safe for Program teardown while keeping every published native entry
        point valid until the owning functions have been destroyed.

        A compile in progress is awaited only while it reads Program data (see waitForBgCompileQueue(QoreProgram*));
        one in the LLVM phase is detached, and its thread is not joined here.  A detached compile skips the optional
        passes of the LLVM pipeline and ends before its code generation (or after the code generation in progress), so
        that shutdown(), which qore_cleanup() calls at its end, waits for its thread only briefly (issue #6296).  A
        process that ends without qore_cleanup() ends with \c _exit() if the thread still runs at the end
        (exitQuickly(), called by qore_fork_child_quick_exit()), or the \c atexit() handler of the library waits for it
        (joinAbandonedCompileThread()), as \c exit() would destroy LLVM's static objects under it.
    */
    void stopBackgroundCompiler();

    //! Returns true if the process must end without running exit-time handlers; called at the end of the process
    /** True if stopBackgroundCompiler() left a compile running in LLVM and it still runs, which happens only in a
        process that ends without qore_cleanup() (which waits for the compile: finishDetachedCompile()): \c exit() would destroy
        LLVM's static objects under it, so the process ends with \c _exit() (see qore_fork_child_quick_exit()).  If the
        compile thread has finished, it is joined, and the process can exit normally.
    */
    static bool exitQuickly();

    //! Waits for a compile thread that stopBackgroundCompiler() left running, if any, to end
    /** Called by shutdown(), and by the \c atexit() handler of the library for a process that exits without
        qore_cleanup() or qore_fork_child_quick_exit(): it waits for LLVM, so that the static objects of LLVM destroyed
        after the handler are not destroyed under the compile.  Function-local statics that LLVM creates during its
        first compile are destroyed before the handler, so a process should call qore_cleanup() before it exits.
    */
    void joinAbandonedCompileThread();

#ifdef DEBUG
    //! The exit status of a process that joinAbandonedCompileThread() ends because a test hook holds the compile
    static constexpr int QORE_JIT_DBG_HELD_AT_EXIT_STATUS = 86;

    //! Test hook: ends the process if the abandoned compile is held at a debug hold point that nothing releases
    /** joinAbandonedCompileThread() would then wait forever: the process writes the reason to \c stderr, flushes the
        standard I/O streams and ends with \c _exit() and QORE_JIT_DBG_HELD_AT_EXIT_STATUS.  A process ends this way
        when it calls \c exit() without qore_cleanup() while a test holds a compile in LLVM (qore_cleanup() lets a held
        compile go: see dbgReleaseBgCompileHolds()), so that a test of that path fails at once instead of hanging.
    */
    DLLLOCAL void dbgExitIfAbandonedCompileHeld() noexcept;
#endif

    //! Waits for a detached compile that stopBackgroundCompiler() left running, if any (issue #6296)
    /** The compile skips what it can of LLVM (see stopBackgroundCompiler()), so the wait is short.  A compile held at a
        debug hold point is let go first.  Called by shutdown() before it releases the engine, and by qore_cleanup()
        when it leaves the library to a foreign thread, which keeps the engine, so that no compile is in LLVM when
        qore_cleanup() returns.

        @return true if a detached compile was waited for
    */
    bool finishDetachedCompile();

    //! Releases the LLVM execution engine, its code and the caches (see shutdown())
    void releaseEngine();

    //! Stop compilation and release the LLVM execution engine.
    /** Every UserVariantBase that can call a published native entry point must already be destroyed
        before this function is called.

        A detached compile that stopBackgroundCompiler() left running is waited for here, briefly, as it skips what it
        can of LLVM (see stopBackgroundCompiler()), before the engine is released: so no compile is in LLVM when
        qore_cleanup() returns, and an embedding program can return from \c main() afterwards (issue #6296).  Releasing
        the engine deregisters the EH frames of the compiled code before \c exit() (qore#5842).
    */
    void shutdown();
    void setDeoptPolicy(DeoptPolicy policy);

    //! Tiered compilation threshold accessors
    static uint64_t getIRThreshold();
    static uint64_t getJITThreshold();
    static void setIRThreshold(uint64_t t);
    static void setJITThreshold(uint64_t t);

    //! Returns true if enqueueBgCompile() must block until the compilation it queued is done.
    /** Off by default: native compilation runs asynchronously so that execution continues on the
        functional IR tier while LLVM works, and a Program that is destroyed before its queued work
        is claimed cancels that work (see waitForBgCompileQueue(QoreProgram*)).  A short-lived
        program can therefore exit before any of its functions reaches the native tier, which makes
        every observable effect of native compilation - promotion to the JIT tier, \c QORE_IR_OPT_STATS
        lowering statistics - depend on winning a race with process teardown.  Set
        \c QORE_JIT_SYNC_COMPILE=1 to serialize the compilation into the enqueueing thread's
        execution instead; tests that must observe native lowering deterministically rely on it.
    */
    static bool syncBgCompile();

    //! Returns the largest %Qore IR function size that may be submitted for native compilation.
    /** Functions (and interprocedural batches) larger than this many IR instructions stay on the
        functional IR tier instead of being compiled to native code, because native compilation of
        exceptionally large functions costs far more than it returns in a tiered JIT and can exhaust
        the background compiler thread's stack or the container's memory.

        The default is 10000; override it with the QORE_JIT_MAX_IR_INSTRUCTIONS environment
        variable, where 0 means "no limit".  An invalid or empty value is ignored.
    */
    static uint64_t getMaxJITIRInstructions();

    //! Returns the largest estimated size of the code that runs the on_block_exit handlers of a function that is
    //! compiled natively (see QoreIRFunction::getHandlerCostEstimate()), 0 for no limit
    /** Defaults to 120000 (with the table-driven code of QoreIRToLLVM::obe_table_mode, more than 900 handlers reach
        it); QORE_JIT_MAX_HANDLER_COST overrides it (qore#6104, qore#6110)
    */
    static uint64_t getMaxJITHandlerCost();

    //! Returns the largest number of LLVM instructions of the module of a function (or batch) that is optimized and
    //! compiled to native code, 0 for no limit (qore#7174)
    /** The IR instruction count (getMaxJITIRInstructions()) does not tell how large the native code of a function is:
        an instruction on an untyped value lowers to about three times the LLVM code of one on a typed value (about
        41 against 14 LLVM instructions per IR instruction), and LLVM's optimization and code generation, which take
        nearly all the time of a compilation, grow faster than the size of the function; a function of untyped
        locals within the IR budget took 40 s and 0.9 GB to compile.  The size of the lowered module is checked
        before it is optimized: a function over it stays on the IR tier, as one over the IR budget does.

        The budget bounds the compile cost (qore#8296): the time of the optimization and code generation of a function
        grows with the square of its size, and the cost of a module is the sum of its functions' (the parts of a split
        function, the members of a batch).  The budget is the size of one function that may be compiled; a module may
        be compiled if its cost is at most that function's (see jit_check_llvm_budget() in QoreJIT.cpp).

        The default depends on the optimization level (getDefaultMaxJITLLVMInstructions()); the
        QORE_JIT_MAX_LLVM_INSTRUCTIONS environment variable sets it for every level, where 0 means "no limit".  An
        invalid or empty value is ignored; when it is not set and QORE_JIT_MAX_IR_INSTRUCTIONS is 0 (no limit), there
        is no limit either.

        @param opt_level the JIT optimization level of the compile (getEffectiveJITOptLevel())
    */
    static uint64_t getMaxJITLLVMInstructions(int opt_level);

    //! Returns the default of getMaxJITLLVMInstructions() for an optimization level (qore#8296)
    /** The size of one function that compiles in about 3 s of CPU on a release build: 780000 LLVM instructions at
        level 0, 103000 at level 1, 115000 at level 2 and 112000 at level 3 (design/jit-compile-cost-budget.md)
    */
    static uint64_t getDefaultMaxJITLLVMInstructions(int opt_level);

    //! Returns the IR instruction count from which a function is split into bounded LLVM functions before its native
    //! compilation, 0 if no function is split (qore#6379)
    /** LLVM's code generation, the register allocator in particular, costs more than linearly in the size of one
        LLVM function: a function of this size or larger is compiled as a coordinator that calls helpers of about
        getSplitTargetIRInstructions() IR instructions each (qore_jit_split_function()), so that its compile cost is
        linear in its size; the budgets above then apply to each of the functions, and getMaxSplitIRInstructions() to
        the whole function.  A function over getMaxJITHandlerCost() is split too.

        The split costs run time: the locals that a helper shares with its coordinator are on the runtime stack, and
        are reloaded after each call of a helper (a function with 100 locals and 25 to 200 catch blocks ran 48% to 58%
        more instructions per call), so by default only the functions that the budgets keep on the IR tier are split: the
        default is one more than getMaxJITIRInstructions(), and no function is split when that budget is 0 (no
        limit), as every function is then compiled whole.  Override the default with QORE_JIT_SPLIT_MIN_INSTS, where
        0 disables the split; an invalid or empty value is ignored.
    */
    static uint64_t getSplitMinIRInstructions();

    //! Returns the IR instruction count that the split of a function aims at for each helper (see
    //! getSplitMinIRInstructions()); QORE_JIT_SPLIT_TARGET_INSTS overrides the default of 1500
    static uint64_t getSplitTargetIRInstructions();

    //! Returns the largest IR instruction count of a function that is split and compiled natively, 0 for no limit
    /** A larger function stays on the IR tier (see getSplitMinIRInstructions()).  The default is 200000; override it
        with QORE_JIT_MAX_SPLIT_IR_INSTRUCTIONS, where 0 means "no limit"
    */
    static uint64_t getMaxSplitIRInstructions();

    //! Returns the process-wide LLVM optimization level used for JIT compilation.
    /** 0 (no optimization) to 3 (most aggressive); the default is 3, matching the default of the
        qcc AOT compiler.  Overridable with the
        QORE_JIT_OPT_LEVEL environment variable or QoreJIT::setJITOptLevel(); an individual
        %Program may override it with QoreProgram::setJitOptimizationLevel().
    */
    static int getJITOptLevel();

    //! Sets the process-wide LLVM optimization level used for JIT compilation.
    /** @param level 0 (no optimization) to 3 (most aggressive)

        @return 0 if the level was set, -1 if @ref level is out of range (the level is unchanged)
    */
    static int setJITOptLevel(int level);

    //! Returns the optimization level that applies to functions belonging to the given %Program.
    /** @param pgm the %Program owning the function being compiled; may be nullptr

        @return the %Program's own level if it set one, otherwise the process-wide level
    */
    static int getEffectiveJITOptLevel(const QoreProgram* pgm);

    //! Try to acquire the compilation mutex without blocking.
    //! Returns true if the lock was acquired; caller MUST call releaseCompileLock() after compilation.
    //! This prevents deadlocks when JIT compilation is triggered while Qore mutexes are held —
    //! if the lock is contended, the function stays at IR tier and retries on next call.
    bool tryAcquireCompileLock();

    //! Release the compilation mutex after a successful tryAcquireCompileLock().
    void releaseCompileLock();

    //! Releases the native code that \a owner owns: a Program when it is torn down, or a generic specialization
    /** Each module added to the JIT is a code unit with a resource tracker of its own, owned by the Programs (or the
        specialization) whose functions it defines and by the units that link to its symbols; a unit that no owner
        and no other unit references any more is removed from the JIT, with its symbols and its code (qore#5772).

        It must be called only when no code of \a owner can run any more: by the teardown of a Program once no thread
        runs in it, its background compiles are drained and its code is deleted, and when the last reference to a
        specialization is released.  The units are removed at once if no compile holds the compilation lock, and
        otherwise by the compile when it releases the lock, so that the call never waits for a compile.

        @param owner the Program or the specialization; nullptr does nothing
    */
    void releaseCodeOwner(const void* owner) noexcept;

    //! Returns the owner of the native code of \a func: the specialization or the Program that owns it
    static const void* getCodeOwner(const QoreIRFunction& func);

#ifdef DEBUG
    //! For tests: the number of code units in the JIT, once the pending releases are processed
    DLLLOCAL size_t dbgGetCodeUnitCount();

    //! For tests: makes the record of the next code unit that \a owner (a Program) owns fail with std::bad_alloc
    //! after the unit took the types that its code embeds and referenced the units that it links to (nullptr: off);
    //! returns true if a failure armed before had not happened yet (issue #6419)
    DLLLOCAL static bool dbgFailNextCodeUnitRecord(const void* owner);

    //! Test hook: returns the number of entries of the GDB JIT interface's list (qore#5772)
    /** Each linked object of the JIT is registered there while the debugger support is enabled, and unregistered when
        its code is removed (see QoreGdbJitDeregistrationPlugin in QoreJIT.cpp)
    */
    DLLLOCAL size_t dbgGetDebuggerEntryCount();

    //! For tests: the number of compiled functions that can be looked up
    DLLLOCAL size_t dbgGetCompiledFunctionCount() const;
#endif

    //! Returns true in a child process created with fork() while another thread of the parent was compiling
    /** The JIT compiles nothing in such a child; see forkChild()
    */
    bool isUnusableAfterFork() const {
        return unusable_after_fork;
    }

#ifdef DEBUG
    //! For tests: waits for and takes the compilation mutex, as a compilation does
    /** Release it with releaseCompileLock()
    */
    DLLLOCAL void lockCompileForTest() {
        compile_mutex.lock();
        setHoldsCompileLock(true);
    }

    //! For tests: starts the background compilation thread
    DLLLOCAL bool startBackgroundCompilerForTest() {
        return startBackgroundThread();
    }

    //! For tests: the number of background compiles refused because a Program they refer to is being or was deleted
    unsigned bgCompileRefusedClosedCount() const {
        return dbg_bg_compile_refused_closed.load(std::memory_order_relaxed);
    }

    //! For tests: the number of background compiles whose result was discarded because they were detached
    /** See waitForBgCompileQueue(QoreProgram*)
    */
    unsigned bgCompileDiscardedCount() const {
        return dbg_bg_compile_discarded.load(std::memory_order_relaxed);
    }

    //! For tests: the next background compile stops at the given point until dbgContinueBgCompile() is called
    /** The compile thread holds compile_mutex while it is stopped, as a compile that takes a long time does.

        The hold belongs to \a owner: its teardown disarms the hold if it has not fired, and a wait for a compile held
        there once \a owner is torn down (a Program teardown or waitForBgCompileQueue()) lets the compile go (see
        dbgTeardownBgCompileHolds() and dbgReleaseOrphanedBgCompileHold(); qore#8597).

        @param point the hold point
        @param func if not empty, only the compile of the function with this name (the name of its IR function up to
        the \c "@" that precedes the address) stops; other compiles pass the point
        @param owner the Program that armed the hold, if any

        @return false if a hold is already armed at this point
    */
    DLLLOCAL bool dbgHoldBgCompile(BgCompileHoldPoint point, const std::string& func, const QoreProgram* owner);

    //! For tests: disarms every hold that has not fired and lets a held compile go without waiting for it
    /** @return true if a hold was armed or a compile was held (and not let go already)
    */
    DLLLOCAL bool dbgCancelBgCompileHolds();

    //! For tests: the next background compile of the function named that is accepted arms an epoch hold of type
    //! retirement, as the compile of a specialization does (see enqueueBgCompile(); qore#7549)
    /** @param func the name of the root function of the compile (the name of its IR function up to the \c "@")
    */
    DLLLOCAL void dbgForceBgCompileEpochHold(const std::string& func);

    //! For tests: waits until the background compile thread is stopped at the given hold point
    /** @return false if it was not stopped there within \a timeout_ms milliseconds
    */
    DLLLOCAL bool dbgWaitBgCompileHeld(BgCompileHoldPoint point, int64_t timeout_ms);

    //! For tests: returns true if the background compile thread is stopped at a hold point
    DLLLOCAL bool dbgBgCompileHeld();

    //! For tests: returns true if the background compiler is idle as waitForBgCompileQueue() waits for it: no work
    //! queued and none in progress (qore#7831)
    DLLLOCAL bool dbgBgCompileIdle();

    //! For tests: takes the compilation mutex as a synchronous compile does (see lockForSyncCompile())
    /** @return false if the JIT refused, as for a synchronous compile; else the mutex is held: release it with
        releaseCompileLock()
    */
    DLLLOCAL bool lockForSyncCompileForTest();

    //! For tests: the number of synchronous compiles that wait for the compilation mutex
    DLLLOCAL int syncCompileWaitersForTest();

    //! For tests: waits until a synchronous compile waits for the compilation mutex (see sync_compile_waiters)
    /** @return false if no synchronous compile waited within \a timeout_ms milliseconds
    */
    DLLLOCAL bool dbgWaitSyncCompileWaiting(int64_t timeout_ms);

    //! For tests: lets the held background compile continue and waits until it has left the hold point
    /** @return -1 if no compile is held, 0 if it did not leave the hold point within \a timeout_ms milliseconds,
        1 if it did
    */
    DLLLOCAL int dbgContinueBgCompile(int64_t timeout_ms);

    //! Lets a compile held at a debug hold point go and disarms the hold points; called by shutdown() before it waits
    //! for the compile thread, as stopping the compiler is a point where a compile ends (issue #6296)
    /** @return true if a hold was armed or a compile was held (and not let go already)
    */
    DLLLOCAL bool dbgReleaseBgCompileHolds();

    //! For tests: waits until a Program teardown waits for the in-progress background compile
    /** Only a teardown that has to wait counts: one that finds the compile in the LLVM phase detaches it and does
        not wait.  The count of such waits is reset when this returns true.

        @return false if no teardown waited within \a timeout_ms milliseconds
    */
    DLLLOCAL bool dbgWaitBgCompileTeardownWaiting(int64_t timeout_ms);
#endif

    //! Compile an IR function to native code, assuming compile_mutex is already held.
    //! Use after tryAcquireCompileLock() returns true.
    //! @param symbol_name the name of the native function, if not func.name; the compiled function is looked up
    //! with this name
    bool compileFunctionLocked(const QoreIRFunction& func, std::string& error,
            void* deopt_counter = nullptr, const std::string* symbol_name = nullptr);

    //! Batch-compile functions, assuming compile_mutex is already held.
    //! Use after tryAcquireCompileLock() returns true.
    bool compileFunctionBatchLocked(const QoreIRFunction& root_func, std::string& error,
            void* root_deopt_counter,
            const std::vector<BatchCallee>& callees);

    //! Enqueue a function for background JIT compilation.
    //! The function stays at IR tier until compilation finishes in the background.
    //! Safe to call from any thread, including during tiered execution.
    /** @param queued called once the work is queued, before a synchronous compile is waited for
        (QORE_JIT_SYNC_COMPILE), and not called if the work is refused; the teardown of the work's Programs drains or
        detaches queued work
        @param split true if the function, compiled alone from \a owned_ir_func, is split into bounded functions before
        it is compiled (qore_jit_split_function(), qore#6379)
    */
    void enqueueBgCompile(const AbstractQoreFunctionVariant* variant, const QoreIRFunction* ir_func,
            void* deopt_counter, const std::vector<BatchCallee>* callees = nullptr,
            std::shared_ptr<QoreIRFunction> owned_ir_func = nullptr,
            const std::function<void()>& queued = std::function<void()>(), bool split = false);

    //! Wait for all pending background compilations to complete.
    //! Used during shutdown, and after every enqueue when syncBgCompile() is set.
    void waitForBgCompileQueue();

    //! Drain only the background compilations that reference the given Program.
    /** Called when a Program is being destroyed: its IR functions (and the program-owned data they reference, e.g.
        LocalVars and AST) are about to be freed, so any queued compile that touches this Program is cancelled, but
        compiles belonging to OTHER Programs are left running.  This avoids serializing every Program teardown behind
        the entire global compile queue.

        An in-progress compile that touches this Program is awaited only while it reads Program data: while it lowers
        the IR to LLVM IR (BgCompilePhase::Lowering) or publishes its result (BgCompilePhase::Installing, which is
        short and runs no LLVM code).  A compile in the LLVM phase (optimization, code generation and the emission of
        the code by LLJIT), which works on a self-contained llvm::Module and can take without bound, is detached
        instead: this function releases the compile's references to the variants and its private IR (while the
        Program still exists, as the compile thread did before it finished), and returns without waiting.  When the
        LLVM phase ends, the compile thread discards the result: it removes the module from the JIT, installs no
        entry point and caches no symbol.  See "Background JIT compiles" in design/program-teardown-lifetime.md.
    */
    void waitForBgCompileQueue(QoreProgram* pgm);

    //! Drains the background compilations that reference \a pgm before a failed parse of it is rolled back
    /** As waitForBgCompileQueue(QoreProgram*), but the Program stays open for background compiles: the compiles
        queued for it are cancelled, one in progress is awaited while it reads Program data and detached in its LLVM
        phase, and no compile that references it is accepted until endBgCompileRollback() is called, once the rollback
        has deleted the code of the parse.  The code of the parse can have been submitted to the background compiler
        before the parse is committed (a function called by the value of an enum member, which is evaluated when the
        parse is initialized; qore#9159), and the rollback deletes the functions that the lowering reads.
    */
    void drainBgCompileForRollback(QoreProgram* pgm);

    //! Accepts compiles that reference \a pgm again after its rollback (drainBgCompileForRollback())
    void endBgCompileRollback(QoreProgram* pgm) noexcept;

private:
    QoreJIT() = default;
    // Not reached for the singleton: instance() never destroys it, so that it outlives every
    // Program whose teardown calls into it; the background thread is stopped by the atexit handler
    // instance() registers.  Kept correct for any other destruction path.
    ~QoreJIT() {
        // Ensure background thread is stopped before destructor completes
        shutdown();
    }
    QoreJIT(const QoreJIT&) = delete;
    QoreJIT& operator=(const QoreJIT&) = delete;

    std::unique_ptr<llvm::orc::LLJIT> jit;
    bool registerRuntimeSymbols(std::string& error);
    bool symbols_registered = false;
    mutable std::mutex cache_mutex;
    // Mutex to serialize JIT compilations (LLJIT operations are not fully thread-safe)
    std::mutex compile_mutex;
    std::unordered_map<std::string, JitFunctionPtr> compiled_functions;
    //! Standard and fast entry symbols defined by batch modules added to the JIT; a later batch only declares them
    std::unordered_set<std::string> defined_batch_symbols;
    //! The ABI of each defined fast entry; a later batch can only call one whose ABI matches its own analysis
    std::unordered_map<std::string, std::string> defined_fast_entry_abi;
    //! The call-reference adapters defined by batch modules added to the JIT, by their symbols (qore#5725), which
    //! publishCallRefEntry() publishes on their variants with the standard entries installed for them; removed with
    //! the unit that defines the adapter
    std::unordered_map<std::string, QoreJITCallRefAdapter> callref_adapters;

    //! Publishes the call-reference entry of a batch callee whose native code \a fn has just been installed, if a
    //! batch module defined its adapter (qore#5725)
    /** @param uvb the callee's variant
        @param fn the standard entry installed as the variant's native code
        @param callee_name the name of the callee's standard entry
    */
    void publishCallRefEntry(const UserVariantBase* uvb, JitFunctionPtr fn, const std::string& callee_name);

    //! A module added to the JIT: removing its tracker removes its symbols and frees its code (qore#5772)
    struct CodeUnit {
        //! the tracker that the module was added with
        llvm::orc::ResourceTrackerSP rt;
        //! the symbols that the unit defines and that are recorded in compiled_functions, defined_batch_symbols,
        //! defined_fast_entry_abi and symbol_units
        std::vector<std::string> symbols;
        //! the units whose symbols this unit's code links to; each is referenced by this unit
        std::vector<CodeUnit*> deps;
        //! the owners and the units that reference this unit; protected by cache_mutex
        unsigned refs = 0;
        //! the mortal derived types that the unit's code embeds, kept while the code is (issue #6419): a unit can
        //! outlive the Program of its code
        std::unique_ptr<QoreTypeRefSet> type_refs;
        //! the next unit of kept_units
        CodeUnit* kept_next = nullptr;

        DLLLOCAL CodeUnit();
        //! defined where QoreTypeRefSet is complete
        DLLLOCAL ~CodeUnit();
        DLLLOCAL CodeUnit(const CodeUnit&) = delete;
        DLLLOCAL CodeUnit& operator=(const CodeUnit&) = delete;
    };
    //! The units whose record failed for lack of memory (see addCodeUnitLocked()): no symbol or owner refers to them,
    //! and their code, the types that it embeds and the units that it links to (CodeUnit::deps, still referenced)
    //! stay until the JIT is released; a list linked by
    //! CodeUnit::kept_next, so that adding a unit allocates nothing; protected by cache_mutex
    CodeUnit* kept_units = nullptr;
    //! The unit that defines each recorded symbol; protected by cache_mutex
    std::unordered_map<std::string, CodeUnit*> symbol_units;
    //! The units that each owner (a Program or a specialization) references; protected by cache_mutex
    std::unordered_map<const void*, std::vector<CodeUnit*>> owner_units;
    //! The owner references released while a compile held compile_mutex; protected by cache_mutex, processed under
    //! compile_mutex (see processPendingCodeReleasesLocked())
    std::vector<CodeUnit*> pending_unit_unrefs;
    //! Every unit in the JIT; protected by cache_mutex
    std::unordered_set<CodeUnit*> code_units;

    //! Returns the names of the functions that \a module declares and links to: those defined by other units
    static std::vector<std::string> getLinkedSymbols(const llvm::Module& module);

    //! Records a module added to the JIT as a code unit; compile_mutex must be held
    /** @param rt the tracker that the module was added with
        @param linked the symbols that the module declares (see getLinkedSymbols())
        @param symbols the symbols that the unit defines and that were recorded
        @param owners the owners of the functions that the unit defines; nullptr entries are ignored, and a unit
        without an owner stays in the JIT
    */
    void addCodeUnitLocked(llvm::orc::ResourceTrackerSP rt, const std::vector<std::string>& linked,
            std::vector<std::string> symbols, const std::vector<const void*>& owners) noexcept;

    //! Makes \a owner an owner of the unit that defines \a symbol, if it is recorded; cache_mutex must be held
    void addCodeOwnerLocked(const std::string& symbol, const void* owner);

    //! Drops the references released by releaseCodeOwner() and removes the units that are no longer referenced
    /** compile_mutex must be held; called before the lock is released
    */
    //! @return true if the queue was taken and processed, false if nothing was taken (empty, abandoned, no memory)
    bool processPendingCodeReleasesLocked() noexcept;

    //! Releases the units that each acquisition of compile_mutex leaves pending when the lock is released
    class CompileLockScope {
    public:
        //! marks the calling thread as the holder of compile_mutex, which \a lock owns
        CompileLockScope(QoreJIT& jit, std::unique_lock<std::mutex>& lock);
        //! processes the pending releases, releases the lock, and processes the releases added meanwhile
        ~CompileLockScope();
        CompileLockScope(const CompileLockScope&) = delete;
        CompileLockScope& operator=(const CompileLockScope&) = delete;

    private:
        QoreJIT& jit;
        std::unique_lock<std::mutex>& lock;
    };

    //! Processes the releases that a thread added while another held compile_mutex; called after releasing it
    /** A thread that releases code while another holds the lock only queues the release; each thread that releases
        the lock checks the queue again, so a release queued just before is processed
    */
    void processPendingCodeReleasesAfterUnlock() noexcept;

    //! True if the calling thread holds compile_mutex (a releaser then only queues; see releaseCodeOwner())
    static bool holdsCompileLock();
    //! Marks or unmarks the calling thread as the holder of compile_mutex
    static void setHoldsCompileLock(bool holds);
    //! true once initialize() has run; protected by compile_mutex
    bool init_done = false;
    //! the result of initialize(); protected by compile_mutex
    bool init_success = false;
    //! the reason why the JIT cannot compile when init_success is false; protected by compile_mutex
    std::string init_error;
    //! true in a child process created with fork() while another thread of the parent was compiling
    /** The LLVM state that the other thread was changing can be inconsistent, so the JIT compiles nothing in the
        child (the code runs in the IR tier) and is not released by shutdown(); see forkChild()
    */
    bool unusable_after_fork = false;

    //! Runs initialize() the first time; assumes compile_mutex is held
    /** @return true if the JIT can compile; if not, \a error is set to the reason
    */
    bool initializeLocked(std::string& error);
    DeoptPolicy deopt_policy = DeoptPolicy::FallbackToInterpreter;

    //! Tiered compilation thresholds
    static uint64_t ir_threshold;
    static uint64_t jit_threshold;

    //! JIT optimization level (-1 = not yet initialized)
    /** atomic: read by the background compile thread while setJITOptLevel() may set it from another
    */
    static std::atomic<int> jit_opt_level;

    //! Internal compilation logic (assumes compile_mutex is held)
    /** @param over_llvm_budget if not null, set to true when the compile failed because the lowered code of the whole
        function is over QORE_JIT_MAX_LLVM_INSTRUCTIONS (not for a split function, qore#7994)
    */
    bool compileFunctionInternal(const QoreIRFunction& func, std::string& error,
            void* deopt_counter, const std::string* symbol_name = nullptr, bool* over_llvm_budget = nullptr);
    /** @param over_llvm_budget if not null, set to true when the compile failed because the lowered code of the batch
        is over QORE_JIT_MAX_LLVM_INSTRUCTIONS (qore#7994)
    */
    bool compileFunctionBatchInternal(const QoreIRFunction& root_func, std::string& error,
            void* root_deopt_counter,
            const std::vector<BatchCallee>& callees,
            QoreIRFunction* rewrite_root = nullptr, bool* over_llvm_budget = nullptr);

    //! Checks whether a function's standard entry is already compiled or was defined by a batch module
    /** A function compiled into another function's batch module without being published there (an internal
        closure, for one) has its standard entry defined in the JIT, but not cached: compiling it again would define
        its symbol a second time, which LLVM rejects.  Such an entry is looked up and cached instead.

        Assumes compile_mutex is held.

        @param name the symbol of the function's standard entry
        @param owner the owner of the function's code (see getCodeOwner()), which becomes an owner of the unit that
        defines the entry
        @param error set to the reason when the defined entry cannot be looked up

        @return 1 if the entry is now cached, 0 if it is not defined and must be compiled, -1 on error
    */
    int adoptDefinedFunction(const std::string& name, const void* owner, std::string& error);

    //! Background compilation work item
    struct BgCompileWork {
        const UserVariantBase* uvb;                         //!< function to compile
        const QoreIRFunction* ir_func;                      //!< IR representation
        std::shared_ptr<QoreIRFunction> owned_ir_func;      //!< Optional private compilation IR
        void* deopt_ptr;                                    //!< deopt counter pointer
        std::vector<BatchCallee> callees;                   //!< direct callees (if any)
        std::vector<AbstractQoreFunctionVariant*> variant_refs; //!< refs keeping queued variants alive
        bool has_callees = false;                           //!< true if callees should be compiled
        //! true if the function, compiled alone from owned_ir_func, is split before it is compiled (qore#6379)
        bool split = false;
        //! the Programs whose code the work lowers, each one once; set when the work is accepted
        std::vector<const QoreProgram*> pgms;
        //! holds back the free of the declarations that the IR of a specialization names, which the enqueuing thread
        //! read, while the work is queued or compiled: the compile thread has no epoch of its own (issue #6419)
        QoreTypeEpochHold type_epoch_hold;
    };

    // Background compilation thread management
    QoreLlvmCompileThread bg_compile_thread;                //!< dedicated background worker thread
    std::queue<BgCompileWork> bg_compile_queue;             //!< pending compilation work
    std::mutex bg_queue_mutex;                              //!< protects the queue
    std::condition_variable bg_queue_cv;                    //!< signals new work or queue empty
    std::atomic<bool> bg_accept_work{true};                 //!< false once shutdown begins
    std::atomic<bool> bg_thread_running{false};             //!< shutdown flag
    //! count of pending+in-progress compilations
    /** A compile counts until the compile thread has released the compile lock after it (releaseBgActiveWork()), so
        that a thread that waits for the compiler to be idle (waitForBgCompileQueue()) finds the compile lock free
        (qore#8653)
    */
    std::atomic<int> bg_active_work{0};
    std::condition_variable bg_queue_empty_cv;              //!< signals when queue becomes empty
    //! the number of synchronous compiles that wait for compile_mutex; protected by bg_queue_mutex
    /** The background thread takes no more work while a synchronous compile waits: a thread waits for that compile
        (top-level code, for example), and the background thread, which takes compile_mutex for each work item of its
        queue, would otherwise take it again and again, as a mutex grants no order, so that the synchronous compile
        waited until the queue was empty.  Changes are signalled with bg_queue_cv (see lockForSyncCompile())
    */
    int sync_compile_waiters = 0;
#ifdef DEBUG
    //! signalled when sync_compile_waiters is incremented, for dbgWaitSyncCompileWaiting()
    std::condition_variable dbg_sync_compile_waiting_cv;
#endif
    //! The work item currently being compiled by the bg thread (nullptr when
    //! idle).  Protected by bg_queue_mutex; points at the bg thread's local while
    //! it holds compile_mutex.  Used by waitForBgCompileQueue(QoreProgram*) to
    //! decide whether the in-progress compile must be awaited or can be detached;
    //! a waiter that detaches it takes its references (variant_refs, owned_ir_func).
    BgCompileWork* bg_in_progress = nullptr;

    //! The Programs that the in-progress work item refers to, taken when the item was claimed
    /** Protected by bg_queue_mutex.  The bg thread releases the references of the item (which can free the IR
        functions and their variants) before it clears bg_in_progress, so a waiter must not look at the item itself
        to decide whether it refers to a Program; it uses this copy.
    */
    std::vector<const QoreProgram*> bg_in_progress_pgms;

    //! The phase of the in-progress work item; protected by bg_queue_mutex, meaningful while bg_in_progress is set
    BgCompilePhase bg_in_progress_phase = BgCompilePhase::Lowering;

    //! true once the in-progress work item is detached (bg_in_progress_phase is BgCompilePhase::Detached)
    /** Set under bg_queue_mutex with release ordering after the references of the item were taken, and read by the
        compile thread without the lock (acquire) to stop the LLVM work of a detached compile early: the optimizer
        skips its optional passes, and the module is not added to the JIT or not looked up.  Cleared when the next
        item is claimed.
    */
    std::atomic<bool> bg_in_progress_detached{false};

    //! The Programs of detached or cancelled work items whose references are being released; protected by
    //! bg_queue_mutex
    /** A Program appears once for each such item.  The waiter that detaches or cancels an item releases its references
        outside the lock, which can destroy variants of every Program the item refers to; the teardown of another of
        these Programs waits until the release is done, as it waits for the compile thread to release the references
        of an item it finishes.  A releaser waits for nothing while it releases, so two teardowns cannot wait for each
        other.
    */
    std::vector<const QoreProgram*> bg_detach_releases;

    //! true once stopBackgroundCompiler() left the compile thread running a detached compile in the LLVM phase
    /** The thread is not joined then: it ends when LLVM returns, without touching the JIT again.  shutdown() waits
        for it before it releases the LLVM execution engine, which cannot be destroyed under an active compile; a
        process that ends without qore_cleanup() ends with \c _exit() if the thread still runs at the end (see
        exitQuickly()).
    */
    std::atomic<bool> bg_thread_abandoned{false};

    //! true once the compile thread has left its loop: it touches nothing of the JIT or LLVM any more
    std::atomic<bool> bg_thread_done{false};

    //! The state of a background compile seen by compileFunctionInternal() and compileFunctionBatchInternal()
    struct BgCompileContext {
        //! true once the compile entered BgCompilePhase::Installing: its result is published
        bool installing = false;
        //! true once the compile found itself detached: its result is discarded
        bool discarded = false;
    };

    //! The context of the background compile in progress; protected by compile_mutex
    /** Set by the compile thread around a background compile and nullptr otherwise, so the synchronous compiles,
        which hold compile_mutex as well, never see it
    */
    BgCompileContext* bg_compile_ctx = nullptr;

    //! The references of a detached work item, taken by the waiter that detaches it
    /** Released by QoreJIT::releaseDetachedRefs(), or by the destructor if that was not called, so that the Programs
        of the item are always removed from bg_detach_releases
    */
    struct BgDetachedRefs {
        //! the JIT, set when the references are taken
        QoreJIT* jit = nullptr;
        //! the root function, whose state is reset so that it can be submitted again
        const UserVariantBase* uvb = nullptr;
        //! the references that keep the variants alive
        std::vector<AbstractQoreFunctionVariant*> variant_refs;
        //! the private IR of the compile
        std::shared_ptr<QoreIRFunction> owned_ir_func;
        //! the Programs of the item, added to bg_detach_releases while the references are released
        std::vector<const QoreProgram*> pgms;

        DLLLOCAL BgDetachedRefs() = default;
        DLLLOCAL BgDetachedRefs(const BgDetachedRefs&) = delete;
        DLLLOCAL BgDetachedRefs& operator=(const BgDetachedRefs&) = delete;

        DLLLOCAL ~BgDetachedRefs() {
            if (jit) {
                jit->releaseDetachedRefs(*this);
            }
        }
    };

#ifdef DEBUG
    //! the number of background compiles refused because a Program they refer to is being or was deleted
    std::atomic<unsigned> dbg_bg_compile_refused_closed{0};
    //! the number of detached background compiles whose result was discarded
    std::atomic<unsigned> dbg_bg_compile_discarded{0};
    //! the hold points armed for the next compile, as a bit mask; protected by bg_queue_mutex
    unsigned dbg_bg_hold_armed = 0;
    //! the hold point where the compile thread is stopped, -1 if none; protected by bg_queue_mutex
    int dbg_bg_held = -1;
    //! set to let the held compile thread continue; protected by bg_queue_mutex
    bool dbg_bg_hold_release = false;
    //! the number of times the compile thread left a hold point; protected by bg_queue_mutex
    unsigned dbg_bg_hold_exits = 0;
    //! the number of Program teardowns that waited for the in-progress compile; protected by bg_queue_mutex
    unsigned dbg_bg_teardown_waits = 0;
    //! for each hold point, the function whose compile stops there, all if empty; protected by bg_queue_mutex
    std::string dbg_bg_hold_func[static_cast<int>(BgCompileHoldPoint::Count)];
    //! the name of the in-progress compile's root function up to the "@"; protected by bg_queue_mutex
    std::string dbg_bg_in_progress_func;
    //! the function whose next accepted work arms an epoch hold, none if empty (dbgForceBgCompileEpochHold());
    //! protected by bg_queue_mutex
    std::string dbg_bg_force_epoch_hold;
    //! for each hold point, the Program that armed the hold, if any; protected by bg_queue_mutex
    /** Only compared, never dereferenced: it is cleared when the Program is torn down (dbgTeardownBgCompileHolds())
    */
    const QoreProgram* dbg_bg_hold_pgm[static_cast<int>(BgCompileHoldPoint::Count)] = {};
    //! the Program that armed the hold where the compile thread is stopped, if any; protected by bg_queue_mutex
    const QoreProgram* dbg_bg_held_pgm = nullptr;
    //! true if the Program that armed the hold where the compile thread is stopped was torn down: nothing of the test
    //! that armed it can let the compile go any more; protected by bg_queue_mutex
    bool dbg_bg_held_orphaned = false;

    //! Disarms the holds that \a pgm armed, and marks a compile held at one as orphaned; bg_queue_mutex is held
    /** Called by the teardown of \a pgm (waitForBgCompileQueue(QoreProgram*)), so that a hold that it armed and that
        never fired cannot stop a later compile for good, and a compile held at one is let go by the next wait for it
        (qore#8597).  The waiters are woken when a compile is orphaned, so that one that waits already lets it go.
    */
    DLLLOCAL void dbgTeardownBgCompileHolds(const QoreProgram* pgm);

    //! Lets a held compile go if nothing else can: bg_queue_mutex is held
    /** Called by a wait for the in-progress compile (a Program teardown, waitForBgCompileQueue(),
        stopBackgroundCompiler()) before each wait.  The compile is let go if its hold is orphaned
        (dbgTeardownBgCompileHolds(), which wakes the waiters), or always if \a stopping (stopBackgroundCompiler(),
        which no Qore thread can outlast); otherwise the wait waits for the test that holds it, which lets it go
        (examples/test/ir/BgCompileTeardownDetach.qtest).  A compile held at a later point after it is let go is let
        go again when the wait would wait again.  A thread that waits for the compile lock, which the held compile
        keeps, does not let it go.
    */
    DLLLOCAL void dbgReleaseOrphanedBgCompileHold(bool stopping);

    //! Stops the compile thread at \a point if a test armed a hold there; bg_queue_mutex is held
    DLLLOCAL void dbgBgHoldLocked(std::unique_lock<std::mutex>& lock, BgCompileHoldPoint point);
#endif

    //! Stops the compile thread at \a point if a test armed a hold there (debug builds only); no lock is held
    DLLLOCAL void dbgBgHold(BgCompileHoldPoint point);

    //! Ends the lowering phase of the background compile in progress, if any; compile_mutex is held
    /** Called by compileFunctionInternal() and compileFunctionBatchInternal() once the LLVM module is complete and
        no Program data is read any more.  From here on, a Program teardown detaches the compile instead of waiting.
    */
    void bgEndLowering();

    //! Enters the installing phase of the background compile in progress, if any; compile_mutex is held
    /** @return true if the result can be published (always for a synchronous compile), false if the compile was
        detached: the result must be discarded
    */
    bool bgBeginInstall();

    //! Returns true if the background compile in progress was detached; compile_mutex is held
    /** A cheap check without bg_queue_mutex, made between the steps of the LLVM phase; a detached compile is
        recorded in its context as discarded
    */
    bool bgCheckDetached();

    //! Removes the module of a discarded background compile from the JIT; compile_mutex is held
    void bgDiscardModule(llvm::orc::ResourceTracker* rt, const std::string& func_name);

    //! Detaches the in-progress work item, which is in the LLVM phase; bg_queue_mutex is held
    /** Takes the item's references into \a refs and records its Programs in bg_detach_releases.

        @return false if the references could not be taken (no memory): the caller waits for the compile instead
    */
    bool detachInProgressLocked(BgDetachedRefs& refs) noexcept;

    //! Takes compile_mutex for a synchronous compile
    /** A synchronous compile does not wait for a detached background compile, for the compile thread abandoned at
        process exit, or for anything once the compiler stops: they can hold compile_mutex without bound.

        @return false with \a error set if the lock is held by such a compile: the caller runs the code in the IR tier
    */
    bool lockForSyncCompile(std::unique_lock<std::mutex>& lock, std::string& error);

    //! Releases the references of a detached work item; no lock is held
    void releaseDetachedRefs(BgDetachedRefs& refs) noexcept;

    //! Removes the Programs of released work items from bg_detach_releases and wakes the waiting teardowns
    void endRelease(const std::vector<const QoreProgram*>& pgms) noexcept;

    //! Background thread worker loop
    void bgCompileThreadLoop();

    //! Repairs the JIT in a child process created with fork(), where only the forking thread exists
    /** Called by the fork handler of compile_mutex after the fork handlers of cache_mutex and bg_queue_mutex have
        initialized those locks and their conditions again

        @param compile_lock_acquired true if compile_mutex was acquired before fork(): no other thread was compiling
    */
    void forkChild(bool compile_lock_acquired) noexcept;

    //! The fork handler of compile_mutex (see QoreForkHandlers.h)
    /** compile_mutex is held across LLVM compilations, which can take a long time, so fork() does not wait for it
        (QFLM_TRY); see forkChild()
    */
    class CompileForkHandler : public QoreForkStdMutex {
    public:
        DLLLOCAL CompileForkHandler(QoreJIT& jit)
                : QoreForkStdMutex(jit.compile_mutex, QFLR_JIT_COMPILE, "jit_compile", QFLM_TRY), jit(jit) {
        }

        DLLLOCAL void child() noexcept override {
            QoreForkStdMutex::child();
            jit.forkChild(wasAcquired());
        }

    private:
        QoreJIT& jit;
    };

    // the fork handlers are declared last: they are registered after the locks they refer to are created, and
    // unregistered before the locks are destroyed
    //! the JIT caches are only accessed under cache_mutex, which is a leaf lock
    QoreForkStdMutex cache_fork_handler{cache_mutex, QFLR_LEAF, "jit_cache"};
    //! the queue of the background compiler, taken with the program registry's lock held, so at its own rank
    //! (qore#7814); its conditions are created again in the child
    QoreForkStdMutex bg_queue_fork_handler{bg_queue_mutex, QFLR_JIT_BG_QUEUE, "jit_bg_queue", QFLM_ACQUIRE,
        {&bg_queue_cv, &bg_queue_empty_cv}};
    CompileForkHandler compile_fork_handler{*this};

    //! Initialize and start the background compilation thread if work is still accepted.
    //! @return true if work can be enqueued
    bool startBackgroundThread();

    //! Release variant refs held by a background work item.
    void releaseBgCompileWorkRefs(BgCompileWork& work);

    //! True if a work item's root or any folded-in callee IR belongs to pgm.
    static bool workReferencesPgm(const BgCompileWork& work, const QoreProgram* pgm);

    //! Drains the background compilations that reference \a pgm; \a closing: the Program is deleted and takes no
    //! more work, otherwise it is rolled back (see waitForBgCompileQueue(QoreProgram*), drainBgCompileForRollback())
    void drainBgCompileForProgram(QoreProgram* pgm, bool closing);


    //! Cancel a queued background work item: reset its root's state, release refs, update the active count
    void cancelQueuedBgCompileWork(BgCompileWork& work);

    //! Complete a background work item: release refs, clear the compile in progress, and notify waiters.
    /** The work still counts as active: the compile thread calls releaseBgActiveWork() once it has released the
        compile lock
    */
    void finishBgCompileWork(BgCompileWork& work);

    //! Removes a claimed work item from the active count and notifies the waiters for an idle compiler
    /** Called by the compile thread after it released the compile lock that it held for the work (qore#8653)
    */
    void releaseBgActiveWork();
};

#ifdef DEBUG
//! builds and runs an optimization pipeline with an optimization level that was never written (a debug hook, see
//! dbg_llvm_uninitialized_level()); returns 0, or -1 if no target machine can be created
DLLLOCAL int qore_jit_dbg_pipeline_uninitialized_level();
#endif

#endif
