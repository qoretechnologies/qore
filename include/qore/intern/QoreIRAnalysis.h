/* -*- indent-tabs-mode: nil -*- */
/*
    QoreIRAnalysis.h

    Qore Programming Language

    Copyright (C) 2003 - 2026 Qore Technologies, s.r.o.

    This source is released under the MIT license; see README-LICENSE.
*/

#ifndef _QORE_INTERN_QOREIRANALYSIS_H
#define _QORE_INTERN_QOREIRANALYSIS_H

#include <qore/intern/QoreIR.h>

#include <functional>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

using QoreIRValueVisitor = std::function<void(QoreIRValue)>;
using QoreIRBlockVisitor = std::function<void(QoreIRBasicBlock*)>;

class VarRefNode;

//! Extracts the base VarRefNode from an lvalue expression (plain varref, member, index, etc.), or nullptr
DLLLOCAL const VarRefNode* extractLValueBaseVarRef(const QoreValue& lvalue);

//! Visit every SSA operand exactly once, including dedicated instruction fields.
//! @param inst instruction whose operands are visited
//! @param visitor callback invoked once per operand
//! @param check_count optional shared cooperative-cancellation counter
//! @param operation cancellation operation name when @a check_count is provided
//! @return false when cancellation was requested
bool qore_ir_visit_value_operands(const QoreIRInstruction& inst, const QoreIRValueVisitor& visitor,
    size_t* check_count = nullptr, const char* operation = nullptr);

//! Keeps in \a params (LocalVar*, as void*; the parameters that the caller of the function found fit) those whose every
//! use is a read that cannot tell a container with a complex type from a plain one (qore#8015, step 2b)
/** The values loaded from a parameter (LoadLocal) may be used only as the container of a list size or element read, a
    hash key read, keys, elements, exists, a truth test, a size or empty test (and first or last of a list) by a pseudo
    method with an intrinsic, a foreach source, or released without being read; a use in a Phi, a call, a return, a store,
    a copy, a cast, a type test, a generic method call or any other instruction, or as another operand than the first,
    removes the parameter.  Deny by default: the walk visits every operand of every instruction, the dedicated fields
    (qore_ir_visit_value_operands()), the incoming values of a Phi and the lists of values that a fold's exit releases.
    @return false when cancellation was requested (the parameters are then all removed)
*/
DLLLOCAL bool qore_ir_collect_insensitive_read_params(const QoreIRFunction& func,
        std::unordered_set<const void*>& params);

//! Returns the work of the passes of a lowered function, in the units of QorePendingRequestHold
/** The instructions, the blocks and the locals (with the parameters) of the function and of the functions of its
    on_block_exit handlers: the time of the passes depends on all of them.

    @param limit the count ends once it is over this value, so that it takes little time for a large function
*/
DLLLOCAL size_t qore_ir_get_pass_work(const QoreIRFunction& func, size_t limit);

//! Marks a sole-consumer load, generic += and store back to the same untyped local: auto, any or auto! (qore#6279).
//! The marks are always made in the whole function (qore#9787).
DLLLOCAL void qore_ir_mark_auto_string_appends(QoreIRFunction& func);

//! Visit every normal control-flow successor exactly once.
//! @param inst control-flow instruction whose successors are visited
//! @param visitor callback invoked once per successor
void qore_ir_visit_successors(const QoreIRInstruction& inst, const QoreIRBlockVisitor& visitor);

//! Returns the returns of the try block of the try statement whose catch block an exception at an instruction whose
//! exception target is \a target reaches first, if any (QoreIRFunction::catch_interrupted_returns, #6074)
/** Searches the exception path from \a target, breadth first, for the first CatchException; nullptr if there is none
    (the exception leaves the function), an empty list if its try block has no interrupted returns.
*/
DLLLOCAL const std::vector<uint32_t>* qore_ir_exception_catch_returns(const QoreIRFunction& func,
        const QoreIRBasicBlock* target);

//! Returns true for a release that only runs once a functional operator's loop has ended on an exception
/** A ReleaseOwnedTemp of the exception cleanup of a functional operator (QoreIRInstruction::exception_cleanup_release):
    a value that it releases and that a Phi or a container took over is released there through its new owner, so the
    release is not a use that keeps the value from being taken over (qore#5830)
*/
static inline bool qore_ir_is_exception_only_release(const QoreIRInstruction& inst) {
    return inst.exception_cleanup_release && inst.opcode == QoreIROpcode::ReleaseOwnedTemp;
}

//! Visits the paths of the debugger's flow requests of a block (QoreIRDebugFlowTargets, #6200, #6201)
/** Each edge leaves the block from inside it, not at its end: \a visitor gets the position of the edge, the index of
    the instruction before which it leaves (that of a step event, or the one after a ScopeExit, see
    qore_ir_debug_flow_after()), and the block that the request enters, which has the block as its only predecessor.
    Each target is visited once: each path of an event has an entry block of its own, which the requests of the event
    with that path share (QoreIRDebugFlowTargets::targets()).
*/
template <typename F>
void qore_ir_visit_debug_flow_targets(const QoreIRBasicBlock& block, F&& visitor) {
    for (size_t i = 0; i < block.instructions.size(); ++i) {
        const QoreIRInstruction* inst = block.instructions[i].get();
        if (const QoreIRDebugFlowTargets* flow = qore_ir_debug_flow_targets(inst)) {
            size_t pos = qore_ir_debug_flow_after(inst) ? i + 1 : i;
            for (QoreIRBasicBlock* target : flow->targets()) {
                if (target) {
                    visitor(pos, target);
                }
            }
        }
    }
}

//! Visits the paths of the debugger's flow requests that leave a block before each of its instructions, for an
//! analysis that walks the instructions of the block in order (see qore_ir_visit_debug_flow_targets())
/** visit() is called for each instruction before the analysis takes it: the visitor gets the targets of the edges that
    leave before it, which have the state of the analysis then (those of a step event at the instruction, and those of
    a ScopeExit before it, which leave after the ScopeExit; a ScopeExit is never the last instruction of its block)
*/
class QoreIRDebugFlowCursor {
public:
    template <typename F>
    void visit(const QoreIRInstruction* inst, F&& visitor) {
        if (pending) {
            for (QoreIRBasicBlock* target : pending->targets()) {
                if (target) {
                    visitor(target);
                }
            }
            pending = nullptr;
        }
        if (const QoreIRDebugFlowTargets* flow = qore_ir_debug_flow_targets(inst)) {
            if (qore_ir_debug_flow_after(inst)) {
                pending = flow;
                return;
            }
            for (QoreIRBasicBlock* target : flow->targets()) {
                if (target) {
                    visitor(target);
                }
            }
        }
    }

private:
    const QoreIRDebugFlowTargets* pending = nullptr;
};

struct QoreIRControlFlowGraph {
    //! Build reachability, predecessor, successor, and dominator information.
    //! @param func lowered IR function to analyze
    //! @param include_exception_edges include instruction exception-handler edges in the graph
    //! @param code if not null, the graph is that of the code of the function, without the paths of the debugger's
    //! flow requests (QoreIRCodeBlocks): its block ids are those of the blocks of \a code
    //! @param may_cancel if false, a cancellation of the thread does not stop the construction (\a cancelled is then
    //! never set); for a caller that needs the graph for the function to be correct, not only for an optimization
    explicit QoreIRControlFlowGraph(const QoreIRFunction& func, bool include_exception_edges = false,
        const QoreIRCodeBlocks* code = nullptr, bool may_cancel = true);

    //! @param dominator candidate dominator block ID
    //! @param block candidate dominated block ID
    //! @return true if @p dominator dominates @p block; false for every block of a graph that was cancelled
    bool dominates(size_t dominator, size_t block) const;

