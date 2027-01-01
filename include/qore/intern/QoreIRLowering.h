/* -*- indent-tabs-mode: nil -*- */
/*
    QoreIRLowering.h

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

#ifndef _QORE_INTERN_QOREIRLOWERING_H
#define _QORE_INTERN_QOREIRLOWERING_H

#include <map>
#include <stack>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <qore/intern/QoreIRBuilder.h>
#include <qore/intern/QoreParseAnalysis.h>
// AOTConstantReverseMap: the reverse map the lowering resolves constant nodes through
#include "qore/intern/QoreAOTBinary.h"

// Forward declaration for obe_type_e enum
enum obe_type_e;

class QoreParseContext;
class QoreParseListNode;
class QoreListNode;
class QoreValue;
class AbstractQoreNode;
class VarRefNode;
class QoreOperatorNode;
class QorePlusEqualsOperatorNode;
class QoreUnaryMinusOperatorNode;
class AbstractStatement;
class StatementBlock;
class QoreTypeInfo;
class LVList;
class QoreMapOperatorNode;
class QoreSelectOperatorNode;
class QoreFoldlOperatorNode;
class QoreFoldrOperatorNode;
class QoreMapSelectOperatorNode;
class QoreHashMapOperatorNode;
class QoreHashMapSelectOperatorNode;
class QoreStreamingOperatorNode;
class QoreSquareBracketsOperatorNode;
class QoreIROnBlockExitInstruction;
class ForEachStatement;
class ReturnStatement;
class IfStatement;
class DoWhileStatement;
class WhileStatement;
class ForStatement;
class OnBlockExitStatement;
class AssertStatement;
class ContextStatement;
class SwitchStatement;
class TryStatement;
class ThrowStatement;
class RethrowStatement;
class QoreBackgroundOperatorNode;

class QoreIRLowering;

//! The lowering error when the reserve is reached
constexpr const char* QORE_IR_LOWERING_STACK_ERROR = "the code is nested too deeply to be lowered within the stack of "
    "this thread";

//! Returns true if the thread's stack has reached its IR lowering stack reserve in a recursive walk of the code
/** For the analyses and walks of the AST or of the IR that lowering and IR optimization make: they recurse with the
    nesting of the code and stop when this returns true.  An analysis then returns its conservative answer; the
    lowering in progress in the thread, if any, fails with QORE_IR_LOWERING_STACK_ERROR (see
    QoreIRLowering::stackLimitReached()) so that a walk that had to be complete cannot leave its result incomplete.
    The reserve depends on the stack of the thread (see q_thread_ir_lowering_stack_reserve_exceeded()).
*/
DLLLOCAL bool qore_ir_walk_stack_reserve_reached();

//! Returns true if a loop that keeps its state may call the pseudo-method \a name (\a method, if resolved) with
//! \a argc arguments on a plain local variable declared \a receiver_type
/** The one list of the method calls that such a loop may contain: the lowering marks a loop with them
    (qore_ir_loop_body_expr_is_inert()), and a debug build checks the marked loops with it (QoreIRAnalysis.cpp).  The
    caller checks that the receiver is a plain local and that the arguments are scalar literals or scalar locals.
*/
DLLLOCAL bool qore_ir_stable_loop_pseudo_query(const QoreMethod* method, const char* name, size_t argc,
    const QoreTypeInfo* receiver_type);

//! Per-callback state passed to plugin IR lowering hooks.
/** Plugin lowering callbacks use this object to publish their lowered IR result
 *  and, on failure, the diagnostic that should be propagated to the caller.
 */
class QoreIRLoweringContext {
public:
    //! Sets the diagnostic for a failed plugin lowering callback.
    DLLLOCAL void setError(const std::string& message);
    //! Sets the diagnostic for a failed plugin lowering callback.
    DLLLOCAL void setError(const char* message);
    //! Returns the current plugin lowering diagnostic.
    DLLLOCAL const std::string& getError() const;
    //! Sets the IR value produced by a successful plugin lowering callback.
    DLLLOCAL void setResult(QoreIRValue value);
    //! Returns the IR value produced by a successful plugin lowering callback.
    DLLLOCAL QoreIRValue getResult() const;
    //! Returns the active lowering pass for advanced callbacks that need it.
    DLLLOCAL QoreIRLowering& getLowering() const;

private:
    friend class QoreIRLowering;

    DLLLOCAL QoreIRLoweringContext(QoreIRLowering& lowering, std::string& error)
            : lowering(lowering), error(error) {
    }

    QoreIRLowering& lowering;
    std::string& error;
    QoreIRValue result;
};

class QoreIRLowering {
public:
    //! Virtual implicit argument context - eliminates push/pop runtime calls for map/select/foldl/foldr
    /** When active, $1/$2/$# references in lowerExpression() use these IR values directly
     * instead of emitting LoadImplicitArg/LoadImplicitElement runtime calls.
     * This eliminates 6+ runtime calls (push/pop/load for arg and element) per loop iteration.
     */
    struct VirtualImplicitContext {
        QoreIRValue arg0;      //!< virtual $1 value (offset 0)
        QoreIRValue arg1;      //!< virtual $2 value (offset 1, for foldl/foldr)
        QoreIRValue element;   //!< virtual $# value
        bool active = false;   //!< true when virtual context is in effect
        //! true when the implicit argument list (and element, if any) is also set at run time
        bool runtime = false;
    };

    //! Handler metadata for inline compilation at block exit points
    /** Stores on_exit/on_success/on_error handler StatementBlocks along with their type
     *  and location information. These are lowered inline at block exit points rather than
     *  compiled as separate QoreIRFunction objects.
     */
    struct InlineHandler {
        obe_type_e type;                                    //!< handler type (OBE_Unconditional/Success/Error)
        StatementBlock* code;                               //!< handler code block
        const QoreProgramLocation* loc;                     //!< source location for error reporting
        QoreIROnBlockExitInstruction* obe_inst = nullptr;   //!< instruction to attach compiled handler IR
        //! the debugger's nesting depth of the statement that declares the handler, whose place its statements take
        //! (#5816)
        uint16_t debug_nest_depth = 0;
        //! the depth of the statements of the catch block that the handler is declared in, or -1 (see
        //! QoreIRLowering::debug_catch_child_depth)
        int debug_catch_child_depth = -1;
        //! the virtual implicit arguments and element of the block that declares the handler, which it runs in at
        //! every exit, also one in a loop nested in the block that has its own (qore#6383)
        VirtualImplicitContext virtual_implicit;
        //! the statement that declares the handler, whose parse options its code runs with, in code whose statements
        //! have different options; nullptr otherwise (see QoreIRLowering::code_parse_options_vary)
        const AbstractStatement* code_po_statement = nullptr;
        //! where the handler's own locals are released when an exception leaves the handler: the statement that
        //! encloses the block that declares the handler, or nullptr for the root block of the function (the caller's
        //! statement), as in the AST interpreter, which runs the handler when the block ends (qore#6831)
        const QoreProgramLocation* owner_unwind_loc = nullptr;
        //! false if the locals of the block that declares the handler have no release location (see owner_unwind_loc)
        bool owner_unwind_mapped = true;
    };

    explicit QoreIRLowering(QoreIRBuilder& builder, QoreParseContext* parse_context = nullptr,
        const AOTConstantReverseMap* constant_reverse_map = nullptr);

    QoreIRValue lowerExpression(const QoreValue& expr, std::string& error);
    bool lowerStatement(const AbstractStatement* stmt, std::string& error);
    bool lowerStatementBlock(const StatementBlock* block, std::string& error, LocalVar* debug_catch_var = nullptr);

    //! Starts recording the stack that this lowering uses (QORE_IR_LOWERING_STACK_STATS, qore#8621)
    /** From the current stack position to the deepest position at which lowerStatement() checks the stack: the stack
        that the lowering of the code needs for the nesting of its statements; see getStackStatsUse().  Records nothing
        where the stack position cannot be read (HAVE_CHECK_STACK_POS)
    */
    void startStackStats();

    //! Returns the stack in bytes that this lowering used since startStackStats(), or 0 if it records none
    size_t getStackStatsUse() const;

    void setParseContext(QoreParseContext* parse_context);

    //! Returns true if a loop that runs no code (qore_ir_loop_body_expr_is_inert()) may keep the state of its lists
    //! across iterations: false if a module that the program uses registers plugin operations or lowering callbacks,
    //! which can apply to the loop's operators, also to operands of a scalar type
    bool loopStateMayBeKept();

    //! Returns true if neither the element of type \a elem_type that a functional operator's loop reads nor the value
    //! of any of \a exprs can hold an object: the loop releases them where they are used (an element read with a
    //! reference, a predicate's value), and the release of a value of a weak list entry whose last strong reference
    //! another thread dropped runs its destructor in the loop
    bool loopValuesHoldNoObject(const QoreTypeInfo* elem_type, std::initializer_list<QoreValue> exprs);

    //! Returns true if this lowering lowers the operator \a node to a native int or float operation: the opcode that
    //! it chooses for it (arithmeticOpcode(), comparisonOpcode(), unaryMinusOpcode()); a loop that keeps its state
    //! contains no operator that it lowers to an operation over boxed values, which can apply a module's operation,
    //! also to a list's entry of another type than the list's element type (qore_ir_loop_body_expr_is_inert())
    bool loopOperatorIsNative(const AbstractQoreNode* node);

    //! Returns true if this lowering lowers the assignment operator, ++ or -- \a node to a fused change of an int
    //! local (IncrementLocalInt, AddAssignLocalInt) as it decides it (plusEqualsDirectLocal(), fusedPlusEqualsOpcode(),
    //! minusEqualsDirectLocal(), fusedMinusEqualsOpcode(), fusedIncDecLocal()), or \a node is a native float add
    //! (loopFloatAddIsNative()); a loop that keeps its state contains no other assignment operator than = and these
    bool loopChangeIsFused(const AbstractQoreNode* node);

    //! Returns true if lowerPlusEquals() lowers \a op to the native float add (AddAssignFloat) of a plain float local
    //! that is assigned where it is read, with a float literal, such a local or + - * over such operands, whose value
    //! is not used; lowerPlusEquals() asserts it in a loop that keeps its state
    bool loopFloatAddIsNative(const QorePlusEqualsOperatorNode* op);

    //! Returns true if \a op, a += whose value is not used, changes a plain local declared int or float with an
    //! operand of type int or *int (also float or *float for a float local): no form that lowerPlusEquals() gives it
    //! runs code or releases a value that can hold an object; the loop's rule takes the operand separately
    bool loopPlusEqualsByType(const QorePlusEqualsOperatorNode* op);

    //! Returns true if the code being lowered is in a try block: an element read of a loop there is the Invoke form of
    //! its opcode, which a loop that keeps its state does not contain (qore_ir_loop_body_expr_is_inert())
    bool loopInTry() const {
        return getCurrentExceptionTarget() != nullptr;
    }

    //! Closes the innermost temp scope with a DiscardTemps instruction that has the active exception handler
    /** A temporary's destructor can raise an exception when the scope's temporaries are released at the end of the
        statement; the statement raises it, as in the AST interpreter, so it must branch to an enclosing try block's
        handler in the same function instead of leaving the frame.
    */
    QoreIRInstruction* createDiscardTemps(const QoreProgramLocation* loc);

    //! Compile all handler bodies to separate QoreIRFunction objects and attach to OnBlockExit instructions
    //! @param handlers handlers to compile for this block level
    //! @param parent_func parent function for slot inheritance
    //! @param error receives error message for any compilation failures (non-fatal)
    //! @return number of handlers successfully compiled, -1 on error
    int compileBlockHandlerIRs(const std::vector<InlineHandler>& handlers,
        QoreIRFunction* parent_func, std::string& error);

    //! @param error receives error message for any compilation failures (non-fatal)
    //! @return number of handlers successfully compiled
    int compileAllHandlerIRs(std::string& error);

public:
    //! Returns true if lowering stopped because the thread's stack is too small for the nesting of the code
    /** The code itself can be lowered; the function runs on the AST tier, which checks the stack as it executes, and
        its lowering is made again by a later call with more stack (see UserVariantBase::attemptIRLowering()).  Also
        true when a lowering or a walk of the code made in this thread since this lowering started stopped at the
        reserve (a lowering of a handler, of a background expression or of a callee), whose result this lowering
        would have used (see q_thread_ir_lowering_stack_reserve_exceeded()).
    */
    DLLLOCAL bool stackLimitReached() const;

    // Expression handler methods - public for use by QoreIRExprRegistry
    // These are implementation details not meant for external use
    QoreIRValue lowerConstant(const QoreValue& expr, std::string& error);
    QoreIRValue lowerVarRef(const QoreValue& expr, std::string& error);
    QoreIRValue lowerAssignment(const QoreValue& expr, std::string& error);
    //! Returns the result of +=, -=, *= or /= on a variable that is changed by loading it, computing its new value
    //! and storing it
    /** The result is the value the variable holds after the store, as in the AST interpreter, whose +=, -=, *= and
        /= operators return the lvalue's value: the variable's declared type can convert the computed value when it is
        stored (ex: an \c any or \c auto! variable stores a \c hash<HD> as a plain \c hash, a \c softint variable
        stores 17.5 as 17), so the variable is read again when the result is used.  The integer operators (%=, &=,
        |=, ^=, <<=, >>=) apply only to lvalues that accept and return an integer, which store the integer computed
        as it is, so their lowerings return the value they compute.

        @param needs_rv true if the result of the operator is used
        @param var the variable
        @param left the operator's lvalue expression
        @param result the computed value that was stored
        @param error for an error message
        @param context the context of the load for error messages

        @return the result of the operator
    */
    QoreIRValue compoundAssignmentResult(bool needs_rv, const VarRefNode* var, const QoreValue& left,
        QoreIRValue result, std::string& error, const char* context);
    QoreIRValue lowerPlusEquals(const QoreValue& expr, std::string& error);
    QoreIRValue lowerMinusEquals(const QoreValue& expr, std::string& error);
    QoreIRValue lowerMultiplyEquals(const QoreValue& expr, std::string& error);
    QoreIRValue lowerDivideEquals(const QoreValue& expr, std::string& error);
    QoreIRValue lowerModuloEquals(const QoreValue& expr, std::string& error);
    QoreIRValue lowerAndEquals(const QoreValue& expr, std::string& error);
    QoreIRValue lowerOrEquals(const QoreValue& expr, std::string& error);
    QoreIRValue lowerXorEquals(const QoreValue& expr, std::string& error);
    //! Lowers a pre-increment or pre-decrement of lvexp, or a post-increment or post-decrement whose value is unused
    /** @param expr the operator expression
        @param lvexp the lvalue expression
        @param int_op true for the int-specialized operator (the lvalue is typed int)
        @param increment true for an increment, false for a decrement
        @param post true for a post-increment or post-decrement whose value is unused: an error that the lvalue's type
        raises names the post operator (<tt><++ (post) operator></tt>), as the AST interpreter's does
        @param loc the source location
        @param error set on failure

        @return the new value of the lvalue (the old one for a post operator whose lvalue's type can raise an error,
        see qore_ir_incdec_may_name_operator()), or an invalid value on failure
    */
    QoreIRValue lowerPreIncDec(const QoreValue& expr, const QoreValue& lvexp, bool int_op, bool increment, bool post,
        const QoreProgramLocation* loc, std::string& error);
    QoreIRValue lowerPreIncrement(const QoreValue& expr, std::string& error);
    QoreIRValue lowerPostIncrement(const QoreValue& expr, std::string& error);
    QoreIRValue lowerPreDecrement(const QoreValue& expr, std::string& error);
    QoreIRValue lowerPostDecrement(const QoreValue& expr, std::string& error);
    QoreIRValue lowerPlus(const QoreValue& expr, std::string& error);
    QoreIRValue lowerMinus(const QoreValue& expr, std::string& error);
    QoreIRValue lowerMultiplication(const QoreValue& expr, std::string& error);
    QoreIRValue lowerDivision(const QoreValue& expr, std::string& error);
    QoreIRValue lowerModulo(const QoreValue& expr, std::string& error);
    QoreIRValue lowerBinaryAnd(const QoreValue& expr, std::string& error);
    QoreIRValue lowerBinaryOr(const QoreValue& expr, std::string& error);
    QoreIRValue lowerBinaryXor(const QoreValue& expr, std::string& error);
    QoreIRValue lowerBinaryNot(const QoreValue& expr, std::string& error);
    QoreIRValue lowerShiftLeft(const QoreValue& expr, std::string& error);
    QoreIRValue lowerShiftRight(const QoreValue& expr, std::string& error);
    QoreIRValue lowerShiftLeftEquals(const QoreValue& expr, std::string& error);
    QoreIRValue lowerShiftRightEquals(const QoreValue& expr, std::string& error);
    QoreIRValue lowerLogicalEquals(const QoreValue& expr, std::string& error);
    QoreIRValue lowerLogicalNotEquals(const QoreValue& expr, std::string& error);
    QoreIRValue lowerLogicalAbsoluteEquals(const QoreValue& expr, std::string& error);
    QoreIRValue lowerLogicalAbsoluteNotEquals(const QoreValue& expr, std::string& error);
    QoreIRValue lowerLogicalLessThan(const QoreValue& expr, std::string& error);
    QoreIRValue lowerLogicalLessThanOrEquals(const QoreValue& expr, std::string& error);
    QoreIRValue lowerLogicalGreaterThan(const QoreValue& expr, std::string& error);
    QoreIRValue lowerLogicalGreaterThanOrEquals(const QoreValue& expr, std::string& error);
    QoreIRValue lowerLogicalComparison(const QoreValue& expr, std::string& error);
    QoreIRValue lowerUnaryPlus(const QoreValue& expr, std::string& error);
    QoreIRValue lowerUnaryMinus(const QoreValue& expr, std::string& error);
    //! Lowers a read through a reference element (QoreReadReferenceOperatorNode) as ReadReferenceThrough (qore#6662)
    QoreIRValue lowerReadReference(const QoreValue& expr, std::string& error);
    //! Returns the sequence of a list of selectors read through if it can be a reference element (qore#6662)
    QoreIRValue readSelectorSequenceThrough(const QoreValue& seq_expr, QoreIRValue seq, const QoreProgramLocation* loc);
    QoreIRValue lowerRange(const QoreValue& expr, std::string& error);
    QoreIRValue lowerSquareBracketsRange(const QoreValue& expr, std::string& error);
    QoreIRValue lowerSquareBrackets(const QoreValue& expr, std::string& error);
    //! Lowers a list of selectors with ranges that can have side effects as ListSelectorStep instructions
    /** Each selector is evaluated only after the previous one has been applied, and none is evaluated for a
        sequence that no selector applies to, as in the AST interpreter (qore#5665)
    */
    QoreIRValue lowerListSelectorSteps(const QoreSquareBracketsOperatorNode* op, QoreIRValue seq,
        const std::vector<QoreValue>& selectors, std::string& error);
    //! Returns true if the sequence of a list of selectors is always a list, a string or a binary object
    bool listSelectorSeqAlwaysApplies(const QoreValue& expr) const;

