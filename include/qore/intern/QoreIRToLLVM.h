/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreIRToLLVM.h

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

#ifndef _QORE_QOREIRTOLLVM_H
#define _QORE_QOREIRTOLLVM_H

#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <unordered_set>
#include <vector>
#include "qore/intern/QoreAOT.h"
#include "qore/intern/QoreIR.h"
#include "qore/intern/QoreJIT.h"

class LocalVar;
class FunctionEntry;

#include <llvm/ADT/MapVector.h>
#include <llvm/Config/llvm-config.h>
#include <llvm/IR/DIBuilder.h>
#include <llvm/IR/DebugInfoMetadata.h>
#include <llvm/IR/IRBuilder.h>
#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Module.h>
#include <llvm/IR/ValueHandle.h>
#include <llvm/TargetParser/Triple.h>

class QoreIRFunction;
class QoreListNode;
class QoreParseListNode;
struct QoreJITObjectLayout;
struct QoreValueLayout;
class QoreCallTargetCheckCache;
class QoreIRBasicBlock;
class QoreIRBlockReachability;
class QoreIRAssignedValueAnalysis;
class QoreIRInstruction;
class QoreIRPhiInstruction;
class AbstractQoreFunctionVariant;
struct QorePluginLLVMCodegenInfo;
//! The finalization loops of the lowering of a function that a cancellation interrupts, which refuses the function
enum QoreFinalizeLoop : int {
    //! the reload chain slots of QoreIRToLLVM::finalizeCleanupFrame()
    QFL_RELOAD_CHAIN_SLOTS = 1,
    //! QoreIRToLLVM::finalizeObeEntries()
    QFL_HANDLER_LOCAL_TABLE = 2,
};

#ifdef DEBUG
//! Makes the next check of the finalization loop \a loop (QoreFinalizeLoop) at its entry \a index report a
//! cancellation, once (debug builds only; dbg_force_finalize_cancel()); process-wide: it fires in whichever lowering
//! first reaches that loop at that index, on any thread, which can be a callee of the batch of another function
DLLLOCAL void qore_dbg_force_finalize_cancel(int loop, int64_t index);

//! Returns the number of unchecked list reads that the native lowerings emitted as checked reads, as they did not find
//! the list that their loop reads (QoreIRToLLVM::directListReadFromSource(); debug builds only; process-wide)
DLLLOCAL int64 qore_dbg_loop_source_fallbacks();
#endif

//! The metadata that marks the reference that the prologue of a fast entry takes to a boxed argument
//! (QoreIRToLLVM::materializeOwnedFastEntries())
#define QORE_FAST_ENTRY_ARG_REF_MD "qore.fast_entry_arg_ref"
//! The metadata that marks a return of a fast entry before its prologue acquires its parameters (the stack check and
//! the debugger entry), where the copy that takes its arguments over releases the arguments that it owns
//! (QoreIRToLLVM::materializeOwnedFastEntries())
#define QORE_FAST_ENTRY_EARLY_EXIT_MD "qore.fast_entry_early_exit"
//! The infix of the name of a fast entry that takes its arguments over: \<fast entry\>.own.\<mask\>, the mask having
//! a '1' for each parameter whose argument it takes over and a '0' for the others
#define QORE_OWNED_FAST_ENTRY_INFIX ".own."

//! Returns true if the fast entry of \a variant cannot be called by a call that gives the callee a temporary argument
//! (\a call_gives_args), which a parameter of the callee takes over (see QoreIRToLLVM.cpp)
DLLLOCAL bool qore_ir_fast_entry_refuses_given_args(bool call_gives_args, const AbstractQoreFunctionVariant* variant);

//! Returns true if argument \a idx of a call must be bound, as the type of its value is not proven
/** \a parse_args or \a args are the arguments of the call.  Every test of whether a call can pass its arguments to the
    native code of the callee without binding them uses this rule, in the LLVM lowering and in the AOT compiler (whose
    fusions of calls the lowering must be able to emit); see QoreIRToLLVM.cpp
*/
DLLLOCAL bool qore_ir_fast_entry_arg_must_bind(const QoreParseListNode* parse_args, const QoreListNode* args, int idx);

//! Returns true if the standard entry of \a func, which has a fast entry, can be a call of its fast entry (qore#8304)
/** The function's own facts: no parameter takes its argument over, which only the standard entry's body binds so
    (design/param-take-over.md), its callers cannot replace its parameters in the frame of its call (a Program that
    allows the debugger: QoreIRFunction::needs_call_frame, QoreIRFunction::reflective_frame), it does not read argv
    (the arguments after its parameters, which only its standard entry receives), and no guard can
    deoptimize the function, which runs it again from its parameters' runtime variables.  False for every function with
    QORE_DISABLE_STANDARD_ENTRY_WRAPPER set.  The caller checks its own conditions as well: the fast entry is lowered
    from the same IR (not a specialization), the function is not outlined, and its code is not compiled with debugger
    support (the debugger checks and the calls kept for a debugger, which only the standard entry makes).  See
    QoreIRToLLVM::setStandardEntryWrapper().
*/
DLLLOCAL bool qore_ir_standard_entry_can_wrap_fast_entry(const QoreIRFunction& func);

//! Writes a diagnostic dump of LLVM IR on stderr: \a write writes it to the stream that it gets
/** The dumps that environment variables enable (QORE_DUMP_LLVM_IR and the like) are diagnostics: stderr that cannot be
    written, such as a pipe whose reader has exited or a full device, does not stop or fail the compilation.  An LLVM
    stream keeps a write error until it is cleared, and the destructor of one with an error ends the process with
    report_fatal_error(), which calls exit(1).  For llvm::errs(), which is destroyed in exit(), that is a second call
    of exit() in the first: musl 1.2.6 traps it (a segmentation fault), and with glibc the process exits with 1
    although it succeeded.  The dump therefore has a stream of its own, whose error is cleared when it is written.
*/
DLLLOCAL void qore_dump_llvm_ir(const std::function<void(llvm::raw_ostream&)>& write);

//! The value of QoreIRToLLVM::deferred_element_restore when the exit on an exception restores no implicit element after
//! the handlers: no element index, which is an int, has this value
constexpr int64_t QORE_IR_NO_DEFERRED_ELEMENT = INT64_MIN;

//! The calls of AOT code that check whether a debugger is attached before they call a fast entry (qore#7676)
/** A call through a fast entry or a summary of the callee does not report the call to a debugger, so while one is
    attached such a call is made by the runtime call path, which does.  The check is debug support that costs
    performance, so it is emitted only in code compiled with debugging (qcc -g).
*/
//! Returns true while the AOT compilation of this thread links an executable statically with libqore (qcc -S)
/** Native code then references the runtime helpers that it declares weakly otherwise strongly, as a weak reference does
    not take an object out of the static archive (qore#5567)
*/
DLLLOCAL bool qore_aot_compile_static_link();

enum class AOTDebuggerChecks : uint8_t {
    //! code compiled without debugging: no call checks; a debugger can miss the entry and exit of its calls
    None,
    //! code with debugging of a Program that cannot be debugged (PO_NO_DEBUGGING): only its calls into another
    //! module's Program check
    CrossModule,
    //! code with debugging of a Program that can be debugged: every call that a debugger must see checks
    All,
};

//! Returns the terminator of a block, or nullptr if it has none yet
/** LLVM 23 changed getTerminator(): it no longer returns nullptr for a block whose last instruction is not a
    terminator (it asserts the block is well formed, and returns its last instruction in a release build of LLVM), and
    added getTerminatorOrNull() for that; the lowering tests blocks that it is still building, so it uses this.  A raw
    getTerminator() is only for a block that has its terminator (examples/test/runner/test_llvm_terminator_queries.py
    checks the code of the lowering)
*/
inline llvm::Instruction* qoreGetTerminator(llvm::BasicBlock* block) {
#if LLVM_VERSION_MAJOR >= 23
    return block->getTerminatorOrNull();
#else
    return block->getTerminator();
#endif
}

inline llvm::Instruction* qoreGetTerminator(llvm::BasicBlock& block) {
    return qoreGetTerminator(&block);
}

//! The mortal derived types that the JIT code being compiled in this thread embeds (issue #6419): the set that the
//! innermost compile scope of the thread owns (QoreJITUnitTypeRefsScope in QoreJIT.cpp), which the code unit made from
//! the module takes (QoreJIT::addCodeUnitLocked()); nullptr outside a compile, where no type is collected.  A pointer,
//! so that no thread-local object has a destructor (qore#8424)
DLLLOCAL extern thread_local constinit std::unique_ptr<QoreTypeRefSet>* qore_jit_unit_type_refs;

class QoreIRToLLVM {
public:
    explicit QoreIRToLLVM(llvm::LLVMContext& context) : ctx(context) {
    }

    //! Lower an entire QoreIRFunction to an LLVM function in the given module.
    //! The generated function has signature: uint64_t fname(ExceptionSink* xsink)
    //! or in AOT mode: uint64_t fname(QoreAOTContext* ctx, ExceptionSink* xsink)
    //! Returns the NaN-boxed QoreValue as uint64_t.
    //! In AOT mode, fails if the code needs a slot that the AOT slot map walk did not assign (see
    //! AOTSlotMap::beginCodegen())
    bool lowerFunction(const QoreIRFunction& func, llvm::Module& module, std::string& error);

    //! Returns the type of the constant locations that AOT code holds in its image: QoreProgramLocation
    static llvm::StructType* getAotLocationType(llvm::LLVMContext& ctx);

    //! Returns the location of the body of the AOT function with the given symbol, lowered into the module, for its
    //! function table entry (QoreAOTFunc::body_loc), or a null pointer if unknown
    static llvm::Constant* getAotBodyLocation(llvm::Module& module, const std::string& symbol);

    //! Checks that the layout of the constant locations of AOT code in a module with the given data layout is the
    //! layout of QoreProgramLocation in this process; returns false with an error if not
    static bool checkAotLocationLayout(const llvm::DataLayout& dl, std::string& error);

    //! Remove decref calls whose value is proven to be NOTHING.
    //! @return the number of calls removed
    static size_t pruneNoopDecrefs(llvm::Module& module);

    //! Defines the AOT fast entries that take their arguments over, which the calls in the module declared
    /** A call that gives a temporary argument to a fast entry whose parameter takes it over calls an entry declared by
        ownedFastEntry(): a copy of the fast entry without the references that its prologue takes to the arguments
        that the call gives (marked with QORE_FAST_ENTRY_ARG_REF_MD), whose references the call hands over to it.
        Called once all functions of the module are lowered, before it is optimized (issue #6105).

        @return false with \a error set if an entry cannot be defined (its fast entry is not defined in the module,
        or an argument that a call gives has no marked reference): the call would leak or release its argument
    */
    DLLLOCAL static bool materializeOwnedFastEntries(llvm::Module& module, std::string& error);

    //! Gives each block that uses the address of a slot of the cleanup frame a copy of its constant GEP
    /** Called on the optimized module before code generation (JIT and AOT).  The addresses of the slots of a
        function's cleanup frame (see finalizeCleanupFrame()) are GEPs of the frame in the entry block: a GEP used in
        another block is a virtual register live from the entry block to its last use, so a function with thousands
        of slots had thousands of such registers, which made machine sinking and register allocation superlinear
        (qore#6299), where the allocas that the slots replaced were frame indexes in every block.  A copy of the GEP
        in the block of each of its users folds into a frame index and offset there.  Applies to the static allocas
        with at least QORE_FRAME_SINK_MIN_SLOTS such GEPs (16), which leaves ordinary functions as they are; run after
        the optimization passes, which would merge the copies back.  The cost of the registers is in the number of
        GEPs times the size of the function, so a large function with a few dozen slots has it as well: with 64, a
        function of 4,500 instructions and 337 blocks whose frame went from 65 slots to 62 cost 29% more to compile
        (qore#8233).
        @return the number of GEPs copied
    */
    static size_t sinkFrameSlotAddresses(llvm::Module& module);

    //! Makes the cleanup frame of each function of the optimized module an alloca (qore#8380)
    /** Called on the optimized module before sinkFrameSlotAddresses() and code generation (JIT and AOT, at every
        optimization level).  Until then the cleanup frame of a function (see finalizeCleanupFrame()) is the result of
        a call of \c qore.frame.new, given the number of its 8-byte slots: the optimizer does not see an alloca with a
        user for each slot address, the memset and each helper call given it, which some function passes walk on every
        run, at a cost that grew with the size of the function (SROA has no limit on the uses it walks).  Each call
        becomes an alloca of the slots in the entry block, in its place there (the allocas that the inliner moves
        there come before it, as they did before the frame), and the tail markers that TailCallElim gave the calls
        because it did not see an alloca are cleared (the calls given the frame and those that can run after it
        escapes), so that the code is that of the alloca.  The function is then removed from the module.
        @return false with \a error set if a use of the function is not a call with a constant size, which cannot
        be lowered: the module must not be compiled to code
    */
    DLLLOCAL static bool lowerCleanupFrames(llvm::Module& module, std::string& error);

    //! Returns true if \a module has no cleanup frame left to lower (lowerCleanupFrames())
    /** Checked before the code generation of a module: a call of \c qore.frame.new that reached it would be an
        unresolved symbol when the code is linked.  Asserts in a debug build.
        @return false with \a error set if the module still declares \c qore.frame.new: the module must be refused
    */
    DLLLOCAL static bool checkCleanupFramesLowered(const llvm::Module& module, std::string& error);

    //! Expands the scalar llvm.fptosi.sat.i64.f64 calls of createFloatToInt() for an x86-64 target
    /** Called on the optimized module before code generation (JIT and AOT).  On x86-64 the saturating conversion
        costs six instructions more than cvttsd2si, which gives 0x8000000000000000 for every value that does not fit
        an int64 and for NaN: the call is replaced by cvttsd2si and a compare with that value, with the call kept in a
        cold block taken only then (where it also gives the right result for -2^63).  Other targets keep the call
        (AArch64: one fcvtzs).  Run after the optimization passes, so that they do not merge the cold block back.

        @return the number of conversions expanded (issue #6181)
    */
    static size_t expandFloatToIntForTarget(llvm::Module& module, const llvm::Triple& triple);

    //! Use the image's slot indices for AOT helper calls instead of process-local pointers.
    /** Init functions have no native closure dispatch definitions (#6336). Source-debug callers must
        also enter closures through the runtime, where an attached debugger can step into them (#6805).
    */
    void setAOTMode(const AOTSlotMap* slots, bool direct_closure_fast_entry) {
        aot_mode = true;
        aot_slots = slots;
        aot_direct_closure_fast_entry = direct_closure_fast_entry;
    }

    //! Sets which calls of the AOT code check whether a debugger is attached (qore#7676)
    /** AOTDebuggerChecks::All is the default; AOT compilation sets it for each Program (aotDebuggerChecks() in
        QoreAOT.cpp)
    */
    void setAOTDebuggerChecks(AOTDebuggerChecks checks) {
        aot_debugger_checks = checks;
    }

    //! Sets the name of the native function generated for the IR function, if not its own name
    /** Lets a function be compiled again under another symbol without changing the IR function, which is shared by
        every thread running it.
    */
    void setSymbolName(const std::string& name) {
        symbol_name = name;
    }

    //! Returns the LLVM symbol of the AOT body whose slot symbols the function being lowered references
    /** The function's own owner (QoreIRFunction::getAOTSymbolOwner()), or, for a nested function (an on_block_exit
        handler or a background helper), the owner of the function that it is nested in: a nested function shares its
        parent's slot tables, and the dispatch functions of the closures that it creates are defined with the parent's
        closure bodies (qore#6339)
    */
    const std::string& getAOTSymbolOwner() const {
        return !aot_symbol_owner.empty() || !current_ir_func ? aot_symbol_owner : current_ir_func->getAOTSymbolOwner();
    }

    //! Set deopt counter pointer for profile-informed guard failure tracking.
    //! When set, profiled guard failure paths emit a call to qore_rt_deopt()
    //! that increments this counter. The evalTiered() path checks the counter
    //! to trigger JIT recompilation with updated type profiles.
    void setDeoptCounter(void* counter) {
        deopt_counter_ptr = counter;
    }

    //! Set batch callees for multi-function module compilation.
    //! When set, CallDirect instructions targeting variants in this map will emit
    //! direct LLVM calls to the in-module function instead of going through
    //! qore_rt_call_fast().  Maps variant pointer → BatchCalleeInfo.
    void setBatchCallees(const std::unordered_map<const AbstractQoreFunctionVariant*,
            BatchCalleeInfo>* callees) {
        batch_callees = callees;
    }

    //! Find a batch callee and record its body-summary provenance when AOT
    //! object dependency collection is active.
    std::unordered_map<const AbstractQoreFunctionVariant*,
        BatchCalleeInfo>::const_iterator findBatchCallee(
            const AbstractQoreFunctionVariant* variant) const;

    //! Return a batch callee through the dependency-recording lookup.
    const BatchCalleeInfo* getBatchCallee(
        const AbstractQoreFunctionVariant* variant) const;

    //! Returns true when calling \a callee from the function currently being lowered crosses a Program boundary
    //! (or either Program is unknown), so a same-Program fast entry cannot be called without entering the callee's
    //! Program (qore#8246; #8208 extends this branch for cross-Program direct fast entries).
    bool batchCalleeNeedsProgramEntry(const BatchCalleeInfo& callee) const {
        QoreProgram* caller_pgm = current_ir_func ? current_ir_func->pgm : nullptr;
        return !caller_pgm || !callee.pgm || caller_pgm != callee.pgm;
    }

    //! Set fast entry mode for Approach B: parameters are passed as LLVM function
    //! arguments instead of being loaded from the thread-local variable stack.
    //! @param name the LLVM function name for the fast entry (e.g., "fname_fast")
    //! @param args maps LocalVar* (as void*) → LLVM Value* for each parameter
    //! @param arg_kinds maps parameters to their native or boxed ABI representation
    //! @param borrowed_args boxed parameters proven not to escape the call
    //! @param return_kind native or boxed fast-entry return ABI
    //! @param return_type the declared return type from the signature; a fast entry applies it to its return
    //! values itself, since it is called directly instead of through a runtime helper that applies it
    //! @param signature_loc the location of the signature, which locates the error of a missing return value of a
    //! type that rejects NOTHING, as the caller of a standard entry does (UserVariantBase::evalIntern(), qore#7787)
    void setFastEntryMode(const std::string& name,
            const std::unordered_map<const void*, llvm::Value*>* args,
            const std::unordered_map<const void*, BatchCalleeParamKind>* arg_kinds = nullptr,
            const std::unordered_set<const void*>* borrowed_args = nullptr,
            BatchCalleeReturnKind return_kind = BatchCalleeReturnKind::Boxed,
            const QoreTypeInfo* return_type = nullptr, const QoreProgramLocation* signature_loc = nullptr) {
        fast_entry_name = name;
        fast_entry_signature_loc = signature_loc;
        fast_entry_args = args;
        fast_entry_arg_kinds = arg_kinds;
        fast_entry_borrowed_args = borrowed_args;
        fast_entry_return_kind = return_kind;
        fast_entry_return_type = return_type;
        fast_entry_rejects_nothing_return = QoreTypeInfo::hasType(return_type)
            && !QoreTypeInfo::parseAcceptsReturns(return_type, NT_NOTHING);
    }

    //! Makes the standard entry that lowerFunction() lowers a call of the function's fast entry (qore#8304)
    /** The function's body is lowered once, in its fast entry: the standard entry, which the runtime calls after it
        has bound the arguments on the stack of local variables, loads each parameter's value from its variable,
        converts it to the fast entry's ABI, calls the fast entry with it and returns the fast entry's result boxed.
        The analyses of the standard entry that record facts of the function for the runtime (its AOT native locals,
        the body locals that a standard AOT frame reports) are made as for a standard entry with a body.

        The caller makes a separate standard entry instead where the two entries' bodies differ: see
        qore_ir_standard_entry_can_wrap_fast_entry().

        @param fast_fn the function's fast entry, declared with its final ABI
        @param params the function's parameters, in the order of the fast entry's arguments
        @param param_kinds the ABI of each of the fast entry's arguments (Boxed if missing)
        @param return_kind the ABI of the fast entry's result
        @param runtime_reference_params the parameters whose callers bind them on the stack of local variables (a
        reference parameter fast entry, issue #7271), whose arguments the fast entry ignores; null if none
        @param capture_args the arguments of the fast entry after its parameters and before its context arguments (the
        captured values of a closure); empty if none
        @param capture_kinds the ABI of each captured value's argument (Boxed if missing)
    */
    void setStandardEntryWrapper(llvm::Function* fast_fn, const std::vector<const LocalVar*>& params,
            const std::vector<BatchCalleeParamKind>& param_kinds, BatchCalleeReturnKind return_kind,
            const std::unordered_set<const void*>* runtime_reference_params = nullptr,
            const std::vector<const LocalVar*>& capture_args = {},
            const std::vector<BatchCalleeParamKind>& capture_kinds = {}) {
        std_wrapper_fast_fn = fast_fn;
        std_wrapper_params = params;
        std_wrapper_param_kinds = param_kinds;
        std_wrapper_return_kind = return_kind;
        std_wrapper_runtime_reference_params = runtime_reference_params ? *runtime_reference_params
            : std::unordered_set<const void*>();
        std_wrapper_capture_args = capture_args;
        std_wrapper_capture_kinds = capture_kinds;
    }

    //! Set the name of an AOT self-recursive fast entry function.
    //! When set, self-recursive CallDirect instructions in AOT mode emit direct
    //! LLVM calls to this function instead of going through qore_rt_call_direct_aot.
    //!
    //! @p fe identifies the function whose fast-entry @p name refers to;
    //! self-recursion is detected by FE pointer equality rather than base
    //! name, avoiding cross-namespace mis-matches (`OMQ::foo` → `Util::foo`
    //! previously tripped the self-recursion path because base names match).
    //! FE identity is necessary but not sufficient — see
    //! isSelfRecursiveVariant().
    void setAOTSelfRecursiveFastEntry(const std::string& name,
            const FunctionEntry* fe = nullptr,
            const std::vector<BatchCalleeParamKind>* param_kinds = nullptr,
            const std::vector<uint8_t>* param_rejects_nothing = nullptr,
            BatchCalleeReturnKind return_kind = BatchCalleeReturnKind::Boxed,
            const std::vector<uint8_t>* param_dead_value_checks = nullptr) {
        aot_self_recursive_fast_entry = name;
        aot_self_recursive_fe = fe;
        aot_self_recursive_param_kinds = param_kinds ? *param_kinds
            : std::vector<BatchCalleeParamKind>();
        aot_self_recursive_param_rejects_nothing = param_rejects_nothing
            ? *param_rejects_nothing : std::vector<uint8_t>();
        aot_self_recursive_param_dead_value_checks = param_dead_value_checks
            ? *param_dead_value_checks : std::vector<uint8_t>();
        aot_self_recursive_return_kind = return_kind;
    }

    //! Set shared debug info for multi-function module compilation (AOT/batch).
    //! When set, the lowerer uses the shared DIBuilder/DICompileUnit instead of
    //! creating and finalizing its own per-function.  The caller is responsible
    //! for creating the DIBuilder+CU before lowering and finalizing after.
    void setSharedDebugInfo(llvm::DIBuilder* builder, llvm::DICompileUnit* cu) {
        shared_di_builder = builder;
        shared_di_cu = cu;
    }

    //! Control whether DWARF debug info is emitted (default: true).
    //! When false, skip DISubprogram creation and setCurrentDebugLocation
    //! is a no-op.  Caller at the module level is also responsible for
    //! skipping DIBuilder/DICompileUnit creation + finalization.
    void setEmitDebugInfo(bool v) {
        emit_debug_info = v;
    }

    //! Lowers in the size reference mode: the code that the JIT's size budget is measured on (qore#8186)
    /** The JIT keeps a function on the IR tier when its lowered code is larger than
        QoreJIT::getMaxJITLLVMInstructions(); that size is measured on the code that the lowering made before any
        reduction of the size of the lowered code, so that a reduction makes the functions that it compiles cheaper
        without making more functions compile natively (see qore_jit_reference_instruction_count() in QoreJIT.cpp).
        Every lowering that reduces the size of the code that the JIT generates must emit the form it replaces in
        this mode, and record the reduction otherwise (see getSizeReductions()): the step events of a debugger
        (emitDebugStepHook()), the release of the locals and iterators with the cleanup table below
        getCleanupPhiBudget() (getExitPhiBudget()), the release of temporaries at the exits with the calls that
        the PHI operand budget makes (getExitCleanupPhiInputBudget()), and the store of a value that the local's
        type stores unchanged without the assignment coercion (qore#8143) do.
    */
    void setSizeReferenceMode(bool v) {
        size_reference_mode = v;
    }

    //! Records SizeReductions::table_added_max, which only the functions of a split need (qore#10101)
    void setCountTableAdded(bool v) {
        count_table_added = v;
    }

    //! Estimates the size of \a func compiled whole that the JIT's size budget is checked on (qore#10101)
    /** See qore_jit_estimate_llvm_size()
    */
    static size_t estimateLLVMSize(const QoreIRFunction& func);

    //! The prefix of the QORE_IR_OPT_STATS lines of the LLVM lowering of a function
    /** "IR-OPT-LLVM" for the code that compiles, and "IR-OPT-LLVM-REFERENCE" in the size reference mode
        (setSizeReferenceMode()), whose code is only measured and then discarded: a function with a reduction that the
        JIT measures on a lowering in that mode is lowered twice in one compile, and the second lowering's lines must
        not be read as those of the code that compiles (qore#8143)
    */
    const char* llvmStatsPrefix() const {
        return size_reference_mode ? "IR-OPT-LLVM-REFERENCE" : "IR-OPT-LLVM";
    }

    //! The reductions of the size of the code that a lowering made (see setSizeReferenceMode())
    /** A lowering that made none made the code of the size reference mode.  The step events of a debugger are made
        smaller by a number of instructions in the bounds that they record; exact scalar stores record a conservative
        upper bound on their savings (exact_scalar_saved_max); the release of the locals and iterators with the
        cleanup table has no such bound.
    */
    struct SizeReductions {
        //! the releases of locals or iterators with the cleanup table that the size reference mode makes inline, and
        //! the functions whose exits release temporaries with calls that the size reference mode releases inline
        //! (getExitCleanupPhiInputBudget())
        size_t table_exits = 0;
        //! an upper bound on the instructions that table_exits add, as the guards of the calls that read the tables
        //! and the frame of their slots: the lowered code without them is not larger than that of the size reference
        //! mode (qore#10101); recorded with setCountTableAdded()
        size_t table_added_max = 0;
        //! The reference mode inlines catch bookkeeping and checks handlers at every try scope (#6392).
        size_t catch_saved_max = 0;

        static size_t addBound(size_t a, size_t b) {
            return a > std::numeric_limits<size_t>::max() - b ? std::numeric_limits<size_t>::max() : a + b;
        }

        size_t savedMax() const {
            return addBound(catch_saved_max, addBound(step_saved_max, exact_scalar_saved_max));
        }

        //! the step events of a debugger made with the step-event helper
        size_t step_events = 0;
        //! the stores of a value that the local's type stores unchanged, made without the assignment coercion that
        //! the size reference mode makes (qore#8143)
        size_t exact_scalar_stores = 0;
        //! a conservative upper bound on the instructions and exit-cleanup PHI inputs that exact_scalar_stores save
        //! relative to the size reference mode (qore#8143), so small functions far below the JIT budget skip a full
        //! reference re-lowering
        size_t exact_scalar_saved_max = 0;
        //! the fewest instructions that the step events save
        size_t step_saved_min = 0;
        //! the most instructions that the step events save
        size_t step_saved_max = 0;
        //! the bodies that the compile copied or removed after the lowerings recorded these reductions, such as the
        //! owning fast entries that a batch makes as copies of fast entries (materializeOwnedFastEntries()): the
        //! reductions then do not bound the difference to the code of the size reference mode, as a copy repeats
        //! them and a removal drops them
        size_t body_changes = 0;
        //! the instructions that simplifyLocalSlots() removed, exactly, by the name of the function they were removed
        //! from (qore#8317)
        std::map<std::string, size_t> slot_saved;

        //! true if a reduction was made
        bool any() const {
            return table_exits || catch_saved_max || step_events || exact_scalar_stores || !slot_saved.empty();
        }

        //! adds the reductions of another lowering
        void add(const SizeReductions& r) {
            table_exits += r.table_exits;
            table_added_max = addBound(table_added_max, r.table_added_max);
            catch_saved_max = addBound(catch_saved_max, r.catch_saved_max);
            step_events += r.step_events;
            exact_scalar_stores += r.exact_scalar_stores;
            exact_scalar_saved_max = addBound(exact_scalar_saved_max, r.exact_scalar_saved_max);
            step_saved_min += r.step_saved_min;
            step_saved_max = addBound(step_saved_max, r.step_saved_max);
            body_changes += r.body_changes;
            for (const auto& [name, count] : r.slot_saved) {
                slot_saved[name] += count;
            }
        }
    };

    //! The string attribute of a lowered function with the PHI operands that the inline releases at its exits make
    //! over getExitCleanupPhiInputBudget() (decimal), which the JIT's size budget adds to its instructions (qore#8143)
    /** A PHI is one instruction, but the PHI elimination and the register allocation of its operands grow with their
        number: the exit of a function with deeply nested calls is reached from each call that can raise an
        exception, and the temporaries, locals and iterators released inline there are merged with thousands of
        operands each.  The cost model of the budget was fitted on functions with up to about as many operands as
        the budget of the exits, so the operands over it are added.  The attribute is set by the lowering of every
        function that has more, in the size reference mode too, so the budget is checked on the operands of the
        inline form; with no budget of the exits (0), none is.
    */
    static constexpr const char* ExitPhiInputsAttr = "qore-exit-phi-inputs";

    //! Returns the reductions of the size of the code that this lowering made, those of its nested lowerings included
    const SizeReductions& getSizeReductions() const {
        return size_reductions;
    }

    //! Test hook of debug builds (qore#8332): the native code generation of an AOT slot map by this lowerer assigns a
    //! slot that the slot map walk did not (see AOTSlotMap::beginCodegen())
    /** The slot's key is no expression's, so code generated again from the map (the un-outlined retry of an outlined
        function, by another lowerer) finds it assigned, and only the error that the first generation left fails it
        (AOTSlotMap::codegen_error); a release build ignores it
    */
    void setAOTTestAssignSlot(bool v) {
        aot_test_assign_slot = v;
    }

    //! Enable deferred exception checking for code proven not to observe exceptions
    //! before function exit.
    //! This is not semantics-preserving for ordinary code: later instructions can
    //! otherwise run after a dirty ExceptionSink and observe uninitialized values.
    void setDeferredExceptionChecking(bool v) {
        deferred_exception_checking = v;
    }

private:
    llvm::LLVMContext& ctx;

    //! Lowers the function for lowerFunction()
    bool lowerFunctionIntern(const QoreIRFunction& func, llvm::Module& module, std::string& error);

    //! Records the error of slots assigned by the native code generation of \a func from the AOT slot map
    /** Sets AOTSlotMap::codegen_error if \a allocations has a slot that the slot map walk must assign and the error is
        not set yet (see AOTSlotMap::beginCodegen())

        @return true if AOTSlotMap::codegen_error is set
    */
    bool recordCodegenSlotError(const QoreIRFunction& func,
            const std::vector<AOTSlotMap::CodegenAllocation>& allocations);

    //! The arguments that a call hands over to the fast entry that takes its arguments over (defined below)
    struct FastEntryTakeOver;

    // Type cache
    llvm::Type* i64_type = nullptr;
    llvm::Type* i32_type = nullptr;
    llvm::Type* i1_type = nullptr;
    llvm::Type* double_type = nullptr;
    llvm::Type* ptr_type = nullptr;
    llvm::Type* void_type = nullptr;

    // The ExceptionSink* parameter for the current function
    llvm::Value* xsink_arg = nullptr;

    //! the state of the inline cancellation polls of the function that cancel_poll_func names (emitLoopCancelPoll()):
    //! the stack slots that hold the addresses of the two words that a poll reads, and the QoreCancelPollWords that
    //! qore_rt_check_cancel_poll() fills; made in the entry block of the function by its first poll
    llvm::Function* cancel_poll_func = nullptr;
    llvm::AllocaInst* cancel_poll_bits_slot = nullptr;
    llvm::AllocaInst* cancel_poll_count_slot = nullptr;
    llvm::AllocaInst* cancel_poll_words = nullptr;

    // AOT mode: emit _aot helper calls with slot indices instead of embedded pointers
    bool aot_mode = false;
    //! The calls that check whether a debugger is attached (see setAOTDebuggerChecks())
    AOTDebuggerChecks aot_debugger_checks = AOTDebuggerChecks::All;
    const AOTSlotMap* aot_slots = nullptr;
    llvm::Value* aot_ctx_arg = nullptr;   //!< QoreAOTContext* first parameter in AOT mode
    //! the current object (NaN-boxed), read at the start of the function by the first check of a call through self
    //! (QoreIROpcode::CheckCallTarget with no operand, issue #5823); null until then
    llvm::Value* current_self_bits = nullptr;
    //! the call whose check of its target (QoreIRInstruction::fused_call_check) is being lowered, whose arguments the
    //! check after them passes to its helper (issue #5824); null otherwise
    const QoreIRInstruction* fused_check_call = nullptr;
    //! the inline test of each call target that a check before a call's arguments made (emitValidObjectTest()), by
    //! the target's value: the check after the arguments, where the test dominates it, then tests only the deleted
    //! status of an object that passed it (issue #6646)
    std::unordered_map<llvm::Value*, llvm::Value*> valid_object_tests;
    //! the number of checks of call targets before the arguments of their calls lowered in the function
    uint64_t call_target_check_count = 0;
    //! a call target stored at its check before the call's arguments, to be read again for the call (issue #6872)
    struct CallTargetSpill {
        //! call_target_check_count after the check
        uint64_t check_count;
        //! the slot, in the entry block
        llvm::AllocaInst* slot;
        //! the store of the target in the slot, at the check
        llvm::StoreInst* store;
    };
    //! the call targets stored at their checks before the arguments, by the IR value of the target, until their call
    //! or another use of the value
    std::unordered_map<uint32_t, CallTargetSpill> call_target_spills;
    //! the IR value of the call target read again from its slot for its call (call_target_reload_call)
    uint32_t call_target_reload_id = 0;
    //! the value of the call target that the value read from the slot replaces until the call is lowered
    llvm::Value* call_target_reload_orig = nullptr;
    //! the call that uses the call target read again from its slot; null if there is none
    const QoreIRInstruction* call_target_reload_call = nullptr;
    //! the pin of the code of a call through a call reference (QoreIROpcode::PinCallTarget) that took over the spill of
    //! the call target it pins, and the check count of that spill, until the pinned code is stored (qore#8409)
    const QoreIRInstruction* call_target_pin_inst = nullptr;
    uint64_t call_target_pin_check_count = 0;

    //! A call whose arguments check the targets of this many calls or more reads its own target again from memory
    //! for the check after the arguments and for the call (issue #6872)
    /** The target of a call is evaluated and checked before the call's arguments (issue #5784) and used again by the
        check after them and by the call: held in a register over the code of the arguments, the targets of nested
        calls are all live together, so that register allocation and the other passes of code generation take time in
        the square of the nesting.  Such a target is stored in a slot of its own when it is checked and read from it
        again for the call; the store is removed when the call's arguments check fewer targets, where the target stays
        in a register.
    */
    static constexpr uint64_t CallTargetReloadNesting = 4;

    //! Stores the target of a call checked before its arguments in a slot of its own (issue #6872)
    void spillCallTarget(const QoreIRInstruction* check, llvm::Function* llvm_func);
    //! At the first use of a call target stored by spillCallTarget() after its check: reads it again for its call, or
    //! removes its store (issue #6872)
    void reloadCallTarget(const QoreIRInstruction* inst, const QoreIRInstruction* next);
    //! Restores the value of a call target read again for its call once the call \a inst is lowered (issue #6872)
    void endCallTargetReload(const QoreIRInstruction* inst);
    //! Stores the code that the pin \a pin of a call target gave in the slot of the spill that the pin took over, so that
    //! the call uses it after its arguments as it did the target (qore#8409)
    void spillPinnedCallTarget(const QoreIRInstruction* pin, llvm::Function* llvm_func);
    //! Removes the stores of the call targets that were not read again (issue #6872)
    void dropCallTargetSpills();
    bool aot_direct_closure_fast_entry = true;

    // Deferred exception checking for code proven not to observe exceptions before
    // function exit. Ordinary AOT code must keep this disabled to preserve Qore's
    // immediate exception propagation semantics.
    bool deferred_exception_checking = false;
    bool deferred_check_needed = false;        // set when a throwable was skipped
    //! see setAOTTestAssignSlot()
    bool aot_test_assign_slot = false;

    // Deopt counter: pointer to variant's deopt_count atomic for guard failure tracking
    void* deopt_counter_ptr = nullptr;

    // Batch callees: variant → BatchCalleeInfo for multi-function module compilation.
    // When a CallDirect targets a variant in this map, emit a direct LLVM call instead
    // of going through qore_rt_call_fast().  For Approach B eligible callees, emit
    // direct LLVM calls to the fast entry function.
    const std::unordered_map<const AbstractQoreFunctionVariant*, BatchCalleeInfo>* batch_callees = nullptr;

    // Callee AOT contexts loaded once in the logical function entry, keyed by
    // expression slot. The context mapping is immutable during an invocation.
    std::unordered_map<int32_t, llvm::Value*> aot_call_target_contexts;
    //! the storage of the class of each admitted override of a call (#5578 step 5a-3), by base and override slot
    //! (base << 32 | override): null at the function's entry, set by the first call that reaches the site to the class
    //! or to a sentinel if the override is not admitted, so that the call targets are read once per invocation
    std::unordered_map<uint64_t, llvm::AllocaInst*> aot_override_target_classes;
    //! whether the function being lowered has a loop (a block that is a loop header), -1 if not known yet: only the
    //! override branches of such a function read the overrides' classes once per invocation (#5578 step 5a-3); in a
    //! function without a loop, whose calls run once per invocation, they check each override with the combined guard
    int aot_function_has_loop = -1;
    //! a receiver that the function holds for the whole invocation (#5578 step 5a-2): its value at the entry, and the
    //! storage of its class as the receiver class helper gives it and of the address of its status, which the first
    //! call that needs them fetches (the storage is cleared at the entry)
    struct AotRetainedReceiver {
        llvm::Value* snapshot;
        llvm::AllocaInst* class_slot;
        llvm::AllocaInst* status_slot;
    };
    //! the retained receivers of the function being lowered, by local
    std::unordered_map<const LocalVar*, AotRetainedReceiver> aot_retained_receivers;
    // The callee AOT contexts and fast entries of the calls of other modules' functions (qore#6035), loaded once in
    // the logical function entry like aot_call_target_contexts
    std::unordered_map<int32_t, std::pair<llvm::Value*, llvm::Value*>> aot_cross_module_targets;
    // The buffer of the state of a call of another module's function, in the function's entry block
    llvm::AllocaInst* cross_module_call_state_storage = nullptr;
    // Calls in the same activation reuse the buffer after the preceding method returns.
    llvm::AllocaInst* native_method_context_storage = nullptr;
    // Per-function IR value definition map, lazily populated once per function when needed by AOT call-site proofs.
    std::unordered_map<uint32_t, const QoreIRInstruction*> ir_value_defs;
    bool ir_value_defs_built = false;
    bool ir_value_defs_cancelled = false;

    // Exact-class checks for receivers in locals that the code does not write, made once in the logical function
    // entry for the value of the local there; set_local_var_value() can still replace the value (of a parameter, for
    // example), so each call reuses the result only for that receiver (qore#7631).  Object validity remains guarded
    // at each call.
    struct AotExactClassGuard {
        //! the receiver in the local at the entry, which the entry cleanup of the local holds until the function exits
        llvm::Value* receiver;
        //! whether the class of that receiver is the exact class of the call target
        llvm::Value* matches;
    };
    std::unordered_map<int32_t, std::unordered_map<const LocalVar*, AotExactClassGuard>>
        aot_exact_class_guards;
    std::unordered_map<uint32_t, const LocalVar*> stable_exact_receiver_loads;
    //! the locals of the function that an outlined function-body helper that it calls can assign (the
    //! written_shared_locals of its CallAOTHelper instructions), whose entry cleanup the call releases and reloads
    //! (see recordHelperSite()): no exact-class check of such a receiver is hoisted (qore#7631)
    std::unordered_set<const void*> aot_helper_written_locals;
    std::unordered_map<uint32_t, const LocalVar*> stable_scalar_loads;

    using NativeConversionCache =
        std::unordered_map<const LocalVar*,
            std::pair<llvm::BasicBlock*, llvm::Value*>>;
    NativeConversionCache stable_int_conversions;
    NativeConversionCache stable_float_conversions;

    // Approach B fast entry: LLVM function name override and parameter mapping.
    // When fast_entry_name is non-empty, lowerFunction uses it instead of func.name
    // and initializes params from fast_entry_args instead of qore_rt_load_local().
    std::string fast_entry_name;
    //! the name of the generated native function, if not the IR function's own name; see setSymbolName()
    std::string symbol_name;
    const std::unordered_map<const void*, llvm::Value*>* fast_entry_args = nullptr;
    const std::unordered_map<const void*, BatchCalleeParamKind>* fast_entry_arg_kinds = nullptr;
    //! Proven noescape boxed parameters that borrow the caller's reference.
    const std::unordered_set<const void*>* fast_entry_borrowed_args = nullptr;
    BatchCalleeReturnKind fast_entry_return_kind = BatchCalleeReturnKind::Boxed;
    bool fast_entry_rejects_nothing_return = false;
    //! the declared return type of a fast entry
    const QoreTypeInfo* fast_entry_return_type = nullptr;
    //! the location of the signature of a fast entry, of the error of a missing return value (qore#7787)
    const QoreProgramLocation* fast_entry_signature_loc = nullptr;

    //! the fast entry that the standard entry calls (see setStandardEntryWrapper()); null for a standard entry that
    //! has the body
    llvm::Function* std_wrapper_fast_fn = nullptr;
    //! the parameters of the function, in the order of the fast entry's arguments
    std::vector<const LocalVar*> std_wrapper_params;
    //! the ABI of each argument of the fast entry
    std::vector<BatchCalleeParamKind> std_wrapper_param_kinds;
    //! the ABI of the fast entry's result
    BatchCalleeReturnKind std_wrapper_return_kind = BatchCalleeReturnKind::Boxed;
    //! the parameters that the callers of a reference parameter fast entry bind on the stack of local variables
    std::unordered_set<const void*> std_wrapper_runtime_reference_params;
    //! the captured locals that a closure's fast entry takes after its parameters
    std::vector<const LocalVar*> std_wrapper_capture_args;
    //! the ABI of each captured value's argument of the fast entry
    std::vector<BatchCalleeParamKind> std_wrapper_capture_kinds;

    // AOT self-recursive fast entry: when set, self-recursive CallDirect in AOT mode
    // emits direct LLVM calls to this function instead of qore_rt_call_direct_aot.
    std::string aot_self_recursive_fast_entry;
    // FunctionEntry pointer of the function whose fast-entry the above
    // name refers to; `is_self_rec` matches on FE identity (pointer
    // equality) rather than base-name string equality, so a call to a
    // same-named function in another namespace (e.g. `OMQ::foo` calling
    // `Util::foo`) is not mis-identified as self-recursion.
    const FunctionEntry* aot_self_recursive_fe = nullptr;
    std::vector<BatchCalleeParamKind> aot_self_recursive_param_kinds;
    std::vector<uint8_t> aot_self_recursive_param_rejects_nothing;
    //! The values that the parameters of the self-recursive fast entry take as no value (empty: unknown, every
    //! argument that can be one is checked; BatchCalleeInfo::param_dead_value_checks)
    std::vector<uint8_t> aot_self_recursive_param_dead_value_checks;
    BatchCalleeReturnKind aot_self_recursive_return_kind = BatchCalleeReturnKind::Boxed;

    // IR builder
    std::unique_ptr<llvm::IRBuilder<>> builder;

    // Block mapping: QoreIR blocks → LLVM blocks (initial blocks)
    std::unordered_map<const QoreIRBasicBlock*, llvm::BasicBlock*> block_map;

    // Final block mapping: QoreIR blocks → LLVM blocks after lowering
    // When lowering creates intermediate blocks (e.g., cmp_merge), the builder
    // ends up in a different block than the initial one. This map tracks where
    // each IR block's instructions end up, for correct PHI predecessor resolution.
    std::unordered_map<const QoreIRBasicBlock*, llvm::BasicBlock*> final_block_map;

    // Per-edge block mapping: (IR predecessor block, IR successor block) → the LLVM
    // block that outgoing edge actually originates from.  Required when lowering a
    // block's terminator emits its outgoing branches from DIFFERENT LLVM blocks —
    // e.g. TypedForeachNext*, where the done edge leaves the bounds-check block
    // while the continue edge leaves the value-extraction block — so a single
    // final_block_map entry cannot describe both edges for PHI wiring.
    std::map<std::pair<const QoreIRBasicBlock*, const QoreIRBasicBlock*>,
        llvm::BasicBlock*> edge_block_map;

    // Value mapping: QoreIR value IDs → LLVM values
    std::unordered_map<uint32_t, llvm::Value*> values;
    std::unordered_map<uint32_t, const QoreIRInstruction*> value_definitions;
    // the string constants whose only use is the method name of a PinMemberCallTarget: the call passes the name as a
    // constant C string (qore_rt_pin_member_call_target_len()), and the string is not made (qore#8419, qore#8536)
    std::unordered_set<uint32_t> pin_name_constants;
    // PinMemberCallTarget result value ID -> original receiver value ID (borrowed no-pin protocol, qore#8536)
    std::unordered_map<uint32_t, uint32_t> pin_fallback_base;
    //! Returns the effective call receiver value ID for @a inst, mapping a PinMemberCallTarget result back to its
    //! original receiver under the borrowed no-pin protocol (qore#8536)
    uint32_t effectiveCallReceiverId(const QoreIRInstruction* inst) const {
        uint32_t id = qore_ir_call_receiver_id(inst);
        if (id) {
            auto it = pin_fallback_base.find(id);
            if (it != pin_fallback_base.end()) {
                return it->second;
            }
        }
        return id;
    }
    // CheckCallTarget -> immediately following PinMemberCallTarget for the same call site (qore#8536)
    std::unordered_map<const QoreIRInstruction*, const QoreIRInstruction*> check_to_pin;
    // PinMemberCallTarget -> dominating i1 condition that is true when CheckCallTarget hit QoreCallTargetCheckCache
    std::unordered_map<const QoreIRInstruction*, llvm::Value*> pin_skip_cond;

    struct AOTHashStringExtractionCacheEntry {
        const QoreIRBasicBlock* block = nullptr;
        const LocalVar* local = nullptr;
        std::vector<std::string> keys;
        llvm::Value* success = nullptr;
        std::vector<std::pair<llvm::Value*, size_t>> sources;
        const QoreIRInstruction* instruction = nullptr;
        llvm::BasicBlock* dominance_block = nullptr;
        bool cross_call_eligible = false;
        bool imported_across_block = false;
    };

    // Borrowed hash-string values shared by adjacent imported pure calls.
    std::vector<AOTHashStringExtractionCacheEntry>
        aot_hash_string_extraction_cache;
    const QoreIRInstruction* aot_hash_string_extraction_instruction = nullptr;
    size_t aot_hash_string_extraction_reuses = 0;
    size_t aot_hash_string_extraction_overlap_reuses = 0;
    size_t aot_hash_string_extraction_cross_block_reuses = 0;

    // Typed collection state proven or materialized while lowering the current function.
    std::unordered_map<uint32_t, llvm::Value*> typed_list_data_ptrs;
    //! the frame slot of the copy that qore_rt_list_loop_source() made of a list read by a loop (or NOTHING): the
    //! reads of the list's entries that do not use typed_list_data_ptrs read the copy when there is one
    std::unordered_map<uint32_t, llvm::Value*> loop_source_slots;
#ifdef DEBUG
    //! the qore_rt_list_loop_source() call that writes each loop-source slot, and each read of a slot with the call
    //! that wrote it: every such call dominates its reads (checked when the function is complete), so a read never
    //! finds the copy of an earlier run of the loop or a slot that its loop's size read did not set on its path
    std::unordered_map<llvm::Value*, llvm::Instruction*> loop_source_calls;
    std::vector<std::pair<llvm::Instruction*, llvm::Instruction*>> loop_source_reads;
    //! the temporary scope open when each loop-source slot was registered (its mark's alloca count and scope id), or
    //! none: the scope releases the copy when it ends, so it is still open at each read of the slot's list
    struct LoopSourceOwner {
        bool scoped = false;
        size_t invoke_alloca_count = 0;
        uint32_t scope_id = 0;
    };
    std::unordered_map<llvm::Value*, LoopSourceOwner> loop_source_owners;
    //! asserts that the temporary scope that releases the loop-source slot \a slot has not ended at the read \a inst
    DLLLOCAL void assertLoopSourceOwnerOpen(llvm::Value* slot, const QoreIRInstruction* inst) const;
#endif

    //! Returns the list that a loop reads in place of \a list_boxed, the value \a id: the copy in its loop-source slot
    //! if qore_rt_list_loop_source() made one, otherwise the list itself
    llvm::Value* loopSourceList(uint32_t id, llvm::Value* list_boxed, const QoreIRInstruction* inst);

    //! Returns true if an unchecked read of the entries of the list value \a id reads the list that its loop reads: the
    //! address of the values that the loop's size read took, or the list in the loop-source slot of \a id
    /** Otherwise the read is emitted as a checked read (the index checked, a boxed value referenced): the list that it
        would read could be the original of a list that a weak reference designates, which another thread can change in
        place.  Each such read is counted (qore_dbg_loop_source_fallbacks())
    */
    bool directListReadFromSource(uint32_t id, const QoreIRInstruction* inst);

    //! Returns the value of the list that the unchecked list read \a inst reads: the list whose size bounds its loop
    //! (QoreIRInstruction::bounded_list_source_id), or its own operand
    static uint32_t directListReadSourceId(const QoreIRInstruction* inst);

    //! Returns the list that a loop that reads the entries of \a list_boxed through an address taken once reads: a copy
    //! that qore_rt_list_loop_source() makes of a list that a weak reference can change in place, or the list itself
    /** The copy is kept in a slot of the frame, released at the next run of the loop and on every way out of the
        frame (registerInvokeCleanupAlloca()); \a slot_out, if given, receives the slot.  The copy can fail (out of
        memory): the exception of \a inst is raised then, before the loop starts
    */
    llvm::Value* emitLoopSource(llvm::Module& module, llvm::Function* llvm_func, const QoreIRInstruction* inst,
            llvm::Value* list_boxed, llvm::Value** slot_out = nullptr);
    std::unordered_set<uint32_t> fixed_typed_list_outputs;
    std::unordered_set<uint32_t> reserve_typed_list_outputs;
    std::unordered_map<uint32_t, BatchCalleeReturnKind> native_call_result_kinds;
    std::unordered_set<uint32_t> direct_typed_list_read_sources;
    //! the lists of typed foreach statements that a local variable keeps for the whole loop: the statement takes no
    //! reference of its own, and a copy that it takes of a list that weak references designate stays in its cleanup
    //! slot
    std::unordered_set<uint32_t> elided_typed_foreach_refself_values;
    //! the boxed values that a store need not check if their facts say so; see qore_ir_find_checked_values()
    std::unordered_set<uint32_t> store_checked_values;
    std::unordered_set<uint32_t> reusable_hashdecl_literal_values;
    // Single-use declaration initializers that can construct the target
    // container representation directly.
    std::unordered_map<uint32_t, const QoreTypeInfo*>
        fresh_container_init_types;
    std::unordered_set<uint32_t> exact_fresh_container_values;
    size_t fused_fresh_container_inits = 0;
    size_t assigned_hash_guard_elisions = 0;

    //! The alloca that caches the value of a local variable in native code
    /** The variable of a foreach loop is assigned each element as it is (AssignmentMode::Element), so the cache of
        such a variable can hold a weak reference, which reads as its target: loadLocalCacheValue() loads the value
        as the program reads it, and storage() gives the alloca itself, to the code that stores, copies or releases
        the stored value.  A value loaded through storage() would be the weak reference;
        examples/test/ir/ir-local-slot-reads.qtest guards against such loads.
    */
    class LocalCacheSlot {
    public:
        DLLLOCAL LocalCacheSlot() = default;

        DLLLOCAL explicit LocalCacheSlot(llvm::Value* cache) : cache(cache) {
        }

        //! Returns the alloca, to store, copy or release the stored value
        DLLLOCAL llvm::Value* storage() const {
            return cache;
        }

    private:
        llvm::Value* cache = nullptr;
    };

    // Local variable allocas (LocalVar* address → alloca)
    // These maps drive instruction emission, so iterate in registration order rather than pointer-hash order.
    // Pointer values vary with allocator layout, even for identical source and prefix mappings.
    using LocalAllocaMap = llvm::MapVector<const void*, LocalCacheSlot>;
    LocalAllocaMap local_allocas;
    // One-time initialization of these slots, after the native entry check has admitted the call.
    llvm::BasicBlock* locals_entry = nullptr;

    //! Loads the boxed value of a local variable from its cache as the program reads it
    /** The value of an IR-only variable of a foreach loop that holds a weak reference is its target: an object is
        borrowed from the weak reference in the cache, and a list or a hash is held as the value of a reference is
        (see below); a reference held by such a variable is dereferenced.  Every other value is
        loaded as it is.  The runtime helper that reads such a variable is only called when the flag of a typed
        variable is set (see element_local_read_flags), or for a node held by an untyped variable; with
        \a load_builder, which inserts outside the current block (as in the entry block), it is called for any value,
        since no block can be split there, and the target is always borrowed (the variable has no element there yet).

        The value that a reference held by an untyped variable reads as, and the list or hash of a weak reference, are
        owned by the read, which holds it in a slot of the read site (qore_rt_read_element_local_held()), released as
        the slots of emitReferenceLocalRead() are; \a reference_read_slot, if not null, is set to that slot (for
        reference_read_slots), or to nullptr.

        With \a receiver_slot and \a receiver_flag (not with \a load_builder), the read is the receiver of a call:
        the object of a weak reference is returned with a reference of its own, which is stored in the slot, and the
        flag is set to 2; the call releases it when it returns (qore_rt_read_element_local_receiver(),
        endWeakReceiverCall(), qore#6594).  The slot and the flag are left as they are for any other value, which is
        read as without them
    */
    DLLLOCAL llvm::Value* loadLocalCacheValue(const void* key, const LocalCacheSlot& slot, llvm::Module& module,
            llvm::IRBuilder<>* load_builder = nullptr, const char* name = "",
            llvm::AllocaInst** reference_read_slot = nullptr, llvm::AllocaInst* receiver_slot = nullptr,
            llvm::AllocaInst* receiver_flag = nullptr);

    //! Emits the call that raises the error of a return statement that returns no value
    /** The error is the one the AST interpreter raises for such a return statement ("<return statement> expects
        type ..."), for the given declared return type.
    */
    DLLLOCAL void emitReturnStatementNothingError(llvm::Module& module, const QoreTypeInfo* return_type);

    // Track LocalVars that underwent COW in HashKeyStore/ListIndexStore
    // These need fresh reload from runtime stack on next LoadLocal to get updated value
    std::unordered_set<LocalVar*> cow_modified_locals;

    // Ordered list of unique LocalVar* pointers that need instantiation/uninstantiation
    std::vector<LocalVar*> function_locals;

    // Locals first accessed in the entry block (should be instantiated at function entry)
    std::vector<LocalVar*> entry_locals;

    // Set of entry-block locals (for quick lookup)
    std::unordered_set<const void*> entry_locals_set;

    // Track which non-entry-block locals have had their instantiation code emitted
    std::unordered_set<const void*> instantiated_non_entry_locals;

    // Set of locals that have explicit UninstantiateLocal instructions in the IR
    // (block-scoped locals that need mid-function destruction)
    std::unordered_set<const void*> block_scoped_locals;

    //! The locals that an on_block_exit handler of the current function declares in a scope of its own
    /** These have explicit InstantiateLocal and UninstantiateLocal instructions in the IR of the handler, not in the
        IR of the function.  The handler instantiates and pops them at its own scope: instantiating a closure-bound
        one at the function's entry as well put its variable below the variables that the function declares, so that
        popping it at the end of its scope, which pops the top of the closure variable stack, popped one of them
        instead (qore#5707)
    */
    std::unordered_set<const void*> handler_block_scoped_locals;

    // Set of all body locals owned by the current IR function.  This is
    // intentionally separate from pre_instantiated_locals: IR-only body locals
    // can be callee-owned without being present on the runtime local stack.
    std::unordered_set<const void*> current_body_locals;

    // For pre-instantiated closure-use block-scoped locals (loop-body closure captures):
    // i1 alloca flags tracking whether the CVV is currently on the cvstack.
    // Initialized to true (evalTiered pre-instantiates them).  Cleared to false by
    // UninstantiateLocal (pop-only).  Set to true by StoreLocal (conditional re-push).
    // Used by emitPreInstClosureReInstantiation() at function exit to re-push any
    // remaining popped CVVs so evalTiered's cleanup can pop exactly one per variable.
    llvm::MapVector<const void*, llvm::AllocaInst*> closure_pre_inst_flags;

    // Track which value IDs already contain NaN-boxed i64 (from Invoke, Call, CatchException,
    // make_string, .any ops, LoadLocal).  Values NOT in this set are raw typed values.
    std::unordered_set<uint32_t> nanboxed_values;

    // Boxed source values retained when a typed collection read is unboxed.
    // Generic calls and NOTHING guards must observe the source value rather
    // than re-boxing a native zero produced from a sparse list entry.
    // The source of a ListGetInt or ListGetFloat is an element borrowed from its list, which boxValue() and the
    // arguments of a compiled call give to later consumers without a reference of their own.  This is safe because
    // the IR reads a typed element so only where nothing can release the list while the read is used (qore#7372):
    // in a bounded loop over a list local, only when the loop neither assigns nor changes the list and makes no call
    // that can (qore_ir_specialize_bounded_typed_list_reads()), and the read itself is used only in the loop: that
    // function does not check it, but it holds by construction, as a use after the loop takes the value through a
    // Phi, and a Phi never has an entry here (entries are added only by the lowering of ListGetInt and
    // ListGetFloat); and in a functional operator (map, select, foldl, foldr, map with select), from its input
    // list, which is held for all its iterations (a read of a local that the operator's expressions can assign
    // takes a reference of its own, see qore_ir_find_local_reads_overwritten_before_use()), whose results are new
    // values or Phis of native values, not the read itself
    std::unordered_map<uint32_t, llvm::Value*> native_boxed_sources;
    //! The native arguments of fast entries that QORE_AOT_DEBUG reported as needing no NOTHING guard (see
    //! fastEntryArgumentNeedsNothingGuard()), so that each is reported once
    mutable std::unordered_set<uint32_t> reported_native_fast_entry_args;
    std::unordered_map<uint32_t, BatchCalleeParamKind>
        native_boxed_source_kinds;

    // Value IDs known not to be NOTHING.  This is intentionally narrower than
    // assigned-state: only typed locals proven assigned on every load contribute
    // here, so auto/any values assigned to NOTHING are not misclassified.
    std::unordered_set<uint32_t> known_not_nothing_values;

    // LocalVar* keys whose LoadLocal results can be marked known-not-NOTHING.
    std::unordered_set<const void*> assigned_non_nothing_locals;

    // Set of LocalVar* (as void*) that are pre-instantiated by the caller (tiered
    // compilation); skip qore_rt_instantiate_local / qore_rt_uninstantiate_local for these.
    const std::unordered_set<const void*>* pre_instantiated_locals = nullptr;
    //! the pre-instantiated locals of a handler function in native code: those of its IR function and the locals that
    //! it declares other than closure-bound ones (see lowerFunction(), #6002)
    std::unordered_set<const void*> handler_pre_instantiated_locals;

    // Set of LocalVar* (as void*) that are only accessed by LoadLocal/StoreLocal
    // in fully-lowered IR code.  For these locals, skip qore_rt_assign_local
    // and related runtime-stack synchronization when ownership permits.
    const std::unordered_set<const void*>* ir_only_locals_set = nullptr;

    // Original IR-only set used only for reload decisions. AOT may remove body
    // locals that need runtime ownership from ir_only_locals_set so StoreLocal
    // still syncs them, but those locals remain invisible to AST callbacks.
    const std::unordered_set<const void*>* reload_exempt_locals_set = nullptr;

    // Phase 4: True when ALL locals in the function are invisible to AST
    // callbacks, meaning reloadAllLocalsFromRuntime() can be skipped entirely
    // after calls.
    bool all_locals_reload_exempt = false;

    // Sets of IR-only locals that use native (unboxed) allocas.
    std::unordered_set<const void*> native_int_locals;
    std::unordered_set<const void*> native_float_locals;
    std::unordered_set<const void*> native_bool_locals;

    // Set of body locals that are IR-only — these can have their allocas initialized
    // to NOTHING directly instead of loading from the runtime stack (since the fast
    // call path skips their instantiation when all body locals are IR-only).
    std::unordered_set<const void*> ir_only_body_locals;

    // AOT body locals are pre-instantiated by the runtime frame wrapper with an
    // initial NOTHING value. LLVM allocas can therefore start at their default
    // without an entry qore_rt_load_local_aot(); runtime-owned StoreLocal/lvalue
    // mutation paths reload after publishing a real value to the runtime stack.
    std::unordered_set<const void*> aot_body_locals;

    // AOT-adjusted IR-only set: removes pre-instantiated body locals that need
    // runtime-stack ownership. Proven-assigned native int/float locals can stay
    // IR-only because they carry no references and cannot trigger double-free.
    std::unordered_set<const void*> aot_adjusted_ir_only;
    //! the reload-exempt locals without the handlers' locals that the native code keeps on the runtime stack (#5951)
    std::unordered_set<const void*> aot_reload_exempt;
    //! the IR-only locals without the handlers' locals, for a function whose handlers use the table protocol (#5951)
    std::unordered_set<const void*> handler_demoted_ir_only;
    //! the locals that the JIT code instantiates at its entry and uninstantiates at each of its exits, in their
    //! declaration order
    /** The locals that the coordinator of a split function instantiates (QoreIRFunction::jit_entry_runtime_locals,
        qore#6379), and the handlers' IR-only locals that the JIT code of a function whose handlers use the table
        protocol keeps on the runtime stack (handler_demoted_ir_only, qore#8018): no wrapper of JIT code instantiates an
        IR-only local, and an exception that leaves the function must not leave one that its first store instantiated
    */
    std::vector<LocalVar*> entry_runtime_locals;
    //! the pre-instantiated locals with the handlers' locals of entry_runtime_locals (qore#8018)
    std::unordered_set<const void*> handler_demoted_pre_instantiated;
    //! The locals with IR storage (QoreIRFunction::hasIRStorage()) when the function has reference slot locals: the
    //! set that ir_only_locals_set points to, which then includes them
    std::unordered_set<const void*> ir_storage_locals;
    //! The body locals of the function being lowered, which hold a reference only if a store gives them one or the
    //! function creates one (see usesReferenceFlag())
    std::unordered_set<const void*> reference_flag_body_locals;
    //! True if the function being lowered creates a reference (\\var), so that any local of a type that can hold
    //! one can be given one (see usesReferenceFlag())
    bool function_creates_reference = false;

    // Lazy local-cache invalidation. Calls that can execute AST/Qore code bump
    // the function epoch; LoadLocal reloads only the specific stale local it
    // reads. This keeps LLVM IR size O(calls + local reads), not O(calls * locals).
    llvm::AllocaInst* local_reload_epoch = nullptr;
    //! if user code can run in the function, which can change a top-level local (qore_ir_function_may_run_user_code())
    bool checks_user_code = false;
    //! the address of the thread's q_user_code_runs; null if the function reads no cached top-level local (qore#9912)
    llvm::Value* user_code_runs_ptr = nullptr;
    //! q_user_code_runs at the entry of the function
    llvm::Instruction* user_code_runs_at_entry = nullptr;
    //! q_user_code_runs when the function last read the cache of each top-level local
    llvm::MapVector<const void*, llvm::AllocaInst*> local_user_code_runs;
    llvm::MapVector<const void*, llvm::AllocaInst*> local_valid_epochs;
    bool local_reload_boundary_cleanup_pending = false;

    // Saved on_block_exit handler count at function entry (for LIFO cleanup)
    llvm::Value* obe_saved_count = nullptr;

    // Saved catch-scope stack depth.  With specialized tracking this is an i64
    // alloca populated on the first dynamically entered catch scope; otherwise
    // it is the legacy entry-time qore_rt_catch_depth() result.
    llvm::Value* catch_depth_saved = nullptr;

    // Number of runtime catch scopes currently active in this native frame.
    // Kept in an alloca so LLVM can promote it to SSA and remove unwind guards
    // from exits statically known to be balanced.
    llvm::AllocaInst* catch_scope_count = nullptr;

    // LLVM blocks where this frame enters a runtime catch scope.  Final exit
    // lowering uses forward reachability from these blocks to omit unwind
    // guards on exits that cannot possibly own an active catch scope.
    std::unordered_set<llvm::BasicBlock*> catch_entry_blocks;

    // True when the current function contains deferred on_block_exit handlers.
    bool has_on_block_exit_handlers = false;

    //! True if the function has an instruction that runs code of the AST interpreter that can assign a local
    //! (qore_llvm_inst_runs_local_writing_ast(): find, context, the argument of a sized buffer, the reference
    //! expression of a foreach loop), whose expressions are evaluated as AST
    /** Such an expression can change any local variable on the runtime stack.  Not reliable if the function has
        on_block_exit handlers, as the scan ends at the first of them
    */
    bool has_ast_expressions = false;

    // Per-scope saved on_block_exit counts (scope_id -> saved count value)
    // Used by ScopeEnter/ScopeExit for nested on_exit handler execution
    std::unordered_map<uint32_t, llvm::Value*> scope_obe_counts;
    //! the number of catch scopes of the frame open at each ScopeEnter (catch_scope_count, or the depth of the catch
    //! stack without it): the landing pad of a try statement leaves the catch scopes opened in its try block (#5969)
    std::unordered_map<uint32_t, llvm::Value*> scope_catch_counts;

    // Entry-block load values for native pre-instantiated locals (tiered
    // compilation). qore_rt_load_local creates +1 ref at entry; these must be
    // decref'd at function exit. Boxed locals use cleanup allocas below so
    // lvalue mutation can clear the cached ref before the exit path.
    std::vector<llvm::Value*> preinstantiated_entry_loads;

    // Cleanup slots for boxed pre-instantiated entry loads, keyed by LocalVar*.
    // The alloca cache borrows this same +1 ref. Lvalue operations that mutate
    // the local clear the slot before the runtime mutation so cached refs do not
    // delay destruction or force copy-on-write.
    std::vector<llvm::AllocaInst*> preinstantiated_entry_cleanup_allocas;
    //! the entry cleanup of each local in preinstantiated_entry_cleanup_allocas, in the order of their registration
    /** getReleasedReloadLocals() walks it, and the order of the locals that it gives is that of the records of the
        handler local table (and so of the slots of the cleanup frame) for the locals that have no IR slot: keyed by
        the addresses of the locals, a hash map gave the order of the layout of the heap (qore#8907)
    */
    llvm::MapVector<const void*, llvm::AllocaInst*> preinstantiated_entry_cleanup_by_local;
    //! the parameters that take their arguments over and that the normal entry took from their runtime variables
    //! (qore_rt_take_param()), with their LocalVar and the cleanup slot that owns the value (issue #5958): a function
    //! that can deoptimize takes none (the deoptimization exit asserts it)
    std::vector<std::pair<LocalVar*, llvm::AllocaInst*>> taken_param_cleanups;

    // Allocas for fast entry param locals (Approach B).
    // At exit, the current alloca value is loaded and decref'd.  StoreLocal
    // keeps IR-only boxed locals owned by their local alloca so statement-temp
    // cleanup can run without dangling cached locals.
    std::vector<llvm::AllocaInst*> fast_entry_param_allocas;
    std::unordered_map<const void*, llvm::AllocaInst*> fast_entry_param_allocas_by_local;
    //! the parameters of an object type whose object the prologue of a fast entry marks with a real reference, as the
    //! binding of a parameter on the runtime stack does (qore#8327); their allocas are real reference allocas
    std::unordered_set<const void*> fast_entry_object_param_keys;
    //! the allocas of the parameters in fast_entry_object_param_keys (for isRealReferenceAlloca())
    std::unordered_set<const llvm::AllocaInst*> fast_entry_object_param_allocas;
    //! the arguments of native locals that the prologue of a fast entry took a reference to, released at exit with
    //! preinstantiated_entry_loads
    std::vector<llvm::Value*> fast_entry_converted_arg_refs;
    //! the block that returns from the debugger entry of an AOT fast entry (emitAOTDebugFastEntry())
    llvm::BasicBlock* debug_fast_entry_end = nullptr;
    //! Marks the returns of the paths that leave a fast entry before its prologue acquires its parameters:
    //! \a stack_overflow_bb and the debugger entry (QORE_FAST_ENTRY_EARLY_EXIT_MD)
    /** The prologue acquires the parameters after the call is admitted (#7091), so the entry owns no reference at these
        returns; the copy that takes its arguments over (materializeOwnedFastEntries()) owns those that its callers
        hand over from its start, and releases them there (issue #6105)
    */
    DLLLOCAL void emitFastEntryEarlyExitReleases(llvm::Module& module, llvm::BasicBlock* stack_overflow_bb);
    //! Emits the call of the fast entry \a owned_fn that takes over the arguments of \a take_over: the slots that it
    //! hands over are cleared right before the call (issue #6105)
    DLLLOCAL llvm::CallInst* emitOwnedFastEntryCall(llvm::Function* owned_fn, const FastEntryTakeOver& take_over,
            llvm::ArrayRef<llvm::Value*> call_args);

    // Boxed IR-only locals that are neither fast-entry params nor backed by a
    // pre-instantiated cleanup slot. Their alloca owns the current value and
    // must be decref'd at block scope exit and function exit.  Body locals are
    // registered when preCreateLocalAllocas() creates their alloca, so every
    // scope exit and return sees them regardless of block lowering order.
    std::vector<llvm::AllocaInst*> owned_ir_local_allocas;
    std::unordered_set<const void*> owned_ir_local_alloca_keys;

    //! A constant table of slots of the cleanup frame that a runtime helper reads (qore#6299)
    /** The calls of the helper reference \c placeholder, a private global, until finalizeCleanupFrame() replaces it
        with the constant array of the entries of the table (uint64_t, see QORE_FRAME_ENTRY_SHIFT): the index of the
        slot of the cleanup frame that \c slots gives, shifted and or'ed with its tag in \c bits, or \c bits itself
        for an entry without a slot (a local on the runtime stack).  The tables used to be arrays of the addresses of
        the slots, written in the entry block: a function with many slots had thousands of stores there, which made
        LLVM's code generation superlinear.
    */
    struct CleanupFrameTable {
        //! true if the helper form is used
        bool active = false;
        //! the global that the calls reference, made with the first call; null before
        llvm::GlobalVariable* placeholder = nullptr;
        //! the slot of each entry (an alloca in the entry block), or null for an entry that has none
        std::vector<llvm::WeakTrackingVH> slots;
        //! the tag of each entry with a slot; the entry itself otherwise
        std::vector<uint64_t> bits;

        //! Adds an entry
        DLLLOCAL void add(llvm::Value* slot, uint64_t entry_bits) {
            slots.emplace_back(slot);
            bits.push_back(entry_bits);
        }

        //! Returns the number of entries
        DLLLOCAL size_t size() const {
            return slots.size();
        }

        //! Resets the table (an unused placeholder is left to the module, which drops an unused private global)
        DLLLOCAL void clear() {
            active = false;
            placeholder = nullptr;
            slots.clear();
            bits.clear();
        }
    };

    //! The cleanup frame of the function: an array of 8-byte slots in the entry block (qore#6299)
    /** Each alloca that a table of slots of a runtime helper covers (a CleanupFrameTable, the reload chain slots of
        the flushes and the records of the table-driven handler code) is replaced with a slot of this array once the
        function is lowered (finalizeCleanupFrame()), and the tables give the slots by their indexes: nothing is
        written to describe them when the function is entered, as the addresses of the slots were.  Made with the
        first table; its size is set by finalizeCleanupFrame().
    */
    llvm::AllocaInst* cleanup_frame = nullptr;
    //! the buffer of the arrays that the code of one IR instruction passes to the runtime (the operands of a call or
    //! of the construction of a container): one entry-block alloca of the function, whose slots every instruction
    //! uses again, so that the frame holds the arrays of one instruction instead of those of all of them (qore#6415);
    //! made with the first array and given its size when the function is finalized (sizeCallArrayBuffer())
    llvm::AllocaInst* call_array_buffer = nullptr;
    //! the slots of call_array_buffer in use by the instructions being lowered (CallArrayScope)
    unsigned call_array_top = 0;
    //! the most slots of call_array_buffer in use at once
    unsigned call_array_max = 0;

    //! returns the address of \a slots 8-byte slots of the call array buffer for the IR instruction being lowered
    /** the slots stay the instruction's until its lowering ends (lowerInstruction()); the address is computed in the
        entry block, so that it is available in every block of the instruction's code
    */
    DLLLOCAL llvm::Value* allocCallArray(llvm::Function* llvm_func, unsigned slots);

    //! gives the call array buffer the size of the most slots in use at once
    DLLLOCAL void sizeCallArrayBuffer();

    //! Returns the cleanup frame of the function, making it if it has none
    llvm::AllocaInst* getCleanupFrame(llvm::Function* llvm_func);
    //! Returns the declaration of \c qore.frame.new in \a module, adding it if it has none (qore#8380)
    /** The function that stands for the cleanup frame of a function from finalizeCleanupFrame() to
        lowerCleanupFrames(): \c nounwind, \c willreturn, and accessing only memory that the code cannot reach, so that
        the optimizer keeps its calls and orders nothing around them; never defined, so a call left in the code would
        be an unresolved symbol (checkCleanupFramesLowered())
    */
    DLLLOCAL llvm::Function* getCleanupFrameFunction(llvm::Module& module);
    //! Returns the global that the calls of \a table reference, making it if it has none
    llvm::GlobalVariable* getCleanupFrameTable(llvm::Module& module, CleanupFrameTable& table, const char* name);
    //! Returns true if \a slot can be a slot of the cleanup frame: an alloca of one element of at most 8 bytes in the
    //! entry block of its function
    bool isCleanupFrameSlotCandidate(const llvm::Value* slot) const;
    //! Returns the AOT context for an argument of a helper that reads a cleanup frame table: null in JIT code
    llvm::Value* getCleanupFrameAotContext() const;
    //! Replaces the allocas that the tables cover with slots of the cleanup frame and makes the constant tables, once
    //! the function is lowered
    /** The reload chain slots are the first slots of the frame, at their indexes (getReloadChainSlotIndex()).  The
        entry block clears the frame with one memset, which replaces the stores that cleared each alloca.
        @return false, with \a error set, if a finalization loop was cancelled (qore_finalize_cancelled()), leaving
        a table incomplete, or if a slot of a table cannot be a slot of the frame: the function must then be refused
        (qore#6299, qore#6305)
    */
    bool finalizeCleanupFrame(llvm::Function* llvm_func, const std::string& fn_name, std::string& error);
    //! Makes the constant array of the entries of \a table and replaces its placeholder with it, giving each slot an
    //! index in the frame; false if a slot of the table is not a candidate (isCleanupFrameSlotCandidate())
    bool finalizeCleanupFrameTable(llvm::Function* llvm_func, CleanupFrameTable& table, const char* name);
    //! Makes \a frame, an alloca that getCleanupFrame() made, the cleanup frame of \a count slots at the start of the
    //! entry block of \a llvm_func: a call of qore.frame.new that replaces it (qore#8380), or the alloca itself with
    //! QORE_JIT_DISABLE_FRAME_INTRINSIC; returns the frame
    llvm::Instruction* makeCleanupFrameBase(llvm::Function* llvm_func, llvm::AllocaInst* frame, size_t count);
    //! Gives the cleanup frame \a base (makeCleanupFrameBase()) and the memset \a clear that clears it \a count slots
    void setCleanupFrameSize(llvm::Instruction* base, llvm::CallInst* clear, size_t count);
    //! Removes the stores of zero to the slots \a slots (the address of each, with its index in \a count slots) that
    //! come after the memset \a clear of the frame \a base in the entry block, before anything else uses the slot
    /** The scan stops at the first call given the frame or the address of one of its slots, which could write any
        slot, and at the first use of the address of a slot of \a slots by anything but a load or a store to it.
    */
    void removeClearedSlotStores(llvm::BasicBlock& entry, llvm::Instruction* base, llvm::CallInst* clear,
            const std::unordered_map<const llvm::Value*, uint32_t>& slots, size_t count);

    //! The cleanup frame that finalizeCleanupFrame() made, until finalizeExitFrameSlots() is done with it
    struct MadeCleanupFrame {
        //! the frame: the call of qore.frame.new, or the alloca (QORE_JIT_DISABLE_FRAME_INTRINSIC); null if the
        //! function has no frame
        llvm::Instruction* base = nullptr;
        //! the memset that clears the frame in the entry block
        llvm::CallInst* clear = nullptr;
        //! the slots of the frame
        size_t slots = 0;
        //! the users of the frame as made, for QORE_IR_OPT_STATS
        size_t frame_users = 0;
        //! the uses of the addresses of the slots as made, for QORE_IR_OPT_STATS
        size_t slot_uses = 0;
    };
    //! the frame that finalizeCleanupFrame() made for finalizeExitFrameSlots()
    MadeCleanupFrame made_cleanup_frame;

    //! The default of getExitFrameSlotEdges()
    /** In the rtstack and calls functions of 200 to 800 statements of qore#8317, the optimized merged exit has PHIs
        of 2063 to 8063 incoming values (rtstack) and 999 to 3999 (calls), one per predecessor of the exit after the
        optimizer merges its blocks; the threshold is compared with the edges into the exit's heads before
        optimization (exitEdges()), which is an estimate of that number, not a bound in either direction; the
        functions of the perf rows have fewer edges (their code is not changed)
    */
    static constexpr size_t DefaultExitFrameSlotEdges = 256;
    //! Returns the most edges into the merged exit of a function (exitEdges()) whose allocas that the exit reads are
    //! not made slots of the cleanup frame (finalizeExitFrameSlots()): QORE_JIT_EXIT_FRAME_SLOT_EDGES, or
    //! DefaultExitFrameSlotEdges by default; 0 turns the move off (qore#8382)
    /** The same rule and threshold in every mode (JIT, the size reference mode and AOT); the JIT and qcc lower the
        same function differently, so their edge counts differ and the move can happen in one and not the other
    */
    static size_t getExitFrameSlotEdges();
    //! Returns the predecessor edges of the heads of the merged exit of the function being lowered: the error return
    //! (error_return_block), the exception exit (exception_exit_tail), the shared return (return_tail) and the common
    //! cleanup of the landing pads (function_common_cleanup), which the optimizer merges into one exit
    /** In the size reference mode, those of the lowered code: the exception edges of the checks of the coercions that
        only that mode makes (ref_only_exception_checks), and the edges from the blocks that it creates for them only
        (RefOnlyExceptionReach::own), are not counted, so that both modes make the same decision
        (finalizeExitFrameSlots(), qore#8143)
    */
    size_t exitEdges(const llvm::Function* llvm_func) const;
    //! Makes the allocas that the merged exit of \a llvm_func reads slots of its cleanup frame when the exit has more
    //! edges than getExitFrameSlotEdges() (qore#8382); prints the cleanup-frame line of QORE_IR_OPT_STATS
    /** Every exception check of a function branches to its merged exit, which releases the temporaries that the exits
        release inline (the first getTempReleaseInlineTemps()), the boxed-local cleanup values and the locals that
        are released inline; as allocas, SROA promotes them, and the value of each at the merged exit becomes a PHI
        node with an incoming value for each edge, nearly all the constant 0.  With thousands of edges, x86-64's
        register coalescer is quadratic in those PHIs (reMaterializeTrivialDef() walks every def and use of the PHI's
        register for each copy of the constant).  As slots of the frame, which the optimizer does not promote, they
        keep their loads, stores and inline releases, through constant GEPs of the frame, as the table-released
        temporaries do, and no such PHI forms.

        Every alloca of the entry block of at most 8 bytes (isCleanupFrameSlotCandidate()) that an instruction of a
        block reachable from a head of the merged exit loads moves: its lifetime markers are removed, its slot comes
        after the others (the frame is resized, or made for these slots if the function has none) and its stores of
        zero before anything else uses it are removed (removeClearedSlotStores()).  Called after simplifyLocalSlots(),
        whose work on these allocas it keeps, in every mode; a cancelled walk of the exit moves nothing, which is
        correct.  A function whose merged exit has at most getExitFrameSlotEdges() edges is unchanged.
        @return the number of allocas moved
    */
    size_t finalizeExitFrameSlots(llvm::Function* llvm_func, const std::string& fn_name);
    //! Returns the index of \a slot in the cleanup frame, giving it the next one if it has none
    uint32_t getCleanupFrameIndex(llvm::Value* slot);
    //! the slots of the cleanup frame, in the order of their indexes (finalizeCleanupFrame())
    std::vector<llvm::Value*> cleanup_frame_slots;
    //! the index of each slot in the cleanup frame (finalizeCleanupFrame())
    std::unordered_map<const llvm::Value*, uint32_t> cleanup_frame_index;

    // The slots of owned_ir_local_allocas, as a table of the cleanup frame.  The inline
    // cleanup emits one load/store/decref triple per IR-only local in the shared
    // error-return block; once SROA promotes those slots, every local needs a PHI
    // for every edge reaching that block, so the PHI count is
    // (locals x exit edges) and code generation becomes superlinear.  Keeping the
    // slots in the cleanup frame keeps them in memory, so the cleanup is a single
    // qore_rt_cleanup_run_frame() call and no PHI is required.  Prepared at
    // function finalization, when both factors are known, and only when their
    // product exceeds getCleanupPhiBudget() -- every other function keeps the
    // inline triples and full SSA promotion of its locals.
    CleanupFrameTable boxed_exit_cleanup_table;
    //! Lexical locals in the exact order of the boxed cleanup entries, for exception location changes.
    std::vector<const LocalVar*> boxed_exit_cleanup_locals;

    // The slots of iterator_cleanup_allocas, as a table of the cleanup frame.  Same
    // problem and same remedy as boxed_exit_cleanup_table: emitLateExitCleanup()
    // repeats the per-iterator load/release/clear sequence at every return and
    // resume, so once SROA promotes the slots the merged common return needs
    // (iterators x exits) PHI operands.  Prepared at function finalization.
    CleanupFrameTable iterator_cleanup_table;
    //! The table form of the iterators that an exception exit releases with the statement temporaries: those without
    //! a place among the locals (see positioned_iterator_allocas), which the release of the locals releases instead
    CleanupFrameTable iterator_cleanup_unpositioned_table;

    // Allocas for Invoke/ConstString results that need cleanup at function exit.
    // qore_rt_invoke_expr returns +1 ref; these allocas track the results so they
    // can be decref'd at exit (matching the IR interpreter's cleanup vector).
    std::vector<llvm::Value*> invoke_result_allocas;
    //! the entry of each of invoke_result_allocas in invoke_cleanup_table, if it has one, in registration order: the
    //! release sequences release the temporaries from getTempReleaseInlineTemps() on with calls of
    //! qore_rt_cleanup_release_frame_slots() with tables of their entries (qore#5962, qore#8350)
    std::unordered_map<llvm::Value*, unsigned> invoke_cleanup_slot;
    //! the entry of each of invoke_result_allocas that is not a persistent cleanup in exit_temp_cleanup_table, if it
    //! has one: an exit that holds the values of the returns that an exception interrupts runs the array in the
    //! ranges between their slots (qore#5989)
    std::unordered_map<llvm::Value*, unsigned> exit_temp_cleanup_slot;

    //! Releases the first \a count entries of the cleanup frame table \a table in reverse order, except those in
    //! \a skip, with one call of qore_rt_cleanup_run_frame() for each run of entries between the skipped ones
    /** The release is that of an inline load/store/decref sequence over the entries that are not skipped, last
        registered first, and takes a number of instructions in the number of skipped entries and not in \a count
        (qore#5989).
        @param skip the indexes of the entries not to release, in any order

        Each call is recorded in exit_cleanup_calls, so that inlineExitCleanupCalls() can replace it with the inline
        sequence once the function is lowered.
    */
    void emitCleanupArrayRunSkipping(llvm::Module& module, CleanupFrameTable& table, const char* name,
        unsigned count, std::vector<unsigned> skip);

    //! A call of qore_rt_cleanup_run_frame() that releases temporaries at an exit (emitCleanupArrayRunSkipping())
    struct ExitCleanupCall {
        //! the call
        llvm::CallInst* call;
        //! true for a call of emitInvokeCleanup() (invoke_cleanup_table), false for one of
        //! emitExitStatementCleanup() (exit_temp_cleanup_table)
        bool invoke;
        //! the first entry of the table that the call releases
        unsigned first;
        //! the number of entries that it releases, from the last
        unsigned count;
    };
    //! the calls of qore_rt_cleanup_run_frame() that release temporaries at the exits of the function being lowered
    std::vector<ExitCleanupCall> exit_cleanup_calls;

    //! an inline release of a cleanup slot: the load of its value, the store of NOTHING into it and the release
    //! (emitCleanupSlotRelease(), emitInvokeSlotRelease()); held weakly, as code emitted later can delete them (a
    //! block removed), in which case the handle is null
    struct InlineSlotRelease {
        //! the slot (an alloca of the function)
        llvm::WeakVH slot;
        //! the load of its value
        llvm::WeakVH load;
        //! the store of NOTHING into it
        llvm::WeakVH clear;
        //! the release of the value loaded
        llvm::WeakVH call;
    };
    //! the inline releases of cleanup slots of the function being lowered (removeEmptySlotReleases())
    std::vector<InlineSlotRelease> inline_slot_releases;

    //! Removes the inline releases of cleanup slots that cannot hold a value where they are made (qore#6392)
    /** The exits of a function, an exception exit in particular, release the temporaries of every scope that they
        leave, each with the release of every cleanup slot that it covers (the exception exit of a try block releases
        the same slots up to four times in a row), and a release of a slot that an earlier one emptied releases
        NOTHING.  LLVM keeps these: the address of a slot is given to the runtime helpers that convert a value into it
        or take a value from it (qore_rt_coerce_value_aot(), qore_rt_take_store_value(), the calls that take their
        arguments over), so a call made after it could write it, and the release of NOTHING is a call.

        This decides with a forward data flow over the CFG, for each slot of inline_slot_releases, whether it may
        hold a value: a store of a constant NOTHING into it empties it; a store of anything else into it, and a call
        of one of the runtime helpers that write it only while they run (given the slot, or an array of the
        function that holds its address and that only those helpers are given), can put a value in it; so can every
        instruction that uses the cleanup frame other than the helpers that only release slots (the runtime helpers
        that write slots by their indexes, as in gateExitCleanupCalls()).  A slot with any other use of its address
        is left alone.  A release of a slot that no path can have put a value in since it was emptied is removed.

        QORE_IR_OPT_STATS prints what it did (empty-slot-release).
        @return the number of releases removed
    */
    size_t removeEmptySlotReleases(llvm::Function* llvm_func);
    //! the tables of the calls of exit_cleanup_calls that release only some entries of their run: those whose slots
    //! may hold a value (gateExitCleanupCalls()) or that are not released inline (inlineExitCleanupCalls()), and those
    //! of the calls of the release sequences (emitTempReleaseTable()), made by finalizeCleanupFrame() with the other
    //! tables
    std::vector<CleanupFrameTable> exit_cleanup_subtables;

    //! Decides the form of the calls of exit_cleanup_calls once the function is lowered: the inline release of the
    //! entries of the temporaries registered first, and the calls, gated, for the others
    /** The calls are emitted at the exits of every function whose tables are active, which bounds the code of a
        function with many exits (qore#5989).  At an exit, a call reads every entry of its table, about 8
        instructions for an empty slot, also at a return taken before any temporary holds a value; the inline
        sequence of a promoted slot folds away there (qore#7905), but it makes the slots SSA values merged at every
        exit, with a call site for each release, whose register allocation makes the compile time grow with exits x
        temporaries (qore#8197).

        So the temporaries registered first are released inline at every exit, up to getExitCleanupInlineCap()
        inline releases over all the exits and not from getTempReleaseInlineTemps() on (those that the release
        sequences release with tables, which are slots of the cleanup frame), and the calls release the others,
        with tables of their own (exit_cleanup_subtables), after which the inline sequence releases the older ones, in the order of the inline
        sequence over all of them (qore#8350).  The split is by registration order, the same at every exit, so that a
        slot is either released inline everywhere, and stays an SSA value, or by the calls, which make it a slot of
        the cleanup frame; a temporary or an exit more adds inline releases up to the cap and entries of the tables
        after it, without a step where the form of the function changes.  A slot released inline is merged at the exit
        of each call with one PHI operand for each edge into it (the predecessors of exit_cleanup_merge_block(); once at
        an exit where several calls release it), thousands in a function whose exit is reached from each of its calls
        that can raise an exception, where the PHI elimination and the register allocation of those operands made the
        compile time grow with temporaries x edges (qore#8143): the split is also before the first temporary whose
        inline releases, weighted with those edges, make the PHI operands exceed getExitCleanupPhiInputBudget(), except
        in the size reference mode, for which the reduction is recorded (SizeReductions::table_exits).
        gateExitCleanupCalls() removes, guards and narrows the calls that stay, as it does for all the calls of a
        function that keeps them (gated, budget, big-fn).

        The calls stay for all their releases (kept) when the cap is 0 (gated), other code than the calls reads
        invoke_cleanup_table or exit_temp_cleanup_table (other-reads), the inline sequences would exceed
        getCleanupPhiBudget()
        (budget; 0: no limit), the function is an initializer (of a constant, a static or global variable or a
        module), which runs once (init), or the function is not optimized: a function compiled without optimization
        (getBigFunctionThreshold()) keeps every instruction of the inline sequences (optnone), and their blocks must
        not make it one (big-fn).  When no call stays, the tables are not made, and SROA promotes the slots.

        QORE_IR_OPT_STATS prints the choice for each function (temp-exit-cleanup): the inline releases (inline) and
        the number of the temporaries released inline (split), the releases of the release sequences (seq-inline,
        seq-table: emitTempReleaseSequence()), the reason that a function keeps the calls: gated, budget, init,
        other-reads, optnone, big-fn, slot (a slot that is no entry-block alloca of the function) or cancelled, and
        what the gating did (gated, removed, flagged, narrowed, frame-writes) or why it did not (gate-fail), and on a
        line of its own (temp-exit-phi) the most edges into the exit of a call (fan-in), the PHI operand budget
        (phi-budget), the temporaries that it left to the calls (cut) and the PHI operands of the inline releases
        (phi-inputs); in the size reference mode, with the prefix of that mode (llvmStatsPrefix()).
    */
    void inlineExitCleanupCalls(llvm::Module& module, llvm::Function* llvm_func);

    //! The result of gateExitCleanupCalls()
    struct ExitCleanupGating {
        //! true if the calls were gated; false if they stay as they are
        bool gated = false;
        //! the calls removed: no temporary of the function can hold a value at their exits
        size_t removed = 0;
        //! the calls made conditional on the flag that a temporary has held a value
        size_t flagged = 0;
        //! the calls that stay (with or without the flag) that release only the entries of their run whose slots
        //! may hold a value, with a table of their own (exit_cleanup_subtables)
        size_t narrowed = 0;
        //! the instructions that use the cleanup frame other than the calls (the runtime helpers that read and write
        //! its slots by their indexes), each of which can put a value in every slot
        size_t frame_writes = 0;
        //! why the calls stay as they are, if they do: other-reads (other code reads the tables), init (an
        //! initializer), optnone, local (an entry without a slot), address-used (the address of a slot in a
        //! constant expression) or cancelled
        const char* fail = nullptr;
    };

    //! Removes or guards the calls of \a calls whose exits no temporary may hold a value at (qore#8197)
    /** A call of qore_rt_cleanup_run_frame() reads every entry of its table, also at an exit taken before any
        temporary of the function held a value (an early return, ex: AbstractHttpRequestHandler::authenticateRequest()
        on its hot path), while the inline release of the slots that #7905 put in its place makes them SSA values
        merged at every exit, whose register allocation is what the compile time of a large function grows with.
        This keeps the calls and the slots in memory, and decides for each call with a forward data flow over the
        CFG, for each slot of the two tables, of whether it may hold a value (on some path) and must (on every path):
        a store of a constant NOTHING into a slot empties it, and any other instruction that uses its address can put
        a value in it (a store of anything else into it, or any other use of its address: anything written through
        it is written after that instruction, so a store of NOTHING empties only a slot whose address escaped
        nowhere), as can every instruction that uses the cleanup frame other than the calls, in every slot (the
        runtime helpers that write slots by their indexes).  A call where none of the slots of the entries that it releases may
        hold a value is removed; a call where one must stays; the others run only if an i8 flag, cleared at the entry
        and set by each instruction that can put a value in a slot, is set.  A call that stays releases only the
        entries of its run whose slots may hold a value there, in their order, with a table of their own
        (exit_cleanup_subtables), when they are fewer: the call reads every entry of its table, about 8 instructions
        for an empty slot.

        The calls stay as they are (gated is false) when the address of a slot is in a constant expression, an entry
        of a table has no slot, or the analysis is cancelled; no call is flagged when their two blocks each would make
        the function one compiled without optimization (getBigFunctionThreshold()).
        @param big_fn_threshold the threshold of getBigFunctionThreshold(), or 0 if none
    */
    ExitCleanupGating gateExitCleanupCalls(llvm::Function* llvm_func, const std::vector<ExitCleanupCall>& calls,
        size_t big_fn_threshold);

    //! The default of getExitCleanupInlineCap(): the hot functions of the perf rows (at most 108 releases at their
    //! exits, temporaries x exits) and mid-size functions (about 20 temporaries x 10 exits) keep their inline
    //! sequences (qore#8350)
    static constexpr size_t DefaultExitCleanupInlineCap = 256;
    //! Returns the most inline releases of the calls of a function that inlineExitCleanupCalls() puts in their place
    //! (QORE_JIT_EXIT_CLEANUP_INLINE_CAP; DefaultExitCleanupInlineCap by default; 0 gates every call); the same in
    //! every mode
    static size_t getExitCleanupInlineCap();
    //! The default of getExitCleanupPhiInputBudget()
    static constexpr size_t DefaultExitCleanupPhiInputs = 16384;
    //! Returns the most PHI operands of the inline releases of the calls of a function that inlineExitCleanupCalls()
    //! puts in their place, each release weighted with the edges that merge at the exit of its call
    //! (QORE_JIT_EXIT_CLEANUP_PHI_INPUTS; DefaultExitCleanupPhiInputs by default; 0: no limit); not applied in the
    //! size reference mode (qore#8143)
    static size_t getExitCleanupPhiInputBudget();

    //! Returns the number of LLVM blocks from which a function is compiled without optimization
    //! (QORE_AOT_BIG_FN_THRESHOLD, which qcc sets from --big-fn-threshold), or 0 if none is
    static size_t getBigFunctionThreshold();

    //! The blocks of \a llvm_func that getBigFunctionThreshold() is compared with
    /** The number of its blocks, except in the size reference mode with exception checks of coercions that the
        lowered code leaves out (qore#8143): there the blocks of the lowered code, so that both make the same big-fn
        decisions: its blocks, less those that it creates for those checks only (RefOnlyExceptionReach::own: their
        edge blocks and release chains, which finalizeOrderedErrorReturnEdges() adds once the function is lowered,
        among them), less one for each of those checks in another block (a check splits its block in two).  A block
        that another exception edge also reaches (the error return, a release chain shared with another check) is
        counted, and so is a block that the lowered code has without predecessors (the handler of a try block whose
        only checks are those checks, in code without debugger hooks).
    */
    size_t getBigFunctionBlockCount(const llvm::Function* llvm_func) const;

    //! The blocks of a function that the exception edges of the checks of the coercions that only the size reference
    //! mode makes (ref_only_exception_checks) change (qore#8143)
    struct RefOnlyExceptionReach {
        //! the exception edge (successor 0) of each such check, by the block of its branch
        std::unordered_map<const llvm::BasicBlock*, const llvm::BasicBlock*> edge;
        //! the blocks that the size reference mode creates for those checks only (ref_only_check_blocks), which the
        //! lowered code does not have: those whose every predecessor edge is the exception edge of such a check or
        //! an edge from another such block (the edge blocks of the exception edges, their release chains, the
        //! blocks of finalizeOrderedErrorReturnEdges()); a block that the lowered code also creates, such as the
        //! handler of a try block whose only checks are such checks, is not one, even if only such edges reach it:
        //! the lowered code has it without predecessors
        std::unordered_set<const llvm::BasicBlock*> own;
    };
    //! Sets \a reach for \a llvm_func and returns true in the size reference mode with such checks in it, otherwise
    //! returns false
    bool getRefOnlyExceptionReach(const llvm::Function* llvm_func, RefOnlyExceptionReach& reach) const;
    //! true if \a bb is a block that the size reference mode creates for the checks of \a reach only (see
    //! RefOnlyExceptionReach::own), which the lowered code does not have
    static bool isRefOwnBlock(const RefOnlyExceptionReach& reach, const llvm::BasicBlock* bb) {
        return reach.own.count(bb) > 0;
    }
    //! Calls \a fn with each successor of \a bb in the flow of the lowered code given \a reach (see
    //! getRefOnlyExceptionReach(); every successor without it): none for a block that only the size reference mode
    //! has (isRefOwnBlock()), and not the exception edge of a check of \a reach; a block of the lowered code that only
    //! such edges reach is then one without predecessors, as in the lowered code
    template <typename F>
    static void forEachLoweredSuccessor(const RefOnlyExceptionReach* reach, const llvm::BasicBlock* bb, F&& fn);
    //! Returns the predecessor edges of \a head (0 if null); with \a reach (in the size reference mode: see
    //! getRefOnlyExceptionReach()), those of the lowered code only: not the exception edge of a check of \a reach,
    //! nor an edge from a block that the size reference mode creates for them only (isRefOwnBlock()), so that both
    //! modes make the same decisions on them (exitEdges(), prepareBoxedExitCleanupArray(),
    //! prepareIteratorCleanupArray(); qore#8143)
    /** An edge is counted per branch, as llvm::pred_begin() / llvm::pred_end() count them
    */
    static size_t headEdges(const llvm::BasicBlock* head, const RefOnlyExceptionReach* reach);

    //! Emits the release of the temporary of the slot \a alloca_ptr of the inline sequence of emitInvokeCleanup()
    void emitInvokeSlotRelease(llvm::Value* alloca_ptr, llvm::FunctionCallee decref);

    // The slots of invoke_result_allocas, as a table of the cleanup frame.  Large
    // functions use qore_rt_cleanup_run_frame() to avoid emitting thousands
    // of load/decref/store triples at every cleanup exit, unless the inline
    // sequences are cheap enough (inlineExitCleanupCalls()).
    CleanupFrameTable invoke_cleanup_table;
    unsigned invoke_cleanup_array_capacity = 0;
    unsigned invoke_cleanup_array_count = 0;
    bool invoke_cleanup_array_overflow = false;
    // The slots of invoke_result_allocas that are not persistent cleanups, in registration order, as a table of the
    // cleanup frame.  Every exit of a function releases these temporaries before its on_block_exit handlers
    // (emitExitStatementCleanup()); emitted inline, that is a load/store/decref triple per temporary of the whole
    // function at every exit, so a function with many statements and many exits (ex: a large switch whose cases
    // return) grew quadratically -- 3.9 million LLVM instructions and over 6 GiB of compile memory for 1600
    // returning cases.  Large functions release them with one qore_rt_cleanup_run_frame() call instead, unless the
    // inline sequences are cheap enough (inlineExitCleanupCalls()).
    CleanupFrameTable exit_temp_cleanup_table;
    unsigned exit_temp_cleanup_array_count = 0;
    bool exit_temp_cleanup_array_overflow = false;
    // the slots of invoke_result_allocas that are not persistent cleanups
    size_t exit_temp_cleanup_count = 0;
    //! the inline releases and the entries of the tables that the release sequences of the function made, for
    //! QORE_IR_OPT_STATS
    size_t temp_release_inline_releases = 0;
    size_t temp_release_table_releases = 0;
    //! the PHI operands that the inline releases at the exits of the function make: the temporaries released inline
    //! at the exits (inlineExitCleanupCalls()) and the locals and iterators that its exits release inline
    //! (prepareBoxedExitCleanupArray(), prepareIteratorCleanupArray()), each times the edges into its exit; given to
    //! the JIT's size budget with the function attribute ExitPhiInputsAttr (qore#8143)
    size_t exit_phi_inputs = 0;
    //! exact scalar stores skipped in the function currently being lowered (qore#8143)
    size_t fn_exact_scalar_stores = 0;
    //! in size_reference_mode: the branches of the omitted exact scalar coercion checks (qore#8143) and pending
    //! handler checks (#6392), whose successor 0 is the exception or handler edge and successor 1
    //! the code after the check (see getBigFunctionBlockCount())
    std::vector<llvm::WeakVH> ref_only_exception_checks;
    //! true while the exception check of a coercion that only the size reference mode makes is emitted (qore#8143)
    bool ref_only_exception_check = false;
    //! in size_reference_mode: the blocks created while the exception checks of ref_only_exception_checks are
    //! emitted, and those that finalizeOrderedErrorReturnEdges() adds to a function with such checks: the candidates
    //! of RefOnlyExceptionReach::own (qore#8143)
    std::vector<llvm::WeakVH> ref_only_check_blocks;
    //! adds the blocks of \a llvm_func after \a last to ref_only_check_blocks
    void addRefOnlyCheckBlocks(llvm::Function* llvm_func, llvm::BasicBlock* last) {
        for (auto it = std::next(last->getIterator()); it != llvm_func->end(); ++it) {
            ref_only_check_blocks.emplace_back(&*it);
        }
    }
    //! adds \a count slots merged from \a edges edges each to exit_phi_inputs, saturating
    void addExitPhiInputs(size_t count, size_t edges) {
        if (!count || !edges) {
            return;
        }
        const size_t max = std::numeric_limits<size_t>::max();
        const size_t product = count > max / edges ? max : count * edges;
        exit_phi_inputs = product > max - exit_phi_inputs ? max : exit_phi_inputs + product;
    }
    //! the inline releases that the release sequences of the function made and that tables could make instead (of
    //! temporaries with an entry in invoke_cleanup_table: hasTempReleaseTableEntry()), which count against
    //! getTempCodeBudget() (checkTempReleaseInlineBudget(), qore#8411); a release that the ordered error-return edges
    //! share counts once
    size_t temp_release_budget_releases = 0;
    //! the number of the temporaries of the function, the first registered, that its release sequences release
    //! inline: getTempReleaseInlineTemps(), or 0 once the inline releases of its sequences reached
    //! getTempCodeBudget() (checkTempReleaseInlineBudget(), qore#8411)
    size_t temp_release_inline_temps = 0;
    // Map from value ID to invoke-result alloca (for clearing at Return)
    std::unordered_map<uint32_t, llvm::Value*> invoke_alloca_map;
    //! the values that the Return instructions of the function return (qore#5941)
    /** When an exception interrupts a return (as one that a handler of a block that the return leaves raises), the
        AST interpreter keeps the value of the return until the function ends, after its locals: an exit of the
        function on an exception releases the cleanup allocas of these values after the locals
        (see holding_return_values).
    */
    std::unordered_set<uint32_t> return_value_ids;
    //! for each value of a Return instruction, the values of return_value_ids that hold it
    std::unordered_map<uint32_t, std::vector<uint32_t>> return_value_family;
    //! true between the release of the temporaries and that of the locals of an exit on an exception: the values of
    //! return_value_ids are released after the locals (see emitLocalUninstantiation())
    bool holding_return_values = false;
    //! Returns true if \a alloca_ptr is the cleanup alloca of one of return_value_ids
    bool isReturnValueAlloca(llvm::Value* alloca_ptr) const;
    //! the slot that keeps the value that a handler run out of line while an exception or a thread_exit leaves its
    //! block hands over (QoreIROpcode::HandlerReturn, #5992, #6074)
    /** The value replaces the value of the return that the unwind interrupted, as in the AST interpreter: the runtime
        keeps it here (qore_rt_exec_on_block_exit_hold()) and releases the values of the interrupted return at the
        first hand-over (see handler_return_hold_sites), and the slot is released after the locals of an exit on an
        exception or at the catch block of a try statement of the function.  Created at the entry of a function with
        handlers.
    */
    llvm::Value* handler_return_hold = nullptr;
    //! the value of an interrupted return that an outlined function-body helper hands over to its coordinator
    /** Created at the entry of a helper with in-region returns of a value or with handlers that can return a value:
        an exit of the helper on an exception does not release the value of an interrupted return or of a handler's
        return (holding_return_values, handler_return_hold) but returns it, and the coordinator's call holds it as the
        value of its own return until after its locals, as the function that the helper was outlined from does
        (qore#6650)
    */
    llvm::AllocaInst* outline_held_return = nullptr;
    //! true while an exit of an outlined helper on an exception that returns outline_held_return is emitted
    bool outline_transfer_held = false;
    //! the temp scopes that the coordinator of the outlined function-body helper being lowered opens (qore#6379)
    /** The scopes of the PushTempMark and PushTempMarkPair instructions of the coordinator
        (QoreIRFunction::value_facts_owner), among them those that it has open when it calls the helper, which every
        temp scope of the helper is nested in.  A handler of the helper whose scope is not open in the helper is in
        one of these, or in a scope that no mark opens (QoreIRBuilder::allocateUnmarkedTempScopeId()), whose
        exception releases only the raising instruction's own scope (see getExceptionEdgeTarget() and
        isCoordinatorTempScope()); empty for any other function
    */
    std::unordered_set<uint32_t> coordinator_temp_scope_ids;
    //! Returns true if \a scope_id is a temp scope that the coordinator of the outlined helper being lowered opens
    /** For a helper that does not know its coordinator (an operand helper of an init expression), every scope that
        the helper does not open
    */
    bool isCoordinatorTempScope(uint32_t scope_id) const;
    //! Returns the value that an exit of the function on an exception returns: NOTHING, or the value of an interrupted
    //! return that an outlined helper hands over (outline_held_return)
    llvm::Value* getExceptionExitReturnValue();
    //! an i8 slot set to 1 when a handler run out of line past the inline cap in the block cleanups of a return
    //! statement hands a value over to handler_return_hold, which the return takes (#6137)
    /** See QoreIRScopeExitInstruction::hand_over_return, qore_rt_exec_on_block_exit_return_hold(),
        qore_rt_take_handed_over_return() and qore_rt_release_handed_over_return(); cleared with
        handler_return_hold at the catch block of a try statement of the function.  Created at the entry of a function
        that has such a ScopeExit, which has handler_return_hold too.
    */
    llvm::Value* handler_return_handed = nullptr;
    //! true if the function is the body of a handler compiled as a function of its own: the handlers of its blocks
    //! run out of line with qore_rt_exec_on_block_exit_forward() (#6074)
    bool handler_function = false;
    //! the AOT slot-symbol owner of the function that a nested function is lowered for; see getAOTSymbolOwner()
    std::string aot_symbol_owner;
    //! A call that runs handlers out of line with handler_return_hold, and the returns whose values the first
    //! hand-over of a handler replaces (see finalizeHandlerReturnHoldSites())
    struct HandlerReturnHoldSite {
        llvm::CallInst* call;
        //! the values of the returns of the try block of the try statement that catches the exception
        //! (QoreIRFunction::catch_interrupted_returns), or nullptr for those of the function (return_value_ids)
        const std::vector<uint32_t>* try_returns;
        //! true if the first hand-over replaces the values of \a values instead: the call runs the handlers in the
        //! block cleanups of a return past the inline cap (qore_rt_exec_on_block_exit_return_hold(), #6137)
        bool own_values = false;
        //! the value of the return that the first hand-over of the call replaces and the value that it took a
        //! reference of its own to, if own_values (the operands of QoreIRScopeExitInstruction::hand_over_return)
        std::vector<uint32_t> values;
        //! the index of the argument of the call that takes the array of the values that the first hand-over
        //! releases, followed by the argument that takes their number
        unsigned replace_arg = 3;
    };
    //! the calls that run handlers out of line with handler_return_hold whose handlers replace the value of an
    //! interrupted return
    std::vector<HandlerReturnHoldSite> handler_return_hold_sites;
    //! Emits the call that runs the handlers registered since \a saved_count out of line with handler_return_hold
    /** @param release_returns true if the first hand-over of a handler replaces the values of the function's returns:
        false where a try statement of the function can catch the exception, where it replaces those of the try
        block's returns, \a try_returns
        @param try_returns see HandlerReturnHoldSite::try_returns
    */
    llvm::CallInst* emitOnBlockExitHoldCall(llvm::Module& module, llvm::Value* saved_count, bool release_returns,
            const std::vector<uint32_t>* try_returns = nullptr);
    //! Gives each call of handler_return_hold_sites the slots of the values of the returns that the first hand-over
    //! of its handlers replaces and releases, now that their cleanup allocas are known
    void finalizeHandlerReturnHoldSites(llvm::Module& module);
    //! the blocks at the start of the catch paths of try statements that release the values of the returns of their
    //! try blocks (QoreIRFunction::catch_interrupted_returns), filled once the function is lowered, as the catch
    //! block is lowered before the try block (qore#5941)
    std::vector<std::pair<llvm::BasicBlock*, const std::vector<uint32_t>*>> catch_return_release_blocks;
    //! Fills the blocks of catch_return_release_blocks
    void finalizeCatchReturnReleases(llvm::Module& module);
    //! Releases the cleanup allocas of return_value_ids, after the locals of an exit on an exception
    void emitHeldReturnValueRelease(llvm::Module& module);
    //! the value id of each cleanup alloca of invoke_alloca_map, for the order of the release of a statement's
    //! temporaries by an exception
    std::unordered_map<llvm::Value*, uint32_t> cleanup_alloca_value_ids;
    //! the class of each value for the order of the release of a statement's temporaries by an exception (see
    //! qore_ir_build_exception_release_groups())
    std::vector<uint32_t> exception_release_groups;

    //! Returns the cleanup slot of a Phi that owns its value (see consumable_phis and owning_phis), made on its
    //! first use: the Phi's lowering, or a release lowered before the Phi (qore#8075)
    llvm::AllocaInst* getPhiTempCleanupSlot(uint32_t phi_id, llvm::Function* llvm_func);
    //! Returns true if \a phi is lowered as a Phi of QoreValues with a cleanup slot of its own (see
    //! getPhiTempCleanupSlot())
    bool isQoreValuePhiWithSlot(const QoreIRPhiInstruction* phi) const;

    //! Records the cleanup alloca of a value
    void setInvokeAlloca(uint32_t id, llvm::Value* alloca) {
        invoke_alloca_map[id] = alloca;
        cleanup_alloca_value_ids[alloca] = id;
    }
    //! the output slot of each IteratorNext, by its result id: it holds a reference to the current element, which
    //! ReleaseOwnedTemp releases when a return or an exception leaves the loop
    std::unordered_map<uint32_t, llvm::Value*> iterator_element_allocas;
    //! The release of the previous element of each IteratorNext with release values (QoreIRIteratorNextInstruction::
    //! release_values), and the values: the loop's body defines them after the instruction, so their cleanup slots
    //! are known only once the function is lowered (see finalizeIteratorReleases())
    std::vector<std::pair<llvm::CallInst*, std::vector<uint32_t>>> pending_iterator_releases;

    //! Emits, after the release of the previous element of each IteratorNext with release values, the release of the
    //! reference that the cleanup slot of each value holds, in their order, as ReleaseOwnedTemp releases it; a value
    //! without a cleanup slot of its own is left to its usual release
    void finalizeIteratorReleases(llvm::Module& module, llvm::Function* llvm_func);

    //! the IteratorCreate of each fold whose values the frame's exit on an exception releases before its iterator, by
    //! the iterator's cleanup slot (QoreIRIteratorCreateInstruction::exit_release_values, qore#7930, and
    //! QoreIRIteratorCreateInstruction::exit_release_temps, qore#7976)
    std::unordered_map<llvm::Value*, const QoreIRIteratorCreateInstruction*> fold_exit_release_iterators;
    //! The releases of the iterators of folds on the exits: the instruction that the values' releases go before (the
    //! load of the iterator) and the iterators' cleanup slots, in the order of their releases; the loop defines the
    //! values after the iterator, so their cleanup slots are known only once the function is lowered (see
    //! finalizeFoldExitReleases())
    std::vector<std::pair<llvm::Instruction*, std::vector<llvm::Value*>>> pending_fold_exit_releases;

    //! Records the release of the iterator in \a iter_alloca before \a before if it is the iterator of a fold whose
    //! values the frame's exit releases before it (see pending_fold_exit_releases)
    void recordFoldExitRelease(llvm::Instruction* before, llvm::Value* iter_alloca) {
        if (!fold_exit_release_iterators.empty() && fold_exit_release_iterators.count(iter_alloca)) {
            pending_fold_exit_releases.emplace_back(before, std::vector<llvm::Value*>{iter_alloca});
        }
    }

    //! Releases the iterators that are not positioned, last created first, a fold's after its values and the
    //! temporaries of its expression (see finalizeFoldExitReleases()), and clears their cleanup slots; for a function
    //! with a fold whose values or temporaries the frame's exit releases before its iterator (see
    //! fold_exit_release_iterators, qore#7930, qore#7976)
    void emitFoldIteratorReleases(llvm::Module& module);

    //! Emits, before each release of the iterator of a fold on an exit, while the iterator is active (its cleanup slot
    //! holds it), the release of the reference that the cleanup slot of each of the fold's exit release values holds,
    //! in their order, as ReleaseOwnedTemp releases it, so that the frame's cleanup finds the slots empty: the AST
    //! interpreter's fold releases its argument list, the accumulator and then the element, before its functional
    //! iterator (qore#7930); a value without a cleanup slot of its own is left to its usual release.  The temporaries
    //! of the fold's expression (QoreIRIteratorCreateInstruction::exit_release_temps), which the AST interpreter
    //! releases while the exception unwinds the expression, are released so before them, in the order of
    //! qore_ir_order_exception_release() (qore#7976)
    void finalizeFoldExitReleases(llvm::Module& module, llvm::Function* llvm_func);

    //! Emits the exception check of \a inst on the path where its helper's \a result is NOTHING, which the helpers of
    //! operations that can raise (DivAny, ModAny, DivNumber, AddString, StringConcat) return when they raise, so that
    //! the exception leaves the code where it is raised, as in the AST interpreter, at the cost of a comparison on the
    //! normal path: left pending, it let the code after it run, and a functional operator's next() took it for its
    //! own (qore#5670)
    void emitExceptionCheckIfNothing(llvm::Module& module, llvm::Function* llvm_func, const QoreIRInstruction* inst,
            llvm::Value* result);

    //! Emits an untyped division or modulo (DivAny, ModAny) of \a lhs by \a rhs: two integers with a divisor that is
    //! not zero, and two floats with a divisor that is not zero for a division, inline; any other operands by the
    //! helper (qore_rt_div_any(), qore_rt_mod_any()), whose exception raises where it happens
    //! (emitExceptionCheckIfNothing()); returns the NaN-boxed result
    llvm::Value* emitAnyDivModFastPath(bool modulo, const QoreIRInstruction* inst, llvm::Value* lhs, llvm::Value* rhs,
            llvm::Function* llvm_func, llvm::Module& module);
    //! The selector-segment loop of the iterator of a list of selectors created with QoreIRListSelectorFlag::Segment
    //! (qore#5711): its cursor and the selector needed next live in the frame of the function, and the iterator only
    //! keeps the sequence
    struct SelectorSegmentState {
        //! the cursor: an array of QORE_RT_SEGMENT_CURSOR_SIZE int64 values (see QoreRtSelectorSegmentCursor)
        llvm::AllocaInst* cursor = nullptr;
        //! the index of the selector needed next
        llvm::AllocaInst* selector = nullptr;
        //! the sequence, NaN-boxed, which dominates the loop
        llvm::Value* seq = nullptr;
        //! the QoreIRListSelectorFlag flags of the iterator
        int64_t flags = 0;
        //! the number of selectors
        int64_t count = 0;
    };
    //! the selector-segment loops of the function, by the value of their iterator
    std::unordered_map<uint32_t, SelectorSegmentState> selector_segment_states;
    //! the iterators of lists of selectors whose IteratorCreateSelectors has been lowered
    std::unordered_set<uint32_t> lowered_selector_iterators;
    //! fails the lowering if the iterator of a list of selectors is used before its creation is lowered
    /** The state of a selector-segment loop is registered when its IteratorCreateSelectors is lowered, so that the
        pending, feed and next steps of the loop, which use it, must be lowered after it; a step lowered first would
        use the iterator instead of the cursor (qore#5711).

        @return true if \a iterator is not the iterator of a list of selectors, or if its creation has been lowered
    */
    DLLLOCAL bool checkSelectorIteratorLowered(uint32_t iterator, std::string& error) const;
    // Cleanup allocas whose lifetime is tied to a local cache rather than an
    // expression temporary.  They are cleaned on function/error exits, but
    // discard.temps must not clear them while the local alloca still borrows
    // their owned reference.
    std::unordered_set<llvm::Value*> persistent_cleanup_allocas;
    //! Constructor-result slots cleared by ReleaseOwnedTemp. A later statement cleanup on a path that
    //! skipped the release still owns the object until that cleanup (#6657).
    std::unordered_set<llvm::Value*> released_constructor_slots;
    //! The cleanup slots of each argument cleanup array that buildArgCleanupArray() made (null for an argument that
    //! gives no slot, or one given only when it holds its value: a select), by the array
    std::unordered_map<llvm::Value*, std::vector<llvm::Value*>> arg_cleanup_array_slots;
    //! Cleanup slots given to a call that a fast path makes without the runtime and a cold fallback makes through it
    //! (giveFallbackArgCleanupCopies()): the fast path empties them, the fallback leaves them as the runtime does,
    //! and the release of a slot tests it inline, so that LLVM removes the release from the fast path (qore#7850)
    std::unordered_set<llvm::Value*> fallback_given_cleanup_slots;
    //! Argument cleanup arrays that a call gives to qore_rt_clear_given_arg_cleanups_value()
    //! (emitArgCleanupClearIntern()): the addresses of their slots escape the function on the fast path too, so the
    //! cold fallback of the call is given the slots themselves (see giveFallbackArgCleanupCopies())
    std::unordered_set<llvm::Value*> runtime_cleared_arg_cleanups;
    //! Cleanup allocas that the call that uses their value clears when it returns (the slots of the reads of foreach
    //! variables that keep the object of a weak reference for a call, qore#6594): they hold a value only between the
    //! read and the call, so only an exception edge or an exit releases them, not the end of the statement
    std::unordered_set<llvm::Value*> call_return_cleanup_allocas;
    //! The slots of the reads through references, and of the lists and hashes of weak references, of the variables of
    //! foreach loops (see loadLocalCacheValue()), of borrowed list elements (ListGetValueNoRef) and of the copies of
    //! the lists of loops (see captureHeldLoopList()), which hold a value only if element_read_held_flag is set: the
    //! end of a statement releases them behind one test of the flag (emitDiscardTemps())
    std::unordered_set<llvm::Value*> rarely_held_cleanup_allocas;
    //! The flag of the frame that qore_rt_read_element_local_held() and qore_rt_list_get_value_noref_held(), and
    //! the copy of the list of a loop, set when they give one of rarely_held_cleanup_allocas a value; it is never
    //! cleared, or nullptr if the function has no such read
    llvm::AllocaInst* element_read_held_flag = nullptr;
    //! Creates a slot of rarely_held_cleanup_allocas in the function's entry block, and element_read_held_flag if there
    //! is none yet
    DLLLOCAL llvm::AllocaInst* createRarelyHeldSlot(llvm::Function* llvm_func, const char* name);
    //! Emits the inline release of the cleanup slot \a alloca_ptr with \a decref, which leaves NOTHING in it
    DLLLOCAL void emitCleanupSlotRelease(llvm::Value* alloca_ptr, llvm::FunctionCallee decref);
    //! The function-lifetime slots of the results of the slow paths of the unary operations (see
    //! emitAnyUnaryFastPath()), which hold NOTHING unless the slow path ran: an exit releases them only if they hold a
    //! value (issue #6132)
    std::unordered_set<llvm::Value*> unary_result_slots;
    // Map from local key (LocalVar* as void*) to invoke-result cleanup allocas
    // that hold references to values stored in this local.  Used by
    // UninstantiateLocal to clear cleanup allocas when block-scoped locals
    // are destroyed, preventing deferred-to-exit cleanup from keeping objects alive.
    std::unordered_map<const void*, std::vector<llvm::Value*>> local_cleanup_allocas;

    //! The release of a local at an UninstantiateLocal lowered before the code that registers some of the allocas
    //! holding references to its value
    /** Blocks are lowered in layout order, and a block's exception cleanup (block.lvars.exception.cleanup.cont) is
        laid out before the statements of the block: its UninstantiateLocal of a local declared in the block finds
        none of the allocas that the local's stores register later (local_cleanup_allocas, the reload tracker and the
        deferred reload value), whose references then outlived the local's value, so that the destructor of an
        object it held ran after those of locals declared before it.  finalizeDeferredLocalReleases() releases them
        there once the function is lowered; they are all allocas of the entry block, which dominates every release
        point (a debug build asserts it).
    */
    struct DeferredLocalRelease {
        //! the local
        const void* key;
        //! the block of the UninstantiateLocal
        llvm::BasicBlock* block;
        //! the instruction the releases are inserted after (null: at the start of \a block), which the release of
        //! the local's value follows
        llvm::Instruction* after;
        //! the allocas released when the UninstantiateLocal was lowered
        std::vector<llvm::Value*> released;
    };
    std::vector<DeferredLocalRelease> deferred_local_releases;

    // Phase 2B — SSA-direct cleanup tracking.  An alternative to the flat
    // cleanup-alloca forest: when a refcounted temp would normally be
    // tracked via invoke_result_allocas, it can instead be tracked as an
    // SSA value along with its defining basic block.  Per-invoke landing
    // pads then filter these entries by dominance so only values that
    // dominate the invoke site are decref'd on the unwind path, which
    // preserves LLVM SSA dominance.  Populated by trackResultForCleanup
    // when canUseSsaCleanup's predicate holds.
    struct SsaCleanupEntry {
        llvm::Value* value = nullptr;
        llvm::BasicBlock* def_bb = nullptr;
        uint32_t result_id = 0;
    };
    std::vector<SsaCleanupEntry> pending_ssa_cleanup;

    struct TempCleanupMark {
        size_t invoke_alloca_count = 0;
        size_t pending_ssa_count = 0;
        // Matches QoreIRInstruction::temp_scope_id of the PushTempMark that
        // produced this entry (0 = legacy/unpaired).  A DiscardTemps selects
        // its mark by this id rather than by stack position, so the pairing
        // survives basic-block reordering (e.g. short-circuit operators that
        // move a loop-body DiscardTemps after a sibling block's DiscardTemps).
        uint32_t scope_id = 0;
        //! the number of iterator_cleanup_allocas when the mark was pushed
        size_t iterator_count = 0;
    };
    std::vector<TempCleanupMark> temp_cleanup_marks;
    //! The release code of the exception edges to each handler block (see getExceptionEdgeTarget())
    /** An edge releases the temporaries of the temp scopes that the exception leaves, in the order in which the AST
        interpreter unwinds them: those of argument lists, then the receivers (qore_ir_order_exception_release()).  The
        edges of the checks of a statement to the same handler release the temporaries registered up to each check, and
        each of the two parts of a later check's order is mostly that of an earlier check with the temporaries
        registered after it in front.  So each part is a chain of blocks, each of which releases the temporaries that a
        check adds and continues with the block of the earlier check, instead of each edge releasing all of its
        temporaries itself, which made the code of a statement quadratic in its size (qore#5962).  The chain of the
        argument lists ends in a block that continues with the receivers of the edge, which the edge stores in \c
        selector; that of the receivers ends in the handler.
    */
    struct ExceptionEdgeChain {
        //! the temporaries that the last block of the chain releases with the blocks that it continues with
        std::vector<llvm::Value*> temps;
        //! the last block of the chain
        llvm::BasicBlock* block = nullptr;
    };
    struct ExceptionEdges {
        ExceptionEdgeChain lists;
        ExceptionEdgeChain receivers;
        //! the end of the chain of the argument lists: a switch on \c selector to the receivers of the edge
        llvm::BasicBlock* lists_end = nullptr;
        llvm::SwitchInst* lists_end_switch = nullptr;
        //! the receivers of the edge (0: none, then the handler), stored by each edge
        llvm::AllocaInst* selector = nullptr;
        //! the case of each block of the receivers' chain in lists_end_switch
        std::unordered_map<llvm::BasicBlock*, uint32_t> receiver_cases;
    };
    std::unordered_map<llvm::BasicBlock*, ExceptionEdges> exception_edges;
    //! the number of invoke_result_allocas when the mark of each temp scope was closed (see emitDiscardTemps())
    std::unordered_map<uint32_t, size_t> temp_scope_end;
    //! The marks of the temp scopes that were open when each temp scope was closed, up to its own mark (see
    //! getTempScopeMarks())
    /** The blocks are lowered in layout order, which is not the order of the control flow: a block that comes after
        the block holding the end of its statement (DiscardTemps) has its exception checks lowered once the mark of
        their temp scope is gone (qore#5997).  The join blocks of ?:, ??, ?*, && and || are placed after the blocks of
        their operands since qore#6080, so these operators no longer produce such blocks; the saved marks remain a
        safety net for any other construct that does.
    */
    std::unordered_map<uint32_t, std::vector<TempCleanupMark>> closed_temp_cleanup_marks;

    //! An exception check outside a try block whose edge to the error return is completed once the function has been
    //! lowered (see finalizeOrderedErrorReturnEdges())
    struct OrderedErrorReturnSite {
        //! the conditional branch of the exception check
        llvm::Instruction* check = nullptr;
        //! the branch to the error return: the check, or the branch of its implicit context restore edge
        llvm::Instruction* branch = nullptr;
        //! the temp scope of the raising instruction
        uint32_t scope_id = 0;
        //! the statement's cleanup allocas registered before the check: invoke_result_allocas from start to count
        size_t start = 0;
        size_t count = 0;
        //! the first of the cleanup allocas registered after the check (count, plus the SSA cleanups of enclosing
        //! scopes that the check put in allocas)
        size_t later_start = 0;
        //! the iterators of the statement's functional operators: iterator_cleanup_allocas from iter_start to iter_end
        size_t iter_start = 0;
        size_t iter_end = 0;
        llvm::DebugLoc loc;
        //! the block that the edge leads to after the releases: nullptr for the error return; the C++ unwind tail
        //! (ordered_unwind_tail) for the landing pad of an invoke (createOrderedUnwindLP(), qore#8051)
        llvm::BasicBlock* root = nullptr;
        //! true for the check of a coercion that only the size reference mode makes (ref_only_exception_checks):
        //! the releases of its edge do not count against getTempCodeBudget(), as the lowered code has no such edge
        //! (qore#8143)
        bool ref_only = false;
    };
    std::vector<OrderedErrorReturnSite> ordered_error_return_sites;
    //! the shared tail of the landing pads of the invokes whose unwind edge releases the statement's temporaries in
    //! their order (createOrderedUnwindLP()): it loads the landingpad value from ordered_unwind_lp_slot and branches
    //! to function_common_cleanup, or nullptr
    llvm::BasicBlock* ordered_unwind_tail = nullptr;
    //! the landingpad value of the landing pad that branched to ordered_unwind_tail
    llvm::AllocaInst* ordered_unwind_lp_slot = nullptr;
    //! the index in ordered_error_return_sites of the site of the landing pad that createOrderedUnwindLP() just
    //! created, whose check is the invoke that emitMaybeInvoke() creates next, or SIZE_MAX
    size_t ordered_unwind_site = SIZE_MAX;

    // Incremental block-level immediate-dominator map, populated as
    // blocks are entered during lowering.  Conservative approximation:
    // single-predecessor -> that predecessor; zero or multiple
    // predecessors -> nullptr (non-dominating).  This is sufficient
    // for the strict single-pred-chain predicate; broader dominance
    // (catch-block pushes dominating post-try code, etc.) needs full
    // Cooper-Harvey-Kennedy — deferred to Step 3.
    std::unordered_map<llvm::BasicBlock*, llvm::BasicBlock*> immediate_dominator;

    // Entry block of the currently-lowered LLVM function; its idom is
    // conceptually nullptr.  Cached at function start for the dominance
    // walk to terminate cleanly.
    llvm::BasicBlock* entry_block_for_idom = nullptr;

    // Remaining use count for each value register ID.  Used to track when a
    // register's last use is reached, enabling early release of DotEval base
    // cleanup allocas.
    std::unordered_map<uint32_t, int> operand_remaining_uses;
    //! the operands that += takes over although their release follows it (qore_ir_find_released_add_operands())
    std::unordered_set<uint32_t> released_add_operands;
    //! the values that are the results of weak or opaque stores (qore_ir_weak_store_result()): a store does not take
    //! their references, which the statement holds until its end (qore#7342)
    std::unordered_set<uint32_t> weak_store_results;
    //! the block defining each value, for decisions that are only safe when a value is used in the block defining it
    /** The use counts above are static: a value defined before a loop and used once in its body counts one use,
        but that use runs on every iteration.
    */
    std::unordered_map<uint32_t, const QoreIRBasicBlock*> value_def_block;
    // the temp scope (QoreIRInstruction::temp_scope_id) of the instruction defining each value
    std::unordered_map<uint32_t, uint32_t> value_def_temp_scope;
    // the values created by a call instruction (qore_ir_call_arg_start() >= 0)
    std::unordered_set<uint32_t> value_defined_by_call;
    //! the call arguments that are list or hash literals or AddAny results whose release at the call's return can be
    //! observed, by value id (qore_ir_find_observable_temp_call_args())
    std::vector<uint8_t> observable_temp_call_args;
    // the values read from a variable (LoadLocal, LoadArg, LoadClosure, LoadGlobal, LoadThreadLocal): one that the
    // read gave a reference of its own to (a cleanup slot) and that a call takes as an argument is released when the
    // call returns, as any argument
    std::unordered_set<uint32_t> value_defined_by_variable_read;
    // non-zero for each value id of a call argument that a later execution of the call uses again without the value
    // being defined again, such as a read hoisted out of a loop (qore_ir_find_reused_call_args()): no call releases
    // it or takes its cleanup slot
    std::vector<uint8_t> reused_call_args;
    std::unordered_set<uint32_t> invoke_store_moves;
    // the values read through a reference by a local with a reference flag -> the slot holding the reference that the
    // read took (see emitReferenceLocalRead()): the slot is not a cleanup slot of the value, as the value is the
    // cached value when the local holds no reference, so a call that takes the value as an argument releases the slot
    // only if it holds the value (qore_rt_release_reference_read())
    std::unordered_map<uint32_t, llvm::AllocaInst*> reference_read_slots;
    // the loads from the runtime stack of an untyped local that are paired with a += -> the i1 that is true if the
    // local held a reference at the load, which then read nothing (see emitRuntimeLocalRead()); the operation and its
    // paired store use the same answer (autoAddHoldsReference())
    std::unordered_map<uint32_t, llvm::Value*> paired_load_reference_flags;
    // the slot of each read site of emitReferenceLocalRead() -> the slot of the value read before it at the site
    std::unordered_map<llvm::AllocaInst*, llvm::AllocaInst*> reference_read_previous_slots;
    // the result of each generic += of an untyped local paired with its store whose local can hold a reference -> the
    // i1 that is true if the local held one when the operation was made: the operation is made through it, and the
    // paired store stores nothing then (autoAddHoldsReference(), QoreIRInstruction::paired_auto_add_store, qore#7421)
    std::unordered_map<uint32_t, llvm::Value*> auto_add_reference_flags;
    // the result of each generic += of an untyped local paired with its store -> the value that its load gave: the
    // store stores nothing if the operation gives the same value, as after a change in place (qore#9670)
    std::unordered_map<uint32_t, llvm::Value*> auto_add_loaded_values;
    // the arrays of given argument slots that are null when no read through a reference holds its value (see
    // buildArgCleanupArray())
    std::unordered_set<llvm::Value*> nullable_arg_cleanups;
    // the slot of the last reference read emitted by emitReferenceLocalRead()
    llvm::AllocaInst* last_reference_read_slot = nullptr;

    // Single-use or nonescaping stored closure values consumed directly by
    // CallClosureDirect. Their creation can be fused into the call without
    // changing the identity of any closure value visible to Qore code.
    std::unordered_map<uint32_t, const QoreIRCreateClosureInstruction*>
        immediate_closure_creates;
    // Exact single-variant function call references that are immutable at
    // their call sites.  AOT can dispatch these through the callee's typed
    // fast entry while retaining ordinary call-reference creation semantics.
    std::unordered_map<uint32_t, const AbstractQoreFunctionVariant*>
        known_function_call_refs;
    // Native scalar captures cached at creation for entry-assigned stored
    // closures whose captured parameters cannot be modified by the owner.
    std::unordered_map<uint32_t, std::vector<llvm::AllocaInst*>>
        stored_closure_capture_allocas;
    // Proven nonescaping immediate closures with read-only required scalar
    // parameter captures can initialize the native cache once at owner entry.
    std::unordered_set<uint32_t> entry_promoted_closure_captures;
    // Top-level closure locals can be changed by called code outside the owner
    // IR. Loads mapped here use a retained closure-identity guard before the
    // native direct path and retain the ordinary dynamic fallback.
    std::unordered_map<uint32_t, const QoreIRCreateClosureInstruction*>
        guarded_stored_closure_creates;
    // Function-lifetime retained references used for inline identity guards.
    std::unordered_map<uint32_t, llvm::AllocaInst*>
        guarded_stored_closure_identity_allocas;
    // StoreLocal/LoadLocal instructions eliminated when an entry-assigned,
    // nonescaping closure local is used only as a direct call target.
    std::unordered_set<const QoreIRInstruction*> elided_closure_local_accesses;

    // Comparison result IDs consumed exclusively by ToBool.  These can remain
    // native i1 through LLVM lowering instead of being boxed and decoded again.
    std::unordered_set<uint32_t> native_boolean_result_values;

    // Set of register IDs that are ONLY used as DotEval bases (operands[0]
    // of DotEvalMethodDirect, InvokeDotEvalMethodDirect, or Invoke with a
    // DotEval invoke_opcode).  For these registers, LoadSelfMember uses the
    // _for_call variant that returns the raw value without evaluating
    // WeakReferenceNode — safe because all DotEval helpers handle NT_WEAKREF.
    // This avoids creating temporary strong references from weak member
    // dereferences that would keep objects alive for the function lifetime.
    std::unordered_set<uint32_t> dot_eval_only_bases;
    //! The hard comparisons (EqHard, NeHard) whose right operand is a member of self that they alone read, by the
    //! result of the comparison: the read and the comparison are made in one call (see findComparedMemberReads())
    std::unordered_map<uint32_t, const QoreIRSelfMemberInstruction*> fused_self_member_compares;
    //! The LoadSelfMember results of fused_self_member_compares, which are not read where they are defined
    std::unordered_set<uint32_t> fused_self_member_loads;
    //! The LoadSelfMember results that are the value of an earlier read of the same member of self in the same
    //! block, with a reference of their own, by result: the earlier read's result (see findComparedMemberReads())
    std::unordered_map<uint32_t, uint32_t> shared_self_member_loads;
    //! The constant-key reads of members of hashes in locals that only a comparison uses, which can read a hashdecl
    //! member without a reference (see findComparedMemberReads())
    std::unordered_set<uint32_t> compared_hash_member_reads;
    //! The values read from a local's storage (LoadLocal and StoreLocal results) that a later write to the local can
    //! release while they still have a use (see qore_ir_find_local_reads_overwritten_before_use()): a value read
    //! from the local cache is borrowed from it, so each of these takes a reference of its own, released as a
    //! temporary's
    std::unordered_set<uint32_t> overwritten_local_reads;
    //! The reads of a local whose value has a native representation (NativeInt or NativeFloat facts), which are
    //! unboxed where they are read (see findNativeLocalReads())
    std::unordered_set<uint32_t> native_local_reads;

    // Locals assigned through the weak assignment operator. Loads must go
    // through LocalVar::eval() so weak refs are resolved to the current target
    // (or NOTHING if the target has already been deleted), rather than reading
    // the cached WeakReferenceNode from an LLVM alloca.
    std::unordered_set<const void*> weak_assigned_locals;
    //! Returns true if a local is declared with a reference type: it is read through the runtime stack on every load
    /** Its value is that of the referenced lvalue, which can change without a store to the local (x = 10), so it is
        never read from its native cache, and a store to it writes the referenced lvalue.  A local of no reference
        type that holds a reference is handled by its reference flag instead (see usesReferenceFlag()).
    */
    bool readsThroughReference(const LocalVar* local) const {
        return local && QoreTypeInfo::isReference(local->getTypeInfo());
    }

    //! Returns true if a top-level local must be read from the runtime stack on every load without caching
    /** See qore_ir_top_level_local_reads_from_runtime(): holding a strong reference in a native reload tracker or
        entry cleanup slot delays destruction when a callee removes or replaces the top-level variable (qore#9644).
    */
    bool readsTopLevelFromRuntime(const LocalVar* local) const;

    //! Returns true if the function being lowered caches the value of a variable of the top-level code
    /** Any call can change such a variable, so the cached value is checked at each read; see
        readsTopLevelFromRuntime() for the ones without a cache.  To be called after preCreateLocalAllocas()
    */
    bool hasCachedTopLevelLocal() const;

    //! The reference flag of each local that has one: see localReferenceFlag()
    std::unordered_map<const void*, llvm::AllocaInst*> local_reference_flags;

    //! Returns true if a local can hold a reference without a reference type and so has a reference flag
    /** A local of no type, \c auto or \c any can hold a reference (<tt>auto r = \x;</tt>, a reference element of a
        container, a reference passed to a parameter), which it reads as the referenced lvalue and through which a
        store writes; its native cache then holds the reference itself (see qore_rt_load_local_raw()), and the flag
        records whether it does: a load dereferences the cached value only when the flag is set
        (qore_rt_read_reference_local()), so a local that never holds a reference reads its cache as any other.
        Closure-bound, weak-assigned and foreach variables have mechanisms of their own.
    */
    bool usesReferenceFlag(const void* key) const;

    //! Returns true if a weak or opaque store to a local on the runtime stack can assign through a reference it holds
    /** A local that holds a reference assigns the referenced lvalue (LocalVarValue::getLValue()), whose type, known
        only when the store runs, converts the value before the weak or opaque reference is made, as the AST
        interpreter assigns it; such a store is made by qore_rt_assign_local_mode() (qore#7164).  A local of a reference
        type, and a local of no type, \c auto or \c any that can be given a reference (a parameter, a local of an
        enclosing scope, a body local that a store or an element of a foreach loop can give one, or a local of a
        function that creates one; see usesReferenceFlag()), can.
    */
    bool modeStoreMayAssignThroughReference(const void* key) const;

    //! Returns true if a local keeps a reference it holds in its native cache (QoreIRFunction::reference_slot_locals)
    bool isReferenceSlotLocal(const void* key) const {
        return current_ir_func && current_ir_func->reference_slot_locals.count(key)
            && ir_only_locals_set && ir_only_locals_set->count(key);
    }

    //! Returns true if a local is an object local whose object has a real reference from its native cache
    /** See QoreIRFunction::real_reference_locals: a store marks the object stored and releases the object replaced
        with its mark (qore_rt_object_slot_replace()), and a release of the cache releases the mark with the value
        (qore_rt_object_slot_release())
    */
    bool isRealReferenceLocal(const void* key) const {
        if (fast_entry_object_param_keys.count(key)) {
            return true;
        }
        return current_ir_func && current_ir_func->hasRealReferenceStorage(key)
            && ir_only_locals_set && ir_only_locals_set->count(key);
    }

    //! Returns true if an alloca is the native cache of an object local (see isRealReferenceLocal())
    bool isRealReferenceAlloca(const llvm::AllocaInst* alloca) const;

    //! Returns the reference flag of a local (an i8 that is non-zero if its native cache holds a reference)
    /** Created in the entry block, cleared, the first time it is needed; null if the local has none (see
        usesReferenceFlag())
    */
    llvm::AllocaInst* localReferenceFlag(const void* key, llvm::Function* llvm_func);

    //! Emits the load of a local's value from the runtime stack for its native cache
    /** For a local with a reference flag (see usesReferenceFlag()), a reference that the local holds is loaded as the
        reference itself and the flag is set accordingly (qore_rt_load_local_raw()); any other local is loaded with
        qore_rt_load_local().  Every load that fills a local's native cache uses this function.

        @return the value loaded, with a reference for the cache
    */
    llvm::Value* emitLocalCacheLoad(const void* key, llvm::IRBuilder<>& b, llvm::Module& module);
    //! As emitLocalCacheLoad() for a parameter that takes its argument over: the runtime variable's reference is
    //! released, so that the value loaded holds the only reference that the call gave (qore_rt_take_param())
    llvm::Value* emitParamTake(const void* key, llvm::IRBuilder<>& b, llvm::Module& module);
    //! Emits the body of a standard entry that calls the function's fast entry (see setStandardEntryWrapper())
    /** Called by lowerFunctionIntern() once the analyses of the standard entry are made, in place of the lowering of
        the body; the function is verified.

        @return false with \a error set on an internal error (an ABI that does not match) or a cancellation
    */
    bool emitStandardEntryWrapper(llvm::Module& module, llvm::Function* llvm_func, std::string& error);
    //! Returns true if a call gives its callee the cleanup slot of the argument \a value_id
    /** The one test for the calls that are chosen by whether they give an argument (callGivesArgs(),
        callCanTakeOverToFastEntry()) and for the slots that they give (buildArgCleanupArray()).

        The slot of the read of a weakly assigned local (weak_load_result_ids) is not given: it holds a reference to
        the value only if the read took one, which is known at run time.  For the object of a weak reference it holds a
        weak reference (setWeakLoadCleanup()), so a callee that took it over would release a reference to the object
        that nothing took.  The caller releases the slot when the call returns (releaseConsumedCallArgs()).

        The read of a variable that a closure uses as well always takes a reference to the value
        (owned_weak_load_ids), so its slot is given as that of any other temporary: a reference that the caller kept
        during the call would keep an object, or a list or hash and the objects in it, that the callee releases.
    */
    DLLLOCAL bool givesCleanupSlot(uint32_t value_id) const;
    //! Returns true if the call \a inst gives the callee the cleanup slot of an argument (buildArgCleanupArray()):
    //! such a call does not call the fast entry of a callee whose parameter takes its argument over (issue #5958),
    //! unless it can call the entry that takes its arguments over (callCanTakeOverToFastEntry())
    bool callGivesArgs(const QoreIRInstruction* inst) const;
    //! Returns true if the call \a inst of \a variant, which gives its callee arguments (callGivesArgs()), can call
    //! the fast entry of \a info that takes its arguments over (ownedFastEntry(), issue #6105)
    /** For a local callee whose fast entry refuses the arguments that a call gives
        (qore_ir_fast_entry_refuses_given_args()). A JIT batch can lower its body again when an earlier batch
        owns the ordinary entry. The AOT entry must belong to this image. The call must give only the cleanup slots of temporaries (no slot of a read through a
        reference, whose value is known at run time only: givenReferenceReadSlot()), at least one of them to a
        parameter whose fast entry takes a reference of its own (qore_aot_fast_entry_param_takes_ref())
    */
    DLLLOCAL bool callCanTakeOverToFastEntry(const QoreIRInstruction* inst, int arg_start,
            const AbstractQoreFunctionVariant* variant, const BatchCalleeInfo& info) const;
    //! The arguments that a call hands over to the fast entry that takes its arguments over (issue #6105)
    struct FastEntryTakeOver {
        //! for each parameter, the cleanup slot of the argument whose reference the call hands over, or nullptr for
        //! an argument that the entry takes a reference to itself
        std::vector<llvm::Value*> slots;
        //! true if the call gives a slot that it does not hand over (the slot of an argument of a borrowed
        //! parameter), which it releases when the call returns
        bool releases_given = false;
        bool hasOwnedSlot() const;
    };
    //! Returns the cleanup slots that a call of the fast entry of \a info that takes its arguments over hands over
    /** \a given_slots are the slots of the temporaries that the call gives, by argument (buildArgCleanupArray())
    */
    DLLLOCAL FastEntryTakeOver fastEntryTakeOverSlots(const AbstractQoreFunctionVariant* variant,
            const BatchCalleeInfo& info, const std::vector<llvm::Value*>& given_slots) const;
    //! Returns the declaration of the copy of \a fast_fn that takes over the arguments of the parameters with a slot in
    //! \a take_over (fastEntryTakeOverSlots()), which materializeOwnedFastEntries() defines, or nullptr if the call
    //! hands nothing over; sets \a releases_given if the call then releases a given slot (issue #6105)
    DLLLOCAL llvm::Function* ownedFastEntry(llvm::Function* fast_fn, const FastEntryTakeOver& take_over,
            llvm::Module& module, bool& releases_given) const;
    //! Returns the slot of the reference that the read of argument \a value_id through a reference took, if the call
    //! \a inst gives it to the callee (buildArgCleanupArray()), or nullptr
    /** The value read through a reference by a local with a reference flag is kept in the slot of its read site
        (reference_read_slots), which holds it only if the local held a reference when the value was read; the call
        gives the slot when it holds the value, as it gives the cleanup slot of a temporary, so that a parameter that
        the callee writes holds the only reference that the read took, as in the AST interpreter, whose argument list
        holds the value read and moves it into the parameter (issue #6262).  The conditions are those of its release
        when the call returns (releaseConsumedCallArgs()); a call of a function or a static method none of whose
        parameters takes its argument over does not give it (qore_ir_call_takes_no_arg_over())
    */
    llvm::AllocaInst* givenReferenceReadSlot(const QoreIRInstruction* inst, uint32_t value_id) const;

    //! Emits the read of a local with a reference flag: the cached value, or the referenced value if it is a reference
    /** The referenced value is read only when the flag is set (qore_rt_read_reference_local()); it is owned and kept,
        for the consumers of the value returned, until the end of the statement (the read after the next one at this
        site releases it earlier); the AST interpreter releases it when the expression using it completes

        The loads of the two slots of the read site (the value read and the one read before it) are marked
        \c !noundef (qore#8317): without it, SimplifyCFG freezes the value that the release test reads when it folds
        the test into a switch, and LLVM's queries of a frozen value walk the dominator tree of the function, whose
        depth grows with its statements, so that the optimization of a long function with reads through references
        took a time in the square of its size.  The slots hold a defined value wherever they are read:
        - each slot is stored \c VAL_NOTHING in the entry block, right after it is made, before any other use (a
          slot that moves to the cleanup frame is cleared by its \c memset as well, see finalizeCleanupFrame())
        - the code generated stores in them only constants (\c VAL_NOTHING by the releases at the ends of statements,
          on the exception paths and at the exits of the function), the value that qore_rt_read_reference_local()
          returns (a QoreValue's bits, \c NOTHING when it raised an exception) and the value loaded from the other
          slot of the site
        - the runtime functions given the address of a slot (qore_rt_release_reference_read(),
          qore_rt_release_unobservable_reference_read(), qore_rt_release_replaced_return(),
          qore_rt_drop_local_string_cache(), and the callees and cleanup functions that a call given the slot in its
          argument cleanup array runs, see buildArgCleanupArray()) store only \c 0 or a QoreValue's bits in it
        - the cold call through the runtime of a guarded call is given a copy of a slot given in an argument cleanup
          array, which is loaded from the slot and stored back after the call (giveFallbackArgCleanupCopies(),
          restoreFallbackArgCleanupCopies()): it holds the slot's value or what the runtime functions above left in it

        A debug build checks the code generated (checkReferenceReadSlotWriters()); a new writer of the slots must
        store a defined value only.

        @param cached the value in the local's cache
        @param inst the load whose exception edge an exception raised by the read takes (the referenced lvalue can be
        gone), or nullptr if the caller checks for an exception itself
    */
    llvm::Value* emitReferenceLocalRead(const void* key, llvm::Value* cached, llvm::Module& module,
            llvm::Function* llvm_func, const QoreIRInstruction* inst = nullptr);

    //! Returns the i1 that is true if \a local holds a reference on the runtime stack
    DLLLOCAL llvm::Value* emitLocalHoldsReference(const LocalVar* local, llvm::Module& module);

    //! Emits the read \a read of an untyped local from the runtime stack for the load \a inst; returns the value read
    /** The += paired with a load (QoreIRInstruction::auto_local_string_append), its only consumer, takes the reference
        that the local holds itself (prepareAutoLocalStringAppend()) and reads the referenced lvalue with the locks that
        its change takes: a read here, without them, can meet a change that another thread makes through a weak
        reference.  Such a load therefore reads nothing if the local holds a reference, and gives no value
        (qore#9670).  A top-level local can be given a reference by any function, so it is always checked
    */
    DLLLOCAL llvm::Value* emitRuntimeLocalRead(const QoreIRLocalInstruction* inst, llvm::Module& module,
            llvm::Function* llvm_func, const std::function<llvm::Value*()>& read);

    //! Keeps the value that the read of an uncached top-level local (readsTopLevelFromRuntime()) gave through a
    //! reference that the local holds as a temporary of the statement (qore#9644)
    /** The AST interpreter keeps a value read through a reference in the temp scope of the statement
        (QoreStatementTempScope::holdRead()), so that an object read through it lives until the end of the statement
        even if the referenced variable is cleared in the same statement (qore#8702); a local with a reference flag
        keeps it in the slot of its read site (emitReferenceLocalRead()).  An uncached top-level local has no flag:
        when it holds a reference at the read, a reference of its own to \a value is kept in a slot of the read site,
        which the next read at the site and the end of the statement release; the read itself stays owned by its
        consumers, so a read of a value that the local holds directly is released as before
    */
    DLLLOCAL void emitTopLevelReferenceReadHold(const LocalVar* local, llvm::Value* value, llvm::Module& module,
            llvm::Function* llvm_func, const QoreIRInstruction* inst);

#ifdef DEBUG
    //! Debug-only: checks that every value that the code generated stores in a slot of a read through a reference is
    //! defined, as the loads that emitReferenceLocalRead() marks \c !noundef require (qore#8317)
    /** Run on the function lowered, before its slots move to the cleanup frame (finalizeCleanupFrame()).  Each slot
        is stored a constant in the entry block before any other use there; every store to it stores a constant, the
        result of qore_rt_read_reference_local() or a value loaded from a slot of a read through a reference; its
        address is given only to the runtime functions that store \c 0 in it, or to the argument cleanup array of a
        call (a \c select of the slot, see buildArgCleanupArray()), which is stored in the array, loaded and stored
        the value of its copy (giveFallbackArgCleanupCopies(), restoreFallbackArgCleanupCopies()); a copy must be an
        alloca whose uses are loads, the store of the value loaded from the same \c select (at least one) and the
        store of its address in the cleanup array given to the call.  Any other use fails
        an assertion.

        Limits: the check is structural.  It sees the code generated, not the runtime functions that are given a slot
        or its copy, whose writes (\c 0 or a QoreValue's bits) are documented with emitReferenceLocalRead(); and the
        copies of a guarded call's fallback were not seen together with a slot of a read through a reference in the
        tests, so that part of the check has not been exercised
    */
    DLLLOCAL void checkReferenceReadSlotWriters() const;
#endif

    //! Emits the reference flag of a value (an i8, non-zero if the value is a reference) at the builder's position
    /** Only a node can be a reference: qore_rt_value_is_reference() is called for a node only, and not at all for
        a value that the IR knows is never a reference (QoreIRFunction::valueNeverReference(), ex: a string constant)

        @param value_id the IR value of \a value
    */
    llvm::Value* emitValueIsReference(llvm::Value* value, QoreIRValue value_id, llvm::Module& module,
            llvm::Function* llvm_func);
    //! IR-only variables of foreach loops (AssignmentMode::Element): their caches can hold weak references, which
    //! read as their targets (see loadLocalCacheValue())
    std::unordered_set<const void*> ir_only_element_locals;
    //! Records a local that \a inst gives a weak reference or the element of a foreach loop in weak_assigned_locals or
    //! ir_only_element_locals, which tell whether the native cache of the local can hold a reference
    //! (usesReferenceFlag()); every lowering of a function's body, and a standard entry that calls the function's fast
    //! entry (qore#8304), which must load each parameter as the fast entry's body reads it, record them with this
    void recordWeakOrElementStore(const QoreIRInstruction* inst);
    //! Records the locals that the block exit handlers of \a func, and theirs, give a weak reference (qore#9848)
    /** A handler that runs out of line assigns the local where it is stored: the function and its other handlers then
        read a local that holds a weak reference, as if they had assigned it.  For the function of a handler, the locals
        that the function it belongs to and the other handlers give one are recorded too (enclosing_weak_locals)
    */
    void recordHandlerWeakStores(const QoreIRFunction& func);
    //! The function of a handler: the locals that can hold a weak reference in the function that it belongs to
    /** These are the weak_assigned_locals of that function, which are read from the runtime stack on every access; the
        variables of foreach loops that are on the runtime stack are among them.
    */
    std::unordered_set<const void*> enclosing_weak_locals;

    //! The flags of the typed variables in ir_only_element_locals: whether the cache holds a weak reference
    /** Only a foreach store assigns a typed variable of a foreach loop a weak reference (any other store assigns its
        target), and it sets the flag; a read checks the flag instead of the value, so that a read of any other value
        makes no call.  Another store leaves the flag as it is: a flag that is still set only makes a read call the
        helper that reads the variable, which gives any other value as it is.  An untyped variable can also hold a
        reference, which any store can assign it, so its reads check the value itself.
    */
    std::unordered_map<const void*, llvm::AllocaInst*> element_local_read_flags;

    //! Returns the flag of a typed variable of a foreach loop in ir_only_element_locals (see
    //! element_local_read_flags), or nullptr for any other variable
    DLLLOCAL llvm::Value* getElementLocalReadFlag(const void* key, llvm::Function* llvm_func);

    // Result IDs produced by LoadLocal/LoadClosure on weak-assigned locals.
    // These loads return temporary strong refs that must be released at last
    // use; otherwise a loop condition like `while (weak)` keeps the referent
    // alive until function exit in LLVM mode.  The receivers of calls
    // (receiver_value_ids) are released at the end of their statement instead
    std::unordered_set<uint32_t> weak_load_result_ids;
    // The values of weak_load_result_ids whose read always took a reference to the value (qore_rt_load_local()): the
    // reads of a variable that a closure uses as well, except for the receivers of calls
    std::unordered_set<uint32_t> owned_weak_load_ids;
    //! Whether a load of weak_load_result_ids is used in a loop that it is not part of (weakLoadUsedInLoop()), by value
    std::unordered_map<uint32_t, bool> weak_load_loop_use;
    // The values that are the receiver of a dot-eval call (a method call through an expression) or the called value
    // of a call through a call reference or closure (see qore_ir_call_receiver_id()): they live until the end of the
    // statement (DiscardTemps), as in the AST interpreter, also the value of a load of a weak-assigned local, which
    // owns a reference when the local holds a reference or a value rather than a weak reference (qore#6559)
    std::unordered_set<uint32_t> receiver_value_ids;
    // The receivers of calls with an argument (callHasArgs()), if the function has weak-assigned locals: the load of
    // one keeps also a list, hash or string that the local holds itself, which an argument could release
    // (qore_rt_load_local_weak_receiver_args()); without an argument it is borrowed, so that the code called can change
    // it in place, as in the AST interpreter, which holds the receiver of every call with an argument, also a constant
    std::unordered_set<uint32_t> receiver_args_value_ids;
    // The Phis with exactly one use, if the function has weak-assigned locals (see findMergedWeakLoads())
    std::unordered_set<uint32_t> single_use_phis;
    // The blocks at whose ends a Phi uses a value, by the ID of the value, if the function has weak-assigned locals
    std::unordered_map<uint32_t, std::unordered_set<const QoreIRBasicBlock*>> phi_use_blocks;
    // The loads of weak-assigned locals that are the receiver of a call (receiver_value_ids) and keep the object of a
    // weak reference for the call (qore_rt_load_local_weak_receiver()): the cleanup slot of the value and the flag of
    // the load, which qore_rt_end_weak_receiver_call() reads when the call returns (endWeakReceiverCall(), qore#6590)
    std::unordered_map<uint32_t, std::pair<llvm::Value*, llvm::AllocaInst*>> weak_receiver_holds;
    // The holds in weak_receiver_holds of the reads of foreach variables (qore_rt_read_element_local_receiver()),
    // whose slot holds a value only when the read took a weak reference's object (qore#6594): the call releases them
    // only if their flag is set (see endWeakReceiverCall())
    std::unordered_set<uint32_t> conditional_weak_receiver_holds;

    // Allocas tracking active iterator pointers from IteratorCreate/IteratorCreateReverse.
    // On normal exit (IteratorNext done), the alloca is nulled out.
    // On abnormal exit (return/throw inside foreach body), emitIteratorCleanup()
    // calls qore_rt_iterator_cleanup() for each non-null alloca.
    std::vector<llvm::Value*> iterator_cleanup_allocas;
    //! The cleanup allocas of the iterators of foreach statements whose place among the local slots is known
    //! (QoreIRFunction::interpreter_iterator_slot_boundary), with the boundary, in the order they were lowered: an
    //! exception exit releases such an iterator at its place among the locals (see getExitReleaseSequence()), as the
    //! AST interpreter releases the value a foreach statement iterates when the statement ends, after the locals of
    //! the loop body and before the loop variable and the locals declared before the statement
    std::vector<std::pair<llvm::AllocaInst*, uint32_t>> positioned_iterator_allocas;
    std::unordered_set<const llvm::Value*> positioned_iterator_alloca_set;

    // Reload tracker allocas for local variables modified by lvalue operations.
    // Each tracker alloca holds the most recent qore_rt_load_local reload value
    // (+1 ref) so it can be decref'd before being replaced or at function exit.
    llvm::MapVector<const void*, llvm::Value*> local_reload_trackers;

    // Deferred decref allocas for reload trackers.  When a reload replaces the
    // tracker value, the old value is moved here instead of being decrefd
    // immediately.  This prevents a use-after-free: LoadLocal reads from the
    // alloca (same value as the tracker), and if the reload decrefs the tracker
    // immediately, any live SSA value from LoadLocal becomes a dangling pointer.
    // Deferring by one cycle ensures the old value survives until the next
    // reload, by which time the SSA value has been consumed.
    llvm::MapVector<const void*, llvm::Value*> local_reload_deferred;

    // Release reload tracker refs that survived a side-effecting statement.
    // Deferred reload refs keep pre-call SSA values alive through the rest of
    // the statement; at DiscardTemps those temps are dead and the refs can be
    // dropped before the next source statement observes destructor timing.
    void flushLocalReloadStateAtTempBoundary(llvm::Module& module);

    //! The slots of the reload chains that the flushes of a function over getReloadChainCallThreshold() cover
    /** Each flush rotated or cleared every tracked local with a call of its own (qore_rt_reload_chain_rotate()), so
        a function had calls in the product of its tracked locals and its temp boundaries, and its code generation
        took time in more than that (qore#6299).  Such a flush is one call of qore_rt_reload_chain_flush() with a
        constant table of pairs of indexes of the trackers and deferred slots in the cleanup frame, whose first slots
        they are (finalizeCleanupFrame()).
    */
    std::vector<llvm::WeakTrackingVH> reload_chain_slot_allocas;
    //! the index of each slot of reload_chain_slot_allocas
    std::unordered_map<const llvm::Value*, uint32_t> reload_chain_slot_index;

    //! Returns the index of \a slot in the cleanup frame among the reload chain slots, adding it if it has none
    uint32_t getReloadChainSlotIndex(llvm::Value* slot);

    // Error return block: used for exception cleanup when outside a try block.
    // When a Call/CallDirect/CallMethodDirect throws outside a try, execution
    // jumps here to return NOTHING immediately.  Created lazily on first use.
    llvm::BasicBlock* error_return_block = nullptr;
    //! true if the fast entry of the function binds a parameter with a helper that can raise an exception (the copy of a
    //! container with a complex type for a parameter of the plain type hash or list, or of the type `any`): the entry
    //! checks the sink after it has bound the parameters
    bool entry_bind_may_raise = false;
    //! true until the first instruction of the function has made the check of entry_bind_may_raise
    bool entry_bind_check_pending = false;
    //! the block that the exits of the function on an exception that no handler of the function takes (a throw, a
    //! rethrow, a thread exit) share after the release of their statement's temporaries: it runs the on_block_exit
    //! handlers, releases the locals and returns NOTHING, as error_return_block does; it is created by the first exit
    //! that needs it and written when the function is lowered (see emitExceptionExitTail(), qore#5989)
    llvm::BasicBlock* exception_exit_tail = nullptr;
    //! Returns exception_exit_tail, creating it in \a llvm_func if it does not exist yet
    llvm::BasicBlock* getExceptionExitTail(llvm::Function* llvm_func);
    //! Writes exception_exit_tail
    /** Each exit on an exception wrote the release of the locals and the run of the on_block_exit handlers, with the
        re-synchronization of every local that it takes, inline, so a function with many locals and many exits had
        a block of thousands of LLVM instructions for each exit, and its compile time was quadratic in its size.
    */
    void emitExceptionExitTail(llvm::Module& module);
    //! Returns true if an exit on an exception keeps the values of the returns that it interrupts until after the
    //! locals (see holding_return_values)
    bool holdsReturnValuesOnException() const;

    //! true if the returns of the function share return_tail (see shouldShareReturnTail())
    bool share_return_tail = false;
    //! the block that the returns of the function share after the release of their statement's temporaries when
    //! share_return_tail is set, and the value that it returns
    llvm::BasicBlock* return_tail = nullptr;
    llvm::PHINode* return_tail_value = nullptr;
    //! Returns true if the returns of \a func share one block for the release of the locals and the run of the
    //! on_block_exit handlers
    /** Written at each return, that sequence takes a number of LLVM instructions in the number of the function's
        locals, so a function with many locals and many returns (ex: a large switch whose cases return) had blocks of
        thousands of them for each return and a compile time quadratic in its size (qore#5989).  A function that is
        small in that product keeps the sequence at each return: the code of the functions that the runtime calls
        most is not changed.
    */
    bool shouldShareReturnTail(const QoreIRFunction& func) const;
    //! Branches to return_tail with \a value, which the return returns, creating the block in \a llvm_func
    void emitSharedReturn(llvm::Function* llvm_func, llvm::Value* value);
    //! Writes return_tail
    void emitReturnTail(llvm::Module& module);

    // JIT deopt block: on guard failure, sets thread-local deopt flag and branches
    // to error_return_block.  evalTiered() checks the flag and re-executes via AST.
    // Created lazily on first guard with deopt_target.
    llvm::BasicBlock* jit_deopt_block = nullptr;

    // Debug-step hook state (issue #5352).
    // The IR basic block currently being lowered.  Reset per function.
    const QoreIRBasicBlock* current_lowering_block_ = nullptr;

    // Shared landingpad blocks: maps exception handler block → landingpad block.
    // Multiple invoke instructions targeting the same handler share a single
    // landingpad, avoiding BB explosion.
    std::unordered_map<llvm::BasicBlock*, llvm::BasicBlock*> landingpad_blocks;

    // C++ EH prototype (QORE_AOT_EH=1): when set, AOT CallDirect call sites
    // are emitted as CreateInvoke on a throwing wrapper (qore_rt_call_direct_aot_throwing)
    // with the unwind edge pointing at a shared function-level landing pad.
    // The landing pad cleans up tracked temps and returns NOTHING with xsink
    // already populated by the thrown QoreJITException's underlying raise site.
    // Gated by env var so existing check-based path remains default.
    bool aot_eh_enabled = false;
    //! the number of native call frames that the code being emitted runs in (emitPushNativeCallFrame() and friends),
    //! which a C++ exception thrown by a helper would leave on the thread's call stack, as it skips their pop; the
    //! code in a frame therefore calls the helpers that return their exceptions (emitMaybeInvoke())
    int open_native_call_frames = 0;

    // Set by an EH invoke emission site to tell the NEXT emitExceptionCheck
    // call to skip (control is on the invoke's normal edge where xsink is
    // known clean). Cleared by emitExceptionCheck after being observed.
    // One-shot only — subsequent calls in the same cont block still need
    // their own checks.
    bool skip_next_exception_check = false;

    // Lazily-created shared unwind landing pad for the C++ EH prototype.
    // Reset at function entry, populated on first invoke that needs it, and
    // terminated with a ret NOTHING after invoke_result_allocas are finalized.
    llvm::BasicBlock* function_unwind_lp = nullptr;

    // Phase 2B — per-invoke landing pads: set by emitMaybeInvoke's EH path
    // whenever it just emitted a CreateInvoke + per-invoke cleanup LP.
    // trackResultForCleanup reads + consumes the flag to decide SSA-direct
    // vs legacy alloca tracking for the just-produced result.
    bool last_call_was_invoke_eh = false;

    // Phase 2B — shared common-cleanup block.  All per-invoke LPs branch
    // here after emitting their own filtered pending_ssa_cleanup decrefs.
    // Populated by finalizeFunctionCommonCleanup with a phi that merges
    // landingpad values from every feeding LP, followed by the shared
    // cleanup tail (on_block_exit, iterator, preinstantiated, invoke
    // (allocas), local uninstantiation) and a resume that rethrows.
    llvm::BasicBlock* function_common_cleanup = nullptr;
    //! the flagged PushImplicitArg / PushImplicitElement instructions open at each instruction that leaves the
    //! function on an exception, outermost first (see qore_ir_find_open_implicit_contexts())
    std::unordered_map<const QoreIRInstruction*, std::vector<const QoreIRInstruction*>> open_implicit_contexts;
    //! Returns the block that restores the implicit arguments and elements open at \a inst and then branches to
    //! \a target, or \a target if none is open
    llvm::BasicBlock* getImplicitContextRestoreEdge(llvm::Module& module, llvm::Function* llvm_func,
            const QoreIRInstruction* inst, llvm::BasicBlock* target);
    //! Emits, at the insertion point, the restoration of the implicit arguments and elements open at \a inst,
    //! innermost first, on a path where an exception leaves the function from \a inst (see
    //! getImplicitContextRestoreEdge()); the element of a foreach statement is restored after the handlers of the
    //! frame (QoreIRExceptionExitRestore::AfterHandlers): in a function with handlers, the path stores it in
    //! deferred_element_restore instead
    void emitImplicitContextRestore(llvm::Module& module, const QoreIRInstruction* inst);
    //! The implicit element that an exit on an exception restores after the handlers of the frame have run, which
    //! run with the element of the loop whose body they are in (qore#7379): the element that the outermost foreach
    //! statement open at the exit saved (QoreIRExceptionExitRestore::AfterHandlers), which the exit stores
    //! (emitImplicitContextRestore()), or QORE_IR_NO_DEFERRED_ELEMENT; created at the function's entry in a function
    //! with on_block_exit handlers and such a push open at an exit, nullptr otherwise: without handlers, nothing that
    //! runs before the end of the exit can read the element, which the exit then restores at once
    llvm::AllocaInst* deferred_element_restore = nullptr;
    //! Emits, at the insertion point of an exit on an exception after the handlers of the frame, the restoration of
    //! the implicit element that the exit stored in deferred_element_restore, if any
    void emitDeferredElementRestore(llvm::Module& module);

    // Phase 2B — incoming edges feeding function_common_cleanup's phi.
    // Populated by createPerInvokeCleanupLP; consumed by
    // finalizeFunctionCommonCleanup.  Parallel arrays for clarity.
    std::vector<llvm::BasicBlock*> common_cleanup_phi_preds;
    std::vector<llvm::Value*> common_cleanup_phi_values;

    // Returns the function-level unwind landing pad, creating it if needed.
    // The block starts with a `landingpad { ptr, i32 } cleanup` instruction and
    // is terminated later (in finalizeFunctionUnwindLP) after all live temps
    // have been tracked. Only used when aot_eh_enabled is true.
    llvm::BasicBlock* getOrCreateFunctionUnwindLP(llvm::Module& module,
            llvm::Function* llvm_func);

    // Populate and terminate the function-level unwind landing pad after all
    // instructions have been lowered (so all invoke_result_allocas are known).
    void finalizeFunctionUnwindLP(llvm::Module& module);

    // C++ EH prototype helper: emit either a CreateCall (default) or a
    // CreateInvoke (when aot_eh_enabled and the instruction is not inside a
    // try block) targeting the given normal/throwing helper pair. Sets
    // skip_next_exception_check on the EH path so the surrounding
    // emitExceptionCheck call becomes a no-op for this site. Both helpers
    // must have identical signatures and return a NaN-boxed i64.
    llvm::Value* emitMaybeInvoke(llvm::FunctionCallee normal_helper,
            llvm::FunctionCallee throwing_helper,
            llvm::ArrayRef<llvm::Value*> args,
            llvm::Module& module, llvm::Function* llvm_func,
            const QoreIRInstruction* inst);

    //! Emits the construction of a typed hash or list from its lowered initializer (the instruction's operand 0)
    /** For NewComplexHash and NewComplexList with their initializer lowered as an operand (issue #5704): calls the
        runtime helper that builds the value from the initializer, by type pointer (JIT) or type path (AOT), with the
        hash initializer's precheck as for VrnConstruct.

        @param maybe_invoke true to emit the call with emitMaybeInvoke(), false for a plain call (in an Invoke)

        @return the NaN-boxed result, or nullptr with \a error set
    */
    llvm::Value* emitComplexConstructFromOperand(const QoreTypeInfo* type_info, bool is_hash,
            const QoreIRInstruction* inst, bool maybe_invoke, llvm::Module& module, llvm::Function* llvm_func,
            std::string& error);

    // AOT batch fast entries are only valid when the callee's own AOT context
    // is cached at runtime.  Emit a guarded fast-entry call with a normal AOT
    // helper fallback for linked/source-stripped cases where the fast entry is
    // visible but the callee context is not cached.
    // With ref_fast_variant (the callee), the fast entry is a reference parameter fast entry (issue #7271): the call
    // binds the reference parameters on the runtime stack before it calls it, and the fallback makes the call when an
    // argument does not match its parameter.
    // With box_result (a method call that can run an override of the callee, whose return type does not bind the
    // override's value, qore#8037), the result is boxed: the native result of the fast entry is boxed, and the
    // fallback's result is not converted to the callee's native return kind.
    DLLLOCAL llvm::Value* emitAotBatchFastEntryOrFallback(llvm::Module& module,
            llvm::Function* llvm_func, const QoreIRInstruction* inst,
            int32_t slot, llvm::Function* fast_fn,
            const BatchCalleeInfo& callee_info,
            const std::vector<llvm::Value*>& raw_args,
            const std::vector<uint32_t>& raw_arg_ids,
            const std::vector<llvm::Value*>& boxed_args,
            llvm::Value* args_array, llvm::Value* arg_cleanups,
            int nargs, bool has_arg_cleanups, const char* fallback_name,
            const char* fallback_consume_name, std::string& error,
            llvm::Value* object_base = nullptr,
            uint32_t object_base_id = UINT32_MAX,
            const char* fallback_throwing_name = nullptr,
            const char* fallback_consume_throwing_name = nullptr,
            bool require_exact_object_class = false,
            const std::vector<uint8_t>* date_kind_guards = nullptr,
            const FastEntryTakeOver* take_over = nullptr,
            const AbstractQoreFunctionVariant* ref_fast_variant = nullptr,
            bool box_result = false);

    //! Returns the argument cleanup array to give to the cold call through the runtime of a call that a fast path makes
    //! without it, which cannot unwind: an array of slots of its own, holding the values of @a arg_cleanups' slots
    /** The address of a cleanup slot given to the runtime escapes the function, and LLVM then keeps the slot, its
        stores and its release on the fast path too (qore#7850).  Returns @a arg_cleanups itself for an array that
        buildArgCleanupArray() did not make or makes only when a read through a reference holds its value (it may be
        null).  The release of a copied slot tests it inline (fallback_given_cleanup_slots, emitCleanupSlotRelease()).
        Returns @a arg_cleanups itself too for an array that the fast path of the call gives to
        qore_rt_clear_given_arg_cleanups_value() (runtime_cleared_arg_cleanups; the fast path is emitted first): the
        addresses of its slots escape on the fast path too, so the copies would not let LLVM promote the slots or fold
        the tests of their releases, and the tests would only add two blocks for each release, which counts against
        getBigFunctionThreshold() and can keep the exit cleanup calls (inlineExitCleanupCalls(), big-fn).

        @param copied_slots [out] each slot and its copy, which restoreFallbackArgCleanupCopies() copies back after
        the call
    */
    DLLLOCAL llvm::Value* giveFallbackArgCleanupCopies(llvm::Function* llvm_func, llvm::Value* arg_cleanups,
            int nargs, std::vector<std::pair<llvm::Value*, llvm::AllocaInst*>>& copied_slots);

    //! Copies back the slots that giveFallbackArgCleanupCopies() gave to a call, after it
    DLLLOCAL void restoreFallbackArgCleanupCopies(
            const std::vector<std::pair<llvm::Value*, llvm::AllocaInst*>>& copied_slots);

    //! Emits a call through a context-independent fast entry or its body summary that is made only while no debugger
    //! is attached (qore#7676)
    /** @a emit_fast emits the call without the runtime in the block that the check of the debugger leads to while no
        debugger is attached, and returns its result in the return kind of @a callee_info's fast entry, or nullptr with
        @a error set; it sets its argument to true if the call cannot raise an exception.  While a debugger is
        attached, the call is made through @a fallback_name or, with @a has_arg_cleanups, through
        @a fallback_consume_name, which reports it; if the fast call cannot raise, that call's exception is checked
        right after it, as the code after the call checks none: by branching to the exception edge of
        @a exception_target, the exception target of an Invoke, or else with emitExceptionCheck().

        @param fast_nothrow [out] true if the call made without the runtime cannot raise an exception
        @param fast_guard if not nullptr, an i1 that must also be true for the call to be made without the runtime,
        such as the live-value checks of its arguments (emitFastEntryLiveGuards(), qore#7850): otherwise the call is
        made through the runtime, which binds the arguments as a generic call does, also when the Program cannot be
        debugged

        @return the result in the return kind of the fast entry, or nullptr with @a error set
    */
    llvm::Value* emitAotDebuggerGuardedFastCall(llvm::Module& module, llvm::Function* llvm_func,
            const QoreIRInstruction* inst, int32_t slot, const BatchCalleeInfo& callee_info,
            const std::vector<llvm::Value*>& raw_args, const std::vector<uint32_t>& raw_arg_ids,
            const std::vector<llvm::Value*>& boxed_args, llvm::Value* arg_cleanups, int nargs,
            bool has_arg_cleanups, const char* fallback_name, const char* fallback_consume_name,
            llvm::BasicBlock* exception_target, const std::function<llvm::Value*(bool&)>& emit_fast,
            bool& fast_nothrow, std::string& error, llvm::Value* fast_guard = nullptr);

    //! Emits the entry into the Program of another module's function before its native call (qore#6035)
    /** qore_rt_enter_cross_module_call() enters the Program with the state that the runtime call path sets up
        (qore_rt_call_direct_aot()); the insert point is then the block of the call.

        @return the block taken if the Program cannot be entered: the call is not made and the exception is left in
        the caller's exception sink; emitLeaveCrossModuleCall() completes it
    */
    llvm::BasicBlock* emitEnterCrossModuleCall(llvm::Module& module, llvm::Function* llvm_func, int32_t slot);

    //! Emits the call of another module's function through @a fast_fn, the fast entry that its module registered
    llvm::Value* emitCrossModuleFastEntryCall(const BatchCalleeInfo& callee_info, llvm::Value* fast_fn,
            const std::vector<llvm::Value*>& call_args);

    //! Emits the exit from the Program entered by emitEnterCrossModuleCall()
    /** The arguments that the call gives (@a skip_arg_cleanups, @a nargs) are released on the path of @a skip_bb, on
        which no call was made; the call releases them in its frame (qore#9978)

        @return the call's result, or the zero value of the fast entry's return kind if the Program could not be
        entered (@a skip_bb)
    */
    llvm::Value* emitLeaveCrossModuleCall(llvm::Module& module, llvm::Function* llvm_func,
            const BatchCalleeInfo& callee_info, llvm::Value* call_result, llvm::BasicBlock* skip_bb,
            llvm::Value* skip_arg_cleanups = nullptr, int nargs = 0);

    //! Returns @a can_use_fast_entry ANDed with the date kind checks @a date_kind_guards of a call's arguments
    /** @a date_kind_guards has a QoreDateKindGuardFlags entry (0: no check) per argument, as set by
        qore_ir_fast_entry_args_need_no_binding(); the check of a date argument for a date<absolute> or date<relative>
        parameter that the fast entry does not check (#5730)
    */
    //! Returns @a can_use_fast_entry ANDed with the live-value checks of the arguments of a call that need one
    //! (fastEntryArgumentNeedsLiveGuard(): a deleted object or a freed list or hash is no value for the parameter,
    //! qore#7760), so that a JIT call keeps its direct call of the fast entry for live values
    llvm::Value* emitFastEntryLiveGuards(llvm::Module& module, llvm::Value* can_use_fast_entry,
            const BatchCalleeInfo& info, const std::vector<llvm::Value*>& raw_args,
            const std::vector<uint32_t>& raw_arg_ids, const std::vector<llvm::Value*>& boxed_args);
    //! true if no argument of a call needs the NOTHING check of fastEntryArgumentNeedsNothingGuard() and one needs
    //! the live-value check of fastEntryArgumentNeedsLiveGuard(), which emitFastEntryLiveGuards() emits
    /** \a checks: the checks of the call's arguments, if any; an argument whose type is checked needs no other check */
    bool fastEntryArgsNeedOnlyLiveGuards(const BatchCalleeInfo& info, const std::vector<uint32_t>& raw_arg_ids,
            const std::vector<uint8_t>* checks = nullptr) const;
    //! returns an i1 that is true if the NaN-boxed \a value is a string, held in the value or in a node; false in code
    //! that does not know the layout of nodes
    llvm::Value* emitIsStringTest(llvm::Module& module, llvm::Value* value);
    //! returns an i1 that is true if the NaN-boxed argument \a boxed has the type of \a check
    //! (QoreValueTypeCheckFlags in QoreIRToLLVM.cpp), so that its parameter takes it as it is
    llvm::Value* emitFastEntryValueTypeCheck(llvm::Module& module, llvm::Value* boxed, uint8_t check);
    //! Emits a call of a fast entry whose arguments have the checks of \a method_call_checks
    /** Without a check, it is the call of \a emit_fast alone; else \a emit_bound emits the call that binds the
        arguments, for a value that does not pass, and its result is converted to the return kind of the fast entry;
        returns nullptr if \a emit_fast does
    */
    llvm::Value* emitTypeCheckedCall(const BatchCalleeInfo& callee_info, const std::vector<llvm::Value*>& raw_args,
            const std::vector<uint32_t>& raw_arg_ids, const std::vector<llvm::Value*>& boxed_args,
            llvm::Module& module, const std::function<llvm::Value*()>& emit_fast,
            const std::function<llvm::Value*()>& emit_bound);
    //! Returns the facts of the arguments of the call \a inst from \a arg_start that are native values
    //! (getLoweredNativeOperandFacts()); valid until the next call
    const std::vector<QoreIRValueFacts>* callOperandFacts(const QoreIRInstruction* inst, int arg_start) const;
    //! The vector of callOperandFacts(): a member, so that the frames of the lowering functions do not grow
    mutable std::vector<QoreIRValueFacts> call_operand_facts;
    //! The checks of the types of the arguments of the method call being lowered
    /** Set by the last rule that decides whether the call takes a fast entry
        (qore_ir_fast_entry_operands_need_no_binding(), jitMethodFastEntry(), jitStaticMethodFastEntry()) and read by
        the emission of the same call (emitFastEntryDateKindGuards()); empty if the call needs none
    */
    mutable std::vector<uint8_t> method_call_checks;
    llvm::Value* emitFastEntryDateKindGuards(llvm::Module& module, llvm::Value* can_use_fast_entry,
            const std::vector<uint8_t>& date_kind_guards, const std::vector<llvm::Value*>& raw_args,
            const std::vector<uint32_t>& raw_arg_ids, const std::vector<llvm::Value*>& boxed_args);

    //! Returns the array of the arguments of the parameters of a reference type of a call of a reference parameter
    //! fast entry, in the order of the parameters, for qore_rt_bind_fast_entry_ref_params() (issue #7271)
    /** @param boxed_args the NaN-boxed arguments of the call, one for each parameter
    */
    llvm::Value* emitRefFastEntryArgs(llvm::Function* llvm_func, const AbstractQoreFunctionVariant* variant,
            const std::vector<llvm::Value*>& boxed_args);

    //! Converts the NaN-boxed result of a generic fallback call to the return ABI of @a callee_info's fast entry
    //! and releases the boxed result if it was converted
    llvm::Value* emitFallbackResultToFastReturnKind(llvm::Module& module, const BatchCalleeInfo& callee_info,
            llvm::Value* fallback_result);

    //! Emits the call of a static method of the Program through its fast entry (qore#5697) while no debugger is
    //! attached to any Program, and through the runtime, which reports the call to a debugger, while one is
    /** The fast entry has no debugger hooks, so a call made through it in code that was already running when a
        debugger attached would give the debugger no events for the call or its callee's statements.

        @param module the module that the call is emitted into
        @param llvm_func the function that the call is emitted into
        @param callee_info the fast entry of the static method (jitStaticMethodFastEntry())
        @param method the static method
        @param variant the variant of the static method
        @param raw_args the arguments as the call's code has them
        @param raw_arg_ids the IR value IDs of \a raw_args
        @param boxed_args the boxed arguments, where the call's code has boxed them (a null element is boxed from
        the raw argument when the call goes through the runtime)
        @param arg_cleanups the cleanups of the temporary arguments that the call gives, if \a has_arg_cleanups
        @param has_arg_cleanups true if the call gives temporary arguments to the callee
        @param nargs the number of arguments
        @param error set to the error message if the call cannot be emitted

        @return the result in the return ABI of the fast entry, or nullptr if there is an error
    */
    llvm::Value* emitJitDebuggerGuardedStaticCall(llvm::Module& module, llvm::Function* llvm_func,
            const BatchCalleeInfo& callee_info, const QoreMethod* method,
            const AbstractQoreFunctionVariant* variant, const std::vector<llvm::Value*>& raw_args,
            const std::vector<uint32_t>& raw_arg_ids, const std::vector<llvm::Value*>& boxed_args,
            llvm::Value* arg_cleanups, bool has_arg_cleanups, int nargs, std::string& error);

    // Emit an imported pure scalar leaf body. Returns nullptr when the summary
    // is absent, disabled, or not valid for the supplied native arguments.
    llvm::Value* emitAOTScalarLeaf(const BatchCalleeInfo& info,
            const std::vector<llvm::Value*>& native_args);

    // Emit a bounded pure native-integer expression summary.
    llvm::Value* emitAOTIntExpression(const BatchCalleeInfo& info,
            const std::vector<llvm::Value*>& native_args, llvm::Module& module,
            llvm::Function* fallback_fn, bool* proven_nothrow = nullptr);

    // Emit a bounded pure native-float expression summary without fast-math flags.
    llvm::Value* emitAOTFloatExpression(const BatchCalleeInfo& info,
            const std::vector<llvm::Value*>& native_args,
            llvm::Function* fallback_fn,
            bool* proven_nothrow = nullptr);

    // Emit an imported encoding-aware string operation. Returns nullptr when
    // no valid summary is available for the supplied fast-entry arguments.
    llvm::Value* emitAOTStringOp(const BatchCalleeInfo& info,
            const std::vector<llvm::Value*>& native_args, llvm::Module& module);

    //! Emit an imported bounded typed string expression.
    llvm::Value* emitAOTStringExpression(const BatchCalleeInfo& info,
            const std::vector<llvm::Value*>& native_args, llvm::Module& module,
            const QoreIRStringConsumerCallInstruction* fused_call = nullptr,
            llvm::Function* fallback_fn = nullptr);

    //! Returns false with \a error set if a native parameter of the string producer \a info would get a boxed value
    /** A call that is fused with the use of its result has no bound path and no checks of its arguments, and the
        producer's body summary uses an operand of a native parameter as it is.  The calls are fused only if these
        operands are native values, so a boxed one is an internal error.
    */
    bool checkFusedStringOperands(const BatchCalleeInfo& info, const std::vector<uint32_t>& raw_arg_ids, int nargs,
            std::string& error) const;

    //! Emit an imported string producer directly into a supported consumer.
    llvm::Value* emitAOTStringProducerConsumer(const BatchCalleeInfo& info,
            const std::vector<llvm::Value*>& native_args,
            const QoreIRStringConsumerCallInstruction& call,
            llvm::Module& module, llvm::Function* fallback_fn = nullptr);

    //! Append and validate dynamic integer operands used only by a fused string consumer.
    bool appendAOTStringConsumerOperands(
            const QoreIRStringConsumerCallInstruction& call,
            std::vector<llvm::Value*>& raw_args,
            std::vector<uint32_t>& raw_arg_ids, std::string& error);

    // Emit an imported typed collection operation. Returns nullptr when no
    // valid summary is available for the supplied fast-entry arguments.
    llvm::Value* emitAOTCollectionOp(const BatchCalleeInfo& info,
            const std::vector<llvm::Value*>& native_args, llvm::Module& module,
            const QoreIRCallDirectInstruction* fused_call = nullptr);

    // Emit a bounded affine composition over one exact size/length source.
    llvm::Value* emitAOTComposedInt(const BatchCalleeInfo& info,
            const std::vector<llvm::Value*>& native_args, llvm::Module& module);

    // Emit a bounded affine expression over one argument and one callee-context local.
    llvm::Value* emitAOTContextInt(const BatchCalleeInfo& info,
            const std::vector<llvm::Value*>& native_args, llvm::Value* callee_ctx,
            llvm::Module& module, llvm::Function* fallback_fn);

    // Emit a bounded affine expression over one argument and one global lvalue.
    llvm::Value* emitAOTGlobalInt(const BatchCalleeInfo& info,
            const std::vector<llvm::Value*>& native_args, llvm::Value* callee_ctx,
            llvm::Module& module, llvm::Function* fallback_fn);

    // Emit any importable callee summary through one shared dispatch path.
    llvm::Value* emitAOTImportedSummary(const BatchCalleeInfo& info,
            const std::vector<llvm::Value*>& native_args, llvm::Value* callee_ctx,
            llvm::Module& module, llvm::Function* fallback_fn,
            bool* proven_nothrow = nullptr);

    llvm::Value* emitAOTFixedHashRemap(const BatchCalleeInfo& info,
            llvm::Value* boxed_arg, int32_t slot, llvm::Module& module,
            llvm::Function* llvm_func, const QoreIRInstruction* inst);

    // Load an imported exact self getter in its declared scalar representation.
    llvm::Value* emitAOTSelfGetter(const BatchCalleeInfo& info,
            const AbstractQoreFunctionVariant* variant, llvm::Module& module,
            BatchCalleeReturnKind& return_kind);

    //! Emits the call of qore_rt_restriction_epoch() in place of SandboxManager::getRestrictionEpoch() (qore#7856)
    llvm::Value* emitRestrictionEpoch(llvm::Module& module);

    //! Loads the member of self of a LoadSelfMember site through the site's cache (qore#7856)
    /** @param for_call true for a value used only as the base of a method call (qore_rt_load_self_member_for_call())
    */
    llvm::Value* emitLoadSelfMember(llvm::Value* member_name, bool for_call, llvm::Module& module);
    //! Creates the cache of a site that loads a member of self (a zero-initialized QoreSelfMemberSiteCache in the
    //! writable data of the module, qore#7856)
    llvm::Value* createSelfMemberSiteCache(llvm::Module& module);

    // Load an imported exact explicit-object getter in its declared scalar representation.
    llvm::Value* emitAOTObjectGetter(const BatchCalleeInfo& info,
            const AbstractQoreFunctionVariant* variant, int32_t slot,
            llvm::Value* base, bool rejects_nothing, llvm::Module& module,
            BatchCalleeReturnKind& return_kind);

    // Assign an imported exact-object member and return its declared scalar representation.
    llvm::Value* emitAOTObjectSetGet(const BatchCalleeInfo& info,
            const AbstractQoreFunctionVariant* variant, int32_t slot,
            llvm::Value* base, llvm::Value* args, int nargs,
            bool rejects_nothing, BatchCalleeReturnKind proven_return_kind,
            llvm::Module& module,
            BatchCalleeReturnKind& return_kind);

    BatchCalleeParamKind getFastEntryParamKind(const BatchCalleeInfo& info,
            unsigned index) const;
    bool fastEntryParamRejectsNothing(const BatchCalleeInfo& info,
            unsigned index) const;
    bool fastEntryArgumentKnownNotNothing(uint32_t value_id) const;
    //! true if the argument of a fast entry is checked for NOTHING before the call: its parameter rejects NOTHING and
    //! the value has a boxed form (a NaN-boxed value or the boxed source of a native one) that can be NOTHING
    /** buildAotFastEntryArgs() boxes such an argument and emitAotBatchFastEntryOrFallback() checks it: the one predicate
        keeps them in step (qore#6081: a native element of a map with a boxed source was checked but not boxed)
    */
    bool fastEntryArgumentNeedsNothingGuard(const BatchCalleeInfo& callee_info, unsigned index,
            uint32_t value_id) const;
    //! true if the argument of a fast entry is checked before the call for a value that is no value for the
    //! parameter's type: a list or hash freed under a weak reference, or a deleted object (qore#7760)
    /** The type of the argument, which the parameter accepts unchecked, does not describe that state.  A list or hash
        is checked only if it can be read through a weak reference (a value that the function makes, the result of a
        call, whose return type is checked, and the read of a local that is never assigned with := or from the
        elements of a container are not); an object, which any reference can see deleted, is checked unless it is a
        new object; either only if the parameter's type takes it as no value (BatchCalleeInfo::param_dead_value_checks;
        always if that is not known), so the other calls pay nothing; buildAotFastEntryArgs() boxes such an argument
        and emitAotBatchFastEntryOrFallback() checks it, and the generic call of a failed check raises the parameter's
        error or converts the value
    */
    bool fastEntryArgumentNeedsLiveGuard(const BatchCalleeInfo& callee_info, unsigned index, uint32_t value_id) const;
    //! true if an argument of a call, given as IR operands, needs the check of fastEntryArgumentNeedsLiveGuard()
    bool fastEntryOperandsNeedLiveGuard(const BatchCalleeInfo& info, const std::vector<QoreIRValue>& operands,
            int arg_start, int nargs) const;
    //! true if a call can be replaced by code that uses its arguments as they are and checks none of them
    /** For every shortcut that takes the place of a call and emits no check of its own (the summary of a method's body,
        a member that is set and returned, the native code of a closure): the arguments need no binding
        (qore_ir_fast_entry_operands_need_no_binding(), which proves the type of an argument, not that it has a value),
        and none needs the check for NOTHING or for a value that is not live.  Otherwise the ordinary call is made,
        which binds the arguments.  Only a call that emits the checks uses the rule for the binding alone.

        @param info the facts of the callee's parameters; if nullptr or without them, they are taken from its signature
        @param lowered_facts see qore_ir_fast_entry_operands_need_no_binding()
    */
    bool shortcutTakesArguments(const BatchCalleeInfo* info, const AbstractQoreFunctionVariant* variant,
            const QoreValue& expr, const std::vector<QoreIRValue>& operands, int arg_start, int nargs,
            bool call_gives_args, const std::vector<QoreIRValueFacts>* lowered_facts = nullptr) const;
    BatchCalleeParamKind getFastEntryArgKind(const void* key) const;
    llvm::Value* getFastEntryCallArgument(const BatchCalleeInfo& info,
            unsigned index, const std::vector<llvm::Value*>& raw_args,
            const std::vector<uint32_t>& raw_arg_ids,
            const std::vector<llvm::Value*>& boxed_args,
            llvm::Module& module);

    //! Returns true if a local holds its entry value for the whole invocation, so that no other object can be given
    //! the address of that value while the function runs (the condition of qore#7631; design rule 3 of #5578)
    bool isRetainedReceiverLocal(const LocalVar* local) const;

    //! Collects the locals whose entry values a receiver can be: its value is the load of such a local or a PHI of
    //! such loads (at most 16 values and 4 locals); returns false if it can be anything else
    bool collectRetainedReceiverOwners(uint32_t value_id, std::vector<const LocalVar*>& owners) const;

    //! Emits the class of the receiver of a call whose overrides the code calls inline (#5578 step 5a-2)
    /** For a receiver that is the entry value of a retained local (collectRetainedReceiverOwners()), its class from
        the receiver class helper is fetched once per invocation, and its status is read at each call and compared
        with OS_OK; a receiver that is another value, or whose status is not OS_OK, takes the helper.  Returns nullptr
        if the receiver has no retained owner.
    */
    llvm::Value* emitRetainedOverrideReceiverClass(uint32_t value_id, llvm::Value* value,
        llvm::FunctionCallee receiver_helper, llvm::Module& module, llvm::Function* llvm_func);

    //! Emits the publication of the native entry of the method whose normal body is being lowered (#5578 step 5a-4)
    /** For a method of one int parameter returning int (or of one float parameter returning float) with a
        context-independent fast entry in this module (its body uses neither self nor argv): the body's first call
        passes the entry to qore_rt_bind_method_int_unary_v1() (qore_rt_bind_method_float_unary_v1()) (weak), which
        publishes it in the body's context for the calls of the method that the runtime makes; a flag of
        the image, set after the first call, keeps the later calls from calling the helper again (an image loaded into
        a second Program publishes the entry in the first Program's context only: the second keeps the normal body)
    */
    void emitNativeMethodBinding(llvm::Module& module, llvm::Function* llvm_func);

    //! The blocks of a native unary method continuation (emitAotNameMethodNativeTry())
    struct AotNameMethodNativeTry {
        //! the block that ends the native call, with its boxed result in hit_boxed; nullptr if none was emitted
        llvm::BasicBlock* hit_end = nullptr;
        llvm::Value* hit_boxed = nullptr;
        //! the block where the native call and the call of the runtime meet
        llvm::BasicBlock* merge = nullptr;
    };

    //! Emits the native unary method continuation of a call that AOT code dispatches by name (#5578 step 5a-5)
    /** For a call of a method that the code does not resolve, with one argument that the code holds as a native int
        or float: the call first tries qore_rt_try_method_int_unary_v1() (qore_rt_try_method_float_unary_v1())
        (weak), which calls the method's native entry if the call's dispatch cache admits it; the code then continues
        in the block of the call of the runtime, which the caller emits, for a call that the helper does not make.
        The caller ends both with finishAotNameMethodNativeTry().  Emits nothing for another call.
    */
    template <typename I>
    AotNameMethodNativeTry emitAotNameMethodNativeTry(const I* inst, int32_t slot, llvm::Value* base_boxed,
            llvm::Module& module, llvm::Function* llvm_func, std::string& error);

    //! Joins the native call of a continuation (emitAotNameMethodNativeTry()) with the call of the runtime, whose
    //! result is @p call_result, which becomes the result of either
    void finishAotNameMethodNativeTry(const AotNameMethodNativeTry& native_try, llvm::Value*& call_result);
    //! Returns true if the native parameter of a fast entry has a run-time check of the exact type of a boxed argument
    //! (emitFastEntryNativeTypeGuard()): an int, float or bool parameter that the fast entry takes unboxed
    bool fastEntryParamHasNativeTypeGuard(const BatchCalleeInfo& callee_info, unsigned index) const;

    //! Emits the check that a boxed argument has the exact type of the native parameter of a fast entry
    /** For a parameter for which fastEntryParamHasNativeTypeGuard() is true; a value that does not pass (NOTHING, a
        value of another type, an int outside of the inline range) takes the runtime path, which binds it (qore#8169)
    */
    llvm::Value* emitFastEntryNativeTypeGuard(const BatchCalleeInfo& callee_info, unsigned index,
        llvm::Value* boxed);

    //! \a checks: the checks of the call's arguments, if any; an argument whose type is checked needs no other check
    bool fastEntryNativeArgsNeedNothingGuard(const BatchCalleeInfo& info,
            const std::vector<uint32_t>& raw_arg_ids, const std::vector<uint8_t>* checks = nullptr) const;
    llvm::Constant* getNothingReturnValue() const;
    //! Emits the declared return type's conversion of a returned value, or of a missing return value when
    //! @p boxed is null, and returns the converted NaN-boxed value; the result is released by invoke cleanup
    /** The error of a missing return value is located at the signature of the fast entry
        (fast_entry_signature_loc), as the caller of a standard entry locates it (qore#7787).
    */
    llvm::Value* emitReturnTypeConversion(llvm::Module& module, llvm::Function* llvm_func,
            const QoreIRInstruction* inst, llvm::Value* boxed, const QoreTypeInfo* return_type);
    //! Converts a NaN-boxed return value to the fast-entry return ABI
    llvm::Value* getFastEntryReturnValue(llvm::Module& module, llvm::Value* boxed);

    //! Emit the debugger fallback of a typed native AOT function with its original arguments.
    bool emitAOTDebugFastEntry(llvm::Module& module, llvm::Function& function, const BatchCalleeInfo& callee);
    bool selfRecursiveFastEntryArgsNeedNothingGuard(
            const std::vector<uint32_t>& raw_arg_ids) const;

    // Deferred PHI nodes to fixup after all blocks are lowered; ir_block is the IR
    // block containing the PHI so incoming edges can be resolved via edge_block_map
    struct PendingPhi {
        llvm::PHINode* node;
        const QoreIRPhiInstruction* inst;
        const QoreIRBasicBlock* ir_block;
        QoreIRPhiValueKind value_kind;
        //! the cleanup slot of a Phi of temporaries, which takes each incoming temporary's reference over at the end
        //! of its predecessor (see consumable_phis), or of a Phi in owning_phis; null for any other Phi
        llvm::AllocaInst* temp_cleanup = nullptr;
    };
    std::vector<PendingPhi> pending_phis;

    //! Phis of temporaries: QoreValue Phis whose every incoming value is used by the Phi only
    /** When every incoming value owns its reference in a cleanup slot (a temporary, such as the result of a call or of
        new), the Phi gets a cleanup slot of its own, which takes the reference over from the incoming value's slot at
        the end of each predecessor: the Phi is then a temporary as the incoming values are, which a call consumes as
        its argument as it consumes any temporary (f(new T(), c ? new T() : new T(), new T())).  Otherwise the
        incoming slots kept their references until the end of the statement, after the temporaries that the call
        consumed, which the AST interpreter releases last argument first when the call returns, as the callee's
        parameters.

        A loop header's Phi whose incoming values include the Phi itself (a path that keeps its value, such as the
        skip path of a select stage before a fold at the root of a fused pipeline) is one only when it can hold a
        temporary (see owning_phis): the Phi's own value is not a use of it, and stays in its slot on that edge.
    */
    std::unordered_set<uint32_t> consumable_phis;
    //! QoreValue Phis that hold a reference of their own in a cleanup slot, and that no call consumes
    /** A Phi that is not a Phi of temporaries gets a cleanup slot as one does, which takes over the incoming
        temporaries that it is the only user of (single_use_phi_incoming) and takes a reference of its own to its
        other incoming values (qore#5883), when it is:
        - a loop header's Phi among its own incoming values (the accumulator of a fold at the root of a fused pipeline
          with a select stage, which keeps its value for an element that the stage skips) unless all its values are
          constants: any other value can be released in the loop, such as an iterator's element, which the next
          IteratorNext releases, the value of a call or an operator (a string concatenation, a list), whose slot the
          next execution of the instruction replaces, or a value read from a variable, which code in the loop can
          assign.  It keeps its value in its
          slot on the edge back to the header; without the slot, it borrowed the element that the next IteratorNext
          released, or the value that the next element's operator replaced.  A Phi of temporaries among its own incoming values is one too, as its value can reach the header
          again, and no call consumes it
        - a loop header's Phi that is not a Phi of temporaries and that can hold such a value (the accumulator of a fold
          over a fused pipeline, whose value can be the value of a map stage, which the next IteratorNext releases, or
          of an operator, which the next element replaces)
        - a Phi whose only use is an incoming value of a Phi with a slot of its own and that has an incoming temporary
          that it is the only user of: the value of a fold over a fused pipeline on the edge that gives the
          accumulator, which is the first element or the value of the fold's expression.  The reference of its own
          that it takes to the first element is the one that the accumulator's Phi took to it otherwise, and the value
          of the expression, which it takes over, gave the accumulator a reference of its own as well
    */
    std::unordered_set<uint32_t> owning_phis;
    //! The Phis of owning_phis whose only use is an incoming value of a Phi in the block that their block goes on to:
    //! that Phi takes their slot over on every path, so the slot is empty when they get their next value, which then
    //! releases nothing (a fold's value on the edge that gives the accumulator, see the Phi fixup)
    //! (by Phi, with the Phi that uses it)
    std::unordered_map<uint32_t, uint32_t> emptied_phi_slots;
    //! The incoming values of QoreValue Phis that one Phi uses once, and no instruction outside the block that
    //! defines them (see consumable_phis)
    std::unordered_set<uint32_t> single_use_phi_incoming;

    // Pointer to current IR function being lowered (for reading type profiles)
    const QoreIRFunction* current_ir_func = nullptr;

    // Pointer to current LLVM module (set during lowerFunction)
    llvm::Module* current_module = nullptr;

    // Phase 5c: Debug info (DWARF)
    // Controls whether DWARF is emitted (-g / --strip-debug-info).
    // Default true to match existing behavior; qcc flag flips it.
    bool emit_debug_info = true;
    //! true when lowering the code that the JIT's size budget is measured on (see setSizeReferenceMode())
    bool size_reference_mode = false;
    //! true to record SizeReductions::table_added_max (see setCountTableAdded())
    bool count_table_added = false;
    //! the calls that release the locals and iterators with a table of the cleanup frame
    size_t table_calls = 0;
    //! the reductions of the size of the code that the lowering made (see getSizeReductions())
    SizeReductions size_reductions;
    //! true if the size reference mode would keep the inline release of \a count entries at \a edges exit edges
    bool referenceKeepsInlineExit(size_t count, size_t edges) const;
    // Owned DIBuilder for single-function-per-module case
    std::unique_ptr<llvm::DIBuilder> di_builder;
    // Shared DIBuilder/CU for multi-function-per-module case (AOT/batch)
    llvm::DIBuilder* shared_di_builder = nullptr;
    llvm::DICompileUnit* shared_di_cu = nullptr;
    // Active DIBuilder pointer (points to either owned or shared)
    llvm::DIBuilder* active_di_builder = nullptr;
    llvm::DICompileUnit* di_cu = nullptr;
    llvm::DISubprogram* di_sp = nullptr;
    //! the loads of the value layout in the entry block of a function of AOT code (see valueLayoutTable()): the table
    //! and its fields by offset, by value handles, which are null once their loads are deleted
    struct ValueLayoutLoads {
        llvm::WeakVH table;
        std::unordered_map<size_t, llvm::WeakVH> fields;
    };
    //! the loads of the value layout by function: an entry is reused only while its function and block match (see
    //! getEntryLoad()), as a deleted function's address may be taken by another
    std::unordered_map<llvm::Function*, ValueLayoutLoads> value_layout_loads;
    std::unordered_map<const char*, llvm::DIFile*> di_file_cache;

    // Runtime location tracking: per-function cached TLS pointers
    llvm::Value* loc_cache_ptr = nullptr;   //!< Cached ptr-to-ptr for runtime_loc TLS variable
    llvm::Value* stmt_cache_ptr = nullptr;  //!< Cached ptr-to-ptr for runtime_statement TLS variable
    //! The caller's statement, saved only for bodies with a root local whose release can run a destructor.
    llvm::Value* body_entry_loc = nullptr;
    llvm::Value* body_entry_stmt = nullptr;
    void captureBodyEntryLocation();
    void emitBodyCleanupLocation();
    //! Before a run of handlers through the runtime: stores the location of the caller's statement of the function if
    //! the function releases a local there (QoreIRFunction::local_unwind_locations), so that the frame of a handler
    //! that runs as a function of its own takes it as its body's entry location, as the IR interpreter hands it to the
    //! handler's frame (qore#6831)
    void emitHandlerRunLocation();
    llvm::FunctionType* aotBodyFunctionType(bool takes_body_entry_location) const;
    //! Returns the type of the native function of an outlined function-body helper in the mode of the lowering
    /** AOT: aotBodyFunctionType(); JIT, for the helpers of a function split before its compilation (qore#6379):
        <tt>i64 (ptr xsink[, ptr loc, ptr stmt])</tt>, the function type of JIT code with the body's entry location
        when \a takes_body_entry_location
    */
    llvm::FunctionType* outlinedBodyFunctionType(bool takes_body_entry_location) const;

    //! Cached ptr-to-ptr for the thread's call site, the location of the call being made (QoreRcCallSiteHelper)
    llvm::Value* call_site_cache_ptr = nullptr;
    //! the runtime location (QoreIRInstruction::stmt_loc) that the code of the block being lowered stored last
    const QoreProgramLocation* last_runtime_loc = nullptr;

    //! Returns the constant location that AOT code holds in its image for `loc`, one per distinct location of the
    //! module, or nullptr if `loc` has no line
    /** A location held by the image does not depend on the AOT context that the code runs with, which is not the
        code's own in a context-independent fast entry, and lives as long as the image, which is never unloaded.
    */
    llvm::Constant* getAotLocationConstant(const QoreProgramLocation* loc, llvm::Module& module);


    //! Emit a runtime_loc update if the instruction's source line changed
    void emitRuntimeLocationUpdate(const QoreIRInstruction* inst, llvm::Module& module);
    //! Sets the location of a call instruction as the thread's call site, for the frame of the called code
    /** As QoreRcCallSiteHelper: the frame of the called code takes the location, so that it is located at the call
        expression, as for an AST call; emitCallSiteClear() clears it after the call.

        @return the store of the call site, which placeCallSite() moves once the instruction is lowered, or nullptr
        if the call has no location, and so no call site
    */
    llvm::StoreInst* emitCallSiteSet(const QoreIRInstruction* inst, llvm::Module& module);
    //! Clears the thread's call site after a call or when an exception leaves it; see emitCallSiteSet()
    void emitCallSiteClear();
    //! Places the call site of a call instruction that has been lowered at the calls that take it
    /** \a set is the store of the call site that emitCallSiteSet() emitted before the instruction was lowered; the
        blocks created by its lowering follow \a last_before in the function.  The store is moved before each call
        that can take the call site (a runtime helper that makes a frame of the callee), and the call site is cleared
        after that call; a path that calls the callee's native entry with a frame located at the call
        (qore_rt_push_native_call_frame_at(), the AOT frames, a frameless fast entry), or that makes no call, sets no
        call site at all, so a call through a native fast path costs no store for it.  A call that takes no call
        site is one of callTakesNoCallSite(), or a call made inside a native call frame that the lowering pushed
        (between a qore_rt_push_native_*call_frame*() and qore_rt_pop_native_call_frame()), which took the call's
        location: its callee runs with the call site clear; any other call takes it.
    */
    void placeCallSite(llvm::StoreInst* set, llvm::BasicBlock* last_before);
    //! Returns true if a call made while lowering a call instruction takes no call site (see placeCallSite())
    bool callTakesNoCallSite(const llvm::CallBase* call);
    //! the names of the fast entries of the batch callees, which take no call site (see callTakesNoCallSite())
    std::unordered_set<std::string> call_site_free_fast_entries;
    //! the batch callees and their number when call_site_free_fast_entries was made, which is made again when they
    //! change
    const void* call_site_free_fast_entries_of = nullptr;
    size_t call_site_free_fast_entries_count = 0;
    //! the location of the call instruction being lowered, for the JIT's native call frames (emitPushNativeCallFrame())
    const QoreProgramLocation* native_frame_call_loc = nullptr;

    // Initialize types and helpers
    void initTypes();

    // Declare external runtime helper functions in the module
    void declareRuntimeHelpers(llvm::Module& module);

    // Lower a single instruction; returns false on unsupported opcode
    bool lowerInstruction(const QoreIRInstruction* inst, llvm::Function* llvm_func,
            llvm::Module& module, std::string& error, const QoreIRInstruction* next = nullptr,
            const QoreIRInstruction* after_next = nullptr);

    //! Lowers IteratorNextSelectors for the selector-segment loop of \a seg (qore#5711)
    /** Gives the value at the next index of the cursor, read from the list, or branches to the done target when the
        current selector has no index left; the element is held in an output slot as for the iterator
        (qore_rt_selector_iterator_next())
    */
    bool lowerSelectorSegmentNext(const QoreIRIteratorNextInstruction* iter_inst, const SelectorSegmentState& seg,
            llvm::Module& module, llvm::Function* llvm_func, std::string& error);

    //! Reject AOT codegen that would execute serialized expression trees.
    bool checkNoAotExecutableExprFallback(llvm::Function* llvm_func, std::string& error) const;

    //! Record the exact IR instruction that emitted a forbidden AOT expression fallback.
    void annotateAotExecutableExprFallback(llvm::Value* call, const QoreIRInstruction* inst) const;

    // Helpers to get/create LLVM values
    llvm::Value* getVal(uint32_t id, std::string& error);

    // NaN-boxing helpers: encode typed LLVM values into i64 QoreValue representation
    llvm::Value* boxInt(llvm::Value* int_val);
    //! Box a native double; the result owns a QoreBigFloatNode when boxFloatMayAllocate() is true
    //! and the double collides with a value tag (see QoreValue::rawDoubleCollidesWithTag()); without
    //! allow_branch, no block is created (for code inserted before an existing terminator)
    llvm::Value* boxFloat(llvm::Value* float_val, bool allow_branch = true);
    //! Returns false only for a double constant that boxFloat() encodes inline
    bool boxFloatMayAllocate(llvm::Value* float_val) const;
    //! Box a native double as a borrowed temp: a node allocated by boxFloat() is released at function exit
    llvm::Value* boxFloatTemp(llvm::Value* float_val, bool allow_branch = true);
    //! Box a native int as a borrowed temp: a node allocated by boxIntInline() is released at function exit
    llvm::Value* boxIntTemp(llvm::Value* int_val);
    llvm::Value* boxBool(llvm::Value* bool_val);
    //! Box a native bool, double or int (an owned value, like boxInt()); nullptr for any other type
    llvm::Value* boxNative(llvm::Value* val);
    llvm::Value* boxNothing();

    // Unboxing helpers: extract typed values from i64 QoreValue
    llvm::Value* unboxInt(llvm::Value* qv);
    llvm::Value* unboxFloat(llvm::Value* qv);
    llvm::Value* unboxBool(llvm::Value* qv);

    // Phase 4: LLVM IR helper inlining helpers
    // Check if value has a node (inline NaN-boxing check) - returns bool (i1)
    llvm::Value* hasNodeInline(llvm::Value* qv);

    //! Returns an i1 that is true if the value holds a reference to release: a node, an inline enum value (which
    //! holds its declaration) or an opaque reference, as QoreValue::needsRef()
    llvm::Value* needsRefInline(llvm::Value* qv);

    //! Emits the inline test that @a qv is an object that has not been deleted, with the layout of the running
    //! libqore (JIT only; QoreIROpcode::CheckCallTarget, issue #5784)
    llvm::Value* emitValidObjectTest(llvm::Value* qv, const QoreJITObjectLayout& layout, llvm::Function* llvm_func,
        const QoreClass* qc = nullptr, const QoreClass* method_qc = nullptr);

    //! Emits the inline test of the check of a call's target after its arguments (check_after_args) when the test
    //! @a tested of the check before them, made on the same value @a qv, dominates it: an object that passed that test,
    //! whose type, private data and class do not change, is tested only for its deleted status; otherwise the full
    //! test (emitValidObjectTest()) is made for an object of any class, as the check after the arguments tests only
    //! that the object has not been deleted (JIT only, issue #6646)
    llvm::Value* emitValidObjectRetest(llvm::Value* qv, llvm::Value* tested, const QoreJITObjectLayout& layout,
        llvm::Function* llvm_func);

    //! Emits the inline test of the cache of a call site (QoreCallTargetCheckCache::hit()) for code that always runs
    //! with the class context @a class_ctx (QoreIRFunction::static_call_context): true if @a qv is an object that has
    //! not been deleted and the cache knows that a lookup by name finds a method for its class (JIT only, issue #5824)
    /** An entry is made only after a full check found the lookup stable in the Program of the code; the epoch of the
        entry changes when that can stop being so (a Program or a class is released, module lifetime ends), so the
        stability is not tested again
    */
    llvm::Value* emitCallTargetCacheHitInline(const QoreCallTargetCheckCache* cache,
        const qore_class_private* class_ctx, llvm::Value* qv, const QoreJITObjectLayout& layout,
        llvm::Function* llvm_func);

    //! Emits the fast test of QoreIROpcode::CheckCallTarget: true if @a target needs no other check (a method call
    //! resolved at parse time on an object of its class that has not been deleted; issues #5784, #5824)
    llvm::Value* emitCallTargetFastTest(const QoreIRExprInstruction* check, uint64_t call_bits, llvm::Value* target,
        llvm::Module& module, llvm::Function* llvm_func);

    //! Emits the call of the helper of QoreIROpcode::CheckCallTarget that makes the check when the fast test did not
    //! decide it; the check after the arguments of a call (QoreIRExprInstruction::check_after_args) passes the call's
    //! arguments (fused_check_call), with which the helper resolves the variant whose error it raises (issue #5824)
    /** @return false if an operand could not be lowered (@a error is set)
    */
    bool emitCallTargetCheckHelper(const QoreIRExprInstruction* check, uint64_t call_bits, int32_t slot,
        llvm::Value* target, llvm::Module& module, llvm::Function* llvm_func, std::string& error);

    //! Moves the boxed value's reference out of its cleanup slot if still present, otherwise acquires one.
    void takeOrRefCleanupSlot(llvm::Value* boxed, llvm::Value* slot, llvm::Module& module, llvm::Function* llvm_func);

    // Inline qore_rt_ref - reference count a value if it's a node
    // Returns the value unchanged if not a node, or qore_rt_refself result if node
    llvm::Value* emitHelperRef(llvm::Module& module, llvm::Value* val);
    //! returns \a owned, or a copy of its own if it is a weakly shared list or hash (qore#7342): the tag, the node type
    //! and the flags of the container are tested inline, and the copy is made out of line; \a current is the storage
    //! of the local that a store gives \a owned, if any: the container that it holds already gets no new holder (a +=
    //! changed it in place, qore#7421); with \a view, a container that was ever pinned is copied, too (see
    //! emitWeakSharedTest(), qore#9670)
    llvm::Value* emitWeakShareCheck(llvm::Module& module, llvm::Function* func, llvm::Value* owned,
            llvm::Value* xsink, llvm::Value* current = nullptr, bool view = false);
    //! returns true if something holds the list \a id, the source of an indexed loop, until the loop has ended, so that
    //! the loop needs no reference of its own to it (see QoreIROpcode::CopyCallArg, qore#9670)
    bool loopSourceStaysHeld(uint32_t id) const;
    //! gives the value \a result_id the list that an indexed loop over \a source walks: \a source itself, which
    //! something holds until the loop has ended (loopSourceStaysHeld()), or a copy in a cleanup slot of its own if weak
    //! references designate it
    void captureHeldLoopList(llvm::Value* source, uint32_t result_id, llvm::Module& module, llvm::Function* func,
            llvm::Value* xsink);
    //! returns the list whose storage a loop made of one instruction reads inline: \a source itself, which something
    //! holds until the instruction has ended, or a copy if weak references designate it (qore#9670)
    /** @param slot set to the cleanup slot of the copy, which releases it when the statement or the frame ends
    */
    llvm::Value* captureListForRead(llvm::Value* source, llvm::Module& module, llvm::Function* func,
            llvm::Value* xsink, llvm::AllocaInst*& slot);
    //! returns an i1 that is true if \a value is a weakly shared list or hash (the test of emitWeakShareCheck(), without
    //! the reference count), which a store may have copied (qore#7342); with \a view, if it is a list or hash that weak
    //! references designate or that was ever pinned, which a reader that needs a container that does not change copies
    //! (qore_stable_view_needs_copy(), qore#9670)
    llvm::Value* emitWeakSharedTest(llvm::Module& module, llvm::Function* func, llvm::Value* value, bool view = false);
    //! returns an i1 that is false if \a value is a deleted object or a list or hash freed under a weak reference (the
    //! test of qore_rt_value_is_live(), qore#7760), made inline with the layout of the libqore that runs the code
    //! (qore#7850; see emitWithValueLayout())
    llvm::Value* emitValueIsLiveTest(llvm::Module& module, llvm::Function* func, llvm::Value* value);
    //! returns the size of the list \a value as an i64, as qore_rt_list_size() gives it: a value that is a node of type
    //! NT_LIST has its length read inline with the layout of the libqore that runs the code (see
    //! emitWithValueLayout()); any other value, also a weak reference to a list, calls qore_rt_list_size()
    llvm::Value* emitListSizeInline(llvm::Module& module, llvm::Function* func, llvm::Value* value);
    //! returns element \a index (an i64) of the list \a list as a NaN-boxed i64, as \a helper gives it: the element is
    //! read inline with the layout of the libqore that runs the code (see emitWithValueLayout()) only if \a list is a
    //! node of type NT_LIST that no weak reference designates, \a index is in its range and the element is an inline
    //! int, which needs no reference; any other case gives the result of \a helper, which reads the element as the
    //! runtime does
    llvm::Value* emitListIntElementInline(llvm::Module& module, llvm::Function* func, llvm::Value* list,
        llvm::Value* index, const std::function<llvm::Value*()>& helper);
    //! emits a test that reads fields of nodes inline (QoreValueLayout): \a inline_test emits it with the offsets of
    //! valueLayoutField(), \a helper with the runtime helper that makes the same test; returns its result of type
    //! \a type
    /** JIT code takes the layout of the running libqore as constants, or the helper if it is not known.  AOT code
        reads it from \c qore_rt_value_layout, which the libqore that runs it fills, and takes the helper when that
        libqore does not have the table or does not know the layout (qore#7850): the private data of lists, hashes and objects is not covered by the AOT
        runtime identity, so their offsets are never compiled into AOT code.
    */
    llvm::Value* emitWithValueLayout(llvm::Module& module, llvm::Function* func, llvm::Type* type,
            const std::function<llvm::Value*(const QoreValueLayout&)>& inline_test,
            const std::function<llvm::Value*()>& helper);
    //! returns an i32 field of QoreValueLayout at \a field_offset: \a jit_value in JIT code, an invariant load of
    //! \c qore_rt_value_layout in AOT code
    llvm::Value* valueLayoutField(llvm::Module& module, size_t field_offset, uint32_t jit_value);
    //! returns the address of \c qore_rt_value_layout in AOT code (a weak external symbol), or of a private table of an
    //! unknown layout (all 0) with a libqore that does not have it: an invariant load of a private pointer that a
    //! constructor of the code sets when the image is loaded, which gives a dereferenceable table, so that the loads
    //! of its fields are taken out of loops
    llvm::Value* valueLayoutTable(llvm::Module& module);
    //! returns the load of \a handle if it is still in the entry block of \a func, else nullptr (see valueLayoutTable())
    static llvm::LoadInst* getEntryLoad(const llvm::WeakVH& handle, llvm::Function* func);
    //! gives the instruction \a inst of the entry block the debug location of the function's prologue: line 0 in the
    //! scope of its subprogram, if it has one
    static void setEntryDebugLoc(llvm::Instruction* inst);
    //! sets the insertion point of \a eb in the entry block of the function of the builder, where the loads of the
    //! layout are made once (see valueLayoutTable()): before the insertion point of the builder if it emits the entry
    //! block, else after the allocas
    void setEntryInsertPoint(llvm::IRBuilder<>& eb) const;
    //! moves the instruction \a inst of the entry block before the insertion point of the builder if the builder emits
    //! the entry block before it, so that it dominates the code that the builder emits (see valueLayoutTable())
    void placeInEntry(llvm::Instruction* inst) const;
    //! returns the 11-bit type of the node \a node as an i32, read inline with the layout \a l (see valueLayoutField())
    llvm::Value* emitNodeTypeInline(llvm::Module& module, llvm::Value* node, const QoreValueLayout& l);
    //! stores \a value in the local cache of \a key, which a store to the runtime stack gave the local, or reloads the
    //! local from the runtime stack if the store may have copied it (a weakly shared container, qore#7342)
    void retainOrReloadLocalCacheValue(const void* key, llvm::Value* value, llvm::Module& module,
            llvm::Function* llvm_func);

    // Ensure a value is a native int64_t for typed int operations.
    // Handles: native i64 (pass through), NaN-boxed INT48 or big int (runtime conversion).
    llvm::Value* ensureIntType(llvm::Value* val, uint32_t value_id);

    //! Converts a native float to a native int as q_float_to_int64() does: truncated, saturated, NaN gives 0
    /** An out-of-range value gives poison with fptosi; llvm.fptosi.sat gives the rule of q_float_to_int64() in the
        JIT and AOT code and adds no block, so it can be emitted anywhere (also for a PHI's incoming value); for an
        x86-64 target, expandFloatToIntForTarget() turns it into cvttsd2si and a cold branch after the optimization
        passes (issue #6181)
    */
    llvm::Value* createFloatToInt(llvm::Value* val);

    llvm::Value* getCachedStableConversion(
        uint32_t value_id, const NativeConversionCache& cache) const;
    void cacheStableConversion(
        uint32_t value_id, llvm::Value* value, NativeConversionCache& cache);

    // Inline fast-path version of ensureIntType for typed int ops (NOT in PHI fixup context).
    // Uses LLVM branches to check INT48 tag and sign-extend inline, falling back to runtime
    // only for QoreBigIntNode values.  ~2x faster than ensureIntType for common INT48 values.
    llvm::Value* ensureIntTypeInline(llvm::Value* val, uint32_t value_id);
    //! Converts a boxed value to a native int: an integer in the boxed value inline, any other value with the
    //! runtime helper given (qore_rt_to_int() by default)
    llvm::Value* emitBoxedToIntInline(llvm::Value* val, const char* slow_helper = "qore_rt_to_int");
    //! Converts the operand of += on an integer lvalue to a native int: as ensureIntTypeInline(), except that a
    //! char is converted as its one-character string is (qore_rt_plus_equals_operand_to_int()); the result is not
    //! cached as the value's int conversion
    llvm::Value* ensurePlusEqualsIntOperandInline(llvm::Value* val, uint32_t value_id);
    //! Converts the operand of += on a float lvalue to a native double: as ensureFloatType(), except that a boxed
    //! value that can be a char is converted as its one-character string is (qore_rt_plus_equals_operand_to_float());
    //! the result is not cached as the value's float conversion
    llvm::Value* ensurePlusEqualsFloatOperand(llvm::Value* val, uint32_t value_id, llvm::Module& module);
    //! Returns true if the IR value can hold a char at runtime: it is boxed, and its type does not exclude a char
    bool irValueMayBeChar(uint32_t value_id) const;
    //! Returns true if the IR value can be NOTHING at runtime, as far as its facts show
    bool irValueMayBeNothing(uint32_t value_id) const;
    //! Returns true if the IR value can be a list or a hash at runtime: it is boxed, and its type does not exclude both
    bool irValueMayBeContainer(uint32_t value_id) const;
    //! Returns true if the store or += being lowered is the last use of its operand, apart from its release after a +=
    bool isLastOperandUse(uint32_t value_id) const;
    //! Emits the release of the reference of the operand's temporary after += on an lvalue without a value gave it
    /** The result is then the operand itself, with a reference of its own; when the operand is an owned temporary
        whose last use is the operation and that can be a list or a hash, qore_rt_add_assign_release_operand()
        releases its slot's reference for a list or hash that a weak reference designates, so that the result holds
        the only reference and a local that takes it moves it, as the AST interpreter gives the operand's reference to
        the lvalue (qore#7342)
    */
    void emitAddAssignOperandRelease(const QoreIRInstruction* inst, llvm::Value* rhs, llvm::Value* result,
        llvm::Function* llvm_func, llvm::Module& module);
    //! Returns the value that an untyped local holds after the store of \a result, the result of a generic += of it
    /** For a += with the mark QoreIRAddAssignValue (qore#9670), called after emitAddAssignOperandRelease(); only
        a result with a node is given to qore_rt_add_assign_stored_value(), so a number costs a test of its tag.  The
        result of a += made through the reference that the local holds is the value of the referenced lvalue.

        @param inst the operation
        @param lhs the boxed value that the local held
        @param result the boxed result of the operation, owned
        @param llvm_func the function
        @param module the module

        @return the value, owned as \a result is; the exception of a conversion is raised in the function
    */
    llvm::Value* emitAddAssignStoredValue(const QoreIRInstruction* inst, llvm::Value* lhs, llvm::Value* result,
        llvm::Function* llvm_func, llvm::Module& module);
    //! Returns the type path argument of the return type of a method that AOT-compiled code reads a member for
    //! directly (a getter, an assignment or a compound assignment that returns the member), or a null pointer
    //! when the method has no return type
    /** The runtime helper gives no value to a return type that requires one as the method's return statement gives
        it, and converts a destroyed object or a freed container that the member holds as the return statement
        converts it (qore#9601)
    */
    llvm::Value* getAOTGetterReturnTypePathArg(const AbstractQoreFunctionVariant* variant);

    // Preserve timeout's relative-date-to-milliseconds assignment semantics.
    llvm::Value* ensureTimeoutTypeInline(llvm::Value* val, uint32_t value_id);

    // Inline fast-path version of boxInt for StoreLocal (NOT in PHI fixup/boxValue context).
    // Uses LLVM branches for INT48 range check, falling back to runtime for big ints.
    llvm::Value* boxIntInline(llvm::Value* int_val);

    // Ensure a value is a native double for float operations
    // Handles NaN-boxed values (int or float), native i64, and native doubles
    llvm::Value* ensureFloatType(llvm::Value* val, uint32_t value_id, llvm::Module& module);

    // Inline fast-path version for NaN-boxed floats, with runtime conversion for
    // NOTHING and other representations.
    llvm::Value* ensureFloatTypeInline(llvm::Value* val, uint32_t value_id, llvm::Module& module);

    // Get a declared runtime helper function
    llvm::FunctionCallee getHelper(llvm::Module& module, const char* name, llvm::FunctionType* ft);

    // Return either a JIT-safe QoreTypeInfo* constant or an AOT-safe type-path string.
    llvm::Value* getTypeInfoPointerArg(const QoreTypeInfo* ti);
    llvm::Value* getTypePathArg(const QoreTypeInfo* ti);
    const QoreTypeInfo* specializeType(const QoreTypeInfo* ti) const;

    // Collect all unique LocalVar* pointers from the IR function
    void collectLocals(const QoreIRFunction& func);

    //! Records in QoreIRFunction::aot_native_local_flags the locals that the AOT-compiled standard entry of the
    //! function keeps in native storage, once the IR-only sets of the lowering are final (issue #5890)
    void recordAOTNativeLocals(const QoreIRFunction& func);

    // Emit qore_rt_instantiate_local calls for all function locals at current insert point
    void emitLocalInstantiation(llvm::Module& module);

    //! Emits the instantiation of a closure-use local that an assignment writes, in the current frame
    /** Idempotent at runtime: the helper does nothing when the variable already exists in the current frame.  An
        assignment can be the first write of a block-scoped closure-use local (such as a foreach variable), which is
        created lazily; without it, the variable would be resolved by name in a caller's frame.
    */
    void emitAssignedClosureLocalInstantiation(const LocalVar* root_local, llvm::Module& module);

    // Pre-create LLVM allocas for all function locals so reloadAllLocalsFromRuntime can find them
    void preCreateLocalAllocas(llvm::Module& module, llvm::Function* llvm_func);

    // Emit qore_rt_uninstantiate_local calls for all function locals at current insert point
    void emitLocalUninstantiation(llvm::Module& module);
    void emitLocalUninstantiationIntern(llvm::Module& module);

    //! The boxed slots emitPreinstantiatedCleanup() releases, in emission order.
    /** Pre-instantiated entry cleanup slots, then fast-entry parameter slots, then
        the IR-only locals that own their value directly.
    */
    std::vector<llvm::AllocaInst*> getBoxedExitCleanupSlots() const;

    //! An entry of the release of a function's locals at its exit: the native cache of a local, or a local on the
    //! runtime stack whose value is released (see getExitReleaseSequence())
    struct ExitReleaseEntry {
        llvm::AllocaInst* alloca = nullptr;
        LocalVar* var = nullptr;
        //! the AOT slot of \a var in AOT code, whose LocalVar is known only at runtime (-1: none)
        int32_t aot_slot = -1;
        //! true if \a var is a closure-bound variable that the frame instantiated, which is popped from the closure
        //! stack; false for one the caller instantiated, which only loses its value, and for a runtime-stack local
        bool pop_closure = false;
        //! true if \a alloca holds the iterator of a foreach statement (released with qore_rt_iterator_cleanup())
        bool iterator = false;
        //! Lexical local whose released value or cache this entry owns.
        const LocalVar* local = nullptr;
    };

    //! The locals released at the exit of the function, in declaration order (they are released last first)
    /** The boxed slots of getBoxedExitCleanupSlots(), and, unless \a runtime_locals is false, the closure-bound body
        locals and (except in AOT code) the body locals on the runtime stack that the frame instantiated, between the
        IR-only locals declared before and after them, so that a function left by an exception releases all of its
        locals last declared first, as the AST interpreter does, whichever storage they have; with \a cache_allocas, a
        runtime local is followed by the allocas of its native cache that hold references (released before the
        variable's value)
    */
    std::vector<ExitReleaseEntry> getExitReleaseSequence(bool runtime_locals, bool cache_allocas) const;

    //! Creates the alloca of the reference that a local's native cache replaced at its last reload, if it has none
    //! yet (see retainLocalCacheValueIntern()), so that a release emitted before it is created releases it too
    void ensureLocalReloadDeferred(const void* key, llvm::Function* llvm_func);

    //! Route boxed exit cleanup through qore_rt_cleanup_run_frame() when the
    //! inline per-slot triples would need (slots x exit_edges) PHIs.
    /** @param llvm_func the function being finalized
        @param exit_edges the number of edges reaching the shared cleanup block that choose the form: in the size
        reference mode, those of the lowered code (headEdges(), qore#8143)
        @param phi_edges the number of edges reaching the shared cleanup block, whose PHI operands the inline form
        adds to the JIT's size budget (addExitPhiInputs()); at least \a exit_edges

        @return true if the table was prepared; emitPreinstantiatedCleanup() then
        emits a single runtime call in place of the per-slot triples
    */
    bool prepareBoxedExitCleanupArray(llvm::Function* llvm_func, size_t exit_edges, size_t phi_edges);

    //! Route iterator cleanup through qore_rt_iterator_cleanup_frame() when the
    //! inline per-iterator sequence would need (iterators x exits) PHIs.
    /** @param llvm_func the function being finalized
        @param exits the number of return/resume sites that repeat the sequence and edges into the error return
        that choose the form: in the size reference mode, those of the lowered code (headEdges(), qore#8143)
        @param phi_exits the number of those sites and edges, whose PHI operands the inline form adds to the JIT's
        size budget (addExitPhiInputs()); at least \a exits

        @return true if the table was prepared; emitIteratorCleanup() then emits a
        single runtime call in place of the per-iterator sequence
    */
    bool prepareIteratorCleanupArray(llvm::Function* llvm_func, size_t exits, size_t phi_exits);

    //! PHI-operand budget above which local cleanup switches to the array form.
    /** Overridable with QORE_JIT_CLEANUP_PHI_BUDGET; 0 disables the array form.
    */
    static size_t getCleanupPhiBudget();

    //! The PHI-operand budget of the exits above which the locals and iterators are released with the tables of the
    //! cleanup frame (prepareBoxedExitCleanupArray(), prepareIteratorCleanupArray())
    /** getCleanupPhiBudget() in AOT code, where QORE_JIT_CLEANUP_PHI_BUDGET is set and in the size reference mode
        (setSizeReferenceMode()); otherwise 192 in the JIT, whose compile time the PHIs dominate long before the 4096
        of getCleanupPhiBudget() (qore#8186)
    */
    size_t getExitPhiBudget() const;

    //! Tracked-local count at which the temp-boundary reload-chain flush switches
    //! from inline branches to runtime helper calls.
    /** The inline form costs two basic blocks per tracked local at every temp
        boundary.  Overridable with QORE_JIT_RELOAD_CHAIN_CALL_THRESHOLD; 0 keeps
        the inline form for every function.
    */
    static size_t getReloadChainCallThreshold();

    //! The product of the tracked locals and the IR instructions of a function at which the temp-boundary flush uses
    //! the runtime helpers with fewer tracked locals than getReloadChainCallThreshold() (qore#7187)
    /** The inline form's code is in the product of the tracked locals and the boundaries.  Overridable with
        QORE_JIT_RELOAD_CHAIN_COST_BUDGET; 0 disables the rule.  Not applied when QORE_JIT_RELOAD_CHAIN_CALL_THRESHOLD
        is 0 (the inline form for every function).
    */
    static size_t getReloadChainCostBudget();

    //! returns true if the IR block being lowered is in a cycle of its function (a loop), or if that is not known
    /** Computed for each block once per function, with the reachability of the function's blocks (qore#7187)
    */
    bool isLoweringBlockInCycle();

    //! the reachability of the blocks of the function being lowered, built on the first use of isLoweringBlockInCycle()
    /** A shared pointer, whose deleter is made where the type is complete (QoreIRToLLVM.cpp)
    */
    std::shared_ptr<QoreIRBlockReachability> block_reachability;
    //! whether each block of the function being lowered is in a cycle (isLoweringBlockInCycle())
    std::unordered_map<const QoreIRBasicBlock*, bool> block_in_cycle;

    //! Lazily-built per-function assigned-value analysis for the function currently being lowered (qore#10101)
    /** A shared pointer, whose deleter is made where the type is complete (QoreIRToLLVM.cpp).
        Built into a local and cached only on complete success so a cancellation or failure never caches a partial
        result.
    */
    std::shared_ptr<QoreIRAssignedValueAnalysis> assigned_value_analysis;
    const QoreIRFunction* assigned_value_analysis_func = nullptr;
    bool assigned_value_analysis_attempted = false;

    //! Returns the cached assigned-value analysis for \a func, building it on first use (nullptr if unavailable)
    const QoreIRAssignedValueAnalysis* getAssignedValueAnalysis(const QoreIRFunction& func);

    //! Convenience wrapper querying the cached assigned-value analysis for \a func
    bool areValuesProvenAssignedAt(const QoreIRFunction& func, const QoreIRInstruction* point,
        const std::vector<QoreIRValue>& values);

    // Emit qore_rt_exec_on_block_exit call to execute registered on_block_exit handlers
    void emitOnBlockExitExec(llvm::Module& module);

    //! Branches to a new block that runs only when handlers were registered after \a saved_count, and continues there
    /** @return the block where the code continues after the handlers; endPendingHandlerRun() branches to it */
    llvm::BasicBlock* beginPendingHandlerRun(llvm::Module& module, llvm::Value* saved_count);
    void accountForOmittedHandlerCheck();

    //! Ends the block started by beginPendingHandlerRun() and continues in \a done_bb
    void endPendingHandlerRun(llvm::BasicBlock* done_bb);

    // Emit qore_rt_catch_unwind(catch_depth_saved, xsink) at the current insert
    // point only when specialized tracking proves a runtime catch scope remains
    // active; no-op for functions without catch blocks.
    void emitCatchUnwind(llvm::Module& module);

    //! Keeps the slots of the frame that only catch blocks and exception paths use in memory
    /** The catch depth of the frame (catch_depth_saved) and the caches of the catch variables are set in catch blocks
        and read there and on the exception exits of the frame, which release the catch variables: promoted to SSA
        values, each would be a web of PHI nodes across the whole function, merging at the shared exception exit with
        one incoming value for each exception edge of the function, whose coalescing in register allocation takes time
        in the product of the number of catch blocks and the size of the function (qore#6392).  Their loads and stores
        are made volatile, which keeps them out of SSA; they run only on those paths.
    */
    DLLLOCAL void keepCatchFrameSlotsInMemory(const QoreIRFunction& func);

    //! True once keepCatchFrameSlotsInMemory() has marked the slots of the function being lowered
    /** It must run before finalizeCleanupFrame(), which replaces the allocas of the slots of the cleanup frame and
        erases them: the allocas that it marks (the caches of the catch variables, local_allocas) would be dangling
        afterwards.  finalizeCleanupFrame() refuses the function if it has not run, so that a change of their order
        fails every compile instead of reading freed memory now and then (qore#6392).
    */
    bool catch_frame_slots_kept = false;

    // Update specialized runtime catch-scope state around CatchException,
    // CatchCleanup, and Rethrow lowering.
    void emitCatchScopeEnter(llvm::Module& module);

    //! Leaves the catch scopes above depth, inline only in the size reference mode
    void emitCatchUnwindTo(llvm::Module& module, llvm::Value* depth);
    //! Closes the catch blocks of the frame that are still open on an exception exit of the frame (#5968)
    void emitExceptionExitCatchUnwind(llvm::Module& module);
    void emitCatchScopeExit(unsigned count);

    // Publish current LLVM local allocas to the runtime local stack before
    // deferred handlers execute through AST/IR and read parent locals.
    void syncLocalsToRuntimeForHandlers(llvm::Module& module);

    //! true if the code that runs pending handlers uses the table-driven helpers (qore#6110)
    /** The code of each place that runs the pending handlers (see emitOnBlockExitExec()) published every local of the
        function to the runtime and reloaded it afterwards, inline, so a function with many handlers and many locals
        had code in the product of the two.  The places of a function over a size (shouldUseObeTables()) call helpers
        with a table of the locals that they cover instead: the records of the locals are a constant array
        (obe_entries) that gives their storage by its slots in the cleanup frame, and each table is a constant array of
        record indexes.
    */
    bool obe_table_mode = false;
    //! the global of the records (QoreObeLocal) of the locals that the tables cover, which finalizeObeEntries()
    //! replaces with the constant array of the records
    llvm::GlobalVariable* obe_entries = nullptr;
    //! the local of each record of obe_entries
    std::vector<const void*> obe_entry_keys;
    //! the index of the record of each local
    std::unordered_map<const void*, uint32_t> obe_entry_index;
    //! the constant tables that were made, by their content
    std::map<std::vector<uint32_t>, llvm::GlobalVariable*> obe_tables;

    //! Returns true if the places that run the pending handlers of \a func use the table-driven helpers
    /** True if the estimated size of the inline code is over QORE_JIT_OBE_TABLE_BUDGET (default 8192; 0 for every
        function that has handlers or calls of outlined helpers): handlers x 2 x 18 x (locals + 1) instructions, plus
        18 for each shared local that a call of an outlined helper releases and reloads (the call sites of a
        coordinator, qore#7994), which then use the tables too (see finalizeHandlerSites())
    */
    bool shouldUseObeTables(const QoreIRFunction& func) const;
    //! Returns the index of the record of the local in obe_entries, adding it if it has none
    uint32_t getObeEntryIndex(const void* key);
    //! Returns the constant table with the entries, which is shared by the places that have the same
    llvm::Value* getObeTable(llvm::Module& module, const std::vector<uint32_t>& entries);
    //! Creates the reload storage of the local (tracker, deferred slot and valid epoch) as the inline code does
    void ensureLocalReloadStorage(const void* key, llvm::Function* llvm_func);
    //! Publishes the locals to the runtime with qore_rt_obe_publish(); returns false, emitting nothing, if a local
    //! has a native cache (the inline code publishes it)
    bool publishLocalsViaTable(llvm::Module& module);
    //! Reloads the locals from the runtime after handlers ran with qore_rt_obe_reload()
    void reloadLocalsViaTable(llvm::Module& module, llvm::Function* llvm_func, bool honor_reload_exempt);
    //! Releases the reload storage of the locals with qore_rt_obe_release(); as releaseLocalReloadStorage()
    std::vector<const void*> releaseLocalReloadStorageViaTable(llvm::Module& module,
        const std::unordered_set<const void*>* only = nullptr);
    //! Returns the locals whose reload storage releaseLocalReloadStorage() releases, in the order of its release
    /** @param only if not null, only these locals (the shared locals of an outlined helper) instead of those that
        the handlers reference (see releasesReloadStorageForHandlers())
    */
    std::vector<const void*> getReleasedReloadLocals(const std::unordered_set<const void*>* only = nullptr);
    //! Makes the constant array of the records of obe_entries, once the function is lowered (finalizeCleanupFrame())
    /** @return false if it was cancelled (qore_finalize_cancelled()), leaving records unmade: the function must
        then be refused (qore#6305)
    */
    bool finalizeObeEntries(llvm::Function* llvm_func);
    //! Calls the helper \a name with the records and the table
    llvm::CallInst* emitObeCall(llvm::Module& module, const char* name, const std::vector<uint32_t>& entries,
        bool with_epoch);

    //! Publishes the locals to the runtime local stack before handlers run out of line (see the definition)
    void publishLocalsForHandlers(llvm::Module& module);

    //! Puts the IR-only locals that the handlers reference on the runtime local stack before they run out of line
    /** The runtime stack takes the reference of the native storage, so that a handler that assigns or removes the
        local releases the value right away; retireHandlerIRLocals() takes them back after the handlers (#5951)
    */
    void materializeHandlerIRLocals(llvm::Module& module);

    //! Moves the values of the locals that materializeHandlerIRLocals() published back to their native storage, and
    //! removes them from the runtime local stack, last published first (#5951)
    void retireHandlerIRLocals(llvm::Module& module);

    //! Records the call that runs handlers out of line, around which finalizeHandlerSites() releases and reloads the
    //! reload storage of the locals that the handlers can assign
    /** @param reload true if the locals whose storage is released are reloaded right after the call; false if the
        caller reloads every local itself
    */
    void recordHandlerSite(llvm::CallInst* call, bool reload);

    //! Records the call of an outlined function-body helper, around which finalizeHandlerSites() releases and
    //! reloads the reload storage of the locals that the helper shares with this function (qore#6300)
    /** The helper assigns the shared locals on the runtime local stack: a reference that this function's reload
        storage held to a local's value across the call would keep the value that the helper replaces alive until
        this function next reloaded the local, so its destructor would run late.

        @param call the call of the helper
        @param shared_locals the locals of the function that the helper references
        @param reload_after the instruction after which the released locals are reloaded: the last one of the
        invalidation of the caches after the call, so that the reloads leave the caches fresh
    */
    void recordHelperSite(llvm::CallInst* call, const std::vector<const LocalVar*>& shared_locals,
        llvm::Instruction* reload_after);

    //! Emits the release before and the reload after each call recorded by recordHandlerSite() or
    //! recordHelperSite(), once the function is lowered and its reload storage is known
    void finalizeHandlerSites(llvm::Module& module, llvm::Function* llvm_func);

    //! Releases the reload trackers and deferred slots of the locals that handlers can assign, last declared first,
    //! at the builder's insertion point, and returns the locals released, last declared first
    /** @param only if not null, only these locals (see getReleasedReloadLocals())
    */
    std::vector<const void*> releaseLocalReloadStorage(llvm::Module& module,
        const std::unordered_set<const void*>* only = nullptr);

    //! a call that runs handlers out of line (see recordHandlerSite()) or an outlined helper (see recordHelperSite())
    struct HandlerSite {
        llvm::CallInst* call;
        bool reload;
        //! for the call of an outlined helper: the locals that it shares with this function, whose storage is
        //! released (instead of that of the locals that the handlers reference)
        std::unique_ptr<std::unordered_set<const void*>> shared_locals;
        //! for the call of an outlined helper: the instruction after which the released locals are reloaded
        llvm::Instruction* reload_after;
    };
    std::vector<HandlerSite> handler_sites;
    //! the locals that materializeHandlerIRLocals() published for the handler run being emitted, in declaration order
    std::vector<const void*> materialized_handler_locals;

    //! true if the reload storage of the local is released for handlers run out of line (see handler_locals)
    bool releasesReloadStorageForHandlers(const void* key) const;

    //! true if the local must be published to the runtime stack before on_block_exit handlers run (qore#7936)
    bool needsPublishForHandlers(const void* key) const;

    //! the locals that the function's handlers reference (QoreIRFunction::collectHandlerLocals()), whose reload
    //! storage is released for handlers run out of line; when handler_locals_known is false, every local's
    std::unordered_set<const void*> handler_locals;
    bool handler_locals_known = false;
    //! The locals that the handlers of the function can write (qore_ir_collect_handler_written_locals()): a local
    //! that the handlers only read keeps its reload storage across a handler run (qore#6314)
    std::unordered_set<const void*> handler_written_locals;
    //! true if handler_written_locals is complete
    bool handler_written_locals_known = false;

    //! Returns the keys of a map of locals in reverse declaration order (their IR slot ids, highest first)
    template <typename Map>
    std::vector<const void*> getLocalsInReverseDeclarationOrder(const Map& map) const;

    // Emit qore_rt_decref calls for pre-instantiated local entry loads
    //! @param exception_exit true for an exit by an exception, which releases the body locals on the runtime stack
    //! with the IR-only locals, in declaration order (see getExitReleaseSequence())
    void emitPreinstantiatedCleanup(llvm::Module& module, bool exception_exit = false);

    // Conditionally re-instantiate pre-instantiated closure-use block-scoped locals
    // that were popped mid-execution (e.g. loop-body closure captures).  Called at
    // every function exit point so evalTiered's cleanup can pop exactly one CVV per var.
    void emitPreInstClosureReInstantiation(llvm::Module& module);

    // Emit qore_rt_decref calls for tracked runtime call results
    void emitInvokeCleanup(llvm::Module& module);

    // Releases the temporaries of the statements still running when the function exits - the tracked call
    // results that are not persistent cleanups (local reload trackers) and the pending SSA cleanups - and the
    // iterators of the foreach statements left, before the on_block_exit handlers of the function's blocks run, as
    // the AST interpreter releases them when the statements unwind; the persistent cleanups follow in
    // emitInvokeCleanup()
    //! @param exception_exit true for an exit by an exception, whose release of the locals releases the iterators
    //! that have a place among them (positioned_iterator_allocas), and which releases the other iterators (those of
    //! functional operators) first, before the temporaries, as the AST interpreter unwinds the operators
    void emitExitStatementCleanup(llvm::Module& module, bool pending_ssa, bool exception_exit = false);

    // Returns the block that an exception raised by \a inst branches to on its way to the in-frame handler
    // \a handler: a block that first releases the temporaries of the temp scopes that the exception leaves - the
    // tracked call results registered since the mark of the first temp scope opened after the handler's
    // (QoreIRBasicBlock::getHandlerTempScopeId()), or of the instruction's own scope - as the AST interpreter releases
    // them when the expressions and statements unwind and the IR interpreter drains them before the handler runs; or
    // \a handler itself if there are none.  Pending SSA cleanups are promoted to cleanup allocas first.
    llvm::BasicBlock* getExceptionEdgeTarget(llvm::Module& module, llvm::Function* llvm_func,
            const QoreIRInstruction* inst, llvm::BasicBlock* handler);

    // Returns the mark of the temp scope of \a inst if an exception that \a inst raises outside a try block can
    // release the statement's temporaries in their own order on its way to the error return; nullptr if the
    // instruction has no temp scope, its statement has pending SSA cleanups or too many temporaries
    const TempCleanupMark* getOrderedErrorReturnMark(const QoreIRInstruction* inst) const;

    // Returns the marks of the temp scopes open at \a inst, innermost last: temp_cleanup_marks if the mark of the
    // instruction's temp scope is open, or those open when it was closed (closed_temp_cleanup_marks) if its block is
    // lowered after the end of its scope; temp_cleanup_marks if neither has it
    const std::vector<TempCleanupMark>& getTempScopeMarks(const QoreIRInstruction* inst) const;

    // Completes the edges of the exception checks outside a try block (ordered_error_return_sites) once every cleanup
    // alloca of the function is known: an edge that releases the iterators of the statement's functional operators
    // and then its temporaries in the order in which the AST interpreter unwinds them, on the way to the error
    // return, where the error return's own release gives another order.  The temporaries are those registered before
    // the check and, if the check is in a loop, those registered after it in the statement that the loop stores and
    // does not release before it comes back to the check: a value of the previous element that such a temporary
    // still holds was released before the others (qore#5884)
    void finalizeOrderedErrorReturnEdges(llvm::Module& module, llvm::Function* llvm_func);

    // Emits the release of the iterators of functional operators (those without a place among the locals) of
    // iterator_cleanup_allocas from \a start to \a end, last created first: an exception that leaves the function
    // releases them before the statement's temporaries, as the AST interpreter unwinds the operators
    void emitOperatorIteratorRelease(llvm::Module& module, size_t start, size_t end);

    // Emits, at the insertion point, the release of \a temps (from orderExceptionTemps()), in their order: a
    // throw or a synthetic rethrow that leaves the function releases them so before the statement's exit cleanup,
    // as an exception check does on its edge
    void emitOrderedErrorReturnTemps(llvm::Module& module, const std::vector<llvm::Value*>& temps);

    // Gives the cleanup allocas of a statement's temporaries, registered since \a start, in the order of their release
    // when an exception leaves the statement (see qore_ir_order_exception_release()); returns true if it differs from
    // the reverse of the registration order.  \a observable_only leaves out the values whose release cannot run a
    // destructor
    bool orderExceptionTemps(size_t start, bool observable_only, std::vector<llvm::Value*>& temps,
            size_t* receivers = nullptr);
    //! Emits, at the insertion point, the release of \a temps from \a begin to \a end in their order
    /** The temporaries that isTableReleasedTemp() gives are released with one call with a table of their entries for
        each run of them in the sequence (emitTempReleaseTable()), as each release inline would make the code of a
        large statement large (qore#5962), and the others inline: a temporary more adds an inline release or an entry
        of a table, so the code of a function grows with its temporaries without a step where the form changes, and a
        temporary is released either inline or by tables in every sequence of the function (qore#8350).

        Without \a budget, the inline releases do not count against getTempCodeBudget() and cannot make the sequences
        release every temporary with tables (checkTempReleaseInlineBudget()): the sequences of the edges of the checks
        that only the size reference mode makes, which the lowered code does not have (qore#8143)
    */
    void emitTempReleaseSequence(llvm::Module& module, const std::vector<llvm::Value*>& temps, size_t begin,
            size_t end, bool budget = true);
    //! Emits, at the insertion point, one call of qore_rt_cleanup_release_frame_slots() that releases \a temps from
    //! \a begin to \a end in their order, with a table of their entries of its own (exit_cleanup_subtables), which
    //! makes only their slots slots of the cleanup frame; each of them must have an entry in invoke_cleanup_table
    void emitTempReleaseTable(llvm::Module& module, const std::vector<llvm::Value*>& temps, size_t begin, size_t end);
    //! Returns true if the release sequences release the temporary of the slot \a alloca_ptr with a table: one
    //! registered from temp_release_inline_temps on (its entry in invoke_cleanup_table, which is in registration
    //! order), when the table is active and has the entries of every temporary registered
    bool isTableReleasedTemp(llvm::Value* alloca_ptr) const;
    //! Returns true if the temporary of the slot \a alloca_ptr has an entry in invoke_cleanup_table and the table has
    //! the entries of every temporary registered: the release sequences can release it with a table
    //! (isTableReleasedTemp() with a split of 0)
    bool hasTempReleaseTableEntry(llvm::Value* alloca_ptr) const;
    //! Releases every temporary with a table from here on if \a more inline releases of the release sequences that
    //! tables could make instead (hasTempReleaseTableEntry()) would take those of the function
    //! (temp_release_budget_releases, which the callers count as they make them) over getTempCodeBudget()
    //! (qore#8411)
    /** The inline releases of the first temporaries are repeated in each sequence that releases them, so their code
        grows with the sequences, the exception edges of a statement with many temporaries in particular, and a large
        function went over the compile budget of the JIT (QoreJIT::getMaxJITLLVMInstructions()) that the table form
        of its sequences was within.  temp_release_inline_temps is then 0: the sequences release the temporaries that
        have an entry in invoke_cleanup_table with tables, as long sequences did before qore#8350, and the exits release
        none of them inline (inlineExitCleanupCalls()), as they follow the split.  A temporary released inline by an
        earlier sequence is a slot of the cleanup frame then, which its inline releases read as well.  The releases of
        the temporaries that have no entry (none of a function without a cleanup frame, nor any once the table has
        overflowed) stay inline whatever the split, so they do not count: a function with only such releases keeps
        its split, and its exits their inline releases.  The overflow (registerInvokeCleanupAlloca(): a slot that
        cannot be a slot of the frame, or more slots than the rough estimate of estimateInvokeCleanupArrayCapacity())
        is a defensive path that no test exercises.

        In the size reference mode, the releases of the edges of the checks that only that mode makes do not count
        and do not check the budget (emitTempReleaseSequence() without its budget, finalizeOrderedErrorReturnEdges()),
        so that the split is that of the lowered code: counting them, that mode alone released every temporary with
        tables, and its code was smaller than the lowered code's (qore#8143)
    */
    void checkTempReleaseInlineBudget(size_t more);
    //! The default of getTempCodeBudget()
    static constexpr size_t DefaultTempCodeBudget = 256;
    //! Returns the most code of a function that grows with its temporaries (QORE_JIT_TEMP_CODE_BUDGET;
    //! DefaultTempCodeBudget by default; 0 for no limit; qore#8411); it bounds two things, each to this number:
    //! the inline releases of the release sequences that tables could make instead (checkTempReleaseInlineBudget()),
    //! and the stores of the flag that gates the exit calls (gateExitCleanupCalls())
    /** Both grow with the statements that hold temporaries, and both have a form whose size does not: the tables,
        and the exit calls without the flag.  The same in every mode, so it changes the code of qcc too.  The functions of the perf rows have at most 203 inline releases in their sequences
        (the top-level code of bench-hasheq.q; at most 23 in a function) and fewer temporaries, so their code does not
        depend on it; a function over it has the code of the table form, whose size grows with its temporaries by
        about one call per sequence.  A function without a cleanup frame (invoke_cleanup_table) has no tables, and
        releases its temporaries inline whatever the budget
    */
    static size_t getTempCodeBudget();
    //! The default of getTempReleaseInlineTemps()
    static constexpr size_t DefaultTempReleaseInlineTemps = 32;
    //! Returns the number of the temporaries of a function, the first registered, that its release sequences (of the
    //! statements and the exception edges) release inline; they release the others with tables
    //! (QORE_JIT_TEMP_RELEASE_INLINE_TEMPS; DefaultTempReleaseInlineTemps by default), unless the function's
    //! sequences reach getTempCodeBudget() (temp_release_inline_temps)
    /** The same in every mode (JIT, the size reference mode and AOT), so that the code does not depend on the mode.
        A table makes the slots of its temporaries slots of the cleanup frame, which costs the hot path of the function
        a load and a store for each, so the number covers the temporaries of the hot functions of the perf rows; the
        exits release no temporary inline that the sequences release with a table (inlineExitCleanupCalls()), so that
        the slots of a function in the frame are those of the temporaries from one split on (qore#8350)
    */
    static size_t getTempReleaseInlineTemps();
    //! Emits a block that releases \a temps from \a begin to \a end in their order and continues with \a next
    llvm::BasicBlock* emitExceptionTempRelease(llvm::Module& module, llvm::Function* llvm_func,
            const std::vector<llvm::Value*>& temps, size_t begin, size_t end, llvm::BasicBlock* next);
    //! Returns the block of \a chain that releases \a temps from \a begin to \a end and continues with \a tail,
    //! continuing the chain (see ExceptionEdges)
    llvm::BasicBlock* getExceptionEdgeChainBlock(llvm::Module& module, llvm::Function* llvm_func,
            ExceptionEdgeChain& chain, const std::vector<llvm::Value*>& temps, size_t begin, size_t end,
            llvm::BasicBlock* tail);
    //! the same for the cleanup allocas of \a indices (positions in invoke_result_allocas, in increasing order)
    bool orderExceptionTemps(const std::vector<size_t>& indices, bool observable_only,
            std::vector<llvm::Value*>& temps, size_t* receivers = nullptr);

    // Emit statement/condition-boundary temp cleanup for values tracked since
    // the latest PushTempMark.
    //! Releases the temps registered since the mark of \a scope_id; \a statement_end also releases the local
    //! reload state that is kept until the end of a statement (false for DiscardTempsKeep, which closes the scope
    //! of an operand in the middle of a statement)
    void emitDiscardTemps(llvm::Module& module, uint32_t scope_id = 0, bool statement_end = true);

    // Register an alloca-backed cleanup slot and, for large functions, add it to
    // the cleanup frame tables used by qore_rt_cleanup_run_frame().
    void registerInvokeCleanupAlloca(llvm::Value* alloca_ptr);
    void registerPersistentCleanupAlloca(llvm::Value* alloca_ptr);

    // Conservative upper bound for the invoke cleanup table.  Overflow falls
    // back to the expanded cleanup path, so the estimate only affects whether
    // the compact helper path is available.
    unsigned estimateInvokeCleanupArrayCapacity(const QoreIRFunction& func) const;

    //! @return true if @p variant is the exact variant this function is being lowered from
    /** Every AOT self-recursion path below re-enters the caller's own compiled body, so the
        callee must be this exact variant.  Function identity is not enough: all overloads
        of a function share one QoreFunction and one FunctionEntry, and a sibling overload
        dispatched through those paths runs this body with the sibling's arguments.
        QoreIRBuilder::createCallDirect() applies the same test when it sets
        `is_self_recursive`; re-applying it at emission also covers the FunctionEntry-keyed
        Invoke path, which derives self-recursion on its own, and neutralizes a stale flag
        restored from an AOT binary written before that test compared variants.

        False in code whose parse options change inside it: such a call would run the start of the body with the
        options of the statement that makes the call; the runtime makes it, and sets them. */
    bool isSelfRecursiveVariant(const AbstractQoreFunctionVariant* variant) const;

    //! Emits the release of the active iterators (qore_rt_iterator_cleanup())
    //! @param skip_positioned true to leave the iterators that the release of the locals releases at their places
    //! (see positionIterators()); the table form then releases those of iterator_cleanup_unpositioned_table
    void emitIteratorCleanup(llvm::Module& module, bool skip_positioned = false);

    //! Registers the cleanup alloca of the iterator that \a inst creates in positioned_iterator_allocas if the IR
    //! gives it a place among the local slots
    void registerPositionedIterator(const QoreIRInstruction* inst, llvm::Value* iter_alloca);

    //! Returns true if an exception exit releases the iterators of positioned_iterator_allocas at their places among
    //! the locals, in the inline form and in the array forms of the exit release and of the iterator release alike
    bool positionIterators() const {
        return !positioned_iterator_allocas.empty();
    }

    // Emit llvm.lifetime.start after each entry-block alloca and
    // llvm.lifetime.end before each ret/resume terminator.  Helps SROA/mem2reg
    // understand alloca lifetimes and promote more storage to SSA, which
    // collapses the flag-alloca forest that makes -O3 compile times pathological
    // on large functions.  Called once per function, after all lowering and
    // finalization is complete but before IR verification.
    /** @param llvm_func the function
        @return an upper bound on the markers that the function has because of its cleanup tables (see
            SizeReductions::table_added_max)
    */
    size_t emitLifetimeAnnotations(llvm::Function* llvm_func);

    //! Removes the loads and stores of the scalar slots of a lowered function that cannot change what the function
    //! does (qore#8317)
    /** The slots are the allocas of the entry block whose only users are simple loads and stores of their own type
        (and lifetime markers).  The lowering stores in them at places that the flow of their values does not need:
        every slot is cleared in the entry block, a local's cleanup slots are released again at each exit of its scope
        after the statements that put values in them have released them, a fresh slot's old value is read before the
        first value is stored in it, and a native local is reset at the exit of the function.  Each such store is a
        definition of the slot, and the promotion of the slots to SSA values (SROA, mem2reg) computes the iterated
        dominance frontier of each slot by walking the dominator subtree of each block that defines it: in long
        straight-line code, the rest of the function, so that the compile time grew with locals x blocks.

        For each slot, with walks over the blocks (the walks of all slots visit at most SlotWalkPerBlock blocks for
        each block of the function and SlotWalkBudget more; a slot whose walk exceeds that is left as it is):
        - a load that no store of a value other than the zero of its type reaches (from such a store, every path to
          it passes another store) reads zero when a store of zero dominates every other use of the slot: it is
          replaced with zero, and the calls of qore_rt_decref() and qore_rt_decref_nothrow() given its value, which
          release nothing, are removed;
        - a store from which no load can be reached before another store of the slot is removed.

        Not in AOT code nor in the size reference mode (setSizeReferenceMode()); the instructions removed are recorded
        exactly in SizeReductions::slot_saved.  QORE_JIT_DISABLE_SLOT_SIMPLIFY disables it.  QORE_IR_OPT_STATS prints
        what it did for each function (slot-simplify).
        @return the number of instructions removed
    */
    size_t simplifyLocalSlots(llvm::Function* llvm_func);
    //! The blocks that the walks of simplifyLocalSlots() may visit for each block of the function
    static constexpr size_t SlotWalkPerBlock = 32;
    //! The blocks that the walks of simplifyLocalSlots() may visit in a function in addition to SlotWalkPerBlock for
    //! each of its blocks
    static constexpr size_t SlotWalkBudget = 4096;

    // Phase 2B — incremental idom update.  Called at each new LLVM basic
    // block entry during lowering.  Records the block's immediate
    // dominator based on its currently-wired predecessors: exactly one
    // predecessor -> that predecessor; otherwise nullptr.  Broader
    // dominance (full Cooper-Harvey-Kennedy) is deferred to Step 3.
    void updateImmediateDominator(llvm::BasicBlock* bb);

    // Phase 2B — get (or lazily compute) the immediate dominator of a
    // block.  Covers mid-block helper BBs (invoke cont, guard
    // continuation, check-cont) that aren't iterated by the top-level
    // block-lowering loop.  Caches the result in immediate_dominator.
    llvm::BasicBlock* getOrComputeImmediateDominator(llvm::BasicBlock* bb);

    // Phase 2B — block-level dominance query.  Returns true if
    // `candidate` dominates `target` per the incremental
    // immediate_dominator map.  Walks up the idom chain from target
    // until candidate is found or the chain terminates.
    bool dominates(llvm::BasicBlock* candidate, llvm::BasicBlock* target);

    // Phase 2B — conservative predicate: is `bb` reachable from the
    // function entry along a single-predecessor-only chain?  Used by the
    // strict-mode Step 2 predicate so we only push SSA-direct entries
    // where cleanup paths are trivially dominance-safe.
    bool isOnStraightLineChain(llvm::BasicBlock* bb);

    // Phase 2B — decide whether to track a refcounted temp as an SSA
    // entry or via the legacy cleanup alloca.  Returns true only when
    // aot_eh_enabled && the just-emitted call was an EH invoke &&
    // current_bb is on the entry single-pred chain.  Consumes
    // `last_call_was_invoke_eh` (clears it) when true.  Deferred-mode
    // functions are eligible: the deferred tail-poll sites promote
    // pending SSA to allocas before branching to error_return_block.
    bool canUseSsaCleanup(llvm::BasicBlock* current_bb);

    // Phase 2B — emit a per-invoke cleanup landing pad right after an
    // EH-path CreateInvoke.  Fast path: when no pending_ssa_cleanup
    // entry dominates `invoke_bb`, reuses the shared function-level
    // unwind landing pad (avoids an explosion of empty per-invoke LP
    // BBs — Logger dropped from 452 to 52 inv_lp BBs after this).
    // Slow path: creates a fresh BB with a landingpad { ptr, i32 }
    // cleanup, derefs the dominating snapshot of pending_ssa_cleanup
    // in LIFO order, and branches to function_common_cleanup.  Records
    // the per-LP value for the shared phi used by
    // finalizeFunctionCommonCleanup.  Returns the LP BB to use.
    llvm::BasicBlock* createPerInvokeCleanupLP(llvm::Module& module,
            llvm::Function* llvm_func, llvm::BasicBlock* invoke_bb, const QoreIRInstruction* inst);

    //! Returns a landing pad for an invoke of \a inst that leaves the function as its exception check would
    /** The C++ unwind edge of an invoke leaves the function as the error return of an exception check does: it
        restores the implicit arguments and elements open at \a inst (emitImplicitContextRestore()) and releases the
        iterators of the statement's operators and its temporaries in the order of the frame's exit
        (finalizeOrderedErrorReturnEdges(), as for the error return), and then goes on to the function's common
        cleanup (function_common_cleanup), which releases the rest and resumes the exception; the shared
        function-level landing pad released the statement's temporaries last registered first, with the implicit
        arguments, which hold the element of an operator, left to the caller (qore#8051).  Returns nullptr if
        \a inst has neither an open implicit context nor ordered temporaries
    */
    llvm::BasicBlock* createOrderedUnwindLP(llvm::Module& module, llvm::Function* llvm_func,
            const QoreIRInstruction* inst);

    // Phase 2B — terminate the shared common-cleanup block after all
    // lowering is complete.  Emits a phi over all feeding LP edges,
    // then the shared tail (on_block_exit, iterators, preinstantiated
    // locals, invoke allocas, local uninstantiation) and resume().
    void finalizeFunctionCommonCleanup(llvm::Module& module);

    //! Releases the allocas registered for a local after an UninstantiateLocal of it was lowered (see
    //! DeferredLocalRelease), before the release of the local's value there
    void finalizeDeferredLocalReleases(llvm::Module& module);

    // Phase 2B — emit decrefs for every pending_ssa_cleanup entry whose
    // def_bb dominates the current insert block.  Used by Return /
    // ReturnNothing / Throw / Rethrow / ThreadExit / error_return_block
    // finalization / jit_deopt_block finalization to release SSA-tracked
    // temps along normal exit paths.
    void emitPendingSsaCleanup(llvm::Module& module);

    // Emit idempotent temp cleanup before every function exit after all
    // blocks have been lowered.  This covers returns that were emitted before
    // later blocks created additional cleanup allocas.
    void emitLateExitCleanup(llvm::Function* llvm_func, llvm::Module& module);

    // Phase 2B — spill all currently-pending SSA-direct cleanup entries
    // to per-temp cleanup allocas and clear pending_ssa_cleanup.  Used
    // at the point of a control-flow branch to a shared cleanup target
    // (error_return_block, jit_deopt_block) whose idom is not known to
    // dominate the SSA value's def_bb.  After promotion, the shared
    // block's emitInvokeCleanup covers the cleanup instead.
    void promotePendingSsaToAllocas(llvm::Module& module,
            llvm::Function* llvm_func);

    // Phase 2B — spill pending_ssa_cleanup to cleanup allocas then emit
    // `CondBr(cond, exception_target, normal_target)`.  Promotion runs
    // in the current block BEFORE the branch so both the exception and
    // normal edges see an empty pending_ssa_cleanup downstream; the
    // promoted allocas are decref'd by the shared target's emitInvoke-
    // Cleanup.  A per-site SSA-decref preamble BB on the exception edge
    // was tried and reverted — with conservative single-pred idom it
    // produced SSA dominance violations for catch-block pushes whose
    // decrefs landed in post-try merge BBs.  Used by emitException-
    // Check and the deferred-tail checks (pre-try-flush / Return /
    // ReturnNothing deferred paths).
    void emitCondBrWithSsaPreamble(llvm::Module& module,
            llvm::Function* llvm_func, llvm::Value* cond,
            llvm::BasicBlock* exception_target, llvm::BasicBlock* normal_target);

    // Phase 2B — promote a single SSA-direct cleanup entry (identified
    // by its IR result id) to a cleanup alloca.  Used when downstream
    // bookkeeping — local_cleanup_allocas for block-scoped locals, etc.
    // — needs a concrete alloca it can reference.  Returns the new (or
    // existing) alloca, or nullptr if the id isn't tracked.  A no-op
    // when the id already maps to a real alloca.
    llvm::AllocaInst* promoteSsaEntryToAlloca(uint32_t result_id,
            llvm::Module& module, llvm::Function* llvm_func);

    //! emits the call that makes the weak or opaque form of \a value for a store in the given mode; \a operand is the
    //! operand of the assignment, from which a weak form takes over the record of its maker (qore#9599); for a weak
    //! form, \a container is set to the value that it designates, which the caller releases
    //! (qore_rt_make_designated_weak_value())
    llvm::Value* emitAssignmentModeValue(AssignmentMode mode, llvm::Value* value, llvm::Value* operand,
        llvm::Value*& container, llvm::Module& module);

    // Track a runtime helper result for cleanup at function exit.
    // Creates an alloca initialized to NOTHING in the entry block, stores the result,
    // and registers it for decref at exit.  For Return, the alloca can be cleared
    // via invoke_alloca_map so the returned value isn't decremented.
    //! With \a defer_to (see getInvokeResultDeferBlock()), the result replaces the value of the alloca at the start of
    //! that block, the normal continuation of an IR invoke, rather than where it is emitted; returns true if it does,
    //! and the exception edge of the invoke must then release the result (getInvokeResultDiscardEdge())
    //! Gives the value of a weak or opaque store to a closure, global or thread-local variable to its consumers
    /** @param converted the value that the store helper returned, owned by the frame: the value assigned, converted
        to the variable's type, with a weak reference replaced by its target (qore#7084); it is the result of the
        instruction, released at the end of the statement as a call's result is, or released at once if the
        instruction has no result
    */
    void emitConvertedStoreResult(llvm::Value* converted, const QoreIRInstruction* inst, llvm::Module& module,
            llvm::Function* llvm_func);

    bool trackResultForCleanup(llvm::Value* result, uint32_t result_id,
            llvm::Function* llvm_func, llvm::BasicBlock* defer_to = nullptr);

    //! Tracks a PinMemberCallTarget result (either VAL_NOTHING or an owned pinned node) without calling qore_rt_decref
    //! on the common unpinned (VAL_NOTHING) path (qore#8536)
    void trackPinResultForCleanup(llvm::Value* result, uint32_t result_id, llvm::Function* llvm_func);

    //! Returns the LLVM block of \a normal_target, the normal continuation of an IR invoke, if the cleanup slot of the
    //! invoke's result can be set there (see trackResultForCleanup()), otherwise nullptr
    /** The IR interpreter does not set the value of an instruction that raises an exception: the value that its
        previous execution gave (an element of a functional operator's loop) stays in its slot, and the statement
        releases it with its other temporaries after the operator's values, as the AST interpreter does (qore#5830).
        Native code therefore replaces the slot's value on the normal edge only, at the start of the continuation, which
        costs the normal path nothing.  The block must not be lowered yet, start with no PHI node and have the invoke's
        block as its only predecessor, which dominates it.
    */
    llvm::BasicBlock* getInvokeResultDeferBlock(const QoreIRBasicBlock* normal_target,
        const QoreIRBasicBlock* exception_target);

    //! Returns a block that releases \a result, the value of an IR invoke that raised an exception, and branches to
    //! \a target; for an invoke whose result trackResultForCleanup() deferred to its normal continuation
    llvm::BasicBlock* getInvokeResultDiscardEdge(llvm::Module& module, llvm::Function* llvm_func, llvm::Value* result,
            llvm::BasicBlock* target);

    //! the number of predecessors of each block of the function being lowered, over its normal and exception edges,
    //! computed when first needed (getInvokeResultDeferBlock())
    std::unordered_map<const QoreIRBasicBlock*, uint32_t> ir_block_predecessor_counts;
    bool ir_block_predecessor_counts_valid = false;

    // Track a boxed temp that may own a heap node (boxInt()/boxFloat() result) for release at
    // function exit; each store releases the previous value held by the same cleanup slot.
    void trackBoxedTempCleanup(llvm::Value* boxed);

    // Box any typed LLVM value to NaN-boxed i64, handling already-boxed values
    llvm::Value* boxValue(llvm::Value* val, uint32_t id,
        bool allow_dynamic_inline = true);

    // Emit exception check: if xsink has exception, branch to exception_target
    // unless the caller requests the function-level error path.
    void emitExceptionCheck(llvm::Module& module, llvm::Function* llvm_func,
            const QoreIRInstruction* inst, bool force_function_error = false);
    //! Emits the test of whether an exception is pending in xsink, by inline loads; returns the i1 result
    llvm::Value* emitPendingExceptionTest();
    //! Emits the branch of emitExceptionCheck() to the exception path of \a inst when an exception is pending
    /** @param pending the condition of the branch: the test of whether an exception is pending if nullptr
    */
    void emitExceptionBranch(llvm::Module& module, llvm::Function* llvm_func,
            const QoreIRInstruction* inst, bool force_function_error, llvm::Value* pending = nullptr);
    //! Emits the cancellation check of the branch \a inst into a block that starts an iteration of a loop statement,
    //! with the label \a operation, and its exception check
    /** The check is an inline poll of the thread's cancellation word and of the count of requested sandbox
        interrupts, which calls qore_rt_check_cancel_poll() only when one of them is set; the first poll of an
        invocation finds the words unresolved and calls it as well (see "Inline polls of native code" in
        design/cooperative-cancellation.md)
    */
    void emitLoopCancelPoll(llvm::Module& module, llvm::Function* llvm_func, const QoreIRInstruction* inst,
            const char* operation);
    //! Emits the check of the limits of sandboxed code between the elements of an operator, every 100 elements
    /** @param count the number of elements taken; it is negative while "drop" drops elements, which is no check
    */
    void emitElementLimitCheck(llvm::Module& module, llvm::Function* llvm_func, const QoreIRInstruction* inst,
            llvm::Value* count, QoreIRCancelPoint point);
    //! Emits a call of qore_rt_check_element_limits() that is made when \a due is true
    /** @param skip_weight how often \a due is false for each time that it is true, about
        @param count the number of elements taken
        @param left the address of the variable that is set to the number of elements until the next check, or nullptr
    */
    void emitElementLimitCall(llvm::Module& module, llvm::Function* llvm_func, const QoreIRInstruction* inst,
            llvm::Value* due, uint32_t skip_weight, llvm::Value* count, llvm::Value* left, QoreIRCancelPoint point);

    // Emit the in-place debug-step hook (issue #5352) at a DebugBlock (synthetic=true,
    // block-entry → dbgSyntheticBlockStep) or DebugStatement (synthetic=false,
    // per-statement → dbgStep) instruction.  Gated by an inline attached-debugger check so
    // non-debug JIT execution pays at most one predictable not-taken branch.  In AOT mode, only code compiled with
    // debugging has a hook (emitAOTDebugStepHook(), qore#5567).
    // \a folded_host is the operation that keeps the step event \a inst (qore_ir_folded_debug_step()), whose
    // location the runtime location is when the hook runs: the hook then makes the event in the statement's location,
    // as the hook of a DebugStatement instruction does, and gives the operation its own location back if it starts on
    // another line.
    void emitDebugStepHook(llvm::Module& module, llvm::Function* llvm_func,
            const QoreIRInstruction* inst, bool synthetic, const QoreIRInstruction* folded_host = nullptr);
    //! The step hook of a statement of AOT native code compiled with debugging (qore#5567)
    void emitAOTDebugStepHook(llvm::Module& module, llvm::Function* llvm_func,
            const QoreIRInstruction* inst, bool synthetic, const QoreIRInstruction* folded_host);
    //! Stores \a loc as the runtime location of the frame, without the line check of emitRuntimeLocationUpdate()
    void emitRuntimeLocationStore(const QoreProgramLocation* loc);

    //! Removes the stores of the runtime location that store the location that the thread has already
    /** The code of each block stores the runtime location of its first instruction (emitRuntimeLocationUpdate()),
        as the block can be entered in any location; a store of the location that every path to it has stored last
        is removed, such as the store of a loop's location in its condition after the code of its next iteration
        stored it (qore#6646).  The entry block and the landing pads start in an unknown location; a call restores
        the location of its caller when it returns.
    */
    void removeRedundantRuntimeLocationStores(llvm::Function* llvm_func);

    // Get or create the per-function JIT deopt block.
    // On guard failure, branches here to set the thread-local deopt flag
    // and return to evalTiered() which re-executes via AST.
    llvm::BasicBlock* getOrCreateJitDeoptBlock(llvm::Module& module,
            llvm::Function* llvm_func);

    // Phase 5b: Try to emit a specialized hash key access instead of qore_rt_invoke_expr.
    // Returns true if specialized code was emitted, false to fall through to generic path.
    bool tryEmitHashKeyAccess(const QoreIRInstruction* inst, llvm::Module& module,
            llvm::Function* llvm_func);

    // Try the decomposed `background` lowering for one of five inner-call shapes
    // (self.method / foo(args) / Class::sm(args) / obj.method(args) / callref(args)).
    // On success writes the call result to *result and returns true; on non-match
    // (empty operands or unsupported inner shape) returns false leaving *result
    // untouched so the caller emits the AST fallback path.  In AOT mode, only the
    // self.method shape has a dedicated helper (qore_rt_background_self_call_aot_v2);
    // other shapes fall through to AST eval since they'd need name-based lookup.
    // @param expr_val        The QoreBackgroundOperatorNode wrapped as QoreValue
    // @param operands        Pre-evaluated operands (layout described above)
    // @param throwing_ok     Allow invoke+throwing-helper pair for EH mode (pass
    //                        false when the caller emits its own exception check)
    bool tryEmitDecomposedBackground(const QoreValue& expr_val,
            const std::vector<QoreIRValue>& operands,
            llvm::Module& module, llvm::Function* llvm_func,
            const QoreIRInstruction* inst,
            bool throwing_ok,
            llvm::Value** result);

    bool tryEmitBackgroundMetadata(const QoreIRBackgroundInstruction* inst,
            llvm::Module& module, llvm::Function* llvm_func,
            bool throwing_ok,
            llvm::Value** result);

    //! Emits the helper of a background expression and the call starting the thread with it
    /** The helper (QoreIRBackgroundInstruction::helper_ir) is lowered to a native function in the same module, named
        after the function that starts the thread (<function>_bg_<n>), and shares its AOT context in AOT mode.

        @param inst the background instruction, with QoreIRBackgroundKind::Helper
        @param result the value of the instruction (the TID of the new thread)
        @param error the error, if the helper cannot be lowered

        @return true if the code was emitted
    */
    bool emitBackgroundHelper(const QoreIRBackgroundInstruction* inst, llvm::Module& module,
            llvm::Function* llvm_func, llvm::Value** result, std::string& error);

    //! Emits a call that native code makes directly to a native entry of user code, with the frame of the call
    /** A native entry called directly (a fast entry) pushes no call stack frame; the caller pushes it around the
        call (qore_rt_push_native_call_frame()) in storage of its own frame, and pops it when the call returns, with
        or without an exception (native entries report exceptions by returning), before the exception is checked.
        When the callee is a plain function called from code that can run with an object or a class
        (nativeCallNeedsFunctionContext()), the call also switches to the function's context
        (emitPushNativeFunctionContext()).

        @param fn the native entry
        @param args the arguments of the call
        @param callee the variant called, which names the frame
        @param arg_cleanups if not null, the cleanup slots of the \a nargs arguments whose references the caller gives
        to the call (buildArgCleanupArray()), which are released when the callee returns, before its frame is popped,
        as the AST interpreter releases the parameters that took the arguments over in the callee's frame (issue #5882);
        with an exception pending, the value of the call is released before them, also in the frame (#6039, #9689)
        @param boxed_result true if the native entry returns a boxed value, which is then released before the
        arguments when an exception is pending; false for a native result (int, float or bool)

        @return the value of the call: the call itself, or with \a arg_cleanups and \a boxed_result, the value that
        takes its place (NOTHING when an exception is pending)
    */
    //! @param ref_params_bound true if the call is one of a reference parameter fast entry whose reference parameters
    //! the caller bound (qore_rt_bind_fast_entry_ref_params()): they are released in the call's frame once the fast
    //! entry has returned, as AOT code releases them (issue #7271)
    llvm::Value* emitNativeCall(llvm::FunctionCallee fn, llvm::ArrayRef<llvm::Value*> args,
            const AbstractQoreFunctionVariant* callee, bool boxed_result, llvm::Module& module,
            llvm::Function* llvm_func, const llvm::Twine& name = "", llvm::Value* arg_cleanups = nullptr, int nargs = 0,
            const FastEntryTakeOver* take_over = nullptr, bool ref_params_bound = false,
            bool context_installed = false);

    //! Returns the batch callee that JIT code calls through its fast entry for a call of a method of an object, or
    //! nullptr if the call is made through the runtime (qore#8154)
    /** The call (a DotEvalMethodDirect whose operand 0 is the receiver and whose operands from 1 are the arguments) takes
        the fast entry only if the method is a user method (not static, not copy()) of a batch callee with a fast entry
        whose arguments need no binding (qore_ir_fast_entry_operands_need_no_binding(): unwidened, as for a function).  An
        argument whose boxed value can be NOTHING (fastEntryArgumentNeedsNothingGuard()), such as the implicit argument
        \c $1 of a map, is taken only by an int, float or bool parameter (fastEntryParamHasNativeTypeGuard()), and the
        call checks it for the exact type of its parameter when it runs, taking the runtime path, which binds it, for a
        value that does not have it (qore#8169); \a type_guards, if given, receives the arguments to check.  The class
        of the receiver is checked when the call runs (emitJitMethodFastEntryOrFallback()).  A call of a method of the
        current object (a CallMethodDirect or an InvokeMethodDirect, qore#8168) has no receiver operand: its arguments
        are the operands from \a arg_start 0.
    */
    const BatchCalleeInfo* jitMethodFastEntry(const QoreIRInstruction* inst, int nargs, const QoreMethod* method,
            const QoreClass* qc, const AbstractQoreFunctionVariant* variant, const QoreValue& expr,
            bool call_gives_args, int arg_start = 1, std::vector<bool>* type_guards = nullptr) const;

    //! Emits the call of the fast entry of a method of an object on a receiver of exactly the class of the call, with
    //! the runtime call as the fallback (qore#8154)
    /** The call enters the context of the method first (qore_rt_try_enter_native_method_jit_v1()); a receiver for which it
        refuses (an override or a subclass, a weak reference, an object being destroyed or deleted, a Program that is
        sandboxed or has a thread entry handler pending, a parameterized class) takes the fallback, which the caller
        emits with \a emit_fallback after the arguments that the fast entry took without boxing are stored in the array
        of the call.  The result has the return kind of the fast entry.  \a receiver is nullptr for a call of a method of
        the current object (qore#8168), which enters it with qore_rt_try_enter_native_method_self_jit_v1().  The
        arguments set in \a type_guards (from jitMethodFastEntry()) are checked for the exact type of their native
        parameters before the context is entered, and the call takes the fallback for one that does not have it
        (emitFastEntryNativeTypeGuard(), qore#8169).  An argument that can be a deleted object, or a list or hash freed
        under a weak reference, for a parameter that refuses it (fastEntryArgumentNeedsLiveGuard()) is checked there too,
        and the call takes the fallback, which raises the parameter's error, for one that is not live
        (emitFastEntryLiveGuards(), qore#7760).
    */
    llvm::Value* emitJitMethodFastEntryOrFallback(llvm::Module& module, llvm::Function* llvm_func,
            const BatchCalleeInfo& callee_info, const AbstractQoreFunctionVariant* variant, const QoreClass* qc,
            llvm::Value* receiver, llvm::Function* fast_fn, const std::vector<llvm::Value*>& raw_args,
            const std::vector<uint32_t>& raw_arg_ids, const std::vector<llvm::Value*>& boxed_args,
            llvm::Value* args_array, llvm::Value* arg_cleanups, int nargs, const std::vector<bool>& type_guards,
            const std::function<llvm::Value*()>& emit_fallback, std::string& error);

    //! Emits a call that AOT-compiled code makes directly to a native entry of user code, with its frame
    /** As emitNativeCall(); the callee is the call target of \a target_slot in this function's context, and the
        frame is located at \a inst's location (qore_rt_push_native_call_frame_aot()).
    */
    llvm::Value* emitNativeCallAOT(llvm::FunctionCallee fn, llvm::ArrayRef<llvm::Value*> args,
            int32_t target_slot, const QoreIRInstruction* inst, bool boxed_result, llvm::Module& module,
            llvm::Function* llvm_func, const llvm::Twine& name = "", llvm::Value* arg_cleanups = nullptr,
            int nargs = 0);

    //! Emits the push of the frame of a direct native call in JIT code; see emitNativeCall()
    void emitPushNativeCallFrame(const AbstractQoreFunctionVariant* callee, llvm::Module& module,
            llvm::Function* llvm_func);
    //! Emits the push of the frame of a direct native call in AOT code; see emitNativeCallAOT()
    /** @param inline_body true if the callee runs inline, at its body's location
        (qore_rt_push_native_inline_call_frame_aot())
    */
    llvm::CallInst* emitPushNativeCallFrameAOT(int32_t target_slot, const QoreIRInstruction* inst,
            llvm::Module& module, llvm::Function* llvm_func, bool inline_body = false);
    //! Emits the push of the frame of a direct native call without a call target in AOT code, naming the callee
    /** @param callee_loc the location of the callee's body if the callee runs inline, or a null pointer
    */
    llvm::CallInst* emitPushNativeCallFrameAOTNamed(const std::string& call_name, const QoreIRInstruction* inst,
            llvm::Module& module, llvm::Function* llvm_func, llvm::Constant* callee_loc);
    //! Returns the location of a call that AOT code makes, for the frame of the call: the constant location of the
    //! instruction, or a null pointer
    llvm::Constant* getAotCallLocation(const QoreIRInstruction* inst, llvm::Module& module);
    //! Emits the call of the runtime helper of a plugin operation with an LLVM codegen extension in AOT code
    /** The extension's code names a symbol of the plugin module, which AOT code cannot link (qore#6130); AOT code
        calls the operation's runtime helper instead, through a pointer that the call site resolves on its first
        call and caches (qore_rt_plugin_operation_helper_aot()), as the JIT calls it directly.

        @return the call's result (QoreValue bits), or nullptr if the operation's helper ABI is not that of a unary,
        binary or subscript value operation of the instruction's opcode; the caller then emits the generic dispatch
    */
    llvm::Value* emitAOTPluginHelperCall(const QoreIRPluginInstruction* inst, const QorePluginLLVMCodegenInfo& info,
            const std::vector<llvm::Value*>& operands, llvm::Module& module, llvm::Function* llvm_func);
    //! Emits the process-global id of a plugin operation that AOT code dispatches generically (qore#6136)
    /** Process-global ids are assigned when plugin modules are loaded, so AOT code names the operation by its
        module-local reference; the call site resolves the id on its first call and caches it
        (qore_rt_plugin_operation_id_aot()).  An operation that cannot be resolved raises an exception and gives id
        0, which the dispatch helpers refuse without raising another one.
    */
    llvm::Value* emitAOTPluginOperationId(const QoreIRPluginInstruction* inst, const QorePluginLLVMCodegenInfo& info,
            llvm::Module& module, llvm::Function* llvm_func);
    //! Returns the arguments that name a plugin operation by its module-local reference in AOT code: the module name,
    //! the plugin-local id, the canonical signature version and the signature hash that the code was compiled for
    std::vector<llvm::Value*> getAOTPluginOperationRefArgs(const QoreIRPluginInstruction* inst,
            const QorePluginLLVMCodegenInfo& info);
    //! Emits the pop of the frame pushed by emitPushNativeCallFrame() or emitPushNativeCallFrameAOT()
    void emitPopNativeCallFrame(llvm::Module& module);
    //! Returns true if a direct native call of \a callee from the function being lowered must switch to the
    //! callee's object and class context
    /** A call of user code runs a plain function's body without an object or a class (UserVariantBase::eval()).
        The function being lowered runs in that context when it is a plain function, as each call path into its body
        establishes it; methods, closures (which run in the context they were created in) and top-level code can run
        with an object or a class.  The callee of a closure runs in the caller's context, as it was created there; AOT
        code calls the fast entries of methods with the context that they establish, and JIT batches take the static
        methods of their Program, which run in the context of their class (qore#5697).
    */
    bool nativeCallNeedsFunctionContext(const AbstractQoreFunctionVariant* callee) const;
    //! Emits the switch to the context of a plain function for a direct call of its fast entry
    /** (qore_rt_push_native_function_context_v1()); emitPopNativeFunctionContext() restores the caller's context
        after the call returns, with or without an exception.
        @return the call of the switch, which the caller removes if the call is replaced by a summary of the body
        that does not observe the context
    */
    llvm::CallInst* emitPushNativeFunctionContext(llvm::Module& module, llvm::Function* llvm_func,
            const qore_class_private* cls = nullptr);
    //! Returns the batch callee that JIT code calls through its fast entry for a call of a static method, or nullptr
    //! if the call is made through the runtime (qore#5697)
    /** The call takes the fast entry only if the method is a user static method of a batch callee with a fast entry
        whose arguments need no binding (qore_ir_fast_entry_args_need_no_binding(): the types of the arguments are
        accepted unchecked by the parameters, so that neither a conversion, nor the widening of a container, nor a
        check of a type, nor the marking of a real reference that the binding makes is skipped) and need no check for
        NOTHING (fastEntryNativeArgsNeedNothingGuard()); every other call is made through the runtime, which binds the
        arguments.
        @param inst the call instruction, whose operands from \a arg_start are the arguments
        @param variant the variant of the static method that the call resolves to
        @param expr the expression of the call
        @param call_gives_args true if the call gives temporary arguments to the callee (callGivesArgs())
    */
    const BatchCalleeInfo* jitStaticMethodFastEntry(const QoreIRInstruction* inst, int arg_start, int nargs,
            const AbstractQoreFunctionVariant* variant, const QoreValue& expr, bool call_gives_args) const;
    //! Emits the restoration of the context replaced by emitPushNativeFunctionContext()
    void emitPopNativeFunctionContext(llvm::Module& module);

    //! The instructions that push the frame of an AOT call whose callee may run inline, as a body summary
    struct AotInlineCallFrame {
        llvm::CallInst* push = nullptr;

        //! A real native entry establishes its own locations and inherits its caller's statement for body cleanup.
        void useCallerStatement(llvm::Module& module);
    };
    //! Emits the push of the frame of an AOT call whose callee may run inline, which makes the location of the
    //! callee's body the runtime location, where the inline code runs
    /** @param target_slot the expression slot of the call, whose call target names the frame and gives the location
        of the callee's body (UserVariantBase::getAOTBodyLocation()), or -1 if the call has none
        @param callee the callee, an entry of batch_callees

        A call without a call target, or one made by a function that may run with the context of its caller
        (mayRunWithCallerContext()), whose context does not have the call's call target, has a frame named at compile
        time, located at the body location of a callee of this compilation (BatchCalleeInfo::body_loc_file).
    */
    AotInlineCallFrame emitPushAotInlineCallFrame(int32_t target_slot, const BatchCalleeInfo& callee,
            const QoreIRInstruction* inst, llvm::Module& module, llvm::Function* llvm_func);
    //! Returns true if the function being lowered may run with the AOT context of its caller: a fast entry that is
    //! context-independent or whose callee information is unknown
    bool mayRunWithCallerContext() const;
    //! Returns the variant of an entry of batch_callees, or nullptr if it is not one
    const AbstractQoreFunctionVariant* getBatchCalleeVariant(const BatchCalleeInfo& callee);
    //! the variants of the entries of batch_callees, by entry, built on first use (getBatchCalleeVariant())
    std::unordered_map<const BatchCalleeInfo*, const AbstractQoreFunctionVariant*> batch_callee_variants;
    //! Pushes the frame of an AOT call of a method whose callee may run inline, as emitPushAotInlineCallFrame(), for
    //! the call target of the call's expression, if it has one
    AotInlineCallFrame emitPushAotInlineMethodCallFrame(QoreValue expr, const BatchCalleeInfo& callee,
            const QoreIRInstruction* inst, llvm::Module& module, llvm::Function* llvm_func);
    //! Ends the frame pushed by emitPushAotInlineCallFrame()
    /** @param keep true if the call is made or its inline code may raise an exception: the frame is popped;
        otherwise the push is removed, as nothing can see the frame of inline code that raises no exception (it makes
        no calls and cannot block)
        @param arg_cleanups if not null, the cleanup slots of the \a nargs arguments whose references the caller gives
        to the call, which are released before the frame is popped (see emitNativeCall()); the frame is then kept, as
        the destructor of an argument can see it
        @param callee_proven_nothrow see emitArgCleanupClear()
        @param boxed_value with \a arg_cleanups, the boxed value of the call, which is released before the arguments
        when an exception is pending, and replaced by the value that takes its place (see emitArgCleanupClear()); a
        call with arguments whose value is boxed must give it (#6039, #9689)
    */
    void endAotInlineCallFrame(AotInlineCallFrame& frame, bool keep, llvm::Module& module,
            llvm::Value* arg_cleanups = nullptr, int nargs = 0, bool callee_proven_nothrow = false,
            llvm::Value** boxed_value = nullptr);
    //! Returns the AOT expression slot of a direct function call, whose call target is the callee
    int32_t getCallDirectExprSlot(const QoreIRCallDirectInstruction& call);
    //! Creates the storage of the frames of the native calls of the function being lowered, once
    void ensureNativeCallFrameStorage(llvm::Module& module, llvm::Function* llvm_func);

    //! The storage of the frames of the native calls of the function being lowered, created by the first one
    /** One is enough: a native call's frame is popped before the function makes another call. */
    llvm::AllocaInst* native_call_frame_storage = nullptr;
    //! The current thread's data for the frames of the native calls, got once in the entry block
    llvm::Value* native_call_thread_data = nullptr;
    //! The storage of the context of the plain functions whose fast entries the function being lowered calls
    //! directly, created by the first call that switches to it (emitPushNativeFunctionContext())
    /** One is enough, as for native_call_frame_storage */
    llvm::AllocaInst* native_function_context_storage = nullptr;

    //! The number of background helpers emitted for the function being lowered
    unsigned bg_helper_count = 0;
    //! The number of on_block_exit handlers emitted for the function being lowered
    unsigned obe_handler_count = 0;
    //! The native functions emitted for the on_block_exit handlers of the function being lowered, by handler IR
    std::unordered_map<const QoreIRFunction*, llvm::Function*> obe_handler_fns;
    //! The native functions of the handlers of the function whose handler or helper this lowering lowers, if any
    /** A handler function can be shared by the handlers of a function and of its handlers (#6087): it is emitted
        once in the module.
    */
    std::unordered_map<const QoreIRFunction*, llvm::Function*>* shared_obe_handler_fns = nullptr;
    //! Returns the native functions emitted for the handlers in the module (see shared_obe_handler_fns)
    std::unordered_map<const QoreIRFunction*, llvm::Function*>& getObeHandlerFns() {
        return shared_obe_handler_fns ? *shared_obe_handler_fns : obe_handler_fns;
    }

    //! Lowers an IR function that the function being lowered uses to a native function of its own in the module
    /** Used for the helpers of background expressions and the bodies of on_block_exit handlers.  The nested function
        takes the settings of this lowering; in AOT mode it shares the AOT context of the function being lowered: its
        slot map and its location table, whose entries for the nested function are appended to this lowering's.

        @param func the IR function to lower
        @param name the name of the native function
        @param module the module to emit it in
        @param error the error, if it cannot be lowered

        @return the native function, or nullptr if an error was raised
    */
    llvm::Function* lowerNestedFunction(const QoreIRFunction& func, const std::string& name, llvm::Module& module,
            std::string& error, bool handler = false);

    // Phase 5b: Try to emit a specialized list index access instead of qore_rt_invoke_expr.
    // Returns true if specialized code was emitted, false to fall through to generic path.
    bool tryEmitListIndexAccess(const QoreIRInstruction* inst, llvm::Module& module,
            llvm::Function* llvm_func);

    // Phase 5c: Get or create DIFile from a file path
    llvm::DIFile* getDIFile(const char* file_path);

    // Phase 5c: Set IRBuilder debug location from instruction's source location
    void setDebugLocation(const QoreIRInstruction* inst);

    // NaN-boxed type predicates shared by inline fast paths.
    llvm::Value* emitIsBoxedInt48(llvm::Value* qv);
    llvm::Value* emitIsBoxedFloat(llvm::Value* qv);

    // Phase 5b: Emit inline LLVM fast-path for .any arithmetic (AddAny/SubAny/MulAny).
    // Type-checks operands for int+int and float+float, falls back to helper for mixed types.
    llvm::Value* emitAnyArithFastPath(llvm::Instruction::BinaryOps int_op,
            llvm::Instruction::BinaryOps float_op, const char* slow_helper,
            const QoreIRInstruction* inst,
            llvm::Value* lhs, llvm::Value* rhs,
            llvm::Function* llvm_func, llvm::Module& module);

    // Reload a specific local variable's alloca from the Qore runtime stack.
    // Called after lvalue operations (PostInc, StoreLvalue, etc.) that modify the
    // runtime stack without updating the LLVM alloca cache.
    void reloadLocalFromRuntime(const void* key, llvm::Module& module, llvm::Function* llvm_func,
            bool honor_reload_exempt = true);

    // Retain a just-assigned value directly in the local alloca cache without
    // loading it back from the runtime stack.
    void retainLocalCacheValue(const void* key, llvm::Value* value, llvm::Module& module,
            llvm::Function* llvm_func, bool honor_reload_exempt = true);

    // Stores a new reference to value in the local's alloca and reload tracker without
    // checking whether the local can be reloaded; the tracker's previous value is released
    // one cycle later, so SSA values still borrowing it stay valid.
    void retainLocalCacheValueIntern(const void* key, llvm::Value* local_alloca, llvm::Value* value,
            llvm::Module& module, llvm::Function* llvm_func);

    // Clear the reload tracker for a specific local, releasing the +1 reference
    // held from a previous reloadLocalFromRuntime() call.  Called before lvalue
    // compound operations (+=, -=, etc.) so that the container's refcount drops to 1,
    // enabling copy-on-write to skip the copy (in-place modification).  The tracker is created when it does not
    // exist yet and the local can be reloaded (see canReloadLocalFromRuntime() for honor_reload_exempt), so that the
    // clear is emitted for a later execution of the same code (a loop) as well.
    void clearLocalReloadTracker(const void* key, llvm::Module& module, llvm::Function* llvm_func,
            bool honor_reload_exempt = true);

    enum class LocalCacheClearMode {
        DuplicateRefsOnly,
        IncludeFastEntryOwner,
    };

    // Clear cached +1 local values. For fast-entry params the alloca is the
    // local's real owner, not a duplicate cache; lvalue mutation must keep it
    // counted so copy-on-write can detect caller sharing.
    void clearLocalCachedValue(const void* key, llvm::Module& module,
            llvm::Function* llvm_func, LocalCacheClearMode mode);

    // Resolve the root local key for structured lvalue-path instructions. In
    // AOT mode LVPath roots may carry only a slot id, so this must reverse-map
    // the slot through AOTSlotMap instead of relying on ref_ptr.
    const void* findLVPathRootLocalKey(const QoreIRLValuePathInstruction* path_inst) const;

    // Clear all reload trackers for all locals.  Called before AST-delegated
    // lvalue operations (PushAny, etc.) to prevent refcount inflation.
    void clearAllLocalReloadTrackers(llvm::Module& module, llvm::Function* llvm_func);

    // Pre-decref old result and clear reload tracker before lvalue compound
    // operations.  Ensures the cleanup alloca exists (creating in the entry
    // block if necessary), decrefs the previous value stored in it, and clears
    // the reload tracker for the lvalue target local.  Returns the alloca so
    // callers can store the new result into it after the operation.
    llvm::AllocaInst* emitPreDecrefAndClearTracker(uint32_t result_id,
            const QoreIRLValueInstruction* lvinst,
            llvm::Module& module, llvm::Function* llvm_func);

    // Drop the cleanup entry for a ref-counted temporary result immediately.
    // Handles both alloca-backed and SSA-direct cleanup tracking.
    void releaseCleanupForValueId(uint32_t value_id, llvm::Module& module);

    //! Returns true if the value of a load of a weak-assigned local is used in a loop that does not run the load again
    /** Such a use is not its last one, whatever the order of the instructions: the loop runs it again with the same
        value, which the load's reference keeps (ex: the list that map iterates, while the code that it calls can
        assign or remove the variable), so the reference is not released at that use: the operator or the foreach
        statement that runs the loop releases it when it ends (ReleaseOwnedTemp, see weakLoadReleasedByOwner()), on
        each path out of it.

        The answer is given for each value: a load whose value is not used in such a loop is released at its last use,
        as before.  Holding every load of such a variable to the end of its statement would not be the AST
        interpreter's order either, which does not hold a local's value that it reads, and it is not only the time of
        a destructor that shows the difference: a second holder makes a change of the variable copy its list or hash,
        and a weak reference to the variable's container then no longer sees the change.
    */
    bool weakLoadUsedInLoop(uint32_t value_id);

    //! Returns true if the dot-eval call \a inst has or can have an argument
    bool callHasArgs(const QoreIRInstruction* inst) const;

    //! Returns the loads of weak-assigned locals that reach the call \a inst only as a value of a ??, ?* or ?:
    /** The value of the operator must be an argument of the call and have no other use, so that nothing uses the load
        after the call.  Loads in a loop that can run the call again without them are not returned.

        @param use_pending true if the uses by \a inst are not counted down yet
    */
    std::vector<uint32_t> findMergedWeakLoads(const QoreIRInstruction* inst, bool use_pending);
    //! Releases the loads of findMergedWeakLoads() when the call returned; returns true if there is any
    bool releaseMergedWeakLoads(const QoreIRInstruction* inst, llvm::Module& module, bool use_pending);

    //! Returns true if \a inst is the last use of the load \a value_id of a weak-assigned local, which then releases it
    /** Called while \a inst is lowered, before its uses are counted down.  Not for the receiver of a call, nor for a
        value used in a loop that does not run the load again (weakLoadUsedInLoop()), nor for one that a Phi can give
        (<tt>w ?? x</tt>, <tt>w ?* x</tt>, <tt>c ? w : x</tt>): the use by the Phi is counted and never counted
        down, as the value can be used after the Phi, so the reference is kept until the call that has the Phi as an
        argument returns, if this is the only use of the Phi (findMergedWeakLoads()), else to the end of the statement
    */
    bool isLastWeakLoadUse(const QoreIRInstruction* inst, uint32_t value_id);

    //! Returns true if releaseWeakLoadsAtInvoke() will release a value for \a inst, whose release can raise
    bool usesWeakLoadLast(const QoreIRInstruction* inst);

    //! Releases the loads of weak-assigned locals whose last use is \a inst, an invoke, before its terminator
    /** An instruction that does not end its block releases them after it is lowered (lowerFunctionIntern()).  Without
        this, the references were kept to the end of the statement in a try block, where a change of the container of
        the local by a later operand found it shared and copied it, so that another weak reference to it did not see
        the change.  The loads of findMergedWeakLoads() are released as well.
        @return true if a release was emitted: it can raise an exception
    */
    bool releaseWeakLoadsAtInvoke(const QoreIRInstruction* inst, llvm::Module& module);

    //! Returns true if the value is the load of a weak-assigned local that ReleaseOwnedTemp releases (not the receiver
    //! of a call, which lives until the end of its statement), as it releases other temporaries
    bool weakLoadReleasedByOwner(uint32_t value_id);

    // Mark a lowered IR value use as consumed.  If it is the last use of a
    // weak-local load, drop the temporary strong reference immediately.
    void consumeValueUse(uint32_t value_id, llvm::Module& module,
            bool release_weak_load = true);

    // Releases the temporary arguments of a call that the call consumes - their last use, in the block that
    // defines them - last argument first, as the AST interpreter releases the parameters that took them over when
    // the call returns; \a use_pending
    // is true when the uses of the call's operands have not been consumed yet (in an invoke lowerer).  Returns true
    // if any was released, as releasing can raise an exception
    bool releaseConsumedCallArgs(const QoreIRInstruction* inst, llvm::Module& module, bool use_pending);

    //! Finds the reads of locals that have a native representation
    /** Fills native_local_reads with the LoadLocal results whose facts are NativeInt or NativeFloat (assigned, never
        NOTHING).  The IR gives such a value no owner in the statement that reads it (see design/qore-ir-spec.md),
        and the fixed-aggregate scalar replacement forwards it to the statements that read the members; a local
        whose storage is boxed here gives a value of the local, which is borrowed or released with the temporaries of
        the statement, so each such read is unboxed where it is read (qore#7372).

        @return false if the analysis was cancelled
    */
    bool findNativeLocalReads(const QoreIRFunction& func);

    //! Finds the reads of members that are made only for a comparison (qore#8233)
    /** The comparisons are those that do not consume their operands (EqHard, NeHard, EqAny, NeAny, EqInt, NeInt);
        a try block's call is an Invoke instruction, so none of the reads below is one.  Fills:

        - shared_self_member_loads, in a method of a user class (a variant of the class, not a closure nor the code of
          a try block lowered on its own): a LoadSelfMember of a member that the method's class declares (so that
          every subclass declares it too and its read runs no member gate) and that is no accessor member (whose read
          runs its getter), of which an earlier LoadSelfMember of the same block, read the same way (both for a call
          or neither), is the first read since the last instruction that ends the sharing.  Only these instructions
          do not end it: constants, LoadLocal of a local that is not read through a reference (no reference or
          closure local), the comparisons, ToBool, Not, a read of the restriction epoch
          (SandboxManager::getRestrictionEpoch()) and a LoadSelfMember of such a member, which run no Qore code and
          write nothing; a comparison of two objects compares their identity.  The later read takes the earlier
          value with a reference of its own: no other code of the thread can change the member between the two
          reads, and a concurrent writer can be seen to write before both or after both, as for two reads with
          nothing between them.  An instruction between them that raises leaves the block, so the later read is not
          made.
        - fused_self_member_compares and fused_self_member_loads, unless QORE_DISABLE_IR_SELF_MEMBER_SITE_CACHE is
          set (the self member site cache is the fused read's): a hard comparison (EqHard, NeHard) whose right
          operand is the result of the LoadSelfMember that immediately precedes it, which only the comparison uses,
          which is not its left operand as well and which is neither a shared read nor the earlier read of one.  The
          read is made by the comparison, at the same place, with qore_rt_self_member_cached_hard_eq(), which compares
          an identical value under the object's read lock without taking a reference to it.  Nothing runs between the
          read and the comparison, so the order of evaluation, the exceptions, the debugger's statements and what a
          concurrent writer can observe are unchanged.
        - compared_hash_member_reads: a constant-key HashKeyAccess of the result of a LoadLocal of the same block, of
          a local that only this frame can write (no reference, closure, weak or reference-flag local), that only a
          comparison of the same block uses, with only these instructions between the read and the comparison, which
          run no Qore code and write no local: constants, LoadLocal of a local that is not read through a reference,
          the read of the restriction epoch and the fused member read of the comparison itself.  The local therefore
          holds the hash, and the hash its member, until the comparison, so the HashKeyAccess lowering can read a
          hashdecl member by its slot without a reference (qore_rt_hashdecl_member_peek_slot()) when the member's
          declared type admits no list or hash (the lowering's test).

        QORE_DISABLE_COMPARED_MEMBER_READS=1 disables all three.

        @return false if the analysis was cancelled
    */
    bool findComparedMemberReads(const QoreIRFunction& func);

#ifndef NDEBUG
    //! Asserts that every read in native_local_reads that was lowered has its native value
    /** Called after the function's blocks are lowered, so that it covers the reads used by Phis whose incoming
        values are added after the Phi, and those used in blocks lowered before the defining block.
    */
    void assertNativeLocalReadsUnboxed() const;
#endif

    // Releases the object that the load of a weak-assigned local kept for the call \a inst whose receiver it is
    // (weak_receiver_holds) when the call returns, after its arguments, as the AST interpreter releases the object of a
    // method call; on the exception edge of a call that is no invoke, the cleanup slot releases it as a temporary of
    // the statement.  Returns true if a release was emitted, as releasing can raise an exception.
    //
    // The hold of the read of a foreach variable (conditional_weak_receiver_holds) is released only if the read took
    // one: its flag is tested inline, and the release and the check of its exception are made only then, so that a
    // call on any other value pays a test of the flag only; with \a has_exception (the exception flag of an invoke,
    // computed before the release) the flag is updated after the release, otherwise the exception is checked after
    // it (emitExceptionCheck()); false is returned for such a hold
    bool endWeakReceiverCall(const QoreIRInstruction* inst, llvm::Module& module,
            llvm::Value** has_exception = nullptr);

    // Sets the cleanup slot of the load of a weak-assigned local \a result_id, which holds the value only if the load
    // owns it (\a owned_flag non-zero); a load that is the receiver of a call (\a receiver_hold, with the load of
    // qore_rt_load_local_weak_receiver()) is added to weak_receiver_holds
    void setWeakLoadCleanup(uint32_t result_id, llvm::Value* result, llvm::AllocaInst* owned_flag,
            bool receiver_hold, llvm::Module& module, llvm::Function* llvm_func);

    // Build an entry-block alloca'd array of NaN-boxed args from operands[arg_start..].
    // Sets args_array and nargs.  Returns false on error.
    // If nargs == 0, args_array is set to a null pointer.
    bool buildArgsArray(const QoreIRInstruction* inst, int arg_start,
            llvm::Function* llvm_func, llvm::Value*& args_array, int& nargs,
            std::string& error);

    //! Returns true if AOT code calls the call reference of \a inst (a CallClosureDirect or its invoke form, whose
    //! target is not known) through the call-reference entry of its function first (qore#5578)
    DLLLOCAL bool callRefEntryCallEligible(const QoreIRInstruction* inst) const;

    //! Sets \a facts to the facts that the lowering proves for the arguments of the call \a inst from \a arg_start
    //! from their native representation (qore#9522)
    /** A value that the lowering has as a native int (i64 that is not NaN-boxed), float (double) or bool (i1) is a
        value of that type, and never NOTHING, whatever its facts in the IR say: the IR's local value facts are lost
        across a call whose callee they do not know (a call through a code value), as in a loop that calls a
        closure, while the lowering keeps such a local in its native representation.  An argument without them (a
        NaN-boxed value, a native value whose boxed source is kept, a value with a cleanup slot) has an entry whose
        assigned state is not QoreIRAssignedState::Assigned, and its facts in the IR apply.

        @param inst the call
        @param arg_start the index of the call's first argument in its operands
        @param facts set to one entry per argument
    */
    DLLLOCAL void getLoweredNativeOperandFacts(const QoreIRInstruction* inst, int arg_start,
            std::vector<QoreIRValueFacts>& facts) const;

    //! Returns the facts of a value if its type is known, or nullptr
    /** A store or return leaves out its check or conversion only because of these facts.  The type is known if the
        generated code made or checked the value (store_checked_values), or if the value is held in its native
        representation: as a double, a bool, or an \c i64 that is not recorded as NaN-boxed (nanboxed_values), which
        boxValue() and the stores box as an int.  A native value that was read from a list (native_boxed_sources) is not
        known: boxValue() gives the element itself, whose type is not checked.

        @param value the value
        @param native_facts set to the facts of a native value whose facts in the IR do not describe it as one
    */
    DLLLOCAL const QoreIRValueFacts* getKnownValueFacts(QoreIRValue value, QoreIRValueFacts& native_facts) const;

    //! Emits the call of \a inst through a call-reference entry with no argument or one native argument, if it has
    //! that shape (qore#5578)
    /** Calls qore_rt_call_ref_value_<a>_v1() with the native argument, and if it made no call, the generic call path
        (qore_rt_call_closure_fast()) with the argument boxed in the fallback block, which releases it there; the two
        NaN-boxed results, which the caller owns, are joined.

        @param result set to the joined result, or left nullptr if the call does not have that shape (nothing is emitted)
        @param closure_helpers true if the generic call path is made by qore_rt_call_closure_0() or
        qore_rt_call_closure_1(), as the invoke form of the call makes it, instead of qore_rt_call_closure_fast()

        @return false on error
    */
    DLLLOCAL bool emitScalarCallRefEntryCall(const QoreIRInstruction* inst, llvm::Value* ref_boxed,
            llvm::Module& module, llvm::Function* llvm_func, llvm::Value*& result, std::string& error,
            bool closure_helpers = false);

    //! Emits the call of \a inst through a call-reference entry with no argument or one native argument giving a native
    //! value, when its value is stored into a native local of that kind (qore#5578)
    /** Applies when \a next, the instruction after the call in its block, is the only use of the call's value: a plain
        store into a native int, float or bool local of exactly that type.  Calls qore_rt_call_ref_<r>_<a>_v1(), and
        if it made no call, the generic call path (qore_rt_call_closure_fast()), whose NaN-boxed value is then checked
        and converted with the local's type there, as the store would check and convert it (the value of the kind
        as it is, any other value with qore_rt_coerce_value_by_type_path_aot()), and released; the native values are
        joined, so the store takes a native value, as from a direct call of a native fast entry.

        @param result set to the joined native value, or left nullptr if the call does not have that shape (nothing
        is emitted)
        @param kind set to the kind of the native value

        @return false on error
    */
    DLLLOCAL bool emitNativeStoreCallRefEntryCall(const QoreIRInstruction* inst, const QoreIRInstruction* next,
            llvm::Value* ref_boxed, llvm::Module& module, llvm::Function* llvm_func, llvm::Value*& result,
            BatchCalleeReturnKind& kind, std::string& error);

    //! Emits the call of \a inst through a call-reference entry with NaN-boxed arguments (qore#5578)
    /** Calls qore_rt_call_ref_boxed_v1() and, if it made no call, the generic call path (qore_rt_call_closure_fast())
        with the same arguments, and returns the joined NaN-boxed result, which the caller owns.

        @param arg_cleanups nullptr, or the cleanup slots of the temporaries that the call gives to the callee
        (buildArgCleanupArray()): the helper (qore_rt_call_ref_boxed_given_v1()) releases them in the frame of the call
        that it makes, and the generic call path (qore_rt_call_closure_fast_consume_args()) takes them over otherwise;
        an array that the call gives only when a read through a reference holds its value (nullable_arg_cleanups) is
        tested first, and the call is made as one that gives nothing without it
        @param cleanups_given true if \a arg_cleanups is known to be given (the branch of emitGivenOrPlainCall() that
        gives it)
    */
    DLLLOCAL llvm::Value* emitBoxedCallRefEntryCall(llvm::Value* ref_boxed, llvm::Value* args_array, int nargs,
            llvm::Value* arg_cleanups, llvm::Module& module, llvm::Function* llvm_func, bool cleanups_given = false);

    //! Returns the entry-block slot of the result of a call through a call-reference entry
    DLLLOCAL llvm::AllocaInst* getCallRefEntryResultSlot(llvm::Function* llvm_func);
    //! the slot of getCallRefEntryResultSlot(), or nullptr
    llvm::AllocaInst* callref_entry_result_slot = nullptr;
    //! Returns the entry-block slot that owns the value that the conversion of the generic call's value in
    //! emitNativeStoreCallRefEntryCall() gives, which is released at once
    DLLLOCAL llvm::AllocaInst* getCallRefEntryCoerceCleanupSlot(llvm::Function* llvm_func);
    //! the slot of getCallRefEntryCoerceCleanupSlot(), or nullptr
    llvm::AllocaInst* callref_entry_coerce_cleanup_slot = nullptr;

    // Emit the assigned branch of an argument-taking string pseudo-method
    // whose statically typed operands may still contain NOTHING.  Leaves the
    // builder on the generic fallback block when a fast path was emitted.
    llvm::Value* emitGuardedStringPseudoFastPath(const QoreIRInstruction* inst,
            QoreIRIntrinsic intrinsic, bool pseudo,
            bool base_known_string, bool base_assigned_string,
            bool arg0_known_string, bool arg0_assigned_string,
            bool arg0_assigned_int, bool arg1_assigned_int,
            llvm::Value* base_boxed, llvm::Module& module,
            llvm::Function* llvm_func, llvm::BasicBlock*& fast_end,
            llvm::BasicBlock*& merge_block, bool& result_needs_cleanup,
            std::string& error);

    // Collect fast-entry arguments without eagerly boxing native values.  When
    // a runtime fallback is possible, args_array is allocated but native slots
    // are populated only on the fallback edge.
    bool buildAotFastEntryArgs(const QoreIRInstruction* inst, int arg_start,
            llvm::Function* llvm_func, const BatchCalleeInfo& callee_info,
            bool needs_fallback_array, llvm::Value*& args_array, int& nargs,
            std::vector<llvm::Value*>& raw_args,
            std::vector<uint32_t>& raw_arg_ids,
            std::vector<llvm::Value*>& boxed_args, std::string& error,
            int operand_count = -1);

    // Build an entry-block alloca'd array of cleanup slot pointers for
    // operands[arg_start..].  The runtime uses this to clear consumed
    // call-argument temporaries after callee parameter instantiation.
    // With given_slots, the cleanup slots of the temporaries that the call gives are returned in it by argument
    // (nullptr for an argument whose slot is not given or is the slot of a read through a reference).
    DLLLOCAL llvm::Value* buildArgCleanupArray(const QoreIRInstruction* inst, int arg_start,
            llvm::Function* llvm_func, int nargs, bool& has_cleanup,
            int borrowed_prefix = 0, std::vector<llvm::Value*>* given_slots = nullptr);

    //! Releases the arguments given to a direct fast-entry call in the frame of the call
    /** With an exception pending, \a boxed_value, the boxed value of the call (nullptr for a native result or none),
        is released first (qore_rt_clear_given_arg_cleanups_value()), as the AST interpreter releases the value of a
        return that an exception follows before the parameters, in the callee's frame (#6039, #9689).

        @return the value that takes the place of \a boxed_value (NOTHING if an exception is pending), or nullptr if
        \a boxed_value is nullptr
    */
    llvm::Value* emitArgCleanupClear(llvm::Module& module,
            llvm::Value* arg_cleanups, int nargs,
            bool callee_proven_nothrow, llvm::Value* boxed_value);
    //! Emits the call of a call that gives argument slots with \a given, and when buildArgCleanupArray() gave no
    //! array because no slot of a read through a reference holds its value, the call of a call that gives nothing
    //! with \a plain, branched on the array at run time; returns the call's value (issue #6262)
    llvm::Value* emitGivenOrPlainCall(llvm::Value* arg_cleanups, const std::function<llvm::Value*()>& given,
            const std::function<llvm::Value*()>& plain);
    //! emitArgCleanupClear() for an array that is not null
    llvm::Value* emitArgCleanupClearIntern(llvm::Module& module,
            llvm::Value* arg_cleanups, int nargs,
            bool callee_proven_nothrow, llvm::Value* boxed_value);

    // Returns true if a local can be lazily reloaded from the runtime stack.
    bool canReloadLocalFromRuntime(const void* key, bool honor_reload_exempt = true) const;

    // Per-function epoch helpers for lazy local-cache invalidation.
    llvm::AllocaInst* getOrCreateLocalReloadEpoch(llvm::Function* llvm_func);
    llvm::AllocaInst* getOrCreateLocalValidEpoch(const void* key,
            llvm::Function* llvm_func);
    void markLocalCacheFresh(const void* key, llvm::Function* llvm_func);
    //! Releases compiler-held duplicate owners before a dynamic local string append; returns the left operand of the
    //! += helper: \a lhs, or the reference that the local holds, through which the operation is made (qore#7421)
    llvm::Value* prepareAutoLocalStringAppend(const QoreIRInstruction& inst, llvm::Value* lhs, llvm::Module& module,
        llvm::Function* llvm_func);
    //! returns the i1 that is true if the local of the generic += \a inst paired with its store holds a reference,
    //! read from its reference flag once, or nullptr if the local cannot hold one (auto_add_reference_flags, qore#7421)
    llvm::Value* autoAddHoldsReference(const QoreIRInstruction& inst, llvm::Function* llvm_func);
    //! emits the paired store \a inst of a generic += of an untyped local: it stores nothing if the operation was made
    //! through a reference that the local holds (QoreIRInstruction::paired_auto_add_store, qore#7421)
    bool lowerPairedAutoAddStore(const QoreIRInstruction* inst, llvm::Value* holds_ref, llvm::Function* llvm_func,
        llvm::Module& module, std::string& error, const QoreIRInstruction* next);
    // true while lowerPairedAutoAddStore() emits the store itself
    bool lowering_paired_auto_add_store = false;
    //! the instruction (not an Invoke) being lowered if it runs code of the AST interpreter that can assign a local
    //! (qore_llvm_inst_runs_local_writing_ast()): its exception checks reload the cached locals first, so that the
    //! exception path, whose handlers can read the locals, sees the values that the code stored
    const QoreIRInstruction* local_writing_ast_inst = nullptr;

    //! Emits the copy-on-write string append of \a inst (string.append.cow, or the invoke made for it in a try block)
    /** A paired local append (QoreIRInstruction::string_append_local_cow) of a local that only native code holds
        appends to the local's string through its storage, and the runtime stack's local is released by the compiler
        before the append, so that the helper sees the string as unique if no other variable holds it.  The helpers
        leave the local unchanged if the append raises an exception.

        @param use_in_place the append is marked in place (QoreIRInstruction::string_append_in_place)
        @param borrowed set to true if the result is the local's own value, which is not released
        @return the result of the append, or nullptr with \a error set
    */
    llvm::Value* emitStringAppendCow(const QoreIRInstruction* inst, llvm::Value* lhs_boxed, llvm::Value* rhs_boxed,
            bool use_in_place, llvm::Module& module, llvm::Function* llvm_func, bool& borrowed, std::string& error);
    // Marks the cache of a local stale, so that the next ensureLocalCacheFresh() reloads it from the runtime stack
    // on every path (see clearLocalCachedValue())
    void markLocalCacheStale(const void* key, llvm::Function* llvm_func);
    //! Marks the cache of a top-level local stale if user code has run in the thread since the cache was last read
    /** A function, a method or a destructor can change a top-level local without a reference to it, and it does not run
        only in calls, which raise the epoch, but also in a member gate, a user iterator, the initializer of a member or
        a release (qore#9912).  Without effect for any other local
    */
    void markTopLevelCacheStaleIfUserCodeRan(const void* key, llvm::Module& module, llvm::Function* llvm_func);
    void ensureLocalCacheFresh(const void* key, llvm::Module& module,
            llvm::Function* llvm_func);

    // Invalidate all reloadable local variable allocas. Called after calls that
    // can modify locals through the Qore runtime stack; actual reloads are lazy.
    void reloadAllLocalsFromRuntime(llvm::Module& module, llvm::Function* llvm_func,
            bool honor_reload_exempt = true, bool eager = false);
    void invalidateLocalsForCallee(const BatchCalleeInfo& info,
            llvm::Module& module, llvm::Function* llvm_func,
            bool honor_reload_exempt = true);

    // Phase 5b: Emit inline LLVM fast-path for .any comparisons (EqAny/NeAny/etc).
    // Type-checks operands for int-vs-int and float-vs-float, falls back to helper for mixed types.
    llvm::Value* emitAnyCmpFastPath(llvm::CmpInst::Predicate int_pred,
            llvm::CmpInst::Predicate float_pred, int opcode,
            const QoreIRInstruction* inst,
            llvm::Value* lhs, llvm::Value* rhs,
            llvm::Function* llvm_func, llvm::Module& module, bool native_result = false);

    // Emit inline LLVM fast-path for .any compound assignments (AddAssignAny/SubAssignAny/etc).
    // Type-checks operands for int+int and float+float, falls back to helper for mixed types.
    // For AddAssignAny (handle_nothing=true), returns rhs if lhs is NOTHING.
    llvm::Value* emitAnyCompoundAssignFastPath(llvm::Instruction::BinaryOps int_op,
            llvm::Instruction::BinaryOps float_op, const char* slow_helper,
            const QoreIRInstruction* inst,
            llvm::Value* lhs, llvm::Value* rhs,
            llvm::Function* llvm_func, llvm::Module& module, bool handle_nothing);

    // Emit inline LLVM fast-path for lvalue compound assignments (AddAssignLValue, etc.).
    // Loads the current lvalue value, checks NOTHING (for AddAssignLValue only), then
    // checks INT48+INT48 and float+float for native arithmetic, falling back to
    // qore_rt_lvalue_binary for complex types.  The loaded value is decref'd after use.
    // int_op/float_op may be omitted (pass -1) for ops like div/mod that should skip the
    // fast path.  handle_nothing should be true only for AddAssignLValue.
    llvm::Value* emitLValueCompoundAssignFastPath(
            const QoreIRInstruction* inst,
            llvm::Value* val_boxed, llvm::Value* lv_bits_or_slot,
            int int_op, int float_op,
            bool handle_nothing,
            llvm::Function* llvm_func, llvm::Module& module);

    // Emit inline LLVM fast-path for .any bitwise compound assignments (AndAssignAny/etc).
    // Type-checks operands for int+int, falls back to qore_rt_binary_op for non-int types.
    llvm::Value* emitAnyBitwiseFastPath(llvm::Instruction::BinaryOps int_op,
            const char* slow_helper, int opcode,
            const QoreIRInstruction* inst,
            llvm::Value* lhs, llvm::Value* rhs,
            llvm::Function* llvm_func, llvm::Module& module);

    // Emit inline LLVM fast-path for .any unary operations (UnaryMinusAny/UnaryPlusAny).
    // Type-checks operand for int or float, falls back to qore_rt_unary_op for other types.
    // is_minus=true for UnaryMinusAny, false for UnaryPlusAny.
    llvm::Value* emitAnyUnaryFastPath(bool is_minus, int opcode,
            const QoreIRInstruction* inst,
            llvm::Value* operand, llvm::Function* llvm_func, llvm::Module& module);

    //! returns true if an operand of the comparison can be a buffer, whose comparison gives a buffer (qore#6160)
    bool comparisonOperandsMayBeBuffers(const QoreIRInstruction* inst) const;

    // Emit inline LLVM fast-path for CmpAny (spaceship operator).
    // Type-checks operands for int+int and float+float, falls back to qore_rt_comparison_op.
    // Returns boxed int (-1, 0, or 1).
    llvm::Value* emitAnyCmpSpaceshipFastPath(const QoreIRInstruction* inst,
            llvm::Value* lhs, llvm::Value* rhs,
            llvm::Function* llvm_func, llvm::Module& module);

    // Emit inline LLVM fast-path for EqHard/NeHard (=== and !==).
    // Fast-path: if bits are equal and not a float → return true/false
    // For floats with equal bits, check NaN (NaN !== NaN).
    // is_eq=true for EqHard (===), false for NeHard (!==).
    // An exception that the helper raises (it returns NOTHING then) branches to the instruction's exception target,
    // which is the handler of a try block for a comparison in one (qore#7904)
    llvm::Value* emitHardEqualityFastPath(bool is_eq, const QoreIRInstruction* inst, llvm::Value* lhs,
            llvm::Value* rhs, llvm::Function* llvm_func, llvm::Module& module);

    //! Emits the loop of a native fold over the elements after the first one, in parts with the check of
    //! emitElementLimitCall() between them: the first ends after 100 elements, the others after a multiple of 1000
    /** @param label the prefix of the names of the blocks
        @param point the point of the check
        @param size the number of elements, at least 2 when \a part_bb is entered
        @param initial the accumulator after the first element
        @param part_bb the block that starts a part, which the caller branches to from \a init_end
        @param done_bb the block that is entered when all elements have been taken
        @param init_end the block that ends the code of the first element
        @param part_end set to the block that branches to \a done_bb
        @param step emits the code of an element, given the accumulator and the number of elements taken before it, and
        returns the next accumulator

        @return the accumulator in \a part_end
    */
    llvm::Value* emitElementParts(llvm::Module& module, llvm::Function* llvm_func, const QoreIRInstruction* inst,
            const char* label, QoreIRCancelPoint point, llvm::Value* size, llvm::Value* initial,
            llvm::BasicBlock* part_bb, llvm::BasicBlock* done_bb, llvm::BasicBlock* init_end,
            llvm::BasicBlock*& part_end, const std::function<llvm::Value*(llvm::Value*, llvm::Value*)>& step);
    //! Emit a fold loop over a list, iterating backwards for FoldrDiff.
    //! @param inst the IR instruction (for result id + operand)
    //! @param module LLVM module
    //! @param llvm_func LLVM function
    //! @param label block name prefix (e.g., "foldl_sum")
    //! @param is_float true for float element access, false for int
    //! @param identity_val initial accumulator for identity-init opcodes (sum→0, prod→1);
    //!        nullptr for first-element-init opcodes (diff/min/max)
    //! @param accumulate lambda (acc, elem) → new_acc
    //! @param error error string for reporting
    //! @return true on success
    bool emitFoldLoop(const QoreIRInstruction* inst, llvm::Module& module,
            llvm::Function* llvm_func, const char* label, bool is_float,
            llvm::Value* identity_val,
            std::function<llvm::Value*(llvm::Value*, llvm::Value*)> accumulate,
            std::string& error);

    //! Ends a fold loop that starts with an element: boxes the result, and gives NOTHING for an empty list (qore#9869)
    //! @param inst the IR instruction (for result id)
    //! @param llvm_func LLVM function
    //! @param label block name prefix
    //! @param is_float true if the result is a float, false for an int
    //! @param empty_bb the block that an empty list comes from; it branches to exit_bb
    //! @param box_bb the block that a result comes to; it has no instruction yet
    //! @param exit_bb the block after the loop; it has no instruction yet
    //! @param results the native results with the blocks that they come from, which branch to box_bb
    void finishFoldLoop(const QoreIRInstruction* inst, llvm::Function* llvm_func, const char* label, bool is_float,
            llvm::BasicBlock* empty_bb, llvm::BasicBlock* box_bb, llvm::BasicBlock* exit_bb,
            std::initializer_list<std::pair<llvm::Value*, llvm::BasicBlock*>> results);

    enum class FusedMapMode {
        Scale,
        Square,
        Offset,
    };

    //! Emit an AOT-native fused map/fold loop without an intermediate list.
    bool emitFusedMapFoldLoop(const QoreIRInstruction* inst, llvm::Module& module,
            llvm::Function* llvm_func, const char* label, bool is_float,
            bool product, FusedMapMode map_mode, std::string& error);

    //! Inline a small callee's IR directly into the caller's LLVM function
    //! Phase 3: Aggressive inlining for ≤20 instruction callees
    //! @param callee_ir the QoreIRFunction to inline
    //! @param call_inst the calling instruction (for operands and result ID)
    //! @param llvm_func the caller's LLVM function
    //! @param module LLVM module for helper functions
    //! @param error error string for reporting
    //! @return LLVM value representing the inlined call result, or nullptr on error
    llvm::Value* emitInlinedCallee(const QoreIRFunction& callee_ir,
            const QoreIRInstruction* call_inst, llvm::Function* llvm_func,
            llvm::Module& module, std::string& error);
};

// qore_ir_return_needs_coercion(), qore_ir_return_value_needs_conversion(),
// qore_ir_nothing_return_needs_filter() and qore_ir_function_returns_pass_through() are declared in QoreIRAnalysis.h

#endif