    std::vector<QoreIRBasicBlock*> blocks;
    std::unordered_map<const QoreIRBasicBlock*, size_t> block_ids;
    std::vector<std::vector<size_t>> successors;
    std::vector<std::vector<size_t>> predecessors;
    //! Immediate dominator block ID for each block in the dominator tree (SIZE_MAX if not in tree; idom[0] == 0)
    std::vector<size_t> idom;
    //! Dominator-tree DFS entry/exit timestamps (1-based; 0 for blocks outside the dominator tree)
    std::vector<size_t> dom_tin;
    std::vector<size_t> dom_tout;
    std::vector<uint8_t> reachable;
    //! The step event whose flow request enters a block (see qore_ir_visit_debug_flow_targets())
    struct DebugFlowSource {
        //! the block of the step event
        size_t block = SIZE_MAX;
        //! the index of the step event's instruction in its block
        size_t index = SIZE_MAX;
    };
    //! for each block, the step event whose flow request enters it, if any; empty if the function has no such
    //! edges
    /** The edge is in \a successors and \a predecessors as any other, with the block of the event as the only
        predecessor of its target, but it leaves the block at the event: a forward analysis gives the target the state
        before the event's instruction, and a backward analysis takes what is live at the target as live at the event
        (#6201).
    */
    std::vector<DebugFlowSource> debug_flow_sources;
    //! 1 for each block that is the exception target of an instruction (or of a throw) of a block that runs: a handler
    //! entry, which control can enter in the middle of any block that it handles, whatever the graph's edges
    std::vector<uint8_t> exception_entry;
    //! 1 for each block that runs only through exception edges: not in \a reachable (always 0 with exception edges)
    /** A forward dataflow over a graph without exception edges skips the blocks that are not reachable, so it never
        computes the state at the end of one of these blocks; at a join that one of them flows into (the block after
        a try statement, which the end of its catch block flows into) it must either compute that state, as the
        in-place mutation analyses do from the states at the instructions that throw to the handler, or assume
        nothing from it (issue #6334), while a predecessor that does not run at all can be ignored.
    */
    std::vector<uint8_t> exception_only;
    bool cancelled = false;

    //! Returns the only successor of \a block other than the paths of the debugger's flow requests at its step
    //! events, or SIZE_MAX if it has none or more than one
    size_t getOnlyNormalSuccessor(size_t block) const {
        size_t only = SIZE_MAX;
        for (size_t successor : successors[block]) {
            if (getDebugFlowSource(successor)) {
                continue;
            }
            if (only != SIZE_MAX) {
                return SIZE_MAX;
            }
            only = successor;
        }
        return only;
    }

    //! Returns the step event whose flow request enters \a block, or nullptr if no flow request enters it
    const DebugFlowSource* getDebugFlowSource(size_t block) const {
        if (block >= debug_flow_sources.size() || debug_flow_sources[block].block == SIZE_MAX) {
            return nullptr;
        }
        return &debug_flow_sources[block];
    }
};

//! Answers whether a block of a function can reach any of a set of blocks without passing a given block
/** The control-flow edges are the normal successors and the exception targets of the instructions (a throw's too).
    The strongly connected components of the graph are computed once (iteratively, in linear time); Tarjan's algorithm
    finishes a component after every component that it reaches, so a block of a component that finished later than
    the start's cannot be reached from it, which answers the common case - the uses of an operator's accumulator in its
    loop, and the operator's final block after the loop - in constant time; only a block of the start's own component
    (an operator in an enclosing loop) needs a walk, which stays within the component, and a block of a component that
    finished earlier a walk of the function.

    Built without check points: the IR interpreter caches the results of its analysis for every thread that runs the
    function, so they must not depend on a cancellation pending in the thread that computes them
*/
class QoreIRBlockReachability {
public:
    explicit QoreIRBlockReachability(const QoreIRFunction& func);

    //! returns true if \a from reaches a block of \a targets through a path of at least one edge that does not pass
    //! \a avoid (a path that comes back to \a from counts)
    bool reachesAnyAvoiding(const QoreIRBasicBlock* from, const QoreIRBasicBlock* avoid,
            const std::vector<const QoreIRBasicBlock*>& targets) const;

private:
    std::unordered_map<const QoreIRBasicBlock*, uint32_t> block_ids;
    std::vector<std::vector<uint32_t>> successors;
    //! the component of each block: the order in which Tarjan's algorithm finished it
    std::vector<uint32_t> component;
};

struct QoreIRNaturalLoop {
    size_t header = 0;
    size_t preheader = 0;
    std::vector<size_t> blocks;
};

//! Find natural loops with a unique unconditional preheader.
//! @param cfg control-flow graph to analyze
//! @return natural loops ordered from smallest to largest
std::vector<QoreIRNaturalLoop> qore_ir_find_natural_loops(const QoreIRControlFlowGraph& cfg);

//! Decides the release checks of functional loop bodies (pending CheckExceptions, see QoreIRReleaseCheck; qore#6072)
/** The lowering emits one after each container, at the start of each call's continuation and after the Phis of each
    block in the body of a functional loop, with the value whose release it checks as its operand, and one at the
    loop's back-edge.  A check is removed when its value cannot hold an object (a monotone data-flow analysis over the
    value facts, local types, resolved variants' return types and opcodes), when a ListAppendElement with the same
    handler follows it past instructions that cannot observe the exception, or, at a back-edge, when such an append
    precedes it, or when no value of the back-edge's loop can hold an object.  A kept check of a container's value gives
    the container its handler and becomes QoreIRReleaseCheck::Kept (native code emits nothing for it); one of a call's
    or a Phi's value becomes QoreIRReleaseCheck::Native (native code checks the sink there); the operands are cleared.
    Decided checks are left alone, so running it again changes nothing.  A loop of values that cannot hold an object
    gets no check, and a map of objects whose elements are appended none per element.

    @return the number of instructions removed
*/
size_t qore_ir_prune_release_checks(QoreIRFunction& func);

//! Returns the values that a call takes as an argument and that a later execution of the call uses again.
/** A call that consumes an argument releases it when the call returns (see design/temporary-lifetime.md); that is
    only correct if the argument is defined again for each execution of the call.  Neither the static use count nor
    the temp scope of the defining instruction tells: loop-invariant code motion moves a read of a variable that the
    loop does not write to the preheader of the loop and keeps the temp scope of the statement in the loop body that
    it came from, so a value defined once before the loop has one use, in the temp scope of a call that runs on every
    iteration.  Such an argument is defined in another block than the call, and the call's block can run again
    without the defining block running in between: the next execution of the call uses the value again, and no
    execution of the call may release it.

    The control-flow edges are the normal successors and the exception edges (an instruction's or a throw's
    exception target), so a loop that a catch handler continues is seen as well.  A block can only run again through
    a cycle of its strongly connected component, so only calls in a cycle are considered; an argument defined outside
    the call's component is reused, and one defined inside it is reused if a search within the component finds a
    cycle through the call's block that avoids the defining block.

    The result is a property of the function that its callers cache (QoreIRFunction::interpreter_reused_call_args),
    so it must not depend on the thread that computes it: the IR interpreter runs the analysis without check points
    (\a check_count null), as buildValueUseCounts(); native code polls cancellation and fails the compilation if it
    is requested.

    @param func the IR function
    @param reused set to a flag for each value id (QoreIRFunction::max_value_id + 1 entries): non-zero for a value
    that a call takes as an argument (an operand from qore_ir_call_arg_start() on) and that a later execution of the
    call can use again without the value being defined again; not to be used if the function returns false
    @param check_count the shared cooperative-cancellation counter, or null to run without check points

    @return true if the analysis completed, false if cancellation was requested (only with \a check_count)
*/
bool qore_ir_find_reused_call_args(const QoreIRFunction& func, std::vector<uint8_t>& reused, size_t* check_count);

//! Returns true for the plain release of a temporary: it releases what the value's slot still holds, if anything
/** An operation that takes the value over leaves the slot empty, so that the release after it finds nothing.
*/
static inline bool qore_ir_is_plain_temp_release(const QoreIRInstruction& inst) {
    return inst.opcode == QoreIROpcode::ReleaseOwnedTemp && inst.operands.size() == 1 && !inst.element_type;
}