    //! Returns true if an expression is a local variable of the function that surely has a value where it is read
    /** It is a parameter or a variable declared with an initial value, its declared type takes no absent value, and it
        is never deleted or removed: any other variable can be without a value whatever its declared type (qore#9903)
    */
    bool localAlwaysHasValue(const QoreValue& expr) const;

    //! Returns true if the source of a functional operator surely has a value: a value, a hash literal or a local
    //! variable (see localAlwaysHasValue())
    bool sourceAlwaysHasValue(const QoreValue& expr) const;
    //! Returns true if a bound of a range operator can evaluate to NOTHING
    bool rangeBoundMayBeNothing(const QoreValue& expr) const;
    //! A list of selectors with ranges (seq[a..b, c]) that a foreach statement or a functional or streaming
    //! operator iterates lazily, as the AST interpreter does (see QoreIROpcode::IteratorCreateSelectors)
    struct LazySelectorSource {
        const QoreSquareBracketsOperatorNode* op = nullptr;
        std::vector<QoreValue> selectors;

        explicit operator bool() const {
            return op != nullptr;
        }
    };
    //! Returns true and sets \a src if \a expr is a list of selectors with ranges whose lazy iteration can be
    //! observed: a selector with side effects, or a range with negative offsets, which the AST interpreter iterates
    //! index by index instead of as the range of the sequence that it selects
    bool getLazySelectorSource(const QoreValue& expr, LazySelectorSource& src) const;
    //! Returns true if \a expr is a list of selectors with ranges that is iterated lazily (see getLazySelectorSource())
    bool hasLazySelectorSource(const QoreValue& expr) const {
        LazySelectorSource src;
        return getLazySelectorSource(expr, src);
    }
    //! Lowers the source of an iterator: the sequence and IteratorCreateSelectors for a lazy list of selectors, or
    //! the expression and IteratorCreate (or IteratorCreateIterate if \a iterate) otherwise
    /** @param source set to the value iterated: the sequence for a lazy list of selectors
        @param in_temp_scope true to lower the expression in a temp scope of its own

        @return the iterator handle, or an invalid value on error
    */
    //! The list of a foreach statement that is iterated with the AST interpreter's iterator of its operator
    struct ForeachSourceOperator {
        //! the operator
        QoreIRIteratorSourceKind kind = QoreIRIteratorSourceKind::Keys;
        //! the operand of keys, or the sequence
        QoreValue operand;
        //! the start of a slice, or the list of indices
        QoreValue first;
        //! the end of a slice
        QoreValue second;
        //! the QoreIRListSelectorFlag flags of a list of indices
        int64_t flags = 0;
        //! true if the list is such an operator
        bool valid = false;

        explicit operator bool() const {
            return valid;
        }
    };
    //! Returns true and sets \a src if \a list, the list of a foreach statement, is keys, a slice or a list of indices
    //! (without a range) whose operand can hold an object
    /** The AST interpreter's iterator of the operator keeps the hash or the sequence for the whole loop, while the
        other temporaries of the list are released before the body runs; an object that it holds is then destroyed
        after the loop (qore#5770).  An operand that holds no object cannot show when it is released: its list is
        built first, as for any other expression.
    */
    bool getForeachSource(const QoreValue& list, ForeachSourceOperator& src);
    //! Lowers the iterator of the foreach source \a src: its operand and indices, and IteratorCreateSource, in a temp
    //! scope of their own that ends once the iterator is made
    /** @return the iterator handle, or an invalid value on error
    */
    QoreIRValue lowerForeachSourceIterator(const ForeachSourceOperator& src, const QoreProgramLocation* loc,
        std::string& error);
    //! Creates the iterator of a loop of map or select over \a source, whose expression is \a expr
    /** A buffer is one value for these operators, as in the AST interpreter, while a fold and a foreach statement
        iterate its elements

        @param slice_is_value true for the hash variants of map, which take a slice as one value too; the other
        operators iterate the elements of a slice
        @param weak_targets true if the iterator gives each element that is a weak reference as its target
        (QoreIRIteratorValueFlag::WeakTargets): \a source is a typed list whose elements can be weak references
    */
    QoreIRIteratorCreateInstruction* createValueIterator(const QoreValue& expr, QoreIRValue source,
        const QoreProgramLocation* loc, bool slice_is_value = false, bool weak_targets = false);
    //! Creates the test whether the loop of createValueIterator() iterates a collection, so that its result is a list
    QoreIRValue createIsCollection(const QoreValue& expr, QoreIRValue source, const QoreProgramLocation* loc);
    QoreIRValue lowerSourceIterator(const QoreValue& expr, const LazySelectorSource& src, bool iterate,
        bool in_temp_scope, const QoreProgramLocation* loc, QoreIRValue& source, std::string& error,
        bool takes_value = false);
    //! Emits the iteration of a lazy list of selectors in place of IteratorNext
    /** Emits IteratorNextSelectors in the current block, which gives the next value to \a body_block; when the iterator
        has no value, a block asks it which selector it needs (SelectorIteratorPending), evaluates it in a temp scope of
        its own and gives it to the iterator (SelectorIteratorFeed), and returns to IteratorNextSelectors, or releases
        the iterator and branches to \a exit_block when every value has been given.  An exception raised by a selector
        or the iterator goes to \a exception_target, which must release the iterator; if it is null, to a block that
        releases the iterator and branches to the handler in this frame, if any.

        @return the IteratorNextSelectors instruction, whose result is the value, or nullptr on error
    */
    QoreIRIteratorNextInstruction* emitSelectorIteratorNext(const LazySelectorSource& src, QoreIRValue iter,
        QoreIRBasicBlock* exit_block, QoreIRBasicBlock* body_block, QoreIRBasicBlock* exception_target,
        std::string& error);
    //! Returns true if the lazy list of selectors \a src is iterated with the selector-segment loop in native code
    /** The sequence must be a list whose values hold no reference, whose release cannot be observed, so that native
        code can read each value from the list (qore#5711)
    */
    bool useSelectorSegmentLoop(const LazySelectorSource& src) const;
    //! Returns true if evaluating the selector \a selector (or the bounds of a range) can create a node temp
    static bool selectorMayCreateTemp(const QoreValue& selector);
    //! Returns the QoreIRListSelectorFlag flags of the iterator of a lazy list of selectors
    static int64_t selectorIteratorFlags(const LazySelectorSource& src);
    //! Fills the handler of a selector of a remove or delete expression with a list of selectors that raised an
    //! exception: it removes what the \a selector_count selectors before it select, releases the removed values,
    //! and branches with the exceptions to the handler of the expression, as the AST interpreter does
    //! (LValueRemoveHelper::doRemove()); see tryEmitLValuePathOp()
    //! (\a slice_ranges: the selectors of the path that are ranges, QoreIRLValuePathInstruction::slice_ranges)
    void emitPartialSliceRemove(QoreIRBasicBlock* partial_block, const std::vector<LVPathStep>& path,
        const std::vector<bool>& slice_ranges, const std::vector<QoreIRValue>& dyn_vals, size_t selector_count,
        AssignmentMode mode,
        const QoreProgramLocation* loc);
    QoreIRValue lowerHashObjectDereference(const QoreValue& expr, std::string& error);

    //! Lowers the right operand of a compound assignment as lowerMutationOperand() does; with \a force_int (an
    //! operation that converts its operand to an int), a constant-key read of a hash with int enum values reads the
    //! int (qore#6477)
    //! the node of the operand of an int compound assignment being lowered, or nullptr (see
    //! lowerIntMutationOperand(), qore#6477)
    const AbstractQoreNode* int_operand_node = nullptr;

    QoreIRValue lowerIntMutationOperand(const QoreValue& lvalue, const QoreValue& expr,
        const QoreProgramLocation* loc, std::string& error, bool force_int);
    QoreIRValue lowerPop(const QoreValue& expr, std::string& error);
    QoreIRValue lowerShift(const QoreValue& expr, std::string& error);
    QoreIRValue lowerPush(const QoreValue& expr, std::string& error);
    QoreIRValue lowerUnshift(const QoreValue& expr, std::string& error);
    QoreIRValue lowerSplice(const QoreValue& expr, std::string& error);
    QoreIRValue lowerExtract(const QoreValue& expr, std::string& error);
    QoreIRValue lowerRemove(const QoreValue& expr, std::string& error);
    QoreIRValue lowerDelete(const QoreValue& expr, std::string& error);
    QoreIRValue lowerKeys(const QoreValue& expr, std::string& error);
    QoreIRValue lowerRegexMatch(const QoreValue& expr, std::string& error);
    QoreIRValue lowerRegexNMatch(const QoreValue& expr, std::string& error);
    QoreIRValue lowerRegexExtract(const QoreValue& expr, std::string& error);
    QoreIRValue lowerRegexSubst(const QoreValue& expr, std::string& error);
    QoreIRValue lowerInstanceOf(const QoreValue& expr, std::string& error);
    QoreIRValue lowerTrim(const QoreValue& expr, std::string& error);
    QoreIRValue lowerChomp(const QoreValue& expr, std::string& error);
    QoreIRValue lowerTransliteration(const QoreValue& expr, std::string& error);
    QoreIRValue lowerBackground(const QoreValue& expr, std::string& error);
    QoreIRValue lowerListAssignment(const QoreValue& expr, std::string& error);
    QoreIRValue lowerContainerLiteral(const QoreValue& expr, std::string& error);
    QoreIRValue lowerContainerElement(const QoreValue& expr, std::string& error);
    QoreIRValue lowerParseHash(const QoreValue& expr, std::string& error);
    //! Returns true if a value can be NOTHING although its parse type does not accept NOTHING: a read of an lvalue
    //! or member that may have no value, +, - or * of two values that may be NOTHING (qore#5937, qore#10271), ?: with
    //! such a value (qore#9961), foldl or foldr, or collection/string operators whose operand may be NOTHING
    DLLLOCAL bool valueMayBeNothingDespiteType(const QoreValue& value) const;

    //! Returns true if an expression may evaluate to NOTHING at runtime, either because its parse type accepts
    //! NOTHING or because valueMayBeNothingDespiteType() is true (qore#10271)
    DLLLOCAL bool exprMayBeNothingAtRuntime(const QoreValue& value) const;

    //! Returns true if the typed operation (given by its int opcode) of the operands does not give the result of the
    //! AST interpreter when an operand has no value, so the generic operation must be used (qore#5937)
    DLLLOCAL bool typedOpNeedsNothingFallback(QoreIROpcode int_op, const QoreValue& left,
        const QoreValue& right) const;
    QoreIRValue lowerParseList(const QoreValue& expr, std::string& error);
    QoreIRValue lowerExists(const QoreValue& expr, std::string& error);
    QoreIRValue lowerElements(const QoreValue& expr, std::string& error);
    QoreIRValue lowerDotEval(const QoreValue& expr, std::string& error);
    QoreIRValue lowerFoldl(const QoreValue& expr, std::string& error);
    QoreIRValue lowerFoldr(const QoreValue& expr, std::string& error);
    QoreIRValue lowerFoldlImpl(const QoreValue& expr, std::string& error);
    QoreIRValue lowerFoldrImpl(const QoreValue& expr, std::string& error);
    QoreIRValue lowerMapImpl(const QoreValue& expr, std::string& error);
    QoreIRValue lowerSelectImpl(const QoreValue& expr, std::string& error);
    QoreIRValue lowerMapSelectImpl(const QoreValue& expr, std::string& error);
    QoreIRValue lowerHashMapImpl(const QoreValue& expr, std::string& error);
    QoreIRValue lowerHashMapSelectImpl(const QoreValue& expr, std::string& error);
    //! Lowers a functional operator and releases its source, if it is a temporary, once the operator has run
    template <typename F>
    QoreIRValue lowerWithSourceRelease(const QoreValue& expr, const QoreValue& source,
            const QoreProgramLocation* loc, bool always_ref,
            std::string& error, F&& lower);
    //! Sets the source of the functional operator being lowered to the base source of its fused pipeline
    void setFunctionalBaseSource(const QoreValue& base_source);
    //! The block that an exception leaving the loop of a functional operator goes to (see the definition)
    class FunctionalLoopExceptionCleanup;
    class LoopBodyRegion;
    //! Lowers code that runs with an element as the implicit argument and its index as the implicit element, which
    //! are restored on every path, also when the code raises an exception (see the definition)
    template <typename F>
    QoreIRValue lowerWithImplicitContext(QoreIRValue element, QoreIRValue index, const QoreProgramLocation* loc,
            QoreIRBasicBlock* loop_cleanup, std::string& error, F&& lower);
    //! Lowers the code of an element of a loop whose implicit-argument context \a loop_ctx (the result of a
    //! PushImplicitLoopContext) the loop began: the element is set and cleared in it (qore#7917)
    template <typename F>
    QoreIRValue lowerWithImplicitLoopElement(QoreIRValue loop_ctx, QoreIRValue element, QoreIRValue index,
            const QoreProgramLocation* loc, QoreIRBasicBlock* loop_cleanup, std::string& error, F&& lower);
    //! the implicit-argument context of a loop for the next lowerWithImplicitArgs() only, which takes it at its start
    //! so that the code that it lowers does not see it (see lowerWithImplicitLoopElement())
    QoreIRValue next_implicit_loop_ctx;
    //! returns true if the loop of a functional operator whose body needs the implicit arguments begins an
    //! implicit-argument context once instead of pushing them for each element (qore#7917)
    bool useImplicitLoopContext() const;
    //! Builds the list<auto> exposed by $$ in a functional operator.
    QoreIRValue createImplicitArgList(QoreIRValue first, QoreIRValue second, const QoreProgramLocation* loc);
    //! Lowers code that runs with the implicit argument list (arg0) or (arg0, arg1) (see the definition)
    template <typename F>
    QoreIRValue lowerWithImplicitArgs(QoreIRValue arg0, QoreIRValue arg1, QoreIRValue index,
            const QoreProgramLocation* loc, QoreIRBasicBlock* loop_cleanup, std::string& error, F&& lower);
    QoreIRValue lowerMap(const QoreValue& expr, std::string& error);
    QoreIRValue lowerSelect(const QoreValue& expr, std::string& error);
    QoreIRValue lowerMapSelect(const QoreValue& expr, std::string& error);
    QoreIRValue lowerHashMap(const QoreValue& expr, std::string& error);
    QoreIRValue lowerHashMapSelect(const QoreValue& expr, std::string& error);
    QoreIRValue lowerIterate(const QoreValue& expr, std::string& error);
    QoreIRValue lowerStreaming(const QoreValue& expr, std::string& error);
    QoreIRValue lowerConsumedTruthValue(const QoreValue& expr, const QoreProgramLocation* loc, std::string& error);
    QoreIRValue lowerLogicalAnd(const QoreValue& expr, std::string& error);
    QoreIRValue lowerLogicalOr(const QoreValue& expr, std::string& error);
    QoreIRValue lowerLogicalNot(const QoreValue& expr, std::string& error);
    QoreIRValue lowerNullCoalescing(const QoreValue& expr, std::string& error);
    QoreIRValue lowerValueCoalescing(const QoreValue& expr, std::string& error);
    QoreIRValue lowerQuestionMark(const QoreValue& expr, std::string& error);
    //! lowers the source of a weak assignment that is a ?: or ?? operator choosing a source that is made unique
    //! (qore_weak_assignment_source_chooses(), qore#7342): the chosen operand is made unique if it is such a source,
    //! and lowered as an expression otherwise
    QoreIRValue lowerWeakSource(const QoreValue& expr, const QoreProgramLocation* loc, std::string& error);
    //! lowers the unique step of a source of a weak assignment that is made unique
    //! (qore_weak_assignment_source_made_unique()) and gives its value: the value that the step read for a source that
    //! another thread can assign (a global, a closure variable, a class static, a path), or the variable read again
    QoreIRValue lowerWeakUniqueSource(const QoreValue& expr, const QoreProgramLocation* loc, std::string& error);
    //! Lowers a typed hash or list construction whose initializer is lowered as the operand \a init
    /** @param type_only a NewComplexHashNode or NewComplexListNode of the type without an initializer */
    QoreIRValue lowerNewComplexFromOperand(QoreIROpcode opcode, const QoreValue& type_only, QoreIRValue init,
            const QoreProgramLocation* loc, std::string& error);
    QoreIRValue lowerCast(const QoreValue& expr, std::string& error);
    QoreIRValue lowerBuiltinTypeConversion(const QoreValue& expr, std::string& error);
    QoreIRValue lowerFunctionCall(const QoreValue& expr, std::string& error);
    QoreIRValue lowerCallReference(const QoreValue& expr, std::string& error);
    QoreIRValue lowerSelfCall(const QoreValue& expr, std::string& error);
    QoreIRValue lowerStaticCall(const QoreValue& expr, std::string& error);

private:
    //! set when lowering stopped at the thread's IR lowering stack reserve; see stackLimitReached()
    bool stack_limit_reached = false;

