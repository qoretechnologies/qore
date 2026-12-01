# IR Exception-Branch Temp Scope

Copyright (C) 2026 Qore Technologies, s.r.o.

## Status

Implemented.  Every IR opcode that can raise an exception and branch to a handler
in the same function drains the temp scopes that the exception leaves: the raising
statement's, and every scope nested in the statement that encloses the raising code.

Relevant code:

- `lib/QoreIRBuilder.cpp` — the `create*()` functions record `exception_temp_scope_id`
  in `QoreIRInstruction::temp_scope_id`.
- `lib/QoreIRInterpreter.cpp` — `cleanupToTempScope()`, and the opcode handlers listed
  under *Opcodes that follow the rule*.
- `lib/QoreIRLowering.cpp` — `lowerStatementBlock()` brackets each statement with
  `PushTempMark` / `DiscardTemps`; `lowerExpression()` assigns `exception_target`.

## The two cleanup primitives

The IR interpreter owns node references through a `cleanup` stack of value-slot
ids.  Two primitives release them, and they are not interchangeable:

- `cleanupValues()` drains the **whole** stack and clears every owned slot in the
  frame.  It is correct only when control is leaving the frame for good.
- `cleanupToTempScope(scope_id)` drains back to the `PushTempMark` sentinel with
  that scope id.  Slots registered before that mark — the enclosing statement's
  and enclosing loop's temps — keep their references.

`lowerStatementBlock()` brackets every statement that can create a node temp with
a `PushTempMark` / `DiscardTemps` pair, so at any point during lowering
`QoreIRBuilder::exception_temp_scope_id` names the innermost open mark.

## The rule

An instruction that branches to an in-frame `exception_target` must use the
scoped drain, with the scope that the exception leaves (`exceptionBranchTempScope()`):

    if (!inst->exception_target) {
        return returnAfterUnhandledException();   // leaves the frame: full drain
    }
    cleanupToTempScope(exceptionBranchTempScope(inst), true, false, true);

The scope is the `temp_scope_id` that the instruction recorded at build time,
unless the handler's scope (`QoreIRBasicBlock::getHandlerTempScopeId()`: the scope
that the handler block's first instruction recorded, other than one that opens or
closes a temp scope) is further out: then it is the first scope opened after the
handler's.  An expression can open a temp scope inside its statement's - each
element of a void map has one, as does an expression whose temporaries are released
before the rest of its statement runs (`lowerExpressionInTempScope()`,
`lowerWithImplicitContext()`) - and an exception raised in it leaves that scope and
the statement's.  The AST interpreter releases the temporaries of every expression
and statement that the exception unwinds before the handler runs, so both are
drained: a void map's source list is released before the `catch` block runs, before
an enclosing `foreach` statement's cleanup releases its list, and before the block's
`on_error` handlers run.