//! Finds the operands of += that the operation takes over although their release follows it
/** += takes its operand over, or gives its reference to an lvalue without a value, when it is the operand's only use
    (qore#7342).  The release of the operand at the end of the operator (qore#10035), for an lvalue that had a value,
    is not such a use (see qore_ir_is_plain_temp_release()).

    @param func the IR function
    @param operands set to the ids of the values that one += uses as its operand and that only plain releases use
    otherwise; not to be used if the function returns false
    @param check_count the shared cooperative-cancellation counter, or null to run without check points

    @return true if the analysis completed, false if cancellation was requested (only with \a check_count)
*/
bool qore_ir_find_released_add_operands(const QoreIRFunction& func, std::unordered_set<uint32_t>& operands,
        size_t* check_count);

//! Finds single-use invoke results stored into a direct local on the invoke's sole normal continuation edge.
/** A plain release of the result (see qore_ir_is_plain_temp_release()) is not a use.
*/
bool qore_ir_find_invoke_store_moves(const QoreIRFunction& func, std::unordered_set<uint32_t>& moves,
    size_t* check_count);

//! Marks each LoadLocal directly followed by the CheckCallTarget of its value (QoreIRInstruction::
//! fused_call_target_check): the interpreter then makes the check in the load, without the dispatch of the check
/** Run on the final IR of a function that the interpreter executes; the instructions themselves are unchanged, so
    native code generation ignores the mark.  Returns the number of loads marked (issue #5784).
*/
size_t qore_ir_fuse_call_target_checks(QoreIRFunction& func);

//! Returns @a next if it is the call that makes the check of its target @a check (a CheckCallTarget) when the check is
//! fused into it (see qore_ir_fuse_call_target_checks()): the method call of the same expression; otherwise nullptr
/** Native code generation, which does not fuse the checks, takes the arguments of the call for the check after them
    from it (issue #5824).
*/
const QoreIRInstruction* qore_ir_call_of_target_check(const QoreIRInstruction* check, const QoreIRInstruction* next);

//! Moves the debugger's step event of each statement whose first instruction is a fused local int operation into the
//! operation
/** Run on the final IR of a function lowered for the IR interpreter and the JIT with the debugger's step events
    (QoreIRFunction::source_dpgm_addr): a QoreIROpcode::DebugStatement instruction directly followed by an
    IncrementLocalInt or AddAssignLocalInt instruction of int locals that only the IR uses, which cannot raise an
    exception, is removed from its block and kept by the operation (qore_ir_folded_debug_step()), which makes the event
    before the operation, as the instruction did, in both tiers.  The operation is the first instruction of the
    statement, which can have more: `i += 1;` is then one instruction, as without the debugger's events, and
    `x = ++i;` or `if (++i > n)` have one instruction less.  The exception path of the event becomes the operation's
    exception target, which the operation itself does not use, so that the edges of the function's blocks are
    unchanged.  Not run on the IR of AOT code, whose debug IR is serialized with its DebugStatement instructions.
    Returns the number of events moved.
*/
size_t qore_ir_fold_debug_statements(QoreIRFunction& func);

//! Keeps source statement ends as debugger metadata on the instruction after them, after optimization.
void qore_ir_compact_source_statement_ends(QoreIRFunction& func);

struct QoreIROptimizationStats {
    size_t loops_analyzed = 0;
    size_t instructions_hoisted = 0;
    size_t scalar_loads_forwarded = 0;
    size_t local_value_facts_refined = 0;
    size_t dense_list_facts_refined = 0;
    size_t dense_identity_map_joins_elided = 0;
    size_t native_local_loads_promoted = 0;
    size_t native_local_stores_eliminated = 0;
    size_t scalar_expressions_eliminated = 0;
    size_t fixed_lists_scalarized = 0;
    size_t fixed_hashes_scalarized = 0;
    size_t scalar_list_queries_folded = 0;
    size_t typed_foreach_loops = 0;
    size_t constant_branches_folded = 0;
    size_t unreachable_blocks_pruned = 0;
    size_t borrowed_list_reads = 0;
    size_t bounded_typed_list_reads = 0;
    size_t bounded_boxed_direct_reads = 0;
    size_t in_place_list_pushes = 0;
    size_t in_place_string_appends = 0;
    size_t pure_calls_folded = 0;
    size_t pure_calls_commoned = 0;
    size_t redundant_phis_eliminated = 0;
    //! the checks of return values (CheckReturnValue) removed because the value facts prove them
    size_t return_checks_elided = 0;
    //! the rebuilt constant containers loaded by reference because they are only read (qore#5977)
    size_t constant_containers_loaded = 0;
};

//! Where the values produced by compile-time folding are consumed.
enum class QoreIRFoldTarget : unsigned char {
    //! the folded value is observed by the process that computed it (interpreter and JIT), so
    //! @ref QCF_PURE is enough
    Runtime,
    //! the folded value is written into an AOT image that runs on other hosts, so @ref QCF_PURE
    //! must be accompanied by @ref QCF_HOST_PORTABLE
    Image,
};

//! Everything compile-time folding needs beyond the function itself.
struct QoreIRFoldContext {
    //! where the folded values are consumed; the default is the conservative AOT-image answer, so
    //! a caller that folds for its own process must say so explicitly
    QoreIRFoldTarget target = QoreIRFoldTarget::Image;
    //! program context used to evaluate a call at compile time
    /** AOT lowering must supply this: neither the IR function nor the call instruction carries a
        program there.  When null the folder falls back to the call instruction's program and then
        to the current thread's program, which is what the interpreter and JIT paths have. */
    QoreProgram* pgm = nullptr;
};

//! Conservative interprocedural effects used to preserve caller-side caches.
struct QoreIRFunctionEffectSummary {
    bool may_invalidate_external_caches = true;
    //! True when the callee can change a runtime local visible to its caller.
    //! This is narrower than may_invalidate_external_caches: writes to proven
    //! non-reference globals remain externally visible but cannot rebind a
    //! caller local.
    bool may_modify_runtime_locals = true;
    //! Exact runtime locals modified when may_modify_runtime_locals is false.
    //! Pointer identities are valid within one IR/JIT/AOT compilation group.
    std::vector<const void*> modified_runtime_locals;
    //! True if every return of the code of the function (QoreIRCodeBlocks) has a value that is not NOTHING
    bool never_returns_nothing = false;
    //! True for parameters whose value is only observed during the call.
    //! A returned value is allowed because return lowering takes an owning ref.
    std::vector<uint8_t> param_noescape;
    //! True when the callee can rebind or mutate the parameter value locally.
    //! Pass-by-value parameter changes do not by themselves invalidate caller
    //! lvalue caches, but callers can use this bit to preserve COW semantics.
    std::vector<uint8_t> param_may_modify;
};

//! Return exact scalar closure captures that can be passed by value to a
//! nonescaping immediate call. The proof rejects writes, references, nested
//! closures, opaque AST access, and optional scalar declarations.
/** These are the writes of the closure itself only: code that the body runs can still write a captured variable (any
    function a top-level local, another closure a local of the closure's owner); a native entry takes them by value
    only if qore_ir_closure_body_takes_captures_by_value() is also true
*/
DLLLOCAL bool qore_ir_get_readonly_scalar_closure_captures(
    const QoreIRFunction& func, const LVarSet* captures,
    std::vector<const LocalVar*>& result);

//! Return the local directly written or invalidated by one instruction.
//! Covers ordinary stores, fused scalar writes, and local-rooted lvalue paths.
//! Marks in \a observable (by value id) the list and hash literals, the results of AddAny and the values taken by
//! remove, shift and pop that a call takes as its argument and whose release when the call returns can be observed
/** The AST interpreter releases the argument list of a call when the call returns (see design/temporary-lifetime.md);
    the IR interpreter and native code release such a temporary then only if its release can destroy a value: if it
    holds a value that nothing else holds, such as an object created by the expression, or the value of a local that
    the statement writes later (whose read releasePlainLocalReadsBeforeWrites() releases); a temporary of scalar and
    constant values and of reads of locals that keep their values to the end of the statement is released at the end
    of the statement, which costs no release at the call (qore#5712).
*/
DLLLOCAL void qore_ir_find_observable_temp_call_args(const QoreIRFunction& func, std::vector<uint8_t>& observable);

//! How an instruction changes local variables, for the types of the values that the variables can hold
enum class QoreIRLocalStoreKind : uint8_t {
    //! changes no local variable
    None,
    //! gives a local variable only a value that was checked against its declared type, or no value
    Checked,
    //! can give a local variable a value that was not checked, or is not known to check it
    Unchecked,
};