    //! the number of lowerings and walks that stopped at the stack reserve in this thread when lowering started
    /** see qore_ir_walk_stack_reserve_reached() and stackReserveReached()
    */
    unsigned stack_reserve_stops;

    //! Returns true and sets the lowering error if the thread's stack has reached the lowering reserve
    bool stackReserveReached(std::string& error);

    //! the stack position at which startStackStats() started recording the stack of this lowering, 0 if not recording
    size_t stack_stats_start = 0;
    //! the deepest stack position at a stack check of lowerStatement() since startStackStats()
    size_t stack_stats_deepest = 0;

    //! Records the current stack position if it is the deepest so far (see startStackStats())
    void recordStackStats();

    //! The lowerings of the statements of lowerStatement(), each in a function of its own (qore#8621)
    /** Not inlined, so that the stack frame of lowerStatement(), which every nesting level of the code has, holds
        only the locals of its dispatch, and each level has only the frame of the statement that it lowers: a
        compiler that does not share the stack slots of the cases of one function (Clang at -O0) gave
        lowerStatement() a frame of the locals of all of them
    */
    QORE_INTERN_NOINLINE bool lowerReturnStatement(const ReturnStatement* ret_stmt, std::string& error);
    QORE_INTERN_NOINLINE bool lowerIfStatement(const IfStatement* if_stmt, std::string& error);
    QORE_INTERN_NOINLINE bool lowerDoWhileStatement(const DoWhileStatement* do_stmt, std::string& error);
    QORE_INTERN_NOINLINE bool lowerWhileStatement(const WhileStatement* while_stmt, std::string& error);
    QORE_INTERN_NOINLINE bool lowerForStatement(const ForStatement* for_stmt, std::string& error);
    QORE_INTERN_NOINLINE bool lowerForEachStatement(const ForEachStatement* foreach_stmt, std::string& error);
    QORE_INTERN_NOINLINE bool lowerOnBlockExitStatement(const OnBlockExitStatement* on_block_exit_stmt,
        std::string& error);
    QORE_INTERN_NOINLINE bool lowerAssertStatement(const AssertStatement* assert_stmt, std::string& error);
    QORE_INTERN_NOINLINE bool lowerContextStatement(const ContextStatement* context_stmt, std::string& error);
    QORE_INTERN_NOINLINE bool lowerSwitchStatement(const SwitchStatement* switch_stmt, std::string& error);
    QORE_INTERN_NOINLINE bool lowerTryStatement(const TryStatement* try_stmt, std::string& error);
    QORE_INTERN_NOINLINE bool lowerThrowStatement(const ThrowStatement* throw_stmt, std::string& error);
    QORE_INTERN_NOINLINE bool lowerRethrowStatement(const RethrowStatement* rethrow_stmt, std::string& error);

    //! Native IR lowering for map operator with implicit argument context
    QoreIRValue lowerMapNative(const QoreMapOperatorNode* map, const QoreValue& expr, std::string& error);
    //! Native IR lowering for select operator with implicit argument context
    QoreIRValue lowerSelectNative(const QoreSelectOperatorNode* select, const QoreValue& expr, std::string& error);
    //! Native IR lowering for foldl operator with implicit argument context
    QoreIRValue lowerFoldlNative(const QoreFoldlOperatorNode* foldl, const QoreValue& expr, std::string& error);
    //! Native IR lowering for foldr operator (reverse iteration)
    QoreIRValue lowerFoldrNative(const QoreFoldrOperatorNode* foldr, const QoreValue& expr, std::string& error);
    //! Native reverse-fold lowering over an already-lowered iterable value.
    QoreIRValue lowerFoldrNativeValue(const QoreFoldrOperatorNode* foldr, QoreIRValue input_list,
        const QoreTypeInfo* element_type, std::string& error);
    //! Native IR lowering for map+select operator
    QoreIRValue lowerMapSelectNative(const QoreMapSelectOperatorNode* ms, const QoreValue& expr, std::string& error);
    //! Native IR lowering for hash map operator
    QoreIRValue lowerHashMapNative(const QoreHashMapOperatorNode* hm, const QoreValue& expr, std::string& error);
    //! Native IR lowering for hash map+select operator
    QoreIRValue lowerHashMapSelectNative(const QoreHashMapSelectOperatorNode* hms, const QoreValue& expr, std::string& error);
    //! Apply the element type read before entering a streaming loop
    bool applyStreamingSourceType(QoreIRValue list, QoreIRValue type_state, const QoreProgramLocation* loc,
        std::string& error);
    //! Native IR lowering for streaming operators
    QoreIRValue lowerStreamingNative(const QoreStreamingOperatorNode* op, const QoreValue& expr, std::string& error);
    //! Stage descriptor for fused lazy streaming/functional pipelines.
    struct LazyPipelineStage {
        enum Kind {
            StreamTake,
            StreamDrop,
            StreamTakeWhile,
            StreamTakeUntil,
            Select,
            Map,
            MapSelect,
        };

        Kind kind;
        const QoreValue* primary = nullptr;    //!< limit/predicate/map expression
        const QoreValue* secondary = nullptr;  //!< map-select predicate
        const QoreProgramLocation* loc = nullptr;
        //! Map and MapSelect: the element type of the list that the AST interpreter creates for the operator
        const QoreTypeInfo* ast_element_type = nullptr;
        //! Map and MapSelect: the type of the map expression depends on a narrowed type, so its values can have another
        //! type (see ParseNode::hasNarrowedType())
        bool narrowed_type = false;
    };

    //! Root consumer descriptor for fused lazy pipelines.
    struct LazyPipelineRoot {
        enum Kind {
            Streaming,
            List,
            Foldl,
            MethodJoin,
        };

        Kind kind;
        const QoreStreamingOperatorNode* streaming = nullptr;
        const QoreValue* fold_expr = nullptr;
        const QoreValue* join_expr = nullptr;
        QoreIRValue join_separator;
        const QoreTypeInfo* list_element_type = nullptr;
        const QoreProgramLocation* loc = nullptr;
        bool need_result = true;
        //! List: the last stage is the map, map/select or select operator whose result list is built, which gets
        //! the type that the AST interpreter gives it (see QoreIROpcode::ListSetCommonType)
        bool set_common_type = false;
    };

    //! Returns true if the first stage of a pipeline takes a source that is no list and no iterator as one value
    DLLLOCAL static bool firstStageTakesValue(const std::vector<LazyPipelineStage>& stages);
    //! Collects a supported lazy source chain into ordered stages and an innermost source expression.
    bool collectLazyPipelineStages(const QoreValue& source, QoreValue& base_source,
        std::vector<LazyPipelineStage>& source_stages, std::string& error);
    //! Decides if the list of selectors \a source, which a consumer iterates, is iterated lazily, and records it
    /** It is iterated lazily unless its selectors are stable and the consumer's code - the expressions of \a stages,
        \a consumer_exprs, the lvalue \a written_lvalue and the statements of \a block - does not write the locals that
        they read (qore#5675).  getLazySelectorSource() then gives the decision.

        @return true if the list is iterated lazily
    */
    /** With \a pure_consumer_ok (a map, select, map/select or foldl operator without other stages), a list whose
        selectors have side effects is also evaluated before the iteration when the operator's expressions only
        compute values from numeric elements (qore_ir_consumer_expr_is_pure()), as neither side can observe the other.
        Any other consumer iterates a list of stable selectors over a list whose values hold no reference lazily as
        well (useSelectorSegmentLoop()) when it has at least as many ranges as single indices, which gives the same
        values without building the list of them; a list with more single indices is built first, as a lazy single
        index costs a step of the iteration protocol where the list costs one element (qore#5711).
    */
    bool decideLazySelectorSource(const QoreValue& source, const std::vector<LazyPipelineStage>& stages,
        const std::vector<const QoreValue*>& consumer_exprs, const QoreValue* written_lvalue = nullptr,
        const StatementBlock* block = nullptr, bool pure_consumer_ok = false);
    //! The decisions of decideLazySelectorSource(), by list of selectors
    std::unordered_map<const AbstractQoreNode*, bool> lazy_selector_decisions;

    //! Lowers a pipeline stage with virtual $1/$# values, and with the element as the implicit argument list also at
    //! run time when the stage needs it (see the definition)
    QoreIRValue lowerLazyPipelineStage(const QoreValue& stage_expr, const QoreProgramLocation* stage_loc,
        QoreIRValue element, QoreIRValue index, std::string& error);

    //! Shared native IR lowering for fused lazy streaming/functional pipelines.
    QoreIRValue lowerLazyPipelineFused(const QoreValue& base_source,
        const std::vector<LazyPipelineStage>& source_stages, const LazyPipelineRoot& root, std::string& error);

    //! The instantiation and the cleanups of the variables that the head of a loop declares (qore#9916)
    class LoopHeadLocals;

    //! Native IR lowering for non-reference foreach over a lazy functional/streaming pipeline.
    /** @param foreach_stmt the statement
        @param base_source the source of the pipeline
        @param source_stages the stages of the pipeline
        @param head_locals releases the variables of the statement when a closure or a reference binds one of them
        @param loop_lvars the variables of the statement that the loop itself releases otherwise, or nullptr
        @param error the description of an error
    */
    bool lowerForeachLazyPipelineFused(const ForEachStatement* foreach_stmt, const QoreValue& base_source,
        const std::vector<LazyPipelineStage>& source_stages, LoopHeadLocals& head_locals, const LVList* loop_lvars,
        std::string& error);

    //! Fused native IR lowering for nested streaming and functional-operator chains
    QoreIRValue lowerStreamingFused(const QoreStreamingOperatorNode* op, const QoreValue& base_source,
        const std::vector<LazyPipelineStage>& source_stages, std::string& error);
    QoreIRValue lowerListNode(const QoreValue& expr, std::string& error);
    QoreIRValue tryEmitLValuePathOp(QoreIROpcode opcode, const QoreValue& lvalue,
        const QoreIRValue* rhs, const QoreProgramLocation* loc, std::string& error,
        AssignmentMode mode, LVCompoundOp compound_op = LVCompoundOp::AddAssign,
        LVUnaryOp unary_op = LVUnaryOp::PreInc,
        LVBinaryMutOp binary_mut_op = LVBinaryMutOp::Push,
        const QoreValue& pattern_expr = QoreValue(), bool ref_rv = true);
    bool getAnalysis(const QoreValue& expr, QoreParseAnalysis& analysis) const;
    bool isNeverNothingInt(const QoreParseAnalysis& analysis) const;
    bool isNeverNothingFloat(const QoreParseAnalysis& analysis) const;
    /** Returns true if the value of the right operand of += on a float local is a float, an int or a bool whatever
        the code executed (see design/qore-ir-spec.md, "Native float accumulation"): QoreValue::getAsFloat() then
        converts it exactly as the AST operator converts the operand it adds (qore_plus_equals_float_operand(); the
        two differ only for a char, which such a value never is), so a float add (AddAssignFloat) gives the AST
        result.  The proof is the builder's facts of the lowered value (exactly float, int or bool, assigned and never
        NOTHING: a constant, a typed arithmetic, comparison or conversion result, a read of a variable of that type
        known to be assigned), or the call of a user function or static method of the same Program whose variant is
        fixed at parse time and returns float, which the variant enforces on its return in every execution mode.
    */
    bool isExactFloatAddOperand(const QoreValue& expr, QoreIRValue value) const;
    bool analysisIndicatesInt(const QoreParseAnalysis& analysis) const;
    bool analysisIndicatesFloat(const QoreParseAnalysis& analysis) const;
    bool analysisIndicatesDate(const QoreParseAnalysis& analysis) const;
    bool guaranteedIntType(const QoreValue* expr) const;
    bool guaranteedFloatType(const QoreValue* expr) const;
    bool guaranteedNumberType(const QoreValue* expr) const;
    bool guaranteedStringType(const QoreValue* expr) const;
    bool guaranteedDateType(const QoreValue* expr) const;
    const QoreTypeInfo* selectAnalysisType(const QoreParseAnalysis& analysis) const;
    QoreIROpcode selectNumericOpcode(const QoreValue& left, const QoreValue& right,
        QoreIROpcode int_op, QoreIROpcode float_op, QoreIROpcode any_op);
    QoreIROpcode selectNumericOpcode(const QoreValue& left, const QoreValue& right,
        QoreIROpcode int_op, QoreIROpcode float_op, QoreIROpcode any_op,
        QoreIROpcode number_op);
    //! the opcode that the lowering chooses for an arithmetic or shift operator (Invoke for another node)
    QoreIROpcode arithmeticOpcode(const QoreOperatorNode* node);
    //! the opcode that the lowering chooses for a comparison operator (Invoke for another node): the typed string,
    //! native, general or plugin form
    QoreIROpcode comparisonOpcode(const QoreOperatorNode* node);
    //! the opcode that the lowering chooses for unary minus from the parse analysis of its operand
    QoreIROpcode unaryMinusOpcode(const QoreUnaryMinusOperatorNode* minus);
    //! the local that += changes directly, or nullptr for the lvalue path (\a left_var: the variable of the lvalue)
    const VarRefNode* plusEqualsDirectLocal(const QorePlusEqualsOperatorNode* op, const VarRefNode* left_var,
        bool force_int);
    //! the fused form of += on \a left_var (IncrementLocalInt, AddAssignLocalInt), or Invoke for none (\a value_used:
    //! the value of the operation is used, which rules out AddAssignLocalInt from a local of no type, qore#9912)
    QoreIROpcode fusedPlusEqualsOpcode(const VarRefNode* left_var, const QoreValue& right_expr, bool force_int,
        bool value_used);
    //! the local that -= changes directly, or nullptr for the lvalue path
    const VarRefNode* minusEqualsDirectLocal(const VarRefNode* left_var);
    //! the fused form of -= on \a left_var (IncrementLocalInt), or Invoke for none
    QoreIROpcode fusedMinusEqualsOpcode(const VarRefNode* left_var, const QoreValue& right_expr, bool force_int);
    //! the local that ++ or -- changes with IncrementLocalInt, or nullptr
    const VarRefNode* fusedIncDecLocal(const QoreValue& lvexp, bool int_op);
    //! see loopFloatAddIsNative()
    bool loopFloatAddOperand(const QoreValue& expr);
    QoreIROpcode selectFoldOpcode(const QoreParseAnalysis& analysis,
        QoreIROpcode any_op, QoreIROpcode int_op, QoreIROpcode float_op) const;
    bool ensureBuilderContext(std::string& error) const;
    QoreIRValue tryPluginLowering(const QoreValue& expr, std::string& error);
    QoreIRBasicBlock* createBlock(const std::string& prefix);