A handler is *inside* the frame.  Everything the handler may read, and everything
the code after the handler may read, is still live there: the handler's own scope
and the scopes that enclose it are not drained.  A handler inside the statement
(the exception cleanup block of a functional operator, which releases the
operator's element, list and source itself) records the statement's scope, so only
the scopes nested in the statement are drained before it, as before.

Nothing leaks.  What the scoped drain leaves behind - the marks kept, and the
scopes of the statements that the handler falls through to - is released by the
`DiscardTemps` of the enclosing statement (`try.merge`), or, if the exception
leaves the frame after all, by the full drain in `returnAfterUnhandledException()`.

Native code follows the same rule: `QoreIRToLLVM::getExceptionEdgeTarget()`
releases on the exception edge the cleanup allocas registered since the mark of the
first scope opened after the handler's, or of the instruction's own scope, in the
order of the AST interpreter's unwind (`orderExceptionTemps()`).  Before qore#5689
both drained only the instruction's own scope: a void map whose body raised
released its source after the `catch` block in native code, and in the IR
interpreter after an enclosing `foreach` statement's cleanup and after the block's
`on_error` handlers (`examples/test/ir/exception-edge-temp-drain/`).

## Leaving the frame: temps before handlers, scope by scope

When an exception (or a `thread_exit`) leaves the frame without a handler in it, every exit path goes through
`unwindForException()` (directly, or through `returnAfterUnhandledException()`).  It leaves the open scopes of
blocks with `on_exit` / `on_error` / `on_success` handlers from the innermost, as the AST interpreter unwinds the
blocks (`StatementBlock::execIntern()`): for each scope it releases the temps of the statements of the block, then
runs the block's handlers; the temps of the statements that enclose every scope, and the rest of the frame's values,
are released last (`cleanupValues()`).

`ScopeEnter` records, with the number of handlers registered before the scope (`IRScopeEntry::handler_start`), the
number of temp scopes open then (`IRScopeEntry::temp_mark_count`): those are the marks of the statements that
enclose the block, such as the list of the `foreach` whose body the block is.  The marks pushed after it belong to
the statements of the block, and `releaseScopeTemps()` drains back to the first of them, with its sentinel
(`cleanupToTempMark()`).  A `LandingPad` drains the same way before it runs the handlers of each scope that the
exception left inside the `try` body.

Before (issue #5639), the paths that leave the frame did one of two things, neither of them the AST order:

- `returnAfterUnhandledException()`, the exit of the calls, ran all the handlers first and released the values
  after them, so the temporaries of the statement that raised the exception outlived the `on_exit` handler of its
  block (`on_exit` then `~temp`, where the AST gives `~temp` then `on_exit`);
- most other opcodes released all the values first and left the handlers to the scope exit guard, which released the
  list of a `foreach` statement before the handlers of its body ran, where the AST runs them first.

Native code leaves the frame in the AST order; a function that runs on the IR tier until it is compiled showed the
IR order in its first calls.  `examples/test/qore/statements/on-exit-temporary-order/on-exit-temporary-order.qtest`
records the order for exceptions, returns and breaks in every execution mode, on the IR tier of tiered execution and
as a qcc-compiled executable.

## Every in-frame branch follows the rule

`QoreIRBuilder::append()` records the builder's `exception_temp_scope_id` - the innermost open mark, or 0 for a
statement that creates no node temps and has no mark - on every instruction it creates, and the lowering creates
its own instructions (hash key and list index stores, lvalue paths) through it too. `PushTempMark` and
`DiscardTemps` then set their own scope. Every place where the interpreter branches to an in-frame
`exception_target` drains that scope first, whatever the opcode:

- opcodes that raise and branch themselves (`Invoke*`, `Throw`, `Rethrow`, `Context*`, `Backquote`, `Find`,
  `RefForeach*`, `Summarize`, `TypedForeachNext*`, `ScopeExit`, `Decref`);
- the stores that raise and branch (`StoreLocal`, `StoreClosure`, `StoreGlobal`, `StoreThreadLocal`,
  `HashKeyStore*`, `ListIndexStore`, `ListSetValue`, the `Map*` / `Select*` hash operations, `CallClosureDirect`);
- the comparisons (`Eq*`, `Ne*`, `Lt*`, `Le*`, `Gt*`, `Ge*`, `Cmp*`, `EqHard`, `NeHard` and the plugin comparisons)
  and the constant-key member reads (`HashKeyAccess`, `HashKeyAccessHash`, `HashKeyAccessHashGuarded`) that a try
  block lowers as their plain instructions with the block's handler as their exception target rather than as
  invokes, so that native code keeps their inline paths, native boolean results and the slot access of the members
  of a hashdecl (`QoreIRLowering::lowerBinaryOpOrInvoke()`, `lowerHashObjectDereference()`,
  `qore_ir_comparison_takes_exception_target()`; qore#7904).  Native code branches with the exception check of each
  instruction (`emitExceptionCheck()`, or `emitExceptionCheckIfNothing()` on a slow path), which drains the same
  temporaries on the way to the handler as the landing pad of an invoke;
- `CheckException`, which a block with local variables emits at its end and which is the in-frame branch for
  anything raised while those variables are released;
- the `LValuePath*` family and `Sprintf`, which drained the whole frame (`cleanupValues()`) before an in-frame
  branch, and the cancellation check at loop headers, which did the same;
- scope 0 drains nothing: the statement has no temps, and the innermost mark belongs to an enclosing statement
  whose temps may still be needed.

The drain keeps the mark itself (`cleanupToTempScope(..., keep_mark)`): it releases the temps registered after the
mark's sentinel and removes only the marks above it. An instruction emitted at block level rather than inside a
statement - the check at the end of a block with local variables, the one in its exception cleanup block,
`ScopeExit`, `Decref` - records the scope of the statement that encloses the block, such as the `try` whose body it
is, and that statement runs on after its handler has: its `DiscardTemps` at `try.merge` must still find its mark.
When the mark had been removed, that `DiscardTemps` fell back to the nearest mark - the enclosing typed `foreach` -
and released the list the loop re-reads on every iteration, which crashed. A mark kept for a statement that the
exception did end is removed, with its sentinel, by the `DiscardTemps` of the statement enclosing it.

Before, only the first group drained by scope. A statement that failed in a store or at a block-end check kept its
temps until the enclosing statement ended - after its handler had run, where the AST interpreter had already
released them - and the `LValuePath*` family released the temps of the enclosing statements as well.
`examples/test/ir/exception-temp-scope/exception-temp-scope.qtest` counts the objects destroyed when each handler
runs for every kind of failing statement, including the negative case of a handler inside a loop over a temporary
list, in each execution mode and from a compiled module.

`ContextRef` and `ContextRow` were created without an `exception_target`, so an unknown context key (`%nosuch`)
took the frame-exit path: the interpreter returned from the frame and the exception escaped an enclosing `try` in
the same function, which AST mode caught. `lowerExpression()` sets their target from `getCurrentExceptionTarget()`.

The interpreter's `branchToExceptionTarget()` applies the rule, as do the opcode handlers listed above (through
`exceptionBranchTempScope()`); an instruction that has no target leaves the frame.
`BackgroundInt` (a thread that cannot be started), `SwitchRegexMatch` and `SwitchCaseMatch` had targets that the
interpreter ignored, as did the binary operations, such as `DivAssignInt`, that
`qore_ir_scalar_replace_fixed_aggregates()` puts in place of an `LValuePathCompound` and that keep its target; native
code checks the exception after the division-by-zero helper of `DivAssignInt` and `DivAssignFloat`. `MakeList`,
`MakeHash` and `MakeHashConstKeys` get a target from the lowering when they can raise (`qoreIrContainerLiteralMayRaise()`:
a value checked against a declared element type, a key evaluated at runtime, or a cancellation check); the others get
none, which keeps them available to the optimizations of fixed aggregates.

`DiscardTemps` gets the active target too (`QoreIRLowering::createDiscardTemps()`): a temporary's destructor can raise
when the statement ends, and the statement raises it, as `QoreStatementTempScope` does in the AST interpreter. The
statement's temps and its mark are already gone then, so the branch releases nothing else; native code checks the
exception after the release (`QoreIRToLLVM`, `QoreIROpcode::DiscardTemps`), where `getExceptionEdgeTarget()` finds no
mark for the scope. An instruction that has a target prints it as `exception:<block>` (`QoreIRPrinter`).

## Why it matters: typed foreach

A typed foreach (`foreach int`/`float`/`bool`/`string`) does not allocate an
iterator object.  The preheader takes an owned reference to the list into a value
slot, and `TypedForeachNext*` re-reads that slot, plus the index and limit slots,
on every back edge:

    entry:
      push.temp.mark
      make.list -> %3 ...
      ref.self  -> %4 %3            # owned: live for the whole loop
    foreach.typed.header.1:
      phi -> %7 ...
      foreach.next.string -> %8 %4, %7, %5

`%4` sits in the `cleanup` stack below the loop body's mark.  A full drain at a
`throw` inside the body therefore released the list and set the slot to NOTHING;
the next `TypedForeachNext*` called `size()` on a null `QoreListNode` and the
process crashed after the first iteration.  A loop over `auto` is unaffected:
its `IteratorNext` holds a `FunctionalOperatorInterface*` as a plain integer,
which the cleanup stack does not own.

This is why an exception raised by a *call* inside a typed foreach always worked
— the `Invoke*` opcodes already drained by scope — while a `throw` or `rethrow`
written directly in the loop body did not.

## LLVM / AOT

`QoreIRToLLVM` reads `temp_scope_id` only for `PushTempMark` and `DiscardTemps`, so recording it on every
instruction is inert for the JIT and AOT tiers. Compiled code already released a failing statement's temps before
its handler ran; the compiled-module run of `exception-temp-scope.qtest` checks it.

## Coverage

`examples/test/ir/IRTypedForeachExceptionState.qtest` compares full program output
across the AST, IR, tiered, JIT and AOT tiers for caught throws, single and double
rethrows, nested typed loops, `continue` / `break` / `return` out of a handler,
exceptions that leave the loop, `on_error` handlers, throws nested several statement
scopes below the `try`, and failing `context` initializers, context row references
and `find` expressions inside a typed foreach.

`examples/test/qore/statements/exception-handler-same-frame/exception-handler-same-frame.qtest` raises an exception
from each of the instructions above in a try block, and compares the output in every execution mode and of a
qcc-compiled executable with the AST interpreter's.