//! Returns how an instruction changes local variables; see QoreIRLocalStoreKind
/** The kinds are a closed list: an instruction that writes a local variable (qore_ir_get_written_local()) and is not on
    it is \c Unchecked, and so is one with an opcode added after the list was made

    @param inst the instruction
    @param local set to the variable changed; \c nullptr with \c Unchecked if it can be any variable
*/
DLLLOCAL QoreIRLocalStoreKind qore_ir_get_local_store_kind(const QoreIRInstruction& inst, const LocalVar*& local);

//! Records for each local variable that a lowered function uses if every store checks the value
/** Only such a variable is given to the native entry of a function without binding the argument
    (qore_ir_fast_entry_arg_must_bind()).  A variable declared with the type parameter of a generic function or class is
    never one.  A cancelled classification leaves the variables unknown.
*/
DLLLOCAL void qore_ir_classify_local_stores(const QoreIRFunction& func);

//! Finds the values of a function whose type is that of their facts because the generated code made or checked them
/** They are constants, the results of the conversions and of the operators that compute an int, a float, a bool or a
    string, reads of variables whose stores are all checked, and copies and joins of such values.  Code that leaves out
    a check or a conversion because of the type of a value asks for one of these values.  Any other value is checked,
    whatever instruction gives it and whatever its facts say, also those of a native int, float or bool: a read of a
    variable has the facts of its narrowed type (LocalVar::hasKnownValueType()).

    @param func the function
    @param values the values found; none if the analysis was cancelled
*/
DLLLOCAL void qore_ir_find_checked_values(const QoreIRFunction& func, std::unordered_set<uint32_t>& values);

DLLLOCAL const LocalVar* qore_ir_get_written_local(
    const QoreIRInstruction* inst);

//! returns the local that \a inst can change in place (an lvalue operation on the local: splice, extract, +=, a
//! member or element store, ...), or nullptr if it changes none; StoreLocal, StoreClosure and the integer operations
//! on a local (AddAssignLocalInt, IncrementLocalInt), which store a new value, and the instantiation and the end of
//! the scope of a local (InstantiateLocal, UninstantiateLocal) are not changes in place
DLLLOCAL const LocalVar* qore_ir_get_local_changed_in_place(const QoreIRInstruction* inst);

//! Finds the values read from the storage of a local variable that a later write to the variable can release while
//! they still have a use
/** A LoadLocal gives the value the variable holds, as does a StoreLocal (the value it stored), and an engine can give
    it without a reference of its own, borrowed from the variable's storage (native code reads its local cache this
    way, the IR interpreter the base of a method call).  The AST interpreter evaluates every argument of a call, and
    the operands of an operator, into a value of its own, so a write to the variable between the read and the use
    (ex: <tt>f(t = new T("a"), t = new T("b"))</tt>, <tt>o.m(o = new T())</tt>, <tt>o.m(remove o)</tt>) leaves the
    value read intact; borrowed, it was released by the write while the call still had to use it.

    A write is any instruction that qore_ir_get_written_local() gives for the variable; in a function that creates a
    reference (\c \\x), any instruction that can change state visible to its caller, and any write to a local (which can
    hold a reference), can write a variable through it, and is a write to every variable.  Any instruction that can run
    user code, in a call or not (qore_ir_runs_no_user_code()), is a write to every top-level local.  The value of a
    guard (GuardType, GuardNotNothing) and of a Phi is the value of its operand, so a use of it is a use of the values
    read that it can be.  A write is between a read and a use in the same block when it comes after the read and before
    the use; otherwise when a path from the read reaches the use through the write without executing the read again (a
    path is assumed when the search exceeds its budget, or when a read used in another block needs more than a bounded
    number of checks). A write between a read and its uses in the read's block is found by a binary search in the
    writes of the block, so the analysis takes about n log n steps for a function of n instructions in all but those
    cases.

    A compound assignment on the lvalue path (LValuePathCompound) counts as a write before its own use of an operand
    read from the variable that it changes (<tt>x += x</tt>): native code releases the cached values of the variable
    before the operation.

    @param func the function
    @param result the values found (LoadLocal and StoreLocal results)
    @return false if the analysis was cancelled; @a result then holds every value read from a variable
*/
DLLLOCAL bool qore_ir_find_local_reads_overwritten_before_use(const QoreIRFunction& func,
    std::unordered_set<uint32_t>& result);

//! Returns true for a read of a plain local: not through a reference, not of a closure-bound or a top-level local
/** In a function that creates no reference, such a local is written only by the instructions that
    qore_ir_get_written_local() gives, whether its storage is IR-only or AST-visible (a local of a statement in a try
    block, whose calls carry their expressions, is AST-visible), so a read of it whose statement writes it later can
    be released after its last use, as the AST interpreter borrows the value (qore#5712).
*/
DLLLOCAL bool qore_ir_is_plain_local_read(const QoreIRLocalInstruction& load);

//! Returns true if a top-level local must be read from the runtime stack without caching a strong reference
/** A top-level local is in scope for every function, method, and destructor in the program even when it is not
    closure-bound.  Holding a strong reference to its value in a caller's local cache (native reload tracker, entry
    cleanup slot, or IR interpreter slot cache) delays object destruction when a callee clears or replaces the
    variable (qore#9644) and can inflate container refcounts observed by callees.  Top-level locals declared with
    plain unobservable scalar types (int, float, bool, char, number, date, timeout, string, binary, data, and their
    encoded/soft/or-nothing forms) have no destructors, cannot hold objects, containers, closures, or references, and
    cannot be targets of weak references, so they keep cached-local performance (preserving exact scalar stores and
    in-place top-level string append while call-site cache invalidation keeps cross-call mutations visible).
*/
DLLLOCAL bool qore_ir_top_level_local_reads_from_runtime(const LocalVar* local);

//! Returns true if an instruction is known to run no user code and to change no variable but the one that it names
/** User code can change every top-level local, and it does not run only in calls: the release of an object runs its
    destructor, a member read (also through a reference that a variable holds) can run a member gate, an iteration a
    user iterator, and the creation of an object or of a hashdecl the initializers of its members.  Any instruction
    that is not known to run none, and so a new one, counts as running user code (qore#9912).

    A release of temporaries (DiscardTemps and the like) counts as running none, as the instruction that made the
    object of a temporary, that took it out of a variable, or that read it from a variable that another thread can
    change meanwhile, is not known to run none and is in the same statement; code that keeps a value read in the
    statement after that instruction must check the release itself.
*/
DLLLOCAL bool qore_ir_runs_no_user_code(const QoreIRFunction& func, const QoreIRInstruction& inst);

//! Returns true if user code can run while a function runs, apart from the releases at its end
/** False if every instruction is known to run none (see qore_ir_runs_no_user_code()); such a function needs no check of
    the values of top-level locals that it caches (qore#9912).  The steps of a debugger count as running user code here,
    as a debugger can assign variables at them
*/
DLLLOCAL bool qore_ir_function_may_run_user_code(const QoreIRFunction& func);

//! Returns true for an operator whose value holds no reference to its operands
/** A conversion to bool, a negation, a comparison, a type test, exists and elements; not a comparison that may
    dispatch to a plugin operation (EqPlugin...GePlugin), whose result can hold a reference to its operands
    (qore#5911).  The AST interpreter evaluates such an operand read from a variable on the value borrowed from it, so
    the IR interpreter can borrow such a read, and QoreIRFunction::releasePlainLocalReadsBeforeWrites() releases it
    after the operator when the statement writes the local later (qore#8998)
*/
static inline bool qore_ir_operator_keeps_no_operand(QoreIROpcode op) {
    switch (op) {
        case QoreIROpcode::ToBool:
        case QoreIROpcode::Not:
        case QoreIROpcode::IsNullOrNothing:
        case QoreIROpcode::InstanceOfBool:
        case QoreIROpcode::ExistsAny:
        case QoreIROpcode::ExistsBool:
        case QoreIROpcode::ElementsAny:
        case QoreIROpcode::ElementsInt:
        case QoreIROpcode::EqAny:
        case QoreIROpcode::NeAny:
        case QoreIROpcode::EqHard:
        case QoreIROpcode::NeHard:
        case QoreIROpcode::LtAny:
        case QoreIROpcode::LeAny:
        case QoreIROpcode::GtAny:
        case QoreIROpcode::GeAny:
        case QoreIROpcode::CmpAny:
            return true;
        default:
            return false;
    }
}