    //! True while the lowering lowers a loop that runs no code that can change a list or a hash: the blocks created
    //! then get QoreIRBasicBlock::list_state_stable (see StableLoopBlocks in QoreIRLowering.cpp)
    bool stable_loop_blocks = false;
    //! Continues lowering in the join block of an operator whose operands are lowered in blocks of their own (?:, ??,
    //! ?*, &&, ||, a list of selectors), after laying it out after the blocks that the operands created
    /** The native tiers lower the blocks of a function in layout order, and assign the temporaries of a block to the
        temp scopes open when it is lowered: an operand that calls a function in a try block (or in a block with
        local variables) continues in a block created after the join block, which holds the end of the statement
        (its DiscardTemps), so a temporary that the statement releases at its end (a receiver, or an argument of a
        call that qcc folds) was released only when the next statement ended (qore#6080), and its exception edges
        had no mark of the statement's temp scope (qore#5997).  An if statement lays out its merge block in the same
        way.
    */
    void setJoinBlock(QoreIRBasicBlock* join_block);
    QoreIRValue loadVarRef(const VarRefNode* var, std::string& error, const char* context,
        const QoreValue& expr);
    //! Gives an argument a reference of its own before the next argument is evaluated, and releases its source
    /** @param value the value of the argument
        @param loc the location of the argument
        @param call true if the value is the temporary of a call, whose original stays in the scope of the statement

        @return the captured value
    */
    QoreIRValue captureArgument(QoreIRValue value, const QoreProgramLocation* loc, bool call);

    //! Gives the load of a variable that can hold a reference the exception target in effect, if any
    /** A variable whose type allows a reference (no type or a reference type) can hold one, and its read reads the
        referenced lvalue, which raises an exception if it no longer exists (OBJECT-ALREADY-DELETED for a member of a
        deleted object, PROGRAM-ERROR for a variable of a deleted Program): the exception is handled by the enclosing
        try or scope cleanup, as in the AST interpreter.  The read of any other variable cannot raise, and its load
        gets no exception edge, which would constrain the optimization of the code around it.

        @param load a LoadLocal, LoadClosure, LoadGlobal or LoadThreadLocal instruction, or an AddAssignLocalInt
        instruction, which reads its source as a load does
        @param type_info the declared type of the variable read
    */
    void setReferenceLoadExceptionTarget(QoreIRInstruction* load, const QoreTypeInfo* type_info);
    bool storeVarRef(const VarRefNode* var, QoreIRValue value, std::string& error, const char* context,
        const QoreValue* expr = nullptr, const QoreProgramLocation* guard_loc = nullptr, AssignmentMode mode = AssignmentMode::Normal,
        QoreIRValue* store_result = nullptr);
    LocalVar* getLocalVarFromValue(const QoreValue& expr) const;
    const QoreTypeInfo* getGuaranteedTypeForValue(const QoreValue* expr, const QoreTypeInfo* fallback) const;
    //! Returns the list that an indexed loop over \a list walks, which takes the place of \a list in the statement
    /** The loop walks the contents that the list has when it starts: a list that weak references designate is copied
        (see qore_weak_loop_list()); any other is walked as it is.  The statement keeps the source until the loop has
        ended, so native code takes a reference only if it needs one (see QoreIROpcode::CopyCallArg).  The operator
        releases the list with ReleaseOwnedTemp when its loop ends, before its source: a holder until the end of the
        statement would keep the objects of the list, and make a change of the source copy it

        @param list the source of the loop
        @param loc the location of the loop's operator
    */
    QoreIRValue captureLoopList(QoreIRValue list, const QoreProgramLocation* loc);
    bool lowerCallArgs(const QoreParseListNode* parse_args, const QoreListNode* args,
        std::vector<QoreIRValue>& lowered, std::string& error);
    bool callArgumentMayPassReference(const QoreValue& arg) const;
    //! Returns true if the value of an assignment to a variable can be a reference that the variable now holds
    /** The value of <tt>t = v</tt> and <tt>t += v</tt> in the AST interpreter is the value the lvalue holds
        afterwards, taken as it is (LValueHelper::getReferencedValue()): if \a v is a reference that an untyped
        variable or a variable whose type may be a reference (such as a generic type parameter \c T / \c *T) now
        holds (an element <tt>h.r</tt> holding <tt>\x</tt>, the value of a call), the value is the reference, so
        that <tt>auto r = (t = h.r); r = 5;</tt> assigns \c x.  Reading the variable again gives the referenced
        value instead, so such an assignment whose value is used is lowered as an lvalue path operation, which
        gives the value as the AST interpreter does.
        @param var the variable assigned
        @param right the value assigned or added
    */
    bool assignmentValueMayBeReference(const VarRefNode* var, const QoreValue& right) const;
    bool callArgsMayPassReferences(const QoreParseListNode* parse_args, const QoreListNode* args) const;
    bool markReferenceArgumentAssignmentsUnknown(const QoreParseListNode* parse_args,
        const QoreListNode* args, std::string& error);
    bool callArgumentMayBeRuntimeNothing(const QoreValue& arg) const;
    //! Returns true if the parse has seen an assignment or another change of the variable \a expr before this read
    /** An operator that changes a variable without a value can leave it without one (qore#9903).
        QoreParseContext::isLocalDefinitelyAssigned() gives the state at the end of the variable's scope instead, which
        an assignment after the read gives too
    */
    bool isAssignedAtRead(const QoreValue& expr) const;
    //! Returns true if evaluating an argument of a call can have an effect that the order of evaluation can show
    //! (issue #5784); conservative: only a value and a read of a local variable have none
    bool callArgsMayHaveSideEffects(const QoreParseListNode* parse_args, const QoreListNode* args) const;

public:
    //! Gives the "self" local of the method lowered, the object that a call through self or an unqualified call to a
    //! method is made on; null (the default) for code without one
    void setSelfLocal(LocalVar* n_self_local) {
        self_local = n_self_local;
    }
    //! Gives a plugin dispatch instruction the active handler (see withExceptionTarget())
    /** An exception that the plugin operation raises then branches to an enclosing try/catch in the same function
        instead of returning from the frame (qore#6135).
    */
    QoreIRPluginInstruction* withPluginExceptionTarget(QoreIRPluginInstruction* inst) const {
        return withExceptionTarget(inst);
    }

private:
    //! the "self" local of the method lowered, if any (see setSelfLocal())
    LocalVar* self_local = nullptr;

    //! Emits the check of the object of a call through self (issue #5823), before the arguments are evaluated
    /** The direct calls of a method of a final class or of a final method on self (CallMethodDirect,
        InvokeMethodDirect) call the method without checking the object, so they are always checked; a call that is
        dispatched at run time checks the object itself, after its arguments, so it is checked here only when the
        arguments can show the order (callArgsMayHaveSideEffects()).

        The check has no operand: it takes the current object (see QoreIRBuilder::createCheckCallTarget()).

        @param call the call (QoreDotEvalOperatorNode or SelfFunctionCallNode)
        @param loc the location of the call
        @param check_class the class of the method resolved at parse time, if any
        @param check_method the method resolved at parse time, if any
        @param check_any_class true for a qualified call (Base::m()), which is not virtual: its method is called on
        an object of any class (QoreIRExprInstruction::check_any_class)
    */
    //! Emits the check of the target of a call after its arguments (QoreIRExprInstruction::check_after_args)
    /** @param call the call (QoreDotEvalOperatorNode or SelfFunctionCallNode)
        @param target the value that the method is called on; invalid for a call through self, on the current object
        @param loc the location of the call
    */
    void emitCallTargetCheckAfterArgs(const QoreValue& call, QoreIRValue target, const QoreProgramLocation* loc);

    void emitSelfCallTargetCheck(const QoreValue& call, const QoreProgramLocation* loc,
        const QoreClass* check_class = nullptr, const QoreMethod* check_method = nullptr,
        bool check_any_class = false);
    bool directCallVariantMayRejectRuntimeNothing(const AbstractQoreFunctionVariant* variant,
        const QoreParseListNode* parse_args, const QoreListNode* args) const;
    //! Returns the only variant of \a func, which a call that parsing left without a variant takes when none of the
    //! arguments in \a guarded is NOTHING, or nullptr if the call must be matched at run time (qore#5731)
    const AbstractQoreFunctionVariant* nothingGuardedSingleVariant(const QoreFunction* func,
        const QoreParseListNode* parse_args, const QoreListNode* args, std::vector<size_t>& guarded) const;

    //! Returns true if a call with the variant that the parser found is not made with this variant directly
    /** @param tries_variant_first true for a call that checks its arguments against the variant and finds another one
        if they do not match: such a call keeps a variant that the parser found by a type that is no fact about an
        argument, as an AST call does (see FunctionCallBase::variantMayChange())
    */
    bool overloadedDirectCallNeedsRuntimeDispatch(const QoreFunction* func,
        const AbstractQoreFunctionVariant* variant, const QoreParseListNode* parse_args,
        const QoreListNode* args, bool tries_variant_first = false) const;
    QoreIRValue findLoopInvariantListSize(LocalVar* local) const;
    QoreIRValue findLoopInvariantValue(const QoreValue& expr) const;
    QoreIRValue lowerExprOpOrInvoke(QoreIROpcode op, const QoreValue& expr, const std::vector<QoreIRValue>& operands,
        const QoreProgramLocation* loc, std::string& error, bool has_ref_args = false);
    QoreIRValue lowerExprOpOrInvokeNoGuard(QoreIROpcode op, const QoreValue& expr,
        const std::vector<QoreIRValue>& operands, const QoreProgramLocation* loc, std::string& error);
    QoreIRValue lowerBinaryOpOrInvoke(QoreIROpcode op, const QoreValue& expr, QoreIRValue left, QoreIRValue right,
        const QoreProgramLocation* loc, std::string& error);
    //! returns true if the comparison \a op of the operator \a node may dispatch to a plugin operation (qore#5911)
    static bool comparisonMayDispatchToPlugin(QoreIROpcode op, const QoreOperatorNode* node);
    QoreIRValue lowerUnaryOpOrInvoke(QoreIROpcode op, const QoreValue& expr, QoreIRValue value,
        const QoreProgramLocation* loc, std::string& error);
    QoreIRValue emitHashKeyCompoundOp(const VarRefNode* container_var, const std::string& key_name,
        const QoreValue& key_expr, QoreIROpcode arith_op, const QoreIRValue& right,
        const QoreValue& full_expr, const QoreProgramLocation* loc, std::string& error);
    QoreIRValue emitHashKeyDynamicCompoundOp(const VarRefNode* container_var, const QoreValue& key_expr,
        QoreIROpcode arith_op, const QoreIRValue& right,
        const QoreValue& full_expr, const QoreProgramLocation* loc, std::string& error);
    QoreIRValue emitListKeyCompoundOp(const VarRefNode* container_var, const QoreValue& index_expr,
        QoreIROpcode arith_op, const QoreIRValue& right,
        const QoreValue& full_expr, const QoreProgramLocation* loc, std::string& error);
    //! the store fast paths of an assignment; with \a needs_result, the store gives the value stored as its result,
    //! which is returned as the value of the assignment (qore#7589); otherwise \a value is returned
    QoreIRValue emitHashKeyDirectStore(const VarRefNode* container_var, const std::string& key_name,
        const QoreValue& key_expr, const QoreIRValue& value,
        const QoreValue& full_expr, const QoreProgramLocation* loc, std::string& error, bool needs_result);
    QoreIRValue emitHashKeyDynamicStore(const VarRefNode* container_var, const QoreValue& key_expr,
        const QoreIRValue& value, const QoreValue& full_expr,
        const QoreProgramLocation* loc, std::string& error, bool needs_result);
    QoreIRValue emitListIndexDirectStore(const VarRefNode* container_var, const QoreValue& index_expr,
        const QoreIRValue& value, const QoreValue& full_expr,
        const QoreProgramLocation* loc, std::string& error, bool needs_result);
    QoreIRValue lowerConditionValue(const QoreValue& cond, std::string& error);
    bool tryEmitFusedBranchIfLtLocalInt(const QoreValue& cond,
        QoreIRBasicBlock* true_target, QoreIRBasicBlock* false_target);
    QoreIROpcode selectComparisonOpcode(const QoreValue& left, const QoreValue& right,
        QoreIROpcode int_op, QoreIROpcode float_op, QoreIROpcode any_op);
    QoreIROpcode selectSpecializedComparisonOpcode(qore_type_t node_spec, const QoreValue& left,
        const QoreValue& right, QoreIROpcode int_op, QoreIROpcode float_op, QoreIROpcode any_op);
    bool expressionCanThrow(const QoreValue& expr) const;
    void markLocalAssignmentFromExpression(const QoreValue& exp);
    void markLocalUnassignmentFromExpression(const QoreValue& exp);