//! Returns the number of instructions that QoreIRFunction::releasePlainLocalReadsBeforeWrites() has visited in the
//! process (debug builds; 0 in other builds), so that a test can show that the pass is linear in the size of a
//! function (#8812)
DLLLOCAL int64 qore_ir_dbg_release_reads_steps();

//! Returns false if \a value (of a local declared with type \a declared, if not null) can only be a value whose
//! release cannot be observed: an int, a float, a bool, a string, a date, a binary or a number, which hold no other
//! values, so that releasing it early is not worth an instruction
DLLLOCAL bool qore_ir_value_may_be_observable(const QoreIRFunction& func, QoreIRValue value,
    const QoreTypeInfo* declared);

//! The release class of a value that is the receiver of an operation (see qore_ir_build_exception_release_groups())
constexpr uint32_t QORE_IR_RELEASE_RECEIVER = UINT32_MAX;

//! Classifies the values of a function for the order in which an exception releases the temporaries of a statement
/** When an exception leaves an expression, the AST interpreter unwinds its evaluation: the arguments of each call (and
    the elements of each list or hash) whose evaluation the exception interrupted are released with their argument
    list, first argument first, the innermost call's first, and an operand that an operator holds is released as the
    operator is unwound; a receiver (the object of a method call, the container of [] or {}, the value of a cast) and
    an operand that the statement holds (of an arithmetic, bitwise, shift, comparison, logical, regex, keys,
    elements, exists, instanceof or unary operator, the condition of ?:, the index of [] or the key of {} -
    QoreOperandEvalHolder), which the
    statement holds until it ends (QoreStatementTempScope::holdReceiver()), are released last, last held first.  An
    engine that releases a statement's temporaries last registered first gives another order (f(new T("a"),
    new T("b"), thr()) destroys b before a).

    Each value used once gets a class: 1 + the serial (in block and instruction order) of the instruction whose argument
    list (the arguments of a call, the elements of a list or a hash) it is in, QORE_IR_RELEASE_RECEIVER if it is a
    receiver or an operand that the statement holds (including the source of a CopyCallArg, the original of a call's
    value that an argument took a copy of, qore#7426), or 0 if it is released on its own (an operand of any other
    instruction, or a value used more than once); the release of a temporary (ReleaseOwnedTemp,
    ReleaseCallArgSource) is not a use;
    an incoming value of a Phi in an argument list that has no class of its own gets the Phi's, as the Phi's value is
    the incoming value, which an engine can keep in the incoming value's own slot.

    @param func the function
    @param groups receives the class of each value, indexed by value id
*/
DLLLOCAL void qore_ir_build_exception_release_groups(const QoreIRFunction& func, std::vector<uint32_t>& groups);

//! Finds the implicit arguments and elements open at instructions that may be left by an exception or a dismissal
/** The PushImplicitArg, SetImplicitArgv and PushImplicitElement instructions that the lowering restores on every path
    in the function (QoreIRInstruction::restore_on_exception_exit) are followed through the control flow, normal and exception edges;
    each recorded instruction has its contexts in \a open, outermost first. Frame exit restores them innermost
    first (qore#5670). A debugger dismissal restores the contexts opened since the statement began.

    The result is complete in every case: the interpreter keeps it with the function, and the native lowering builds
    the function's exception paths from it (qore#9786).  Each block is visited once; the time and the size of the
    result are proportional to the number of instructions times the number of contexts open at them.
*/
DLLLOCAL void qore_ir_find_open_implicit_contexts(const QoreIRFunction& func,
        std::unordered_map<const QoreIRInstruction*, std::vector<const QoreIRInstruction*>>& open);

//! Orders the temporaries of a statement for their release when an exception leaves it
/** The temporaries of each argument list (see qore_ir_build_exception_release_groups()) are released together, first
    registered first, and the lists last started first (the innermost first); a temporary released on its own takes
    the place of a list of one; receivers are released after all of them, last registered first.

    @param groups the classes of the values (qore_ir_build_exception_release_groups()); a value id outside it is
    released on its own
    @param ids the value ids of the temporaries, in the order of their registration
    @param count the number of temporaries
    @param order receives the indexes into @a ids in the order of their release
    @return true if @a order differs from the reverse of the registration order
*/
DLLLOCAL bool qore_ir_order_exception_release(const std::vector<uint32_t>& groups, const uint32_t* ids, size_t count,
    std::vector<size_t>& order);

//! Return true when one instruction can mutate state visible to its caller.
//! Direct function calls without reference arguments are handled by the
//! interprocedural fixed-point analysis and therefore return false here.
bool qore_ir_instruction_may_invalidate_caller_caches(
    const QoreIRFunction& func, const QoreIRInstruction* inst);

//! Returns true if the AST interpreter evaluates an expression of \a inst, or of the instruction that an Invoke
//! instruction \a inst calls, that can assign any local that it names, which no instruction shows
/** Find, Context and Summarize, the reference expression of a foreach loop over a reference (RefForeachInit), and,
    without an operand, the arguments of a buffer (sized or filled) and of the construction of a declared variable
    (NewComplexBuffer, VrnConstruct).  qore_ir_instruction_may_invalidate_caller_caches() counts these, and the native
    code reloads its cached locals after them (QoreIRToLLVM)
*/
DLLLOCAL bool qore_ir_instruction_runs_local_writing_ast(const QoreIRInstruction* inst);

//! Returns the name of the opcode of \a inst if the AST interpreter evaluates an expression of the instruction that can
//! assign a local variable (a reference expression, the argument of a call or of a constructor), or nullptr
/** An instruction whose expression the AST interpreter evaluates can assign a local that the IR does not see written;
    qore_ir_instruction_runs_local_writing_ast() must list every such instruction, which debug builds check with this
    function; the native code also reloads its cached locals after an instruction that this function names.  An
    instruction that keeps its expression but takes the values of its operands in its place (the iteration of a value,
    a dynamic hash key or list index, a typed hash or list declared with an argument, a buffer constructed with new
    (not sized() or filled(), which have no operand), a background call, and as Invoke instructions the construction
    of an object, a declared hash made from a hash and a push to a list) is not named, nor are
    constants, static variables, closures and call references, whose expressions are not evaluated as code that can
    assign a local; a call made from its operands is named when its arguments can assign a local through a
    reference, as the call itself can
*/
DLLLOCAL const char* qore_ir_ast_expression_may_write_local(const QoreIRInstruction* inst);

//! Returns true if the AST interpreter's evaluation of \a expr can assign a local variable; true for a node that it
//! does not know
/** A call counts through its arguments only: a local that a closure captures, or a top-level local, which the called
    code can assign, is not covered
*/
DLLLOCAL bool qore_ir_expr_may_write_any_local(const QoreValue& expr);

//! Returns true if the AST interpreter's evaluation of an index or a key of the lvalue \a lvalue can assign a local
//! variable, or if the lvalue has a part that it does not know
/** The lvalue instructions (StoreLValue and the other operators that take the lvalue as an expression) end the facts
    of their base local only (qore_ir_get_written_local()); the builder asserts that their indexes and keys assign no
    local.  The same limit as for qore_ir_expr_may_write_any_local() applies
*/
DLLLOCAL bool qore_ir_lvalue_index_may_write_local(const QoreValue& lvalue);

//! Compute conservative fixed-point effect summaries for a closed function set.
//! Unknown callees and calls with reference arguments are treated as mutating.
//! @param functions variant-to-IR pairs in the analyzed compilation group
//! @param summaries output summaries keyed by function variant
//! @return false when cooperative cancellation was requested
bool qore_ir_compute_function_effect_summaries(
    const std::vector<std::pair<const AbstractQoreFunctionVariant*, const QoreIRFunction*>>& functions,
    std::unordered_map<const AbstractQoreFunctionVariant*, QoreIRFunctionEffectSummary>& summaries);

//! Return true unless an exact user variant proves that every parameter is
//! passed by value.
DLLLOCAL bool qore_ir_variant_has_reference_params(
    const AbstractQoreFunctionVariant* variant);

//! Collect resolved direct callees represented by a lowered function.
/** Closure values are tracked through CreateClosure/CallClosureDirect pairs.
    The output is duplicate-free and excludes unresolved or dynamic calls. */
DLLLOCAL bool qore_ir_collect_resolved_callees(
    const QoreIRFunction& func,
    std::vector<const AbstractQoreFunctionVariant*>& callees);

//! Returns locals that cannot safely use native scalar storage because a load may
//! observe NOTHING, a lvalue mutation bypasses StoreLocal, or the analysis was
//! cancelled. @p initially_assigned contains locals that are assigned on function
//! entry, normally signature parameters.
DLLLOCAL std::unordered_set<const void*> qore_ir_get_native_unsafe_locals(
    const QoreIRFunction& ir_func, const std::unordered_set<const void*>& initially_assigned);

//! The definite assignment of the local variables of a function (see qore_ir_analyze_local_assignment())
struct QoreIRLocalAssignment {
    //! the locals that cannot use native scalar storage, as qore_ir_get_native_unsafe_locals() returns them
    std::unordered_set<const void*> unsafe_locals;
    //! the loads of local variables (LoadLocal) that may observe a variable that is not assigned
    std::unordered_set<const QoreIRInstruction*> unassigned_loads;
    //! false if the analysis was cancelled: every local is unsafe, and no load is known to observe an assignment
    bool complete = false;
    //! the steps of the analysis: the instructions that it visited and the words and elements of the sets of locals
    //! that it processed, for the tests of its scaling (qore#8329)
    size_t work_units = 0;
    //! the number of sets of locals of the blocks that were stored as sorted lists, not bitsets
    size_t list_set_stores = 0;
    //! the most memory that the stored sets of locals of the blocks took (the sums of the capacities of the storage
    //! of each kind of set, at their peaks), for the tests of its scaling
    size_t set_storage_bytes = 0;
};

//! How qore_ir_analyze_local_assignment() stores the sets of locals of the blocks; the results do not depend on it
enum class QoreIRLocalSetStorage : uint8_t {
    //! each set as a bitset or a sorted list, whichever takes less memory
    Auto,
    //! bitsets (for tests)
    Dense,
    //! sorted lists (for tests)
    Sparse,
};

//! Analyzes the definite assignment of the local variables of a function, as qore_ir_get_native_unsafe_locals()
//! does, and also finds each load that may observe a variable that is not assigned: a variable that a load observes
//! before its assignment is unsafe for all its loads, but its other loads can still observe an assignment
DLLLOCAL QoreIRLocalAssignment qore_ir_analyze_local_assignment(
    const QoreIRFunction& ir_func, const std::unordered_set<const void*>& initially_assigned,
    QoreIRLocalSetStorage storage = QoreIRLocalSetStorage::Auto);

//! The dataflow of the locals proven assigned with which qore_ir_optimize() refines the facts of the loads of a
//! function's local ints, floats and bools (see qore_ir_capture_local_value_facts())
struct QoreIRLocalValueFactsAnalysis {
    //! the function of the dataflow
    const QoreIRFunction* func = nullptr;
    //! the (unique) name of the function of the dataflow
    std::string name;
    //! the loads (LoadLocal) of the native scalar locals (int, float and bool locals that are not references or
    //! closure-bound), in the order of the blocks and their instructions: the local of each with whether it is proven
    //! assigned there
    std::vector<std::pair<const LocalVar*, bool>> loads;
    //! the number of native scalar locals of the dataflow
    size_t locals = 0;
    //! the number of blocks of the function when the dataflow ran
    size_t blocks = 0;
    //! the number of instructions of the function when the dataflow ran
    size_t instructions = 0;
    //! false if the dataflow was cancelled: \a loads holds only the loads before the point of cancellation
    bool complete = false;
    //! the steps of the dataflow: the instructions that it visited and the words of the sets of locals that it
    //! processed, for the tests of its scaling (qore#8353)
    size_t work_units = 0;
};

//! While \a capture is not null, qore_ir_optimize() appends the dataflow of the locals proven assigned of each
//! function that it optimizes on the calling thread to it; a debug-build hook for the tests of the dataflow and of
//! its scaling (does nothing without DEBUG)
DLLLOCAL void qore_ir_capture_local_value_facts(std::vector<QoreIRLocalValueFactsAnalysis>* capture);

//! Run conservative, semantics-preserving optimizations on a lowered function.
//! @param func function to optimize in place
//! @param stats optional output statistics
//! @param enable_licm enables loop-invariant code motion; pathological AOT
//! functions selected for outlining disable it so values are not hoisted
//! across prospective helper boundaries
//! @param fold_context what compile-time folding may assume and what it evaluates with
void qore_ir_optimize(QoreIRFunction& func, QoreIROptimizationStats* stats = nullptr,
    bool enable_licm = true, const QoreIRFoldContext& fold_context = QoreIRFoldContext());

using QoreIRParamNoEscapeQuery =
    std::function<bool(const AbstractQoreFunctionVariant*, size_t)>;

//! Return true when an exact callee argument is a pure list-size consumer.
using QoreIRFreshListSizeQuery =
    std::function<bool(const AbstractQoreFunctionVariant*, size_t)>;

//! Return the constant key when an exact callee argument is a pure typed-hash
//! key consumer.
using QoreIRFreshHashKeyQuery = std::function<bool(
    const AbstractQoreFunctionVariant*, size_t, std::string&)>;

enum class QoreIRAggregateProjectionQueryKind : uint8_t {
    DiscardResult,
    ListSize,
    ListIndexInt,
    ListIndexFloat,
    ListIndexValue,
    ListIndexDynamicValue,
    HashKeyInt,
    HashKeyValue,
    HashKeyDynamicValue,
    AggregateSizeValue,
    AggregateExistsValue,
    AggregateValValue,
    AggregateEmptyValue,
};

using QoreIRAggregateProjectionQuery = std::function<bool(
    const AbstractQoreFunctionVariant*, const QoreIRInstruction*,
    QoreIRAggregateProjectionQueryKind, int64_t, const std::string&,
    int16_t&, int64_t&, int64_t&, double&,
    QoreIRCallDirectInstruction::AOTAggregateProjectionKind&,
    std::vector<QoreIRCallDirectInstruction::
        AOTAggregateProjectionDescriptor>&, std::vector<std::string>&)>;

//! Resolve an exact aggregate consumer call to a supported projection query.
using QoreIRAggregateConsumerQuery = std::function<bool(
    const AbstractQoreFunctionVariant*, const QoreIRInstruction*, size_t&,
    QoreIRAggregateProjectionQueryKind&, int64_t&, std::string&)>;

//! Refine fresh-list mutation after interprocedural AOT effects are available.
//! @param func function to optimize in place
//! @param param_noescape returns true for proven nonescaping callee arguments
//! @return number of newly specialized list pushes
size_t qore_ir_optimize_fresh_list_calls(QoreIRFunction& func,
    const QoreIRParamNoEscapeQuery& param_noescape);

//! Replace exact pure list-size calls on fresh scalar list literals with their
//! cardinality. Element-producing instructions remain in place so side effects
//! and exceptions retain source evaluation order.
//! @param func function to optimize in place
//! @param is_list_size returns true for exact pure list-size callee arguments
//! @return number of fresh list allocations and calls eliminated
size_t qore_ir_fold_fresh_list_size_calls(QoreIRFunction& func,
    const QoreIRFreshListSizeQuery& is_list_size);

//! Replace exact pure constant-key calls on fresh scalar hash literals with the
//! corresponding value operand. Other element-producing instructions remain
//! in place so side effects and exceptions retain source evaluation order.
//! @param func function to optimize in place
//! @param get_hash_key returns the key for exact pure typed-hash consumers
//! @return number of fresh hash allocations and calls eliminated
size_t qore_ir_fold_fresh_hash_key_calls(QoreIRFunction& func,
    const QoreIRFreshHashKeyQuery& get_hash_key);