    //! Lowers the value operand of an assignment, compound assignment, push, or unshift to \a lvalue
    /** When \a lvalue is a container path, or, unless \a assignment, a variable whose value can be a container,
        and the operand's evaluation creates temps besides its value, the operand is lowered in a temp scope of its
        own that is closed with DiscardTempsKeep, so that those temps (for example a load of the container being
        changed) are released before the mutation evaluates copy-on-write, as the AST releases them when the
        operand's evaluation returns; see design/lvalue-loads-in-ir.md.
    */
    QoreIRValue lowerMutationOperand(const QoreValue& lvalue, const QoreValue& expr,
        const QoreProgramLocation* loc, std::string& error, bool assignment = false);
    //! Releases the operand's own temporary value when a compound assignment to an own-scope lvalue finishes
    /** When \a lvalue has its own operand scope (a container member/element or a reference-capable variable),
        lowerMutationOperand() closes the operand's inner temp scope with DiscardTempsKeep so the operand's own value
        survives into the compound assignment.  Once the compound assignment has run, emit ReleaseOwnedTemp so the
        operand's own temporary value is released at operator end (matching QoreMutationOperandHolder in the AST
        interpreter, qore#10035); a value already consumed by += is a no-op.  An operand whose type cannot hold an
        object is released with the statement's temporaries, as its release cannot be observed.
    */
    void releaseOwnScopeCompoundOperand(const QoreValue& lvalue, const QoreValue& right_expr,
        QoreIRValue right, const QoreProgramLocation* loc);
    //! Lowers an expression whose value is used after other code has run, releasing its other temps
    /** When the expression's evaluation creates temps besides its value, it is lowered in a temp scope of its own
        that is closed with DiscardTempsKeep, so that only the value is kept.  Used for the operands of a mutation
        (see lowerMutationOperand(); also the keys and indexes of a mutated path), and for the list of a foreach
        statement and the value of a switch statement, whose temps would otherwise be held while the body changes
        the containers they refer to; see design/lvalue-loads-in-ir.md.  With \a containers_only, as for those
        statements, the scope is used only if a temp besides the value can be or hold a container, so that the
        value of a string or scalar expression stays directly available to the statement's optimizations.

        @param scoped if not null, set to true if the expression was lowered in a temp scope of its own
    */
    QoreIRValue lowerExpressionInTempScope(const QoreValue& expr, const QoreProgramLocation* loc,
        std::string& error, bool containers_only = false, bool* scoped = nullptr);
    //! Lowers an expression that a functional operator evaluates for an element, as a statement of its own
    /** The temporaries of an element are released when its value has been computed, before the next element, as in
        the AST interpreter (qore#6288): the expression is lowered with lowerExpressionInTempScope() when it can create
        a temporary besides its value whose release a destructor can observe (a call's or a construction's value, an
        object-holding read of a variable that other code can change), and directly otherwise, so that a loop of plain
        reads keeps its optimizations.

        @param scoped if not null, set to true if the expression was lowered in a temp scope of its own (as the AST
        interpreter evaluates it in a QoreStatementTempScope of the element)
    */
    QoreIRValue lowerElementExpression(const QoreValue& expr, const QoreProgramLocation* loc, std::string& error,
        bool* scoped = nullptr);
    QoreIRBasicBlock* getCurrentExceptionTarget() const;
    //! Gives an instruction that can raise an exception the active handler
    /** Without it, an exception raised by the instruction returns from the frame instead of branching to an
        enclosing try/catch in the same function.  Iterator instructions call iterator code (a user
        iterator's next() and getValue(), or a conversion error), which can raise exceptions.
    */
    template <typename T>
    T* withExceptionTarget(T* inst) const {
        inst->exception_target = getCurrentExceptionTarget();
        return inst;
    }
    //! Emits a CheckException targeting the active handler after exit cleanup releases when a released value can hold
    //! an object (qore#10084); emits nothing for immediate-only types or outside an exception handler
    void emitExitReleaseCheck(bool may_hold_object, const QoreProgramLocation* loc) {
        if (may_hold_object) {
            if (QoreIRBasicBlock* handler = getCurrentExceptionTarget()) {
                auto* check_inst = builder.createCheckException(loc);
                check_inst->exception_target = handler;
            }
        }
    }
    //! The constant operands of the check that createElementLimitCheck() makes for each element of a loop
    struct ElementLimitCheck {
        QoreIRValue point;
        QoreIRValue limit;
    };
    //! Creates the constants of createElementLimitCheck(); called before the loop, so that it does not make them again
    //! for each element
    /** @param point a point for which qore_ir_cancel_point_is_element_limit() is true
        @param limit see QoreIRCancelPoint::FoldReverse and DropElement; for other points, a value that is 0, or an
        invalid value to create it
    */
    ElementLimitCheck prepareElementLimitCheck(QoreIRCancelPoint point, const QoreProgramLocation* loc,
        QoreIRValue limit = QoreIRValue());
    //! prepareElementLimitCheck() for the first stage of a pipeline, which takes the elements of the source
    ElementLimitCheck preparePipelineLimitCheck(LazyPipelineStage::Kind kind, QoreIRValue limit,
        const QoreProgramLocation* loc);
    //! Checks the limits of sandboxed code before a loop of an operator takes its next element (qore#10192)
    /** At the head of the loop, before the test for the end, as the AST interpreter checks (QoreElementCancelCheck)

        @param taken the number of elements taken; for FoldReverse, the index of the next element
        @param check the constants, from prepareElementLimitCheck()
    */
    void createElementLimitCheck(QoreIRValue taken, const ElementLimitCheck& check, const QoreProgramLocation* loc);
    void setLoopCheckpointExceptionTarget(QoreIRInstruction* inst, QoreIRBasicBlock* target,
        QoreIRBasicBlock* handler = nullptr);
    bool needsNotNothingGuard(const QoreValue& expr) const;
    bool needsNotNothingGuard(const QoreValue* expr, const QoreTypeInfo* target_type,
        bool allow_maybe_nothing = false) const;
    void maybeInsertNotNothingGuard(QoreIRValue value, const QoreValue& expr);
    void maybeInsertNotNothingGuard(QoreIRValue value, const QoreValue* expr,
        const QoreProgramLocation* loc, const QoreTypeInfo* target_type,
        bool allow_maybe_nothing = false);
    const QoreProgramLocation* getExpressionLocation(const QoreValue& expr) const;
    const QoreTypeInfo* getVarRefTypeInfo(const VarRefNode* var) const;
    const QoreProgramLocation* getVarRefLocation(const VarRefNode* var) const;

    //! Flags for emitBlockCleanups controlling cleanup behavior
    enum CleanupFlags : unsigned {
        CF_NONE = 0,
        CF_SKIP_LVARS = 1,       //!< skip local var cleanup (for return - pre-instantiation handles it)
        CF_FILL_REMAINING = 2,   //!< fill remaining elements in ref foreach (for break and return)
        //! close the catch blocks left (CatchScope entries) in their place among the other cleanups: a catch block
        //! is closed after its own blocks and before the blocks that enclose it, whose on_exit handlers then see
        //! the exception of an enclosing catch block, as in the AST interpreter (qore#6017)
        CF_CATCH_SCOPES = 4,
        //! run the handlers of the scopes left out of line (a ScopeExit that runs them), except where one of them can
        //! return, whose value replaces that of the exit (#5992): for the paths of a debugger's flow requests, which
        //! run only on a request and stay small (#6201)
        CF_HANDLERS_OUT_OF_LINE = 8,
        //! the walk is the block cleanups of a return statement (see return_walk, #6552)
        CF_RETURN_WALK = 16,
    };

    //! Emit block cleanup instructions (handler lowering + ScopeExit + UninstantiateLocal + RefForeach)
    //! from innermost to target depth
    /** Used by return/break/continue to properly unwind on_exit handlers, block-scoped
     *  local variables, and reference foreach state in the correct interleaved order
     *  matching AST mode. Inlines handler code when handlers have been lowered.
     *  @param target_depth the cleanup_stack depth to unwind to
     *  @param error output string for error messages
     *  @param is_error true if exiting due to an exception
     *  @param flags combination of CleanupFlags
     *  @param unwind_temp_depth for a break or continue, the number of temp scopes open where its target was
     *  pushed: the temp scopes above it are released, each before the cleanup of the block that encloses it (see
     *  design/ir-loop-jump-temp-scope.md); SIZE_MAX releases none
     *  @param unwind_loc the location of the break or continue
     *  @return false if lowering failed
     */
    bool emitBlockCleanups(size_t target_depth, std::string& error, bool is_error = false, unsigned flags = CF_NONE,
        size_t unwind_temp_depth = SIZE_MAX, const QoreProgramLocation* unwind_loc = nullptr,
        size_t start_depth = SIZE_MAX);

    //! The target of a break or a continue at the current lowering position (see findLoopJumpTarget())
    struct LoopJumpTarget {
        QoreIRBasicBlock* target = nullptr;
        size_t cleanup_depth = 0;
        size_t temp_depth = 0;
        QoreIRBasicBlock* exception_target = nullptr;
        //! for a break out of a foreach loop: the value of $# to restore
        QoreIRValue old_elem;
    };
    //! Returns the target of a break (\a is_break) or a continue at the current lowering position: the innermost
    //! loop, or for a break also the innermost switch statement; the target is nullptr if there is none
    /** @param max_cleanup_depth only a loop or switch statement pushed at this cleanup depth or below, which
        encloses the block whose cleanup entry is there
    */
    LoopJumpTarget findLoopJumpTarget(bool is_break, size_t max_cleanup_depth = SIZE_MAX) const;
    //! Returns true if a loop or switch statement pushed at \a cleanup_depth was left by an exit that lowers the
    //! handler whose code is being lowered inline (qore#6905)
    /** A HandlerBarrier entry protects the Scope entry of the block whose handler is lowered inline at an exit (its
        handler_start is the depth just above that entry): the loops and switch statements in that block, pushed above
        the protected entry and below the barrier, belong to the blocks that the exit has already left, and the code of
        the handler cannot break or continue them.  A loop that encloses the block of the handler is pushed at the
        depth of the protected entry or below and stays a target.  Only the paths of a debugger's flow requests ask
        for such a target (getScopeFlowPaths()): a break or a continue statement outside a loop or switch statement
        in the handler does not parse.
    */
    bool flowTargetLeftByHandlerExit(size_t cleanup_depth) const;
    //! Lowers the jump of a break or a continue statement to \a jt at the current lowering position
    /** Emits the cleanups of the blocks that the jump leaves (emitBlockCleanups()), the restore of $# for a break out
        of a foreach loop and the branch to the target; the code of a debugger's break or continue request at a step
        event is the same (lowerDebugFlowPath()), so that the two cannot differ.
    */
    /** @param debug_flow true for the path of a debugger's request, whose handlers run out of line
        (CF_HANDLERS_OUT_OF_LINE)
    */
    bool lowerLoopJump(bool is_break, const LoopJumpTarget& jt, const QoreProgramLocation* loc, std::string& error,
            bool debug_flow = false);

    //! The paths of a debugger's flow requests at the step events of the statements of a block between which the
    //! cleanups that a break or a continue emits are the same (see setDebugFlowTargets())
    struct DebugFlowSegment {
        //! the lowering state that the cleanups depend on
        size_t cleanup_depth = SIZE_MAX;
        size_t handlers = 0;
        size_t temp_depth = 0;
        int catch_depth = 0;
        size_t flow_depth = 0;
        size_t scopes = 0;
        QoreIRBasicBlock* exception_target = nullptr;
        //! the shared code of each request, lowered when a step event first needs it
        QoreIRBasicBlock* break_path = nullptr;
        QoreIRBasicBlock* continue_path = nullptr;
        QoreIRBasicBlock* return_path = nullptr;
        //! in the body of a handler lowered inline (InlineHandlerFlow::segment): the end of the handler that the path
        //! of each request (RC_RETURN, RC_BREAK, RC_CONTINUE) branches to, or nullptr for the path of a loop or a
        //! switch statement of the body; the requests that end at the same block share the path
        QoreIRBasicBlock* handler_end[3] = {};
    };
    //! Gives the step event \a dbg the paths of a debugger's return, break and continue requests at the current
    //! lowering position (QoreIRDebugStatementInstruction::flow, issues #6200 and #6201)
    /** Each path gets a block of its own for the event (makeDebugFlowEntries()), which branches to the code of the
        request that the step events of \a segment share (lowerDebugFlowPath()): that of a return statement without a
        value, or of a break or a continue statement to its target (findLoopJumpTarget()), or of the return if there
        is none, as with the AST interpreter.  The events of a handler's statements get no paths: the frame that runs the handler takes
        their requests.  Only called for the step events of code with the paths (QoreIRFunction::hasDebugFlowPaths():
        the debug IR of AOT code, QoreIRFunction::emit_debug_statements); code lowered from the parse tree has step
        events without them (#6201).
    */
    bool setDebugFlowTargets(QoreIRDebugStatementInstruction* dbg, DebugFlowSegment& segment,
            const QoreProgramLocation* loc, std::string& error);
    //! Sets the targets of \a flow to the entry blocks of the paths of a debugger's requests, one for each path: the
    //! requests whose path is the same (a break or a continue that no loop or switch statement takes is a return)
    //! share the block; returns false if a block cannot be created
    /** An entry block is a single branch to its path, so that the edge from the event has the state of the function
        at the event as its input in the analyses of the IR (QoreIRDebugFlowTargets::targets())
    */
    bool makeDebugFlowEntries(QoreIRDebugFlowTargets& flow, QoreIRBasicBlock* break_path,
            QoreIRBasicBlock* continue_path, QoreIRBasicBlock* return_path, const char* break_name,
            const char* continue_name, const char* return_name, const QoreProgramLocation* loc);
    //! Lowers the code of a debugger's request \a rc (RC_RETURN, RC_BREAK or RC_CONTINUE, with the target \a jt)
    //! at the current lowering position into blocks of its own (QoreIRBasicBlock::debug_flow), as a return statement
    //! without a value (lowerReturnWithoutValue()) or the jump of a break or a continue statement there
    //! (lowerLoopJump()), and returns its first block, or nullptr with \a error set on failure; the lowering state
    //! at the current position is unchanged
    QoreIRBasicBlock* lowerDebugFlowPath(int rc, const LoopJumpTarget& jt, const QoreProgramLocation* loc,
            std::string& error);
    //! Gives the ScopeExit \a se, which runs the handlers of the scope whose entry is cleanup_stack[\a scope_entry],
    //! the paths of a debugger's request that its last handler run ends with (#6201)
    /** The request becomes that of the block, as with the AST interpreter (StatementBlock::execIntern()): its path is
        the code of a return statement without a value or of a break or a continue statement placed after the block,
        whose handlers have run: the cleanups of the entries below the scope's and the jump.  The paths are lowered
        once for each scope (scope_exit_flow_paths).  Only for code with step events.  A scope in the body of a
        handler lowered inline (the code of a debugger's request there runs the handlers of the blocks of the body out
        of line) takes the paths of a request made after the block in that body: those of a loop or switch statement
        of the body, or the end of the handler (getScopeFlowPaths() with the handler, qore#7008).
    */
    bool setScopeExitFlowTargets(QoreIRScopeExitInstruction* se, size_t scope_entry, std::string& error);
    //! Gives the ScopeExit \a se past the inline cap outside the cleanups of a return statement, whose handlers can
    //! hand a value over (its result), the paths of setScopeExitFlowTargets(): a request in its handlers replaces the
    //! value that one of them handed over before it, which the entry of each path releases (qore#7008); in the code
    //! of a debugger's request, and at the normal end of a block in the body of a handler lowered inline, where a loop
    //! or a switch statement of the function can take the request of its handlers (qore#7625)
    bool setHandOverScopeExitFlowTargets(QoreIRScopeExitInstruction* se, size_t scope_entry,
            const QoreProgramLocation* loc, std::string& error);
    //! Gives the ScopeExit \a se past the inline cap whose handlers' values replace the value of a return (its
    //! operands, QoreIRScopeExitInstruction::hand_over_return), or one in the cleanups of a return statement that
    //! replaces the value of the return (replacesPendingReturn()) that runs the handlers of the scope of a handler
    //! whose body has the return (the protected scope of emitBlockCleanups()), the paths of the request that the last
    //! handler it runs ends with (qore#7531), in code with the paths of the requests
    /** A request that goes on with the return (a return request, or a break or a continue that ends the function,
        qore#6949) goes on after the ScopeExit as the code does: in the cleanups of a return statement (\a
        handed_over_return nullptr), the return takes what the handlers handed over or its own value; elsewhere, the
        return of the value handed over (\a handed_over_return, see lowerHandedOverReturn()) if one was, else the path
        of a request made after the block (setScopeExitFlowTargets()).  Another request abandons the return: the entry
        of its path releases what the handlers handed over and, in the cleanups of a return statement, the return's
        own value (pending_return), as a request abandons the return of a handler lowered inline (qore#7022), before the
        path of a request made after the block, which goes on with the return that the replaced one resumes.  Leaves
        the builder in the code after the ScopeExit.
    */
    bool setReplacingScopeExitFlowTargets(QoreIRScopeExitInstruction* se, size_t scope_entry,
            QoreIRBasicBlock* handed_over_return, const QoreProgramLocation* loc, std::string& error);
    //! Returns the shared paths of the requests after the handlers of the scope whose entry is
    //! cleanup_stack[\a scope_entry] (scope_exit_flow_paths), lowering them the first time; nullptr with \a error
    //! set on failure
    /** @param hf_index SIZE_MAX, or the index in inline_handler_flow_stack of the handler lowered inline whose body
        has the scope: the paths are those of a request made after the block in that body
        (lowerInlineHandlerRequestPaths(), inline_scope_exit_flow_paths, qore#7008)
    */
    const DebugFlowSegment* getScopeFlowPaths(size_t scope_entry, std::string& error, size_t hf_index = SIZE_MAX);
    //! Lowers the paths of a debugger's requests at the current lowering position in the body of the handler at
    //! \a hf_index of inline_handler_flow_stack (see setInlineHandlerFlowTargets()) into \a paths (return, break,
    //! continue); false with \a error set on failure
    /** @param own_segment the cache of the paths, or nullptr for the segment of the handler's entry
        (InlineHandlerFlow::segment)
        @param max_cleanup_depth only a loop or switch statement pushed at this cleanup depth or below takes a break
        or a continue (see findLoopJumpTarget())
    */
    bool lowerInlineHandlerRequestPaths(size_t hf_index, DebugFlowSegment* own_segment, size_t max_cleanup_depth,
            const QoreProgramLocation* loc, QoreIRBasicBlock* (&paths)[3], std::string& error);
    //! Gives the step event \a dbg of a statement of the body of a handler lowered inline the paths of a debugger's
    //! requests: those of the loops and switch statements of the body, or the end of the handler
    //! (InlineHandlerFlow)
    bool setInlineHandlerFlowTargets(QoreIRDebugStatementInstruction* dbg, const QoreProgramLocation* loc,
            std::string& error);
    //! the paths of the ScopeExit instructions of each scope (setScopeExitFlowTargets())
    std::unordered_map<uint32_t, DebugFlowSegment> scope_exit_flow_paths;
    //! the paths of the ScopeExit instructions of each scope in the body of a handler lowered inline, which go on in
    //! that handler (getScopeFlowPaths() with a handler, qore#7008); the paths of the same scope in
    //! scope_exit_flow_paths are those of the scope's last handler lowered inline (getInlineHandlerFlowEndAt())
    std::unordered_map<uint32_t, DebugFlowSegment> inline_scope_exit_flow_paths;
    //! The end of the body of a handler being lowered inline in the code of an exit, where a debugger's request at a
    //! step event of the body that no loop or switch statement of the body takes goes (#6201)
    /** The request ends the handler, as with the AST interpreter, where the block of the handler returns it to the
        block whose handler it is (StatementBlock::execIntern()), which takes the request of its last handler run: for
        the last handler of the exit, the request becomes that of the block (the paths of the scope, see
        setScopeExitFlowTargets()); otherwise the exit goes on with the next handler (\a join)
    */
    struct InlineHandlerFlow {
        //! the cleanup depth and the temp scope depth where the body starts, and the size of flow_stack
        size_t cleanup_depth = 0;
        size_t temp_depth = 0;
        size_t flow_depth = 0;
        //! the scope whose handler it is, and the index of its entry in cleanup_stack (for every handler with a scope;
        //! the last handler run takes the scope's paths)
        uint32_t scope_id = 0;
        size_t scope_entry = SIZE_MAX;
        bool last = false;
        //! for a handler that is not the last: the code of the exit after the handler; also for the last handler of
        //! the cleanups of a return statement, for a request that ends the function (see return_walk)
        QoreIRBasicBlock* join = nullptr;
        //! true if the exit that runs the handler is the block cleanups of a return statement (return_walk): a
        //! request in the handler that the scope's paths would end with a return of the function (a return request,
        //! or a break or a continue that no loop or switch statement takes) goes on with that return, which returns
        //! its value, as the AST interpreter ends the handler and goes on with the return (qore#6949)
        bool return_walk = false;
        //! try_depth where the body starts: a return request in a try statement of the body, or of the body of a
        //! handler around it below this one, ends that try statement, whose return value (none) replaces the value of
        //! the return that runs the handler, as in the AST interpreter (TryStatement::execImpl(), qore#6949)
        int try_depth = 0;
        //! the exception target of the handler's code (lowerHandlerAtExit()): an exception raised on the code of a request
        //! that ends the body (the release of a return that the request abandons, qore#7022) goes there before the code
        //! after the handler drops the handlers still registered (ScopeTrim), so that they run with it (bug 380)
        QoreIRBasicBlock* exception_target = nullptr;
        //! try_depth at the handler's scope: try_depth less the try statements that the exit running the handler left
        //! (an exit from a try statement in the scope's block); a request that goes on in the handler around it passes
        //! a try statement of that handler's body only if this differs from that handler's try_depth (qore#6949)
        int scope_try_depth = 0;
        //! for the last handler: the code of each request after the handler for a request made in a try statement of
        //! the body (see try_depth), which the scope's paths end
        QoreIRBasicBlock* request_end_try[3] = {};
        //! for the last handler: the code of a break or a continue that goes on as a request of the handler around it
        //! (lowerInlineHandlerOuterRequest()), which they share when that handler's code of both is the same
        //! (propagated_outer_end)
        QoreIRBasicBlock* propagated_end = nullptr;
        //! the code of the handler around it that propagated_end ends with
        QoreIRBasicBlock* propagated_outer_end = nullptr;
        //! for the last handler: the code of each request after the handler (RC_RETURN, RC_BREAK, RC_CONTINUE)
        QoreIRBasicBlock* request_end[3] = {};
        //! the paths of the requests that the step events of the body with the same lowering state share, as the
        //! events of the code do (setDebugFlowTargets()), so that the code of the paths of a handler lowered inline,
        //! which can lower the handlers of the blocks of the body inline in turn, grows with the body
        DebugFlowSegment segment;
    };
    //! the handlers being lowered inline, innermost last
    std::vector<InlineHandlerFlow> inline_handler_flow_stack;
    //! Returns the block after the body of the innermost handler being lowered inline for the request \a rc
    //! (InlineHandlerFlow), creating it if needed; nullptr with \a error set on failure
    QoreIRBasicBlock* getInlineHandlerFlowEnd(int rc, std::string& error, bool in_try = false);
    //! Returns the block after the body of the handler at \a hf_index of inline_handler_flow_stack for the request
    //! \a rc (see getInlineHandlerFlowEnd())
    /** @param in_try true for a request made in a try statement of the handler's body (see InlineHandlerFlow::try_depth)
    */
    QoreIRBasicBlock* getInlineHandlerFlowEndAt(size_t hf_index, int rc, std::string& error, bool in_try = false);
    //! Returns true if the handler at \a hf_index of inline_handler_flow_stack runs in the cleanups of a return
    //! statement: its own exit is one (InlineHandlerFlow::return_walk), or it is a handler of a block of the body of a
    //! handler that does, at any depth (qore#6949)
    /** @param return_request true for a return request, which a try statement of a handler's body between them ends
        with the try statement's own value (InlineHandlerFlow::try_depth)
    */
    bool inlineHandlerInReturnWalk(size_t hf_index, bool return_request) const;
    //! Returns the code of the request \a rc in the handler at \a hf_index of inline_handler_flow_stack that goes on as
    //! a request of the handler at \a outer_index, whose body has its scope (inlineHandlerOuterBody()): the cleanups
    //! of the blocks of that body from where the handler's body starts, then that handler's code of the request
    //! (getInlineHandlerFlowEndAt()); nullptr with \a error set on failure (qore#6949, qore#7040)
    QoreIRBasicBlock* lowerInlineHandlerOuterRequest(size_t hf_index, size_t outer_index, int rc, std::string& error);
    //! Returns the code of a return request in the handler at \a hf_index of inline_handler_flow_stack, which is not
    //! the last of its exit: the handlers of the scope that have not run run, as the normal end of a handler keeps a
    //! return (StatementBlock::execIntern()), then the return goes on; nullptr with \a error set on failure (qore#6999)
    /** @param in_try true for a request made in a try statement of the handler's body, which ends the try statement
        with its own value (see InlineHandlerFlow::try_depth)
    */
    QoreIRBasicBlock* lowerNonLastHandlerReturnRequest(size_t hf_index, bool in_try, std::string& error);
    //! Returns true if a break (\a rc RC_BREAK) or a continue request that ends the body of the handler at \a hf_index
    //! of inline_handler_flow_stack ends the function: the handler is the last of its exit, and no loop or switch
    //! statement around its block takes the request, nor does the code of the handlers around it that the request goes
    //! on in (getInlineHandlerFlowEndAt(), qore#7040)
    bool inlineHandlerRequestEndsFunction(size_t hf_index, int rc) const;
    //! Returns the index in inline_handler_flow_stack of the handler around the one at \a hf_index whose body (its top
    //! block or a block in it) has that handler's scope: the innermost one whose body starts at or below the scope's
    //! entry, or SIZE_MAX if none does (qore#6949)
    size_t inlineHandlerOuterBody(size_t hf_index) const;
    //! Lowers a return statement without a value at the current lowering position: the cleanups of every block and
    //! the return (\a debug_flow: for the path of a debugger's return request, see lowerLoopJump())
    bool lowerReturnWithoutValue(std::string& error, bool debug_flow = false);
    //! The shared ends of the return paths of a debugger's requests (#6201)
    /** The release of the locals of the blocks at the bottom of cleanup_stack, those with no cleanup but their locals
        (Lvars and CatchVar entries), and the return are the same for every return path in them: each path ends with
        a branch to one block of that code (QoreIRBasicBlock::debug_flow_return_tail), so that the code of the paths
        grows with that of the function and not with the product of its statements and its locals.  Keyed by the
        function and the locals of the entries.
    */
    std::map<std::pair<const QoreIRFunction*, std::vector<const void*>>, QoreIRBasicBlock*> debug_flow_return_tails;