//! Fuse a fresh fixed aggregate producer call with native projections.
/** A sole projection is emitted through the compact AOT call form. A fresh
    aggregate stored in an IR-only local is virtualized when every load is a
    supported native projection dominated by the definition.
    @param func function to optimize in place
    @param get_projection resolves exact aggregate producers
    @param get_consumer optionally resolves exact calls consuming an aggregate
    @return number of aggregate producer/consumer groups optimized */
size_t qore_ir_fuse_aggregate_return_projections(QoreIRFunction& func,
        const QoreIRAggregateProjectionQuery& get_projection,
        const QoreIRAggregateConsumerQuery& get_consumer = {},
        size_t* borrowed_projections = nullptr);

//! Replace dynamic numeric arithmetic and comparisons with native opcodes when
//! late AOT facts prove that every operand is assigned and has the required
//! representation.
//! @param func function to optimize in place
//! @param exception_edges_elided optional counter for throwing Invoke
//! terminators replaced with non-throwing native operations
//! @return number of instructions specialized
size_t qore_ir_specialize_proven_native_operations(QoreIRFunction& func,
    size_t* exception_edges_elided = nullptr);

using QoreIRExactBoxedReturnQuery = std::function<const QoreTypeInfo*(
    const AbstractQoreFunctionVariant*)>;

//! Import exact assigned boxed result facts for resolved calls.
size_t qore_ir_import_exact_boxed_call_facts(QoreIRFunction& func,
    const QoreIRExactBoxedReturnQuery& get_return_type);

//! Refine exact assigned boxed facts through safe local stores and CFG joins.
size_t qore_ir_propagate_exact_boxed_local_facts(QoreIRFunction& func,
    bool propagate_positive = true);

//! Specialize pseudo-method flags and generic collection operations from late facts.
size_t qore_ir_specialize_proven_boxed_operations(QoreIRFunction& func);

//! Mark assigned exact list and binary pseudo-method receivers for no-guard lowering.
size_t qore_ir_specialize_proven_collection_operations(QoreIRFunction& func);

using QoreIRCollectionProducerQuery = std::function<bool(
    const AbstractQoreFunctionVariant*, const QoreIRCallDirectInstruction*)>;

//! Fuse an imported optional integer collection projection with Eq/Ne.
size_t qore_ir_fuse_collection_producer_consumers(QoreIRFunction& func,
    const QoreIRCollectionProducerQuery& is_supported);

using QoreIRBoxedReturnParamQuery = std::function<bool(
    const AbstractQoreFunctionVariant*, const QoreIRInstruction*,
    int8_t&)>;

//! The loads of local variables whose variable is assigned where it is loaded, in a dataflow of the assigned locals
/** The value of a load is that of the variable at the load: an assignment of the variable between the load and the use
    of the value does not change it, so the locals that are assigned at the use do not say that the value is assigned.

    The dataflow adds each load in a block that it visits before its first pass (add()), as every local counts as
    assigned in a block that is not visited yet, and each pass removes the loads whose variable is not assigned where
    they are (note()).  Loads are only removed then, as locals are only removed from the sets of the blocks, so the
    passes end; one that removes a load must be followed by another, as a store of the loaded value can be in a block
    that was visited before.  When the passes are done, the loads that are left are those of assigned variables; a load
    in a block that is never visited is not one of them.
*/
class QoreIRAssignedLoads {
public:
    //! Adds a load before the first pass; any other instruction is ignored
    void add(const QoreIRInstruction* inst) {
        if (!isLoad(inst)) {
            return;
        }
        if (inst->result.id >= loads.size()) {
            loads.resize(static_cast<size_t>(inst->result.id) + 1);
        }
        loads[inst->result.id] = 1;
    }

    //! Removes a load whose variable is not in the locals assigned before it; any other instruction is ignored
    /** @return true if the load was removed: another pass is needed */
    template <typename KnownLocals>
    bool note(const QoreIRInstruction* inst, const KnownLocals& known_locals) {
        if (!isLoad(inst) || !count(inst->result)) {
            return false;
        }
        const LocalVar* local = static_cast<const QoreIRLocalInstruction*>(inst)->local;
        if (local && known_locals.count(local)) {
            return false;
        }
        loads[inst->result.id] = 0;
        return true;
    }

    //! Returns true if the value is that of a load whose variable is assigned where it is loaded
    bool count(QoreIRValue value) const {
        return value.id < loads.size() && loads[value.id];
    }

private:
    //! one entry for each value of the function up to the last load
    std::vector<uint8_t> loads;

    static bool isLoad(const QoreIRInstruction* inst) {
        return (inst->opcode == QoreIROpcode::LoadLocal || inst->opcode == QoreIROpcode::LoadClosure)
            && inst->result.isValid();
    }
};

//! Cached per-function forward dataflow answering whether IR values are proven assigned at an instruction (qore#10101)
/** Computes the same flow-sensitive must-assigned local bitset at every reachable block entry once per function, then
    answers point queries in O(1) lookup plus forward intra-block cursor advance instead of rebuilding the CFG,
    definition table, and fixed-point dataflow on every guarded hash read or initializer check.

    The underlying @ref QoreIRFunction must not be mutated between build() and queries.
*/
class QoreIRAssignedValueAnalysis {
public:
    //! Computes the fixed-point assigned-local entry states for \a func
    /** @return true on completion; false if \a func cannot be analyzed (empty, opaque AST local access, stack reserve
        reached, or cancellation requested), leaving isValid() false
    */
    DLLLOCAL bool build(const QoreIRFunction& func, size_t* check_count = nullptr);

    //! Returns true if build() completed successfully
    DLLLOCAL bool isValid() const {
        return valid;
    }

    //! Returns the IR function this analysis was built for (nullptr if invalid)
    DLLLOCAL const QoreIRFunction* getFunction() const {
        return func_ptr;
    }

    //! Returns true when every value in \a values is proven assigned and non-NOTHING at \a point
    DLLLOCAL bool areValuesProvenAssignedAt(const QoreIRInstruction* point,
        const std::vector<QoreIRValue>& values, size_t* check_count = nullptr) const;

    //! Number of transfer steps executed during build() (for scaling tests)
    DLLLOCAL uint64_t getBuildWorkUnits() const {
        return build_work_units;
    }

    //! Number of transfer steps executed across areValuesProvenAssignedAt() queries (for scaling tests)
    DLLLOCAL uint64_t getQueryWorkUnits() const {
        return query_work_units;
    }

private:
    const QoreIRFunction* func_ptr = nullptr;
    bool valid = false;
    size_t num_locals = 0;
    size_t num_words = 0;
    std::unordered_map<const LocalVar*, size_t> local_to_index;
    std::vector<const QoreIRInstruction*> definitions;
    std::unordered_map<const QoreIRInstruction*, std::pair<uint32_t, uint32_t>> inst_locations;
    std::vector<uint8_t> reachable;
    std::vector<uint64_t> block_in;
    //! the loads whose variables are assigned where they are loaded, as the passes of build() left them
    QoreIRAssignedLoads assigned_loads;
    mutable uint32_t cursor_block = UINT32_MAX;
    mutable uint32_t cursor_inst_idx = 0;
    mutable std::vector<uint64_t> cursor_bits;
    uint64_t build_work_units = 0;
    mutable uint64_t query_work_units = 0;

    DLLLOCAL bool transferInstruction(const QoreIRInstruction* inst, uint64_t* known_words,
        size_t& check_count, uint64_t& work_units) const;
};

/** Proves that all values are assigned at the point immediately before an instruction.

    Plain locals and closure-scoped locals (top-level script variables, captured locals, and any
    local whose address has been taken with \\var, which the parser converts to a thread-safe
    closure-scoped local) are both proven from a flow-sensitive must-analysis over the CFG rather
    than from the parse-time value facts. This matters because a callee reached through a
    reference argument can leave the target untouched or write NOTHING back to it, so the
    assigned state must be killed at every call that passes a reference.

    @param func the IR function containing the instruction and values
    @param point the instruction defining the analysis point
    @param values the values that must all be assigned and non-NOTHING
    @return true only when every value is proven assigned on every reachable path
 */
bool qore_ir_values_proven_assigned_at(const QoreIRFunction& func,
    const QoreIRInstruction* point, const std::vector<QoreIRValue>& values);

//! Return true when a fresh hash initializer already enforces the target value type.
/** The proof requires either an input-identical typed hash producer or assigned,
    non-NOTHING, input-identical facts for every value in a fresh hash literal.
    Missing facts, dynamic values, and non-literal hashes remain on the checked path.
    @param checked_values the values of qore_ir_find_checked_values(): a boxed value that is not one of them, such as
        the result of a call with a declared return type, remains on the checked path */
bool qore_ir_complex_hash_initializer_prechecked(const QoreIRFunction& func,
    const QoreIRInstruction* initializer, const QoreTypeInfo* target_type,
    const std::unordered_set<uint32_t>& checked_values);

//! Return true when every constant key in a fresh hash literal is a target hashdecl member.
/** This proof removes only the redundant unknown-key scan. Member value type
    acceptance, defaults, and declaration-order normalization remain mandatory. */
bool qore_ir_hashdecl_literal_keys_prechecked(const QoreIRInstruction* initializer,
    const TypedHashDecl* target);

//! Return true when every constant-key hashdecl initializer value is already accepted.
/** The proof requires assigned, non-NOTHING, input-identical facts for each
    literal operand and the corresponding target member. Missing facts and
    values requiring conversions remain on the checked path.
    @param func function containing the initializer
    @param initializer candidate constant-key hash literal
    @param target target hashdecl
    @param operands_native_and_assigned true when the caller has already
           established assigned, non-boxed scalar facts for every operand
    @param checked_values the values of qore_ir_find_checked_values(): any other value remains on
           the checked path, and so does every value with nullptr
    @param assigned_analysis optional prebuilt per-function assigned-value analysis to reuse across queries
    @return true only when runtime member value checks can be elided */
bool qore_ir_hashdecl_literal_values_prechecked(const QoreIRFunction& func,
    const QoreIRInstruction* initializer, const TypedHashDecl* target,
    bool operands_native_and_assigned, const std::unordered_set<uint32_t>* checked_values,
    const QoreIRAssignedValueAnalysis* assigned_analysis = nullptr);

//! Return true when a literal contains every target member in declaration order.
/** @param initializer candidate constant-key hash literal
    @param target target hashdecl
    @return true only when runtime layout normalization can be elided */
bool qore_ir_hashdecl_literal_layout_prechecked(
    const QoreIRInstruction* initializer, const TypedHashDecl* target);

//! Replace an exact pure boxed passthrough call with its already-owned argument.
size_t qore_ir_fold_boxed_return_param_calls(QoreIRFunction& func,
    const QoreIRBoxedReturnParamQuery& get_return_param);

using QoreIRStringProducerQuery = std::function<bool(
    const AbstractQoreFunctionVariant*,
    const QoreIRStringConsumerCallInstruction*,
    QoreIRCallDirectInstruction::AOTStringConsumerKind)>;

//! Fuse exact string producers with sole supported consumers.
/** Supports direct consumers, single-assignment non-escaping string locals,
    and compatible producer PHIs. */
//! @param func function to optimize in place
//! @param is_supported returns true for calls with a compatible producer summary
//! @return number of producer/consumer pairs fused
size_t qore_ir_fuse_string_producer_consumers(QoreIRFunction& func,
    const QoreIRStringProducerQuery& is_supported);

//! Replace a native integer conversion with its decimal width when its sole
//! consumer is string size() or length().
size_t qore_ir_fuse_native_int_string_measure_consumers(QoreIRFunction& func);

using QoreIRObjectIntStringMeasureQuery = std::function<bool(
    const QoreIRDotEvalMethodDirectInstruction*, int8_t&)>;

//! Fuse an exact explicit-receiver string(int-param) method with a sole
//! size() or length() consumer.
size_t qore_ir_fuse_object_int_string_measure_consumers(
    QoreIRFunction& func,
    const QoreIRObjectIntStringMeasureQuery& is_supported);

//! Fuse exact string case transformations with supported sole consumers.
size_t qore_ir_fuse_string_transform_consumers(QoreIRFunction& func);

//! Returns the class context of the code of an IR function: the class of a method, the class of the method in which a
//! closure was parsed, or nullptr for other code
/** It is the class context of the function's parse-time checks, and of its runtime type checks: whether a class's
    private parent classes are accessible to the code, for example.  The lowering, analysis and compilation of the
    function's IR make their parse-time type checks in it (see QoreIRClassContextHelper), whatever thread they run in.
    A closure parsed in a static method has no class recorded for it (UserClosureFunction::getClassType()) and gets
    nullptr, the context of code outside a class, in which no private parent class is accessible: a return of such
    a class's object then keeps its runtime check, which decides in the closure's runtime class context.
*/
DLLLOCAL const qore_class_private* qore_ir_function_class_context(const QoreIRFunction& func);

//! sets QoreIRFunction::static_call_context and QoreIRFunction::static_class_ctx of the function lowered from the
//! variant @a variant (issue #5824)
DLLLOCAL void qore_ir_set_static_call_context(QoreIRFunction& func, const AbstractQoreFunctionVariant* variant);

//! Returns true if the declared return type leaves every value returned by the function unchanged
/** A call-site summary that substitutes the callee's returned value is only valid in this case.  The returns are
    checked in the function's own class context (qore_ir_function_class_context()), in any thread.  Defined in
    lib/QoreIRToLLVM.cpp
*/
DLLLOCAL bool qore_ir_function_returns_pass_through(const QoreIRFunction& func, const QoreTypeInfo* return_type);

//! Returns true if a returned value with the given facts must be converted or checked by the declared return type
/** Defined in lib/QoreIRToLLVM.cpp
*/
DLLLOCAL bool qore_ir_return_needs_coercion(const QoreTypeInfo* return_type, const QoreIRValueFacts* value_facts);

//! Returns true if a returned value with the given facts may need a conversion or type check by the declared return
//! type, apart from the rejection of a NOTHING value
/** Defined in lib/QoreIRToLLVM.cpp
*/
DLLLOCAL bool qore_ir_return_value_needs_conversion(const QoreTypeInfo* return_type,
    const QoreIRValueFacts* value_facts);

//! Returns true if the declared return type converts or rejects a missing return value
/** Defined in lib/QoreIRToLLVM.cpp
*/
DLLLOCAL bool qore_ir_nothing_return_needs_filter(const QoreTypeInfo* return_type);

//! Returns true if a value of the type can be or hold an object (whose release runs its destructor)
/** A type that needs no scan holds no object, except for the type of a call reference: one to a pseudo-method holds
    its value, which can hold objects; the elements of a list and the values of a hash of a declared element type are
    of that type.
    @param ti the type; nullptr means any type
    @param depth the nesting depth of the check (types nested more deeply count as possibly holding an object)
*/
DLLLOCAL bool qore_ir_type_may_hold_object(const QoreTypeInfo* ti, int depth = 0);

//! Returns true if assigning a variable of the type can release a value that can be or hold an object
/** As qore_ir_type_may_hold_object(), except for a reference, which counts as one that can: a write through it
    replaces the value that it names, and its target type is no fact about this value, as the value can be an element
    of a list or of a hash whose type the parser took from a narrowed type (see ParseNode::hasNarrowedType()).
    @param ti the declared type of the variable; nullptr means any type
*/
DLLLOCAL bool qore_ir_lvalue_type_may_hold_object(const QoreTypeInfo* ti);

//! Returns true if an instruction can release a value that may hold an object when it changes an lvalue
/** An assignment, a compound assignment, a removal, an element store, a scope exit of a local, or another update of a
    variable releases the value it replaces or removes, and the destructor of an object released runs user code, which
    can replace a local of the frame by name (set_local_var_value()).  The declared type of the variable decides (a
    reference: the type that it refers to); a member, whose type the instruction does not carry, or a variable of
    unknown type, may hold an object.

    In a frame whose locals reflection can replace (QoreIRFunction::reflective_frame), the execution tiers reload the
    frame's locals from the runtime stack after such an instruction, as after a call (qore#7646).
*/
DLLLOCAL bool qore_ir_instruction_may_release_object(const QoreIRInstruction* inst);

#endif