    //! Returns true if what a return statement leaves on its way out of the code depends on an error it raises
    /** A try block catches the error, a catch block and a context clean up, the handlers of a block run by how it
        exits, a reference foreach writes its list back, and the destructor of an object can run when a local variable
        whose value can be or hold one leaves its block: the value of a return statement that leaves any of these
        must be checked before it leaves them, as the AST interpreter checks it in the statement (CheckReturnValue).
        The other local variables leave their blocks without running code, as does the variable whose value is
        returned, which stays referenced, so a check when the code returns is the same.

        @param returned_local the local variable whose value the statement returns, if it returns one as it is
    */
    DLLLOCAL bool returnCleanupObservesError(const LocalVar* returned_local) const;

    //! Returns true if a return statement here runs a handler before it returns: an on_exit or on_success handler
    //! of a block that it leaves
    DLLLOCAL bool returnRunsHandlers() const;

    //! Determine if a handler should execute for a given exit type
    /** Handlers are filtered by type:
     *  - OBE_Unconditional: always executes
     *  - OBE_Success: executes on normal (non-error) exits
     *  - OBE_Error: executes only on error (exception) exits
     */
    bool shouldRunHandler(const InlineHandler& handler, bool is_error);

    struct BlockCleanupEntry;

    //! Lower all applicable handlers for the current block at an exit point
    /** Lowers handler code inline into the IR in LIFO order.
     *  @param is_error true if this is an error/exception exit
     *  @param start_index start index in block_handlers (for multi-block context)
     *  @param end_index end index in block_handlers (SIZE_MAX = through the end)
     *  @param barrier_depth cleanup_stack depth to set as a hard floor while a
     *    handler body is being inlined — any `emitBlockCleanups` invoked from a
     *    non-local exit (return/break/continue) inside the handler body skips
     *    the firing Scope entry (which still owns this handler range) so it
     *    can't re-enter `lowerHandlersAtExit` on the same handlers. Cleanup
     *    entries below that Scope, such as block locals, still run. SIZE_MAX =
     *    no barrier. Implemented via a
     *    HandlerBarrier entry pushed on cleanup_stack for the duration of the
     *    handler body lowering.
     *  @param scope the Scope entry of the statement block that owns the
     *    handlers, if any; the scope is left at runtime once the handlers have
     *    been lowered (an inline ScopeExit).  Before each handler, a trim drops
     *    it and the handlers registered after it from the runtime scope, and the
     *    handler is lowered with the scope's handler_exception_target, so the
     *    handlers that have not run yet still run, with the exception, if it
     *    raises one, as in the AST interpreter (StatementBlock::execIntern()).
     *  @return false if lowering failed
     */
    bool lowerHandlersAtExit(bool is_error, std::string& error, size_t start_index = 0,
            size_t end_index = SIZE_MAX, size_t barrier_depth = SIZE_MAX, const BlockCleanupEntry* scope = nullptr);

    //! Lowers one handler inline for lowerHandlersAtExit()
    /** @param handler the handler
        @param keep_handlers the number of handlers registered in the scope before this one, which stay registered
        @param error receives the error message if lowering fails
        @param barrier_depth see lowerHandlersAtExit()
        @param scope_id the ID of the runtime scope that owns the handler, or 0 if none
        @param scope_loc the location of the scope
        @param set_exception_target true if the handler is lowered with @p handler_exception_target as its exception
        target
        @param handler_exception_target the exception target for the handler, or nullptr for none (the exception
        leaves the frame)

        @return false if lowering failed
    */
    /** @param last_run true if the handler is the last of the exit that runs: a debugger's request in it becomes the
        request of the block (see InlineHandlerFlow)
    */
    bool lowerHandlerAtExit(const InlineHandler& handler, size_t keep_handlers, std::string& error,
            size_t barrier_depth, uint32_t scope_id, const QoreProgramLocation* scope_loc, bool set_exception_target,
            QoreIRBasicBlock* handler_exception_target, bool last_run = false);

    //! Returns true when a concrete constant container can be loaded once instead of rebuilt per read
    bool constantContainerLoadsByReference(const QoreValue& expr) const;

    //! Releases the temporaries of the elements of a list or hash literal once the container holds them
    template <typename F>
    void releaseContainerElementTemps(const std::vector<QoreIRValue>& values, F&& element_expr,
            const QoreProgramLocation* loc);

    //! Lowers an expression (see lowerExpression(), which records the value of a functional operator's source)
    QoreIRValue lowerExpressionImpl(const QoreValue& expr, std::string& error);

    //! The source of a functional operator being lowered and the value it gave, for its release after the operator
    struct FunctionalSourceCapture {
        const AbstractQoreNode* node = nullptr;
        QoreIRValue value;
        //! true if the operator's value can be the source's (a source that is not known to be a list)
        bool may_alias = false;
        //! the list that the stages of a lazy pipeline gave a fold, which the fold iterates as its source (foldr $1,
        //! (select l, c)), released after the operator before the source (issue #6262)
        QoreIRValue intermediate;
        //! the Phi of a fold's accumulator, which can hold a reference of its own to the fold's value when the Phi
        //! after the loop cannot take it over (a conditional fold expression, a fused pipeline): released once the
        //! fold's value has a reference of its own (see lowerWithSourceRelease(); issue #6442)
        QoreIRValue accumulator;
        //! the values that the accumulator's Phi gets on the loop's back edges (the value of the fold's expression),
        //! which can keep a reference of their own when the Phi does not take them over (a ternary expression whose
        //! temporaries are discarded, foldl ($1 ? $1 : $2), l), released with the accumulator (issue #6442)
        std::vector<QoreIRValue> accumulator_values;
        //! A source read through a reference belongs to the statement.
        bool may_read_reference = false;
    };
    //! The sources of the functional operators being lowered, innermost last
    std::vector<FunctionalSourceCapture> functional_source_captures;
    //! Releases the temporary that a functional operator's source gave once the operator has run (see the definition)
    class FunctionalSourceRelease;
    //! returns true if the source of the functional operator being lowered is released after the operator (a
    //! temporary or a plain read of a local, see FunctionalSourceRelease)
    DLLLOCAL bool functionalSourceReleased() const;
    //! records the Phi of the accumulator of the fold being lowered, which is released once the fold's value has a
    //! reference of its own (see FunctionalSourceCapture::accumulator)
    DLLLOCAL void recordFoldAccumulator(const QoreIRPhiInstruction* accumulator, QoreIRValue initial);
    //! Releases the value that a functional operator's expression gave once its result container holds it
    /** The container takes a reference of its own, as the AST interpreter's operator pushes the value, which the
        container then holds alone; see the definition.  Nothing is emitted for a value of a type that holds no object,
        or for \a element, the element that the operator's expression reads (<tt>map $1, l</tt>)
    */
    DLLLOCAL void releaseStoredOperatorValue(QoreIRValue value, const QoreTypeInfo* ti, QoreIRValue element,
            const QoreProgramLocation* loc);
    //! Returns the single value that a functional operator over a single value gives, \a unwrapped, read from its
    //! result list \a list, with a reference of its own, and releases the list (see the definition)
    DLLLOCAL QoreIRValue ownUnwrappedOperatorValue(QoreIRValue unwrapped, QoreIRValue list,
            const QoreProgramLocation* loc);

    QoreIRBuilder& builder;
    QoreParseContext* parse_context = nullptr;
    //! true once program_has_plugin_operations is set (loopStateMayBeKept())
    bool plugin_operations_checked = false;
    //! true if a module that the program uses registers plugin operations or lowering callbacks
    bool program_has_plugin_operations = false;
    const AOTConstantReverseMap* constant_reverse_map = nullptr;
    //! Values known to never be NOTHING (produced by typed opcodes)
    std::unordered_set<uint32_t> never_nothing_values;
    uint32_t block_counter = 0;
    uint32_t scope_counter = 0;  //!< Counter for generating unique scope IDs within a function
    int statement_block_depth = 0;  //!< Nesting depth for debug block markers
    //! the release locations of the locals of the blocks being lowered, innermost last: whether the locals of the block
    //! are mapped (QoreIRFunction::local_unwind_locations) and the statement that they are released at (nullptr: the
    //! caller's statement), for the handlers that the blocks declare (qore#6831)
    std::vector<std::pair<bool, const QoreProgramLocation*>> block_unwind_locs;
    //! set in the lowering of a handler: its root block's locals are released at handler_root_unwind_loc (see
    //! InlineHandler::owner_unwind_loc), not at the caller's statement of the handler's frame (qore#6831)
    bool handler_root_unwind_set = false;
    bool handler_root_unwind_mapped = true;
    const QoreProgramLocation* handler_root_unwind_loc = nullptr;
    //! the body of a handler that lowerHandlerAtExit() lowers inline next: its locals are released where those of the
    //! handler's root block are when it runs as a function of its own (InlineHandler::owner_unwind_loc), not at the
    //! statement of the exit that runs it (qore#6831); consumed by the next lowerStatementBlock()
    const StatementBlock* inline_handler_unwind_block = nullptr;
    bool inline_handler_unwind_mapped = true;
    const QoreProgramLocation* inline_handler_unwind_loc = nullptr;
    //! True if the root block that this lowering lowers is the body of a handler (on_exit, on_error, on_success)
    /** The body of a handler has the block event of the debugger, as in the AST interpreter, which makes one for the
        block of each handler that it runs: a handler lowered inline is a nested block, which has it, while the body of
        a handler compiled to an IR function of its own is the root block of that function, which has none (#5870)
    */
    bool handler_body = false;
    //! True if the statements of the code lowered do not all have the same parse options: the code sets the options of
    //! each statement (emitCodeParseOptions()), and its handlers run with the options of the statements that declare
    //! them (InlineHandler::code_po_statement, qore#6293)
    bool code_parse_options_vary = false;
    //! With code_parse_options_vary: true for a function, method or closure, false for top-level code
    bool code_parse_options_function = false;

    //! Sets the options of a statement, if the statements of the code do not all have the same (code_parse_options_vary)
    /** Called before each statement, and where a statement goes on with its own expressions after a block of it: at the
        condition or the iterator of a loop.  The AST interpreter restores the options of the statement there.
    */
    void emitCodeParseOptions(const AbstractStatement* stmt);
    //! true while the block cleanups of a return statement in a try statement of a handler body (handler_body) are
    //! lowered: the value of the return (handover_try_value) is handed to the function that the handler runs for when
    //! the walk leaves the outermost try statement of the handler, as the AST interpreter's try statement gives the
    //! value of its return to the enclosing block when it ends (QoreIROpcode::HandlerReturn, #6074)
    bool handover_try_active = false;
    //! the value of the return of handover_try_active; invalid for a return without a value
    QoreIRValue handover_try_value;
    //! the value of the switch statement whose case with an operator is being lowered: the value of the
    //! QoreSwitchValueOperatorNode in the case's comparison (qore#6252)
    QoreIRValue switch_case_value;
    //! the switch expression whose value is switch_case_value: the guaranteed type of the switch value in the case's
    //! comparison is that of the expression (qore#6252)
    QoreValue switch_case_expr;
    //! the handler body that lowerHandlerAtExit() lowers inline next: its block gets an exception path of its own for
    //! its locals (see lowerStatementBlock(), #6002)
    const StatementBlock* inline_handler_block = nullptr;
    int loop_depth = 0;  //!< Nesting depth of loop bodies (for is_block_exit detection)


    //! Stack of active scope IDs for tracking nested on_exit handlers
    std::vector<uint32_t> scope_stack;

    //! Entry in the block cleanup stack for interleaved cleanup of on_exit handlers,
    //! block-scoped local variables, and reference foreach state on break/continue/return
    struct BlockCleanupEntry {
        //! HandlerBarrier is a sentinel pushed around a handler body being
        //! inlined by lowerHandlersAtExit().  It has no cleanup effect, but
        //! emitBlockCleanups() uses it to skip the firing Scope entry so a
        //! non-local exit inside the handler body cannot re-enter the same
        //! handler range. Cleanup entries below that Scope still run.
        enum Type { Scope, Lvars, RefForeachRecord, RefForeach, Context, HandlerBarrier, CatchVar,
            ForeachElement, ForeachSource, CatchScope };
        Type type;
        uint32_t scope_id = 0;                    //!< scope ID for Scope entries
        size_t handler_start = 0;                 //!< index into block_handlers at scope entry (for inline lowering)
        //! for a HandlerBarrier entry: the number of handlers of the protected scope that stay registered while the
        //! handler runs (those registered before it), which a return in the handler runs after it (#5992)
        size_t keep_handlers = 0;
        //! for the last entry of a try statement that an exit leaves (the Scope entry of its try block, the
        //! CatchScope entry of its catch block): try_depth in the statement, 0 for the other entries (#5992)
        int try_end_depth = 0;
        //! for an entry with try_end_depth: the exception target outside the try statement, which an exception raised
        //! once the statement has ended goes to (#6128; the hand-over of a return in it, #6074)
        QoreIRBasicBlock* try_outer_target = nullptr;
        //! for an entry with try_end_depth: the handler of an exception raised when the try statement ends (qore#6658:
        //! the exception stack of a walk from the body of a handler lowered inline does not hold it): the catch block
        //! of the try statement for its try block, the handler outside the statement for its catch block (nullptr: the
        //! exception leaves the frame)
        QoreIRBasicBlock* try_end_target = nullptr;
        const LVList* lvars = nullptr;             //!< local variables for Lvars entries
        //! the exception target where the entry was pushed, outside the block: an exception that a destructor raises
        //! when a break, a continue or a return releases the locals of an Lvars or CatchVar entry goes there, to the
        //! cleanups of the enclosing blocks and the handler that encloses them, as when the block ends (qore#6084)
        QoreIRBasicBlock* outer_exception_target = nullptr;
        //! the size of the exception stack where the entry was pushed (its top is outer_exception_target): the code
        //! that a non-local exit lowers after the entry's cleanup has the exception targets outside the entry (qore#6643)
        size_t exception_depth = 0;
        const QoreProgramLocation* loc = nullptr;  //!< location for cleanup instructions
        //! the runtime location of the cleanup: the location of the statement whose code the entry's block is, where
        //! the block was entered (QoreIRBuilder::getStatementLocation()); an exit that leaves the block from a
        //! statement in it runs the cleanup in this location, as the AST interpreter ends the block once the
        //! statement in it has ended (qore#6646)
        const QoreProgramLocation* stmt_loc = nullptr;
        QoreIRValue ref_foreach_state;             //!< state handle for RefForeach/RefForeachRecord
        //! for a RefForeach entry: the exception target outside the statement, where an exception raised by the
        //! write-back of the list goes (an enclosing try block's handler, or nullptr to leave the frame; qore#6197)
        QoreIRBasicBlock* ref_foreach_exception_target = nullptr;
        QoreIRValue old_implicit_element;          //!< saved $# for RefForeachRecord/ForeachElement
        QoreValue var_expr;                        //!< loop variable expression for RefForeachRecord
        //! the statement of a RefForeach/RefForeachRecord entry, whose parse options its cleanup runs with
        const AbstractStatement* po_statement = nullptr;
        QoreIRValue context_state;                 //!< Context* handle for Context entries
        LocalVar* catch_var = nullptr;             //!< single local for CatchVar entries (try-catch exception param)
        //! the value of the CatchException of the catch block of a CatchScope entry, which the CatchCleanup that
        //! closes it releases (see QoreIRFunction::catch_cleanup_results, #6079)
        uint32_t catch_result_id = 0;
        QoreIRValue foreach_iterator;              //!< iterator handle released by a ForeachSource entry, if any
        QoreIRValue foreach_list;                  //!< list temporary released by a ForeachSource entry, if any
        QoreIRValue foreach_element;               //!< current element released by a ForeachSource entry, if any
        size_t temp_scope_depth = 0;               //!< temp scopes open when the entry was pushed
        //! the lowering state where the entry was pushed: the number of scope_stack entries, catch_cleanup_depth and
        //! the number of try_catch_cleanup_depth_stack entries
        /** The handlers of a Scope entry that a return, break or continue runs are lowered with this state: they
            run after the exit has left the blocks, catch blocks and try statements inside the block, so code in them
            must not count those (qore#6017)
        */
        size_t open_scopes = 0;
        int open_catch_depth = 0;
        size_t open_try_depth = 0;
        //! true for the Scope entry of a statement block with on_exit/on_success/on_error handlers
        bool block_scope = false;
        //! the exception target of the body of the block of a Scope entry with handlers (block_scope)
        /** An exception raised by one of the scope's handlers lowered inline goes here, while the scope is still
            open at runtime with the handlers that have not run yet: the block's own exception cleanup block (which
            runs them with the exception, then releases the block's locals), or nullptr when nothing in the frame
            encloses the block, and the exception leaves the frame, running them on the way.
        */
        QoreIRBasicBlock* handler_exception_target = nullptr;
        //! For Scope entries of a block with an exception path of its own that releases the locals of the block, or that
        //! nothing encloses: the part of the path after its ScopeExit, where an exception goes that the handlers raise
        //! when a ScopeExit runs them (qore#9860); otherwise nullptr
        QoreIRBasicBlock* after_scope_exit_target = nullptr;
    };
    //! Unified cleanup stack tracking scope exits, block-scoped locals, and ref foreach state
    /** Entries are pushed in nesting order. Reverse iteration gives correct cleanup ordering.
     *  For reference foreach, the ordering is:
     *    RefForeach (state) → Scope (try scope) → RefForeachRecord (state, var, $#)
     *  On break, all three are processed (fill remaining + write back).
     *  On return, all three are processed (write back without fill remaining).
     *  On continue, only body inner entries above RefForeachRecord are processed.
     */
    std::vector<BlockCleanupEntry> cleanup_stack;

    //! Handlers registered for current block, to be lowered inline at exit points
    std::vector<InlineHandler> block_handlers;

    //! True while lowering top-level code
    /** Top-level IR is executed without the IR optimization passes, so the analyses that prove a local list unique
        for a native list push (qore_ir_mark_local_list_pushes()) and a local string unique for an append in place
        (qore_ir_mark_in_place_string_appends()) never run for it; see lowerPush() and lowerPlusEquals() (qore#8695)
    */
    bool lowering_top_level = false;

    //! Local variables of foreach loops assigned each element as it is (AssignmentMode::Element)
    /** Such a variable can hold a weak reference, which a mutation of the variable changes as the AST interpreter
        changes it, through the variable itself; the mutations of these variables therefore use the structured
        lvalue paths instead of the sequences that load and store the variable.
    */
    std::unordered_set<const LocalVar*> foreach_element_locals;

    //! Returns true if an operation that reads and changes the variable must change it through its lvalue
    /** A variable that other threads can change (see isSharedVar() in QoreIRLowering.cpp) is changed in one
        operation, and the variable of a foreach loop (foreach_element_locals) and a variable assigned with := or @=
        (LocalVar::isWeakAssigned()) are changed through the variable itself, as they can hold a weak reference.
    */
    DLLLOCAL bool changesThroughLValue(const VarRefNode* var) const;

    //! Returns true if evaluating \a expr reads, other than as its own value, a local variable that can hold a weak
    //! reference to an object (the variable of a foreach loop, or one assigned with := or @=)
    /** A load of such a variable takes a strong reference of its own, a temporary of the statement that must be
        released before the variable is destroyed when a return statement leaves its block.
    */
    DLLLOCAL bool expressionReadsWeakCapableLocal(const QoreValue& expr) const;

    //! Returns true if evaluating \a expr reads, other than as its own value, a local variable whose value can be or
    //! hold an object and whose release by the cleanups of a return statement can be observed (see
    //! localReleaseObservedByReturn())
    /** The value read is a temporary of the statement, which can keep the variable's object after the variable is
        released: the AST interpreter releases the temporaries of the statement first, so the object is destroyed when
        its variable is, in reverse declaration order with the other locals (qore#6309).
    */
    DLLLOCAL bool expressionReadsReleasedObjectLocal(const QoreValue& expr) const;

    //! Returns true if the cleanups of a return statement release the local, which can be or hold an object whose
    //! destructor sees when and where the object is destroyed
    /** The local is one of a block that the return leaves, or the variable of a catch block that it leaves.  A
        temporary of the statement that keeps the local's object (the value that a method call is made on) makes the
        destructor run after the local is released, at the return statement, so the object is destroyed after the
        locals declared before it (qore#6309) and in the location of the return instead of the one of the cleanup of
        the local's block, as the AST interpreter, which releases the temporaries first, destroys it (qore#7481).
    */
    DLLLOCAL bool localReleaseObservedByReturn(const LocalVar* lv) const;

    //! Emits the block that an exception leaving the body of a value foreach loop goes to before \a outer_target
    /** Releases the element (if valid), the values that map expressions gave from it last (the valid ones, in their
        order: the list holds a reference of its own), the partial result (if valid: the list that a functional operator built so far), the
        iterator (if valid), the list and the loop variables, in this order, as the AST's foreach statement and
        functional operators do when an exception unwinds them, before the handler of the enclosing try block or block
        with handlers runs.  Without \a outer_target, the exception then leaves the function (a synthetic rethrow).
    */
    //! Releases the value of a functional operator's predicate once it has been converted to a bool, if it can
    //! hold an object
    /** The AST interpreter holds the value of the predicate for the element (ValueEvalOptimizedRefHolder) and
        releases it when it has decided on the element; as a temporary of the statement, it was released when the
        next element's value was, or with the statement's temporaries after the operator's values when an exception
        left the operator.  Nothing is emitted for a value that cannot hold an object, whose release cannot be
        observed, or that is the element (\a element) itself.
    */
    DLLLOCAL void releasePredicateValue(QoreIRValue value, const QoreValue& expr, QoreIRValue element,
            const QoreProgramLocation* loc);

    //! Creates the block that restores the implicit element of a foreach statement for an exception that leaves its
    //! body for a handler of this function, and puts it on the exception stack (qore#6432)
    /** Returns nullptr, and changes nothing, when no handler of this function encloses the body: the exception then
        leaves the function.  The block is emitted with emitForeachElementExceptionRestore() once the body has been
        lowered; \a next is set to the exception target that the block continues to.
    */
    DLLLOCAL QoreIRBasicBlock* beginForeachElementExceptionRestore(QoreIRBasicBlock*& next, std::string& error);

    //! Pushes the cleanup entry of a value foreach statement that restores the enclosing element (\a old_element,
    //! the result of the PushImplicitElement before the loop; none if the loop does not set it) on a return from its
    //! body (BlockCleanupEntry::ForeachElement; qore#7379)
    /** The entry is pushed before the loop's other entries, so that a return restores the element after their
        releases, and with the exception stack outside the loop's element exception blocks (\a exception_depth, whose
        top is \a outer_target), so that the code that the return lowers after the restoration does not restore it
        again (see BlockCleanupEntry::exception_depth)
    */
    DLLLOCAL void pushForeachElementCleanup(QoreIRValue old_element, size_t exception_depth,
            QoreIRBasicBlock* outer_target, const QoreProgramLocation* loc);

    //! Emits the block of beginForeachElementExceptionRestore(): it restores the implicit element that the loop set
    //! (\a old_element, the result of its PushImplicitElement) and continues to \a next with the exception, so that
    //! the handlers of the enclosing blocks run with the element of the code around the loop, as in the AST
    //! interpreter, whose foreach statement restores it when the exception unwinds it (qore#6432)
    DLLLOCAL void emitForeachElementExceptionRestore(QoreIRBasicBlock* block, QoreIRBasicBlock* next,
            QoreIRValue old_element, const QoreProgramLocation* loc);

    //! Emits the exception cleanup block of a foreach statement or a functional operator
    /** @param first_values values released before the element: the Phis of the predicate of a map-select or a hash
        map-select that give the element, which the AST interpreter holds no reference of its own to (qore#8006)
    */
    DLLLOCAL void emitForeachExceptionCleanup(QoreIRBasicBlock* cleanup_block, QoreIRBasicBlock* outer_target,
            QoreIRValue iterator, QoreIRValue list, QoreIRValue element, const LVList* lvars,
            const QoreProgramLocation* loc, QoreIRValue partial_result = QoreIRValue(),
            const std::vector<QoreIRValue>& element_values = {}, const std::vector<QoreIRValue>& first_values = {});

    //! Top-level handlers saved before block_handlers is erased
    /** Used by compileAllHandlerIRs() to iterate over handlers that would otherwise
     *  be lost when lowerStatementBlock() erases block_handlers. Only populated at
     *  the top-level block scope (block_handler_start == 0).
     */
    std::vector<InlineHandler> saved_top_level_handlers;

    //! Stack of handler vector sizes at each block entry for nested block tracking
    /** When entering a nested block, push the current block_handlers.size().
     *  On exit, pop and restore to enable proper handler isolation between block scopes.
     */
    std::stack<size_t> handler_stack;

    struct FlowTarget {
        QoreIRBasicBlock* break_target = nullptr;
        QoreIRBasicBlock* continue_target = nullptr;
        bool is_switch = false;
        size_t cleanup_stack_depth = 0;  //!< cleanup_stack depth when this flow target was created
        QoreIRValue old_implicit_element;  //!< saved $# value for foreach loops (for break/continue cleanup)
        size_t temp_scope_depth = 0;     //!< temp scopes open when this flow target was created
        //! the exception target in force when this flow target was created: a continue or break that branches to a
        //! block that checks for cancellation raises it in the scope of the loop, as the loop's own branches do,
        //! and not in a try block that the statement is in inside the loop
        QoreIRBasicBlock* loop_exception_target = nullptr;
    };
    std::vector<FlowTarget> flow_stack;
    //! Push a block cleanup entry, recording the number of temp scopes open where it is pushed
    void pushBlockCleanup(BlockCleanupEntry entry);
    //! Push a break / continue target, recording the number of temp scopes open where it is pushed
    void pushFlowTarget(FlowTarget target);
    //! In the debug IR of the body of a handler compiled as a function of its own, emits the release of what the
    //! handler run has handed over (QoreIROpcode::HandlerAbandonReturn) on the path of a debugger's break or continue
    //! request (\a rc) that abandons the return of the block that the request leaves, where that block decides it
    //! (qore#7625)
    /** @param taken true if the function takes the request (a loop or a switch statement of the body): the return is
        abandoned; false if the request leaves the function: the run of the handler decides
        (qore_handler_abandon_return())
    */
    void emitHandlerAbandonReturn(int rc, bool taken, const QoreProgramLocation* loc,
        QoreIRBasicBlock* exception_target);
    std::vector<QoreIRBasicBlock*> exception_stack;
    //! Scope stack depth at each exception handler's entry point.
    //! Parallel to exception_stack — records scope_stack.size() when each handler was pushed.
    //! Used to set QoreIRInvokeInstruction::exception_scope_depth so the IR interpreter
    //! can execute on_error/on_exit handlers when an invoke throws.
    std::vector<size_t> exception_scope_depth_stack;

    //! Phase 3b: Maps OnBlockExitStatement to compiled handler IR
    //! Stores compiled handlers during lowering, ready for Phase 4 execution
    std::unordered_map<const OnBlockExitStatement*, std::unique_ptr<QoreIRFunction>> compiled_handlers;

    //! Depth of active catch scopes that need CatchCleanup on non-local exit
    int catch_cleanup_depth = 0;

    //! An active catch block (see catch_exit_stack)
    struct CatchExitInfo {
        //! true if it has an exit block, which closes it when an exception leaves it
        bool has_exit;
        //! its catch variable, if any
        LocalVar* catch_var;
    };
    //! the active catch blocks, innermost last (see the lowering of TryStatement, #5968)
    std::vector<CatchExitInfo> catch_exit_stack;
    //! A block with an exception path of its own (lowerStatementBlock()), and the catch blocks without exit blocks
    //! whose statements' exceptions go to it
    struct AnchorCatchInfo {
        //! the block's exception path
        QoreIRBasicBlock* anchor = nullptr;
        //! catch_cleanup_depth in the block
        int catch_depth = 0;
        //! the catch variables of those catch blocks
        std::vector<LocalVar*> vars;
        //! true if there is any
        bool any = false;
    };
    //! the blocks with exception paths of their own being lowered, innermost last (#5968)
    std::vector<AnchorCatchInfo> anchor_catch_stack;
    //! The catch blocks to leave at each exception block of a statement that is an exception target of its own and
    //! runs code before the exception goes on (see pushExceptionAnchor()), once its body has been lowered (qore#6472)
    std::unordered_map<const QoreIRBasicBlock*, AnchorCatchInfo> exception_block_catches;

    //! Makes an exception block of a statement the exception target of the code lowered until popExceptionAnchor()
    /** The block runs code of its own on the exception path before the exception goes on to the handlers of the
        enclosing blocks: the exception cleanup of a foreach statement, the restoration of its implicit element, the
        catch block of a foreach over a reference or of a context statement.  A catch block without an exit block whose
        statements' exceptions go to it is left there first, as at the exception path of a block or a try statement:
        its catch variable is released before the code of the block, the code of the blocks that the exception goes on
        to and their handlers run, as the AST interpreter leaves the catch block when the exception leaves it (#5968,
        qore#6472); emitAnchorCatchLeave() emits that at the start of the block.
    */
    DLLLOCAL void pushExceptionAnchor(QoreIRBasicBlock* block);
    //! Ends pushExceptionAnchor(), keeping the catch blocks to leave at the block for emitAnchorCatchLeave()
    DLLLOCAL void popExceptionAnchor();
    //! Emits the leaving of the catch blocks whose statements' exceptions went to an exception block of a statement
    //! (see pushExceptionAnchor()), at the start of the block's code, after its landing pad if it has one
    DLLLOCAL void emitAnchorCatchLeave(const QoreIRBasicBlock* block, const QoreProgramLocation* loc);
    //! Emits the leaving of catch blocks without exit blocks whose statements raised an exception: their catch
    //! variables are released and the catch blocks of the frame opened since \a catches.catch_depth that are still
    //! open are closed (#5968)
    DLLLOCAL void emitCatchLeave(const AnchorCatchInfo& catches, const QoreProgramLocation* loc);

    //! catch_cleanup_depth at the body of each enclosing try statement, innermost last
    /** An exception raised in a try body lands in that try statement's catch block, so a throw or rethrow there
        leaves only the catch scopes entered since the try body began; the catch scopes that enclose the try statement
        stay active (see catchScopesLeftByThrow()).
    */
    std::vector<int> try_catch_cleanup_depth_stack;
    //! the values of the Return instructions in the try block of each enclosing try statement, innermost last (see
    //! QoreIRFunction::catch_interrupted_returns)
    std::vector<std::vector<uint32_t>> try_return_value_stack;
    //! the number of try statements (their try and catch blocks) that enclose the code being lowered
    /** A try statement runs its blocks with a return value of its own (TryStatement::execImpl()), so a return in a
        try statement in a handler does not replace the value of the return that the handler runs after (#5992).
    */
    int try_depth = 0;
    //! the value of the return statement whose block cleanups are being lowered, which a return in a handler that
    //! they lower inline replaces (#5992)
    /** As in the AST interpreter, where the handlers of a block run with the block's return value and a return
        statement in one replaces it and releases the replaced value (ReturnStatement::execImpl()), the return of a
        handler releases this value when it replaces it.  An invalid value is no value (a return without one), or
        none to release.
    */
    QoreIRValue pending_return;
    //! the value that pending_return took a reference of its own to before the block cleanups, if any, which holds a
    //! reference of the frame until the frame ends; released with it (#5992)
    QoreIRValue pending_return_base;
    //! true while the block cleanups of a return statement are lowered (see pending_return)
    bool pending_return_active = false;
    //! try_depth at the return statement of pending_return
    int pending_return_try_depth = 0;
    //! true while the exit being lowered is the block cleanups of a return statement (CF_RETURN_WALK), not a block end,
    //! a break or a continue (#6552)
    /** A ScopeExit whose handlers run out of line past the inline cap in it leaves the value that they hand over to the
        return, which takes it when its cleanups end (pending_return_handed_over); in another exit, a value handed
        over ends the code around the run as a return statement there would (lowerHandedOverReturn())
    */
    bool return_walk = false;
    //! Lowers the return of the value that handlers run out of line past the inline cap handed over, on the path
    //! where they did, in an exit that is not the block cleanups of a return statement (#6552)
    /** As a return statement at the point of the ScopeExit: the cleanup entries below \a start_depth (the index of the
        scope that the ScopeExit left) are lowered as the block cleanups of a return, and the Return gives the value.
    */
    DLLLOCAL bool lowerHandedOverReturn(size_t start_depth, QoreIRValue result, const QoreProgramLocation* loc,
        std::string& error);
    //! true if the block cleanups of pending_return have a ScopeExit whose handlers run out of line past the inline cap
    //! and hand the values of their returns over (QoreIRScopeExitInstruction::hand_over_return, #6137)
    /** The return takes the value handed over, if any (QoreIROpcode::TakeHandedOverReturn), and a return in a handler
        that replaces pending_return releases it (QoreIROpcode::ReleaseHandedOverReturn).
    */
    bool pending_return_handed_over = false;
    //! the nesting of emitBlockCleanups() and lowerHandlersAtExit() calls (see QORE_IR_INLINE_HANDLER_BUDGET in
    //! QoreIRLowering.cpp)
    int exit_lowering_nesting = 0;
    //! the nesting of the handler bodies being lowered inline by lowerHandlerAtExit()
    int inline_handler_body_depth = 0;
    //! the handler bodies lowered inline since the outermost exit being lowered began
    size_t inline_handlers_lowered = 0;
    class ExitLoweringNesting;
    class PendingReturnScope;
    //! the nesting of the lowering of the paths of a debugger's flow requests (see DebugFlowPathLowering)
    int debug_flow_path_depth = 0;
    //! the handler bodies lowered inline in the paths of the debugger's requests of the function (see
    //! QORE_IR_PATH_INLINE_HANDLER_BUDGET)
    size_t path_handlers_lowered = 0;
    class DebugFlowPathLowering;
    //! the value of the return that a return in a try statement in a handler replaces when the walk of its
    //! cleanups leaves the outermost try statement in the handler (try_end_depth == try_replaced_depth), as the AST
    //! interpreter's try statement replaces it when it ends (TryStatement::execImpl(), #5992)
    QoreIRValue try_replaced_return;
    //! the value that try_replaced_return took a reference of its own to (see pending_return_base)
    QoreIRValue try_replaced_return_base;
    //! the try_depth of the try statement whose end releases try_replaced_return, or 0
    int try_replaced_depth = 0;
    //! true if the end of the try statement of try_replaced_depth releases the value that handlers run out of line
    //! handed over to the return that it replaces (see pending_return_handed_over, #6137)
    bool try_replaced_handed_over = false;
    //! Returns true if a return at the current point replaces the value of pending_return (see there)
    DLLLOCAL bool replacesPendingReturn() const;
    //! Releases the value of the return that a return in a handler replaces (see pending_return)
    DLLLOCAL void releaseReplacedReturn(const QoreProgramLocation* loc);
    //! Hands the value of a return statement in a handler body run out of line (handler_body) to the function that
    //! the handler runs for (QoreIROpcode::HandlerReturn, #6074); in a try statement of the handler, when the outermost
    //! one ends (handover_try_active); an invalid \a value is a return without a value
    DLLLOCAL void emitHandlerReturn(QoreIRValue value, const QoreProgramLocation* loc);
    //! the depth of the statements lowered, for the nesting of DebugStatement instructions (#5816)
    uint16_t debug_nest_depth = 0;
    //! the depth of the statements of the catch block lowered, or -1 (QORE_IR_DEBUG_NEST_IN_CATCH)
    int debug_catch_child_depth = -1;

    //! Returns the number of active catch scopes that a throw or rethrow statement at the current point leaves
    /** These are the catch scopes entered since the body of the innermost enclosing try statement began, or all of
        them when there is none.  Popping more would delete the exception of a catch block that is still running, and
        that a rethrow in it reads after the inner try statement.
    */
    int catchScopesLeftByThrow() const {
        return catch_cleanup_depth - (try_catch_cleanup_depth_stack.empty() ? 0 : try_catch_cleanup_depth_stack.back());
    }

    //! Releases the catch variable of the catch block that a throw or rethrow statement closes (see
    //! catchScopesClosedByThrow()), if any
    void emitCatchVarReleaseForThrow(const QoreProgramLocation* loc);
    //! Closes the catch block that a throw statement closes (see catchScopesClosedByThrow()), if any, after
    //! releasing its catch variable
    void emitCatchCloseForThrow(const QoreProgramLocation* loc);

    //! Returns the number of the catch scopes that a throw or rethrow statement at the current point closes before
    //! it raises the exception
    /** A catch block with an exit block is closed there, after the code in it that the exception leaves; one without
        (see qore_ir_catch_block_needs_exit()) has no code in it that the exception leaves, can only be the innermost
        catch block, and is closed by the statement, as no code can see its exception afterwards (#5968).
    */
    int catchScopesClosedByThrow() const {
        // the innermost catch block that the statement is in: the handlers of a block left by a return, break or
        // continue are lowered with the state of their block (catch_cleanup_depth, qore#6017)
        return catchScopesLeftByThrow() > 0 && !catch_exit_stack[catch_cleanup_depth - 1].has_exit ? 1 : 0;
    }

    VirtualImplicitContext virtual_implicit;

    //! The state of the lowering of a background helper function; see lowerBackgroundHelper()
    struct BackgroundHelperLowering {
        //! the values that the expression takes when the thread starts, in the order in which they are evaluated
        /** Each occurrence of a variable that is not global (except \c self), a member, an implicit argument or element
            of the starting code, a closure, a reference or a find expression; each is held by the parameter with the
            same index in \a params
        */
        std::vector<QoreValue> leaves;
        //! the parameter that holds each value in \a leaves
        std::vector<std::unique_ptr<LocalVar, QoreIROwnedLocalVarDeleter>> params;
        //! true if the expression calls a method of the object of the starting code
        bool uses_self = false;
    };
    //! Set while the expression of a background helper is lowered, null otherwise
    BackgroundHelperLowering* bg_helper = nullptr;

    //! Returns the index of the helper parameter that is the callee of a background expression (qore#7087)
    /** See QoreIRBackgroundInstruction::helper_callee; \a params are the helper's parameters: the object of the
        starting code, if it is used, then those of \a state
    */
    DLLLOCAL static int backgroundHelperCallee(const QoreValue& expr, const std::vector<LocalVar*>& params,
        const BackgroundHelperLowering& state);

    //! The number of background helpers lowered by this lowering and the lowerings nested in it
    unsigned bg_helper_count_own = 0;
    //! Counts background helpers for the outermost lowering, so that the names of their parameters are unique and
    //! deterministic within the function; nested lowerings (handlers, helpers) share their parent's counter
    unsigned* bg_helper_count = &bg_helper_count_own;
    //! The number of the background helper this lowering lowers, if any (see bg_helper)
    unsigned bg_helper_index = 0;

    //! The handler functions compiled by the outermost lowering and the lowerings of the handlers nested in it
    //! (see compileBlockHandlerIRs(), #6087)
    struct HandlerIRCache;
    //! Created by the first handler compiled; the lowerings of the handlers share their parent's
    std::shared_ptr<HandlerIRCache> handler_ir_cache;

    //! Lowers a reference to a parameter of a background helper, or a closure value, while lowering the helper
    /** All other values that a background expression takes when the thread starts are variables in the expression that
        the helper is lowered from (see backgroundStartValueParam())

        @param expr the expression to lower
        @param rv the value; invalid if an error was raised
        @param error the error message, if the lowering fails

        @return true if \a expr is such a value, false if not
    */
    bool lowerBackgroundLeaf(const QoreValue& expr, QoreIRValue& rv, std::string& error);

    //! Returns a new parameter of the background helper being lowered for a value that the expression takes when the
    //! thread starts
    /** The starting code evaluates the values in the order in which their parameters are created

        @param expr the expression that gives the value
        @param type_info the type of the parameter; the default type is auto
    */
    LocalVar* backgroundLeafParam(const QoreValue& expr, const QoreTypeInfo* type_info = nullptr);

    //! Returns a reference to a new parameter of the background helper being lowered that holds a reference
    /** The reference is taken when the thread starts; a reference to the parameter refers to the same lvalue

        @param expr the reference (a ParseReferenceNode)

        @return the reference to the parameter, owned by the caller
    */
    QoreValue backgroundReferenceParam(const QoreValue& expr);

    //! Returns the expression for a value that a background expression takes when the thread starts, in the copy of the
    //! expression that its helper is lowered from (see copy_background_with_params())
    /** @param expr a reference to a variable that is not global, a member, an implicit argument or element, a closure,
        a reference or a find expression

        @return the reference to the parameter that holds the value, or \a expr itself for \c self; owned by the caller
    */
    QoreValue backgroundStartValueParam(const QoreValue& expr);

    //! Lowers a background expression to a helper function and the instruction starting the thread with it
    /** See QoreIRBackgroundInstruction.
    */
    QoreIRValue lowerBackgroundHelper(const QoreValue& expr, const QoreBackgroundOperatorNode* op,
        std::string& error);

    //! Counter for AST-delegated instructions (Call/Invoke with expr, DotEval* except
    //! DotEvalMethodDirect/HashKeyAccess).  Used by lowerMapNative to determine whether
    //! push/pop implicit arg calls are needed for the map body.
    int ast_delegate_count = 0;

    //! Hoisted per-loop values for safe, invariant <list>.size() expressions.
    std::vector<std::unordered_map<LocalVar*, QoreIRValue>> loop_invariant_list_sizes;

    //! Hoisted per-loop values for safe invariant expressions keyed by AST node.
    std::vector<std::unordered_map<const AbstractQoreNode*, QoreIRValue>> loop_invariant_values;
};

#endif
