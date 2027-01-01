# The lifetime of temporary values

Copyright (C) 2026 Qore Technologies, s.r.o.

A temporary - a value that an expression creates and that nothing else refers to, such as the object that a call
returns in `getDocument().components.schemas.Pet.getDataType()` - lives until the end of the statement that created
it, in every execution mode (David, 2026-10-25: "all chains, whole statement").  Every part of a chain of member
accesses, element accesses, casts and method calls can therefore use it, including code that reaches it through a weak
reference (an OpenApi3 `SchemaObject` refers to its document weakly), a closure created by one of its methods, or a
call reference to one of its methods.

When a statement ends, the temporaries that it still holds are released in the reverse order of their creation.

A temporary passed to a call as an argument is released when the call returns, as the AST interpreter releases the
argument list of a call (`CodeEvaluationHelper`): the IR interpreter releases the arguments that a call consumes
(`releaseConsumedCallArgs()`, `consumeLastUseCallArgSlots()`), native code clears their cleanup slots
(`QoreIRToLLVM::releaseConsumedCallArgs()`, the `_consume_args` helpers).  An argument created by a call (a function,
method or closure call or an object construction) and a value read from a variable that the read gave a reference of
its own to (see [Values read from variables](#values-read-from-variables)), in the block or the temp scope of the
call, are released there; a value borrowed from a variable or a constant has no reference of the frame to release.

When an argument takes a copy of a weakly designated hash or list returned by a call, the caller keeps the original
until the end of its statement (#7426). Each argument captures its value before evaluation of the next argument.
For example, in `f(x = make(), x.n = 2)` the first argument has the value before the write, and a weak reference to
the container moved into `x` observes the write. This also applies inside a `try` block.  The compiled modes capture
such an argument with `CopyCallArg` and release or keep its source with `ReleaseCallArgSource`.  A loop that walks a
list by index captures the list with the two-operand form of `CopyCallArg`, whose source the statement keeps until the
loop has ended: the interpreter takes a reference, and native code walks the source itself where something holds it for
the whole loop (`QoreIRToLLVM::loopSourceStaysHeld()`) and copies it only if a weak reference designates
it.  When an exception leaves the statement, the captured argument is released with its argument list and a kept
original with the receivers, as the AST interpreter's statement scope holds it
(`qore_ir_build_exception_release_groups()`, which does not count the release as a use).  The AOT aggregate-return
projections remove the capture of the value of a call to a
producer of a fresh list or hash literal, which no weak reference can designate, so that the call stays the operand of
its consumer (`qore_ir_fuse_aggregate_return_projections()`).  A cancellation leaves the function valid: the removal
completes for the captures already chosen, a projection whose rewrite is being prepared restores the facts that the
preparation set, and the rewrite, once started, completes.  A debug build stops an analysis operation at its n-th check
with `QORE_DEBUG_IR_ANALYSIS_CANCEL="<operation>:<n>"` (`examples/test/ir/AggregateProjectionCancellation.qc`).

Only a value defined again for each execution of the call is released by it.  Loop-invariant code motion moves a read
of a local or a parameter that a loop does not write (`qore_ir_is_hoistable_query_load()`) to the preheader of the
loop, and the moved instruction keeps the temp scope of the statement in the loop body that it came from, so neither
the static use count (one use) nor the temp scope tells a hoisted read from an argument defined in an earlier block of
the statement (a call in a `try` block is an invoke that ends its block).  `qore_ir_find_reused_call_args()` gives the
call arguments defined in another block than the call whose block can run again without the defining block running
in between (over the normal and the exception edges, searched within the strongly connected component of the call's
block; an argument defined outside that component is reused without a search); no call releases them or takes their
slot.  The IR interpreter counts such an argument one use more in its use counts (`buildValueUseCounts()`), so
`consumed_call_args`, `consumeLastUseCallArgSlots()` and the moves of a value used once leave it alone with no check at
run time; native code leaves it out of `releaseConsumedCallArgs()` and of the cleanup array that a `_consume_args`
helper or `qore_rt_clear_arg_cleanups()` releases (`buildArgCleanupArray()`).  Such a read lives until the end of the
statement that the preheader belongs to.

The answer is a property of the function, cached for every thread that runs it, so it must not depend on the thread
that computes it: the IR interpreter runs the analysis without cancellation check points, as its other analyses, and
native code fails the compilation when it is cancelled.  Before, a cancelled analysis gave every value as reused, and a
function first called by a thread whose cancellation was pending (one that caught the THREAD-CANCELLED exception) never
released an argument at the return of its call again, in any thread
(examples/test/ir/ReusedCallArgumentCancel.qtest).  Before, `foreach string m in (l) { m.find(text); }` (since the
release of variable reads at call return) and `foreach string m in (l) { toupper(text); }` (before it) released the
hoisted read of `text` at the first call, and every later iteration gave the call NOTHING in the IR interpreter and
native code (qore#5638; examples/test/ir/LoopInvariantCallArgument.qtest).

## Statement boundaries

These parts of a statement are statements of their own: their temporaries are released when their value has been
computed, before the code that follows runs.

| Part | AST interpreter | IR lowering |
|---|---|---|
| every statement | `AbstractStatement::exec()` | `lowerStatementBlock()`: `PushTempMark` / `DiscardTemps` |
| condition of `if`, `while`, `do`, `for` (each evaluation) | `qore_eval_condition()` | `PushTempMark` / `DiscardTemps` around `lowerConditionValue()` |
| initializer and iterator of `for` | `ForStatement` | `PushTempMark` / `DiscardTemps` |
| list of `foreach` | `ForEachStatement` | `lowerExpressionInTempScope()` |
| value of `switch` (the value is kept for the cases) | `SwitchStatement` | `lowerExpressionInTempScope()` |
| return expression (before `on_exit` handlers and local destruction) | the return statement | `DiscardTempsKeep` before `emitBlockCleanups()`, when the expression creates a value with a call and a handler or a local that can hold an object runs before the `Return` (`returnCleanupObservesError()`); otherwise the `Return` releases them, which no code can tell apart, and callee summaries keep the plain body form they recognize |
| `on_exit`, `on_success`, `on_error` handler | `StatementBlock::execIntern()` | the handler's statements |
| operand of a change to a container: assignment to a member or element, compound assignment (`+=` ...) except to a variable of a type without references, `push`, `unshift`. For a compound assignment to a container element, member, or reference-capable variable, the operand's own temporary value is released when the operator ends, unless `+=` has taken it over: in IR code the release follows the `+=`, which is still the operand's last use (`qore_ir_find_released_add_operands()`), and finds an empty slot then; an operand whose type cannot hold an object, such as a string, has no release of its own in IR code, as no destructor shows when it is released; for a compound assignment to a variable of a type without references, it is held until the end of the statement (`QoreIRLValuePathInstruction::operand_held`: such a `+=` does not take it over) | `QoreMutationOperandHolder` | `lowerMutationOperand()` |
| key or index of an lvalue | `LValueHelper::doHashObjLValue()`, `doListLValue()` | `lowerExpressionInTempScope()` |
| expression of a `map` or the map expression of a map-select whose value is not used (each element) | `QoreScopedEvalHolder` | per-iteration `PushTempMark` / `DiscardTemps` |
| each element's expression of a `map` or map-select whose value is used, condition of a `select` or map-select, expression of `foldl` and `foldr`, key, value and condition of a hash `map`, stage of a fused pipeline, condition of a streaming operator (the value is kept; qore#6288) | `QoreScopedEvalHolder` (`QoreStatementTempScope` for the fold expression) | `lowerElementExpression()`: `lowerExpressionInTempScope()` (`DiscardTempsKeep`) when the expression can create a temporary besides its value whose release can be observed (a call's value, an object-holding read of a variable that other code can change) |
| expression of a `background` operator, in the new thread | `op_background_thread()` | the same (the thread evaluates the expression) |
| default value of a parameter, initializer of a class member, of a static class variable and of a hashdecl member, which the callee or the code that creates the object or hash evaluates while the caller's statement runs | `QoreScopedEvalHolder` (`CodeEvaluationHelper::prepareDefaultArgs()`, `qore_class_private::initMember()`, the static variable initializer, `typed_hash_decl_private`) | evaluated without the caller's temp scope |

The expressions that a functional operator evaluates for each element are statements of their own (qore#6288): the
temporaries of an element are released when its value has been computed, before the operator appends it, tests it
or goes on with the next element, in every execution mode, so a `map (new C($1)).get(), l` destroys each object
right after its `get()` call.  Before, an expression evaluated again within the same statement - the expression of a
`map` whose value is used, of a `select`, of `foldl` - kept one temporary per expression, released when the next
element's replaced it.  An expression that raises an exception releases the temporaries that it created before the
exception, as any statement does.  Only an expression that can create a temporary besides its value whose release can be observed
gets a scope of its own (`qore_expr_may_create_observable_temp()`, shared by the AST interpreter and the IR lowering): a
call or a construction that it uses, or a value that can hold an object read from a variable that other code can
change.  The AST operators decide it when they are initialized for parsing and again when the parse of the Program's
code ends (`QoreElementScopeFlags`, `QoreElementScopeParseHelper`), as a reference to a local, or a closure that binds
it, can follow the operator; the element loop reads the decision with the same load as whether the value is used, so
an element costs nothing more.  An operator created at run time without a parse (by the AOT reader or the IR
interpreter) gives every expression a scope.  The blocks
that a functional operator's lowering creates for the code after its loop are laid out after the blocks of its body
(`qore_ir_move_loop_exit_blocks()`): they hold the end of the statement, and native code, which closes a temp scope
in the order of the blocks, otherwise left the temporaries of the body to the enclosing statement, which released
them after the handler of an exception, and after the code that followed the statement in a `try` block.

## AST interpreter

`QoreStatementTempScope` (`include/qore/intern/QoreStatementTemps.h`, `lib/AbstractStatement.cpp`) holds the
temporaries of the innermost scope of the thread.  The chain nodes hand their receiver to it when it is a temporary
(`QoreStatementTempScope::holdReceiver()`):

- `QoreHashObjectDereferenceOperatorNode` (`.member`, `{key}`, slices)
- `QoreSquareBracketsOperatorNode` (`[index]`)
- `QoreDotEvalOperatorNode` (method calls)
- the container casts (`QoreHashDeclCastOperatorNode`, `QoreComplexHashCastOperatorNode`,
  `QoreComplexListCastOperatorNode`; a class cast gives its operand itself)
- `ParseObjectMethodReferenceNode` (`\obj.method()`)

The operators hand the operands that they evaluate to it in the same way, as soon as each is evaluated
(`QoreOperandEvalHolder`): the arithmetic, bitwise, shift, comparison, logical, regex, `keys`, `elements`, `exists`,
`instanceof` and unary operators, `?:` its condition, `[]` its index, `{}` its key and a scalar cast its
operand.  Holding a value when it is created, as the compiled modes
register a temporary when the instruction that creates it runs, gives the same order of release: the right operand
before the left one, and the operand that an operator created for an earlier element of a functional operator when
the operand is evaluated again.  So in `f(h + {"a": o}) + (o = NOTHING) + mark()` the hash literal, an operand of
`+`, lives until the end of the statement, and the object is destroyed after `mark()`, as in the other execution
modes (David, 2026-11-10, qore#5712: "all chains, whole statement").  An operand that the operator takes into its
result is not held, and the operands of a functional operator's expression are held by the scope of each element.  When
an exception leaves the statement, these operands are released with the receivers, after the argument lists that the
exception interrupted; the compiled modes order them the same way (`qore_ir_build_exception_release_groups()` puts the
operands of the corresponding instructions in the receiver class).

A value borrowed from a variable is not held by these nodes, and a value that a read of a variable gives a
reference of its own to is held by the variable reference itself (see [Values read from
variables](#values-read-from-variables)).  Nor are strings, numbers, binaries, dates, and ints and floats outside the
inline range (nodes), which hold no other values, so their lifetime cannot be observed; an operator that returns its
operand (unary plus) then returns such a value owned, never one that only the scope holds.

The left operand of a binary operator whose right operand is evaluated (`QoreBinaryOperatorNode::snapshotLeft()`)
gets a reference of its own when it is borrowed (`QoreLeftOperandEvalHolder`), held while the operator runs, unless
the right operand only reads a variable whose type does not take a reference, which runs no code (the test is made once
for each operator): the right operand can change the value in place (qore#7722) or reassign the variable and free it (qore#8997), as in
`(o ?? 0) + o.m(o = NOTHING)`.  An object borrowed from a weak reference gets a weak reference (`tRef()`) instead,
so that it is destroyed when its last strong reference is released, as in the other modes; the weak read marks the
object in a thread-local variable, which every read that borrows an object strongly clears
(`qore_last_weak_object_borrow_tls`).  The operand of a change to an lvalue path is pinned the same way while the
path is evaluated (`QoreScopedEvalHolder::pinBorrowed()`), or before the temporaries of an operand evaluated as a
statement of its own are released, and so is the key of a hash literal while its value is evaluated.  An operand
that a later operand of the same operator can free is pinned the same way (`QoreBorrowedValuePin`) when the later
operand is evaluated: the start index of a range (`l[a..b]`), the offset and length of `extract` and `splice`, and the
key of `hmap` and `hmapselect`; the list operand of `hmap` and `hmapselect`, a list or an `AbstractIterator` object,
gets a reference of its own while it is iterated, as the operand of `map` does.

The left operand is held only while its operator runs; an object that a variable reads through a weak reference is held
by the statement as well (`QoreStatementTempScope::holdWeakRead()`), as a weak reference, when the read gives it
borrowed (`qore_peek_weak_object_borrow()` tells it by the weak-borrow mark) and other code can assign the variable
during the statement: a closure-bound variable (also a local that a reference was taken to; `VarRefNode::evalImpl()`),
or the variable that a reference held by a local refers to (`qore_local_reference_eval()`, after the reference has been
resolved, as the temp scope is suspended while it is); a global or thread-local variable gives a reference of its own.
A closure or a reference can assign such a variable in a part of the statement that is evaluated after the operator that
read it has returned its operand, as in `(w ?? 0) + r` where reading `r` runs a closure that assigns `w`.  The weak
reference of a local that no other code can reach stays in the variable, and keeps the memory of the object valid,
unless the statement itself assigns the variable, which the operators handle as above.  The scope holds the object
itself with `QoreObject::tRef()`, under the key of the site with a bit set that marks the entry as weak, so the hold
allocates nothing; a site has one entry whatever it holds.  The IR interpreter and native code read through a
reference with `qore_local_reference_eval()` too: when they run under an AST statement (tiered mode, or IR code
called from AST code), the weak hold goes into that statement's scope until it ends; with no scope, nothing is held.

The IR interpreter and native code borrow the object of a weak reference that a load of a local gives as well, and
keep its memory, as the AST interpreter's left operand does, until the last use of the load's value (qore#9249): a
later operand of the operator that uses the value, or a later argument of the call, can clear the variable and the last
strong reference, as in `w === r` where reading `r` runs a closure that clears `w`, or in
`w + ((o = NOTHING) ?? (w = NOTHING) ?? 1)`.  The IR interpreter pins the object of such a load (`LoadLocal`,
`LoadClosure`) with `QoreObject::tRef()` (`IRCallFrame::weak_load_pins`; a closure-bound variable gives it with the
reference taken under its lock, `ClosureVarValue::evalWeakBorrowed()`), released with the load's entry in
`weak_load_temp_slots`: at the last use, when the slot is overwritten, at the end of the statement, and when the frame
ends.  Native code stores a weak reference to the object in the cleanup slot of the load
(`qore_rt_weak_load_cleanup_value()`), which the slot's release at the last use, at the end of the statement or on an
exception releases; it reads the value of a closure-bound variable as an operand with a reference of its own
(`qore_rt_load_local()`).  A list, a hash, a string or another value with a reference that the variable holds itself at
the time of the load, not through a weak reference, is read with a reference of its own
(`qore_rt_load_local_weak_owned()`), except by the load of a container that a store changes in place, which borrows it.
That reference is released after the last use, also when an invoke in a `try` block makes it
(`QoreIRToLLVM::releaseWeakLoadsAtInvoke()`). A value that a `??`, `?*` or `?:` gives as an argument of a call, its
only use, is released when the call returns (`QoreIRToLLVM::findMergedWeakLoads()`), and at the end of the statement
for another use, or if the variable is bound by a closure and its load has no slot of its own. An exception that the
release raises is raised there, before the next instruction. A change in place that finds the container shared copies
it, and another weak reference to it is then left with the old one. A load that is the receiver of a call keeps the
object until the call returns instead (qore#6590), and, if the call has an argument, also a value that the variable
holds itself (`qore_rt_load_local_weak_receiver_args()`), as an argument can assign the variable; without an argument
the value is borrowed, so that the code called can change it in place, as in the AST interpreter. Only the memory of
the object of a weak reference is kept for any other operand, so the object is destroyed when its last strong
reference is released, during the right operand, in every mode.

An implicit argument (`$1`) is the element as it is, so a call can have a weak reference itself as its receiver, also
through a selection or a cast of the element.  No load keeps the object then: the call keeps it until it returns, as
`qore_object_private::startCall()` does in the AST interpreter (`qore_rt_dot_eval_method_direct_impl()` in native code
and `tryExecuteInterpreterInlineIRWeakReceiver()` in the IR interpreter).  Native code never enters a method directly
with such a receiver.

## Values read from variables

A read of a variable that gives the code a reference of its own to the value gives a temporary of the statement,
which lives until the statement ends like any other temporary (David, 2026-11-09, qore#5638: "we cannot lose
expression results needed to execute a statement while the statement is being evaluated").  These reads are:

- a read through a reference: a local or a parameter that holds a reference (`auto v = \o;`, a `reference<T>`
  parameter, a reference to a member of `self` or to a global), also when the variable that holds the reference is
  closure-bound or holds a reference to another reference;
- a read of a closure-bound local, a global or a thread-local variable, which is read under the variable's lock; a
  local that a reference is taken of (`\o`) anywhere in its function is read this way in the whole function, also by
  a statement that does not use the reference;
- a read of a static class variable (`S::s`, `StaticClassVarRefNode`, `LoadStaticVar`) or of a member of `self`
  (`m`, `SelfVarrefNode`, `LoadSelfMember`), which is read under the lock of the class or the object.

The first change for qore#5638 (033fd1f8cd) said that static class variables and members of `self` already gave
the same results in every mode: that was so only for a receiver.  As an operand the AST interpreter released such a
read when the operator returned while the other modes held it, and as an argument native code (JIT, tiered, a qcc
executable) held it to the end of the statement; both now follow the rule below.

An element lookup first evaluates its receiver, then its key or index, and takes its own reference to the
result. A plain local can then release its extra read before a write in the same statement. In particular,
`h{k} ?? (h{k} = v)` no longer copies the whole hash on every miss (qore#9234).

For other variable receivers and nested lookups, the AST checks for an indexed assignment to the same
root variable when it enters the right operand of `??`, `?:` or `||`. It uses the holds already recorded
for the left operand, without evaluating any expression again. The compiler emits `ReleaseIndexReceiver`
only if it finds an element assignment rooted in that variable later in the statement. A bounded search
that finds no assignment leaves the hold in place. The ordinary local read pass alone handles its own
loads, including those that might hold a reference or occur at top level.

Both paths require a runtime container type with scalar leaves, a false `needs_scan()` and no weak
reference designating the container. The type check excludes weak elements and callbacks which the scan
count alone cannot rule out. A temporary returned by a call or a cast retains its statement lifetime.
The key, the lookup result and any other references keep their usual lifetimes.

A write can still copy the container in a try block, for class statics or when the value type permits
objects (including an untyped hash or `hash<auto>`). The compiler examines at most 64 instructions
after the lookup, including instructions on alternative paths. A later write outside that search
can still incur a copy.

The statement holds the value as long as it uses it, by what it is used for (David, 2026-11-09):

- the receiver of a chain (a method call, a member or element access, a cast, a call reference and the callee of a
  call through a call reference), the operand of an operator (`!v`, `v && ...`, `v ? ... : ...`, `exists`,
  `instanceof`, a comparison, `keys`, `elements`, `??`, `?*`; not the sequence of a slice, which the slice releases
  when it has been made), the source of a functional operator, the
  value of an assignment, an element of a literal and the value of a `return` statement live until the end of the
  statement (a `return` statement releases its temporaries before the `on_exit` handlers run).  So in
  `auto v = \o; string s = v.name() + (o = NOTHING) + mark();` the object that `v` gave is destroyed after `mark()`
  has run, also when a call later in the statement throws;
- an argument of a call - of a function, a static method, a method, a method of `self`, a closure, a call reference,
  a constructor, a builtin function, also of a builtin conversion that compiled code runs inline (`boolean()`,
  `int()`, `float()`, `string()`) - is released when the call returns, as every argument is: the call cannot use the
  value after it returns, and a callee that keeps it holds a reference of its own.  So in
  `string s = f(v) + (o = NOTHING) + mark();` the object is destroyed by the assignment, before `mark()` runs.

An expression evaluated for each element of a `map` keeps the value that it read last only, as for any other
temporary.

The IR interpreter and native code keep the result of such a load in the temp scope of the statement until
`DiscardTemps` (a load through a reference is owned: `qore_local_reference_eval()`, `LoadLocal`), except a value whose
lifetime cannot be observed (`QoreStatementTempScope::isObservable()`), which the AST interpreter does not hold and
which `ReleasePlainLocalRead` can release earlier (qore#8702).  The AST
interpreter holds it in the innermost `QoreStatementTempScope` (`VarRefNode::evalImpl()`,
`SelfVarrefNode::evalImpl()`, `StaticClassVarRefNode::evalImpl()`, `QoreStatementTempScope::holdRead()`), which takes
a reference of its own: the code that evaluated the variable keeps its reference, so a value that it keeps after the
scope ends (the scope of a condition, or of an operand that is a statement of its own) stays valid.  Handing the
read's reference over to the scope instead would make the value borrowed from the scope, which ends before the code
that evaluated it is done in the scopes that keep their value (a switch value, an lvalue key, an operand of its own,
the class cast that gave its operand itself, a26c622cb7), so it is not done.  A scope holds its first four values in
storage of its own (`InlineCapacity`), so a statement allocates no memory for them.

A value that a callee, or the code that creates an object or a hash, evaluates while the caller's statement runs -
a default argument, a member initializer, a hashdecl member default, a static variable initializer - is evaluated as
a statement of its own (see [Statement boundaries](#statement-boundaries)): a read that it makes is not a temporary of
the caller's statement, which it would otherwise be held by (`dflt() + (gd = NOTHING)` with `*E e = gd` destroyed the
object after the caller's statement in the AST interpreter only).

An argument is released at the return of the call:

- AST interpreter: the argument list of a call reads a variable given as an argument without handing the value to
  the statement (`evalCallArg()` of `VarRefNode`, `SelfVarrefNode` and `StaticClassVarRefNode`, used by
  `qore_list_private::eval()`; a declaration that creates an object, `VarRefNewObjectNode`, overrides it with a normal
  evaluation), so the argument list holds the only reference that the read took and releases it when the call returns
  (`CodeEvaluationHelper`);
- IR interpreter: a value read by `LoadLocal`, `LoadArg`, `LoadClosure`, `LoadGlobal`, `LoadThreadLocal`,
  `LoadSelfMember` or `LoadStaticVar` and used
  once, as an argument of a call in its block or temp scope, is consumed by the call as a temporary created by a call
  is (`buildValueUseCounts()`: `consumed_call_args`); only a read that owns its value has a cleanup entry to release;
- native code: such a read is released by `QoreIRToLLVM::releaseConsumedCallArgs()` when the call returns, or passed
  to a `_consume_args` helper with its cleanup slot.  A read through a reference keeps its reference in the slot of
  its read site (`emitReferenceLocalRead()`), which holds the cached value's predecessor when the local holds no
  reference, so the slot is released only if it holds the value read (`qore_rt_release_reference_read()`).  A read
  that a later write to the local can release before its last use takes a second reference of its own, in a cleanup
  slot of the value (`overwritten_local_reads`: `f(v, \x)`, `f(v, (v = x))`), which is released as well;
- a builtin conversion that the lowering runs inline (`lowerBuiltinTypeConversion()`: `ToBool`, `ToInt`, `ToFloat`,
  `ToString`) releases its argument after it with `ReleaseOwnedTemp`, as the call it replaces would.

These reads are not held:

- a value borrowed from the variable: a local that holds the value itself, and a variable that holds a weak
  reference, which reads as its target (the statement or the operator holds a weak reference to such an object, which
  does not keep it alive; see above); no mode keeps such a value after the variable is assigned
  another value in the same statement (`o.name() + (o = NOTHING)` and `(o && (o = NOTHING))` destroy the object before
  the rest of the statement runs).  The IR interpreter reads a local's value from its slot cache with a reference of
  its own, which kept the operand of an operator to the end of the statement; a load of an IR-only local that is used
  once, as the operand of an operator whose value keeps no reference to it (`ToBool`, `Not`, a comparison,
  `InstanceOfBool`, `Exists*`, `Elements*`, `IsNullOrNothing`), and that no write to the local can release before it
  is used, is borrowed as the base of a method call is (`interpreter_borrowed_bases`,
  `qore_ir_operator_keeps_no_operand()`);
- the reads made while a reference is resolved: the lvalue expression of a reference is evaluated in the context of
  the code that created the reference, with the temp scope of the statement suspended
  (`QoreStatementTempScopeSuspension`, the first member of `RuntimeReferenceHelperBase`), so the variable that it
  names and the temporaries of its keys and indexes are released when the reference is resolved, and the read through
  the reference is held as a whole by the variable reference that read it.  The suspension also keeps a reference
  that compiled code resolves (`qore_local_reference_eval()`, `ClosureVarValue::eval()`) from holding a value in the
  scope of the AST statement that called the compiled code.

## IR interpreter and native code

All owned instruction results are kept in the cleanup vector (interpreter) or cleanup slots (native code) of the
statement's temp scope until `DiscardTemps`.  Method call receivers used to be released when the call returned
(`releaseDeadMethodCallBase()` in the interpreter, `is_dot_eval_base_release` in `QoreIRToLLVM`, from 36643fca8a);
that release was removed, so a method chain keeps its receivers to the end of the statement as well.  Only the strong
reference that a load of a weak local variable takes is still released at its last use (`weak_load_result_ids`,
`weak_load_temp_slots`): in the AST interpreter, a variable read is not held either.

A read of a plain local (`qore_ir_is_plain_local_read()`: not through a reference, not of a closure-bound or a
top-level local, in a function that creates no reference; its storage can be IR-only or AST-visible, as for the
locals of a statement in a `try` block, whose calls carry their expressions) holds a reference of the frame, while
the AST interpreter borrows the value from the variable; the two differ only when the statement writes the variable
after the read, which destroys the value in the AST interpreter (qore#5712):

- a read that is a call argument is released when the call returns (`read_needs_release_at_return()` in the IR
  interpreter's `buildValueUseCounts()`);
- a read whose uses are all later in its block and only take values from it - an element of a list or hash literal
  (`MakeList`, `MakeHash`, `MakeHashConstKeys`), the receiver of a member read (`HashKeyAccess`) and an operand of
  `AddAny` - is released after its last use when the statement can write the local later, in the read's block or in a
  block that the statement continues in (a `try` block, `&&`, `||` and `?:` split a statement into blocks):
  `QoreIRFunction::releasePlainLocalReadsBeforeWrites()`, which runs after `computeIROnlyLocals()`, inserts
  `ReleaseOwnedTemp`; a read whose local is declared with, or whose value facts give, a type that holds no other
  values (an int, a float, a bool, a string, a date, a binary or a number) is skipped, as its release cannot be
  observed (`qore_ir_value_may_be_observable()`).  So `f((o,)) + (o = NOTHING) + mark()` and
  `o.n + (o = NOTHING) + mark()` destroy the object before `mark()` runs.  A slice is not such a use: as the source of
  a functional operator, the AST interpreter iterates the sequence itself (`map $1, l[0..(l = ()).size()]`).
- an operator whose value holds no reference to its operands (`qore_ir_operator_keeps_no_operand()`: a conversion to
  bool, `!`, `exists`, `elements`, `instanceof`, a comparison that cannot dispatch to a plugin) is such a use too, so
  that the read of a guard is released after it: `exists o && o.m() && !(o = NOTHING) && mark()` destroys the object
  before `mark()` runs in every mode and on every tier, as the AST interpreter evaluates the guard on the value
  borrowed from the variable (qore#8998); native code borrows such a read, and the IR interpreter releases it, so that
  the first call of a function with JIT execution, which runs on the IR tier, gives the order of the later calls.  In
  a `try` block, such an operator is an `Invoke` that ends its block, and the read is released at the start of the
  block that the statement continues in, as after a method call.
- a read that is an incoming value of the Phi of `??`, `?*` or `?:` (`(o ?? x) && o.m() && !(o = NOTHING) && mark()`,
  `(c ? o : p).m() + (o = NOTHING) + mark()`) is released with the Phi after the Phi's last use, when the Phi forwards
  the read's value: every incoming value of the Phi is a read of a local, a constant or such a Phi, so that the release
  of the Phi releases no temporary that the statement keeps (`(o ?? mk()) && ...` keeps the object that `mk()` made);
  every use of the Phi keeps nothing of its value and is in its block, but for one that is the next Phi of a chain
  (`o ?? x ?? y`) in the same temp scope, and a method call made as an `Invoke` (in a `try` block) whose receiver the
  last Phi of the chain is, after which the release starts the block that the statement continues in; and the blocks of
  the Phis of the chain dominate the block of the release.  The Phi owns a reference of its own (the IR interpreter's
  `setPhiValue()`, the cleanup slot of a Phi in native code; a Phi of borrowed values in native code has none, and its
  release does nothing), released once.  A read whose block dominates the block of the release (the left operand of
  `??`) is released there too; one whose block does not (a branch of `?:`, the right operand of `??`:
  `(o ?? p) && p.m() && !(p = NOTHING)`) is not made on every path to the release, and only the Phi is released, when
  the Phi is the read's only use: the IR interpreter's Phi then takes over the reference that the read owns
  (`QoreIRFunction::interpreter_phi_takes_incoming`, as for a temporary), native code's Phi of temporaries takes a
  reference of its own to the read that it borrows, and a borrowing Phi takes none.  A value read through a reference
  stays in the slot of its read in either (the IR interpreter's Phi takes a reference of its own to it), until the
  statement ends, as the AST interpreter keeps it (see below).  So every tier releases the object at the write, as the
  AST interpreter does.
- a cast to a class of the read (`CastObject`) whose value is used as a read is
  (`exists cast<C>(o) && o.m() && !(o = NOTHING)`, `cast<C>(o).m() + (o = NOTHING)`) owns a reference of its own to the
  object, which the AST interpreter's cast gives to the operator that uses it; it is released with the read after its
  last use.  A cast made as an `Invoke` in a `try` block is handled the same way: its value is released in the block
  that the statement continues in, after its last use (at the start of a later call's continuation block when that
  call is the last use).

The same pass selects the reads of a local that can hold a reference (an untyped parameter, or a local assigned a
value that can be one, such as the value of a call: the load's `is_ref`), and releases them with
`ReleasePlainLocalRead`, which decides at run time: a read of the value that the local holds is released as a plain
read is, and a read through a reference only if its value's lifetime cannot be observed
(`QoreStatementTempScope::isObservable()`: a string, a binary, a number, a date), as the AST interpreter keeps the
other values read through a reference until the statement ends (see above) and does not keep these.  In native code,
`qore_rt_release_unobservable_reference_read()` makes the run-time decision for a read through a reference.  So
`splice s, s.size() - 1` changes the string in place in every mode also when `s` is an untyped parameter passed a
reference, or a local assigned the value of a call, and `auto v` passed `\o` keeps the object in
`v.name() + (v = NOTHING) + mark()` until after `mark()` (qore#8702).

The receiver of a method call is such a use too, with the uses that a call whose arguments can have side effects
makes of it: the check of its target before and after the arguments (`CheckCallTarget`, which keeps no reference),
and the pin of the code of a member that it can call (`PinMemberCallTarget`, qore#8419), whose result is the call's
base in place of the read and holds a reference of its own.  The read is released after the call returns (after the
call that the pin's result is the base of), as the AST interpreter holds a receiver that it borrowed from a variable
while the call runs (`QoreDotEvalOperatorNode::evalCommon()`); as the pin holds the object, the point of the release
gives the AST interpreter's order of destruction and is not needed for memory safety.  So
`o.m(o) + (o = NOTHING) + mark()` with an untyped `o`, and `o.m(o = NOTHING) + mark()`, destroy the object after the
call and before `mark()` in every mode (qore#8730).

These uses can be in later blocks of the statement: the block where a `?:`, `??`, `&&` or `||` in the call's
arguments merges (`o.m(b ? (o = NOTHING) : 1)`), and the block that a call made as an `Invoke` continues in (in a
`try` block, the pin and the call end their blocks).  The pass then searches the blocks of the statement after the
read's block (the region: those that it leads to by branches and the debugger's flow requests until the statement's
`DiscardTemps`), and releases the read after its last use, or at the start of the block that a last use made as an
`Invoke` continues in, only when:
- every use, and the release, is after the read in its block or in a block of the region that the read dominates: a
  block each of whose edges (branches and flow requests) comes from the read's block after the read or from another
  dominated block of the region, so that every path to it has made the read.  A block of the region that a path that
  skips the read enters as well is not dominated, such as the block where an enclosing `&&`, `||`, `?:` or `??` merges
  after the call (`(o && o.m(b ? (o = NOTHING) : 1)) + mark()`, `if (o && o.m(...) && !mark())`).  Such a block does
  not keep the release before it from being made; a use in it (which the SSA form of the IR allows only in a `Phi`)
  keeps the read until the statement ends;
- no block of the region is a handler that an exception edge leads to, and the region has no cycle and no edge back to
  the read's block, so the release runs at most once for each read;
- no use is after the last use in its block or in a block that its block leads to.

A path that skips the release (`(b ? o.m(o = NOTHING) : 0) + (o = NOTHING)` with `b` false) keeps the read until the
statement ends; a path that runs it clears the value's cleanup entry (IR interpreter) or slot (native code), so the
end of the statement or an exception after the release does not release it again.  The search is limited to 16 blocks
after the read's block (`MaxStatementBlocks` in `QoreIRFunction::releasePlainLocalReadsBeforeWrites()`); a statement
that has more (such as 13 nested `?:` in the arguments), or one that fails a condition above (such as a loop in the
statement, as in a `map`, `select` or `foldl` expression), keeps the read until the statement ends, which is the safe
fallback: the object then lives until the end of the statement, later than in the AST interpreter
(`receiver-lifetime-fallback-worker.qr` pins this).  The exits and the statement ends of a block are found once, and
the handlers of the function once, when a search first needs them; a use is looked for in the first 32 instructions of
a block (`MaxUseScan`), and past them by a binary search of the block's instructions, which are sorted once.  So each
search visits at most 17 blocks and costs at most 32 steps or a binary search for each use, and the pass stays linear in
the size of the function (up to the sorts of the blocks), also in the nesting depth of calls on one receiver (qore#8812; `ObservableTempArgsScaling.qtest`).

A list or hash literal, the result of `AddAny`, of `SubAny` (`hash - key`) and of a list or hash cast (`CastList`,
`CastHash`), and the value that `remove`, `shift` or `pop` takes, passed to a call as its argument, are released when
the call returns, as every argument is, when that release can be observed: when
they hold a value that nothing else holds, such as an object that the expression created or the value of a local that
the statement writes later (`qore_ir_find_observable_temp_call_args()`, used by the IR interpreter and by
`QoreIRToLLVM::releaseConsumedCallArgs()`).  A literal of scalars, constants and reads of locals that keep their values
is released at the end of the statement, which costs the call nothing.

A plain read of a local whose only use takes values from it - `SubAny`, `CastList` and `CastHash` as well as the uses
above - is released after that use as well (qore#5801), so `f(cast<list<T>>(l)) + (l = NOTHING)` and
`f(h - "k") + (h = NOTHING)` destroy the objects before the rest of the statement, as the AST interpreter does.  The
IR interpreter counts a pure check of a call argument before the call in its block (a `GuardNotNothing` or a
`GuardType` with no result, as a cast's result has) as no use of its own, so the call can still take the argument's
slot over or release it when it returns (`buildValueUseCounts()`).

A method call reference to a temporary (`\make().getName()`) is created from the receiver that the lowering
evaluated (`qore_rt_create_object_method_ref()`, `ParseObjectMethodReferenceNode::makeReference()`); the interpreter
and JIT code used to evaluate the AST node again, which evaluated the receiver expression a second time.

## Exceptions and function exits

When a statement raises an exception that a handler in the same function catches, its temporaries are released before
the handler runs (the IR interpreter's `cleanupToTempScope()`, native code's `QoreIRToLLVM::getExceptionEdgeTarget()`).
When the function is left, the temporaries of the statements still running and the iterators of the `foreach`
statements left are released before the `on_exit` / `on_error` handlers that the function exit runs
(`QoreIRToLLVM::emitExitStatementCleanup()`), as the AST interpreter releases them when the statements unwind.

## Functional operators in an expression

The predicate of a streaming operator (`takewhile`, `first`, `count` ...), of `select` and the expressions of a
map-select run with the element as the implicit argument (`$1`) and its index as `$#`
(`QoreIRLowering::lowerWithImplicitContext()`).  Their temporaries stay in the statement's temp scope, one per
expression, as for the AST interpreter's receivers: the code records a temp scope that no `PushTempMark` opens
(`QoreIRBuilder::allocateUnmarkedTempScopeId()`), so the normal path has no per-element mark or drain, an exception
that the code raises releases nothing before the operator's cleanup, and the arguments that it creates for a call are
still the call's.  A map-select sets the implicit argument once for its predicate and its map expression, as the AST
interpreter does.  The IR interpreter's slot of a `PushImplicitArg` borrows the context that it restores: the context
does not change hands until the `PopImplicitArg`, or the frame's exit, restores it, so the loop takes no reference
per element.  Whether code over a list, a map expression or a fused pipeline's stage needs the runtime implicit argument
(because it reads `$2` or later, or delegates to the AST interpreter) is decided before it is lowered
(`qore_ir_body_needs_implicit_context()`); code that needs it is lowered with `lowerWithImplicitContext()`, whose
exception cleanup block restores the implicit argument and element before the operator's cleanup or the handler, as the
AST interpreter's helpers restore them when an exception unwinds the operator; the argument list holds a reference to
the element, which was otherwise released after the handler.  Code that does not need it runs with the virtual
implicit argument only.  The body of an operator with an exception cleanup (see below) records a temp scope that no
mark opens (`UnmarkedExceptionTempScope`), so the statement's temporaries, the body's among them, are released after
the operator's values; the body of a map over an iterator had the statement's scope, which released its temporary
before the iterator (qore#5830).  The argument list that foldl and foldr set for their expression is owned by the
implicit arguments alone, as the AST interpreter's `ArgvContextHelper` owns it, so that its restoration releases it
for each element and on an exception (`QoreIRLowering::createFoldPopImplicitArg()`).

A fused pipeline's stages run the same way, with the virtual implicit argument.  When a map stage gives a value that
can hold an object, the `IteratorNext` instruction releases the previous element and then the values that the stages
gave from it, in the order of the stages, before it asks the iterator for the next element
(`QoreIRIteratorNextInstruction::release_values`, serialized in AOT IR from format `QORE_AOT_ITERATOR_RELEASES_VERSION`), and the pipeline's end
releases them before the iterator and the source: the AST interpreter's functional map iterator releases the element
when it has evaluated the value, and its consumer releases the value before it takes the next one.  The values are not
operands, as the body defines them after the instruction: it releases what their slots hold, as `ReleaseOwnedTemp`
does (native code emits the releases once the function is lowered, `QoreIRToLLVM::finalizeIteratorReleases()`), so
the loop dispatches no instruction of its own for them.  A stage whose value holds no object adds nothing.  A map
stage's input (the element, or the value of the stage before it) is released once the stage has given its value,
before the stages after it, the consumer and a `foreach` body run, as the AST interpreter's functional map iterator
releases it: a `ReleaseOwnedTemp` with the stage's value as a second operand, which keeps a value that is the stage's
value at run time (an optimization can make `$1 ?? $1` the element itself, so a release list of `IteratorNext` drops
a value that became the element, and the element's slot holds nothing once it is released).  Unlike the other
releases of `ReleaseOwnedTemp`, which also run on the path of an exception, this one runs on the normal path only:
an exception that the input's destructor raises leaves the pipeline to the instruction's exception target, and only
a release that ran checks for one: in the body, the pipeline's exception cleanup; at the end of `first`, whose
releases come after the pipeline's cleanup has closed, a block that releases the other values, the iterator and
the source and then gives the exception to the enclosing handler or leaves the function.  The value of `first`
replaces the code's previous value of the expression after the operator's iterator and source are released, as the
AST interpreter returns it.  The value of a
predicate that can hold an object is released when the element has been decided on
(`QoreIRLowering::releasePredicateValue()`), as the AST interpreter's holder of the predicate's value releases it:
as a statement temporary it outlived the element, and an exception released it after the operator's list.  The
value of a map-select's predicate is kept while the map expression runs, also in a map-select stage of a fused
pipeline and of a `foreach` statement over one, and is released after the map expression and its temporaries,
before the element or the stage's input (or at once, when the predicate is false), as the AST interpreter's
functional map-select iterator releases its holder; each path releases it once, as before (qore#8049).  An exception
that the map expression raises releases it first in the operator's exception cleanup (over a list, an iterator or as
a stage of a fused pipeline or of a `foreach` statement), before the element.  Over a list or an iterator, the
cleanup first releases the Phis of the predicate that give the element (`($2 ?? $1)`, which the AST interpreter holds
no reference of its own to, qore#8006), then the predicate's value, the element and the map's value, each once: a
predicate's value that is one of those Phis is released with them, and one that is a Phi with such a Phi as an
incoming value (`o ?? ($2 ?? $1)` with a local `o`) does not release that Phi again
(`qore_ir_map_select_cleanup_predicate()`, the released values of `qore_ir_value_release_order()`).  An operator with
no exception cleanup (no handler of the function encloses it) leaves it, and the values that map stages gave, to the
frame's exit, which releases them after the operator's iterator, while the AST interpreter releases them before it
(qore#8085).  A hash map-select releases its key's and its predicate's values in the same way: the key's value once it
has been inserted (the hash keeps the key's string) and the predicate's value when the element has been decided on,
before the element, as the AST interpreter destroys the holders of the value, the key, the predicate's value and the
element's implicit argument list in this order; both were statement temporaries that outlived the element, the last ones
the operator's iterator (qore#8093).  A key that can be the element (a Phi of it, `($2 ?? $1)`, which holds the
element's reference in the compiled modes, while the AST interpreter's key holds none) is released after the predicate's
value, where the element is, also by the exception cleanup (`qore_ir_phi_can_give()`); a key that is either the element
or another object (`c ? $1 : new Obj()`) is then released after the predicate's value also when it is the other object,
which the AST interpreter releases before it.  The append block of a map-select, the insert block of a hash map-select
and their continue blocks, which release the predicate's value, are laid out after the blocks that the predicate created
(and the continue block after those of the map, key and value expressions): the LLVM code generator lowers the blocks in
their order, pairs the marks of the temp scopes with the temporaries in that order, and `ReleaseOwnedTemp` releases only
a value whose cleanup slot it has already created.  Laid out before the blocks of a ternary or the continuation of a
call that can raise (in a `try` block), the release of the predicate's value was lost in native code, and the temp scope
of a hash map-select's key took the predicate's value and released it before the value expression ran (qore#8093).
A predicate whose value borrows the values of plain locals - a plain read (`o`), an object cast of such a value
(`cast<*Obj>(o)`) or a Phi whose incoming values are all such values or constants (`o ?? o`, `c ? o : cast<*Obj>(o)`,
`o ?? NOTHING`, `o ?? 1.5n`; `qore_ir_predicate_borrows_locals()`), when the expression gives such values in the AST
interpreter (`qore_ir_expr_borrow_kind()`: not an assignment, whose IR reads the local after writing it, while its value
is the assignment's own reference) - is the exception: the AST interpreter borrows it from the variable, so a write of
the local in the operator's expressions or in the rest of the statement destroys the value, while the compiled code
holds references of its own (a plain read in its frame slot until the next element's read or the end of the statement, a
cast and the IR interpreter's Phi in theirs).  A map-select and a hash map-select release such a value and the reads of
the locals right after the conversion to a bool, with nothing in the exception cleanup
(`qore_ir_lower_predicate_bool()`), and `QoreIRFunction::releasePlainLocalReadsBeforeWrites()` removes the releases of
the reads in a function that creates no reference when the statement does not write the local after the read, where they
cannot be observed (`elidable_predicate_reads`; qore#8093, qore#8125).  A select (the operator and a select stage of a
fused pipeline) releases its predicate's value right after the conversion in any case, and the reads of the locals with
it (qore#8156).  A null or a value coalescing operator whose left operand borrows from locals and whose right operand
gives a value of its own or the element (`o ?? new Obj()`, `o ?? $1`) borrows on the left operand's path only, when the
left operand leaves the locals that it reads NOTHING or false whenever the right operand is chosen
(`qore_ir_expr_locals_unset_when()`: a local, a cast, the same operator of such operands; not a ternary, nor `??` under
`?*`): the reads of those locals (`qore_ir_expr_mixed_left_locals()`) are released after the conversion, and the value
is released there too when the code took the path of a value that borrows from them, which a flag tells: a `NativeBool`
Phi beside the value's Phi, with a constant true from the predecessors whose values borrow, false from the others and
the flag of a nested Phi (`qore_ir_borrow_path_flag()`); the predicate's code must not write those locals; otherwise the
value is released when the element has been decided on, as any other value; the reads of other locals and the values of
their own are left as they are (qore#8156).  A ternary of a local and a value of its own is not split by path, as its
other branch can give the local's object with a reference of its own.

An exception that leaves the operator releases, in the AST interpreter's order, the element, the values that map
expressions gave last (only those that can hold an object: native code keeps a released value in a cleanup slot on
the normal path, see `qore_ir_observable_release()`), the list built so far, the iterator and the source, then the statement's temporaries
(`FunctionalLoopExceptionCleanup`); an exception that the iterator's `next()` raises releases the iterator and the
source before the list (`routeNext()`), as the AST interpreter's functional iterator ends as if the source were
exhausted.  The cleanup exists only if a handler of the function encloses the operator: an exception target gives
the operator's calls and operations their invoke form, which the IR interpreter runs much more slowly, so an operator
with no handler keeps the form it has always had and an exception leaves the function directly.  The function's exit
then restores the implicit arguments and elements open at the raising instruction, innermost first, before it
releases the frame's values (`qore_ir_find_open_implicit_contexts()`: the IR interpreter's frame exit, native code's
`QoreIRToLLVM::getImplicitContextRestoreEdge()`, which has the instructions on the error edge only, and
`emitImplicitContextRestore()` on the exit of a `throw` and of an operator cleanup's synthetic rethrow, which also
release the statement's temporaries in the order of an exception check's exit), and releases the operator's iterator
before the handlers of the blocks left (`QoreIRInstruction::restore_on_exception_exit`) and before the statement's
temporaries, as the IR interpreter's frame exit does (`releaseOperatorIterators()`; native code's
`emitExitStatementCleanup()` for an exception exit, and the edge below): native code released it after them, so a
fold's list outlived an enclosing map's element (qore#5884).  The edge of a native exception check that releases the
statement's temporaries in their order on the way to the error return is made once the function is lowered
(`QoreIRToLLVM::finalizeOrderedErrorReturnEdges()`), and orders, with the temporaries registered before the check, those
registered after it that a loop containing the check stores and does not release before it comes back to the check:
the value that such a temporary holds from the previous element (the value of `??` in a map) was released before the
element and the list (qore#5884).  The function is not complete then (its error return block, among others, has no
terminator yet), so the cycles of its control flow graph are found over the terminators of its blocks
(`qoreFindBlockCycles()`, `qoreForEachSuccessor()`), never with LLVM's successor iterators or graph algorithms over a
function (`llvm::successors()`, `succ_begin()`, `llvm::scc_iterator`), which LLVM 23 made require a terminator: they
crashed qcc on every qlib module with the LLVM 23 of the macOS CI job
(`examples/test/ir/unterminated-block-cfg/unterminated-block-cfg.qtest` guards the source).
Native code raises an integer
or float division by zero where it happens, on the path that only a zero divisor takes, and the exception of an
operation through a runtime helper (an untyped division, modulo, addition, subtraction or multiplication, a number
division, a string concatenation) on the path where the helper returns NOTHING, which it returns when it raises: left
pending, the exception let the code after it run, and the operator's `next()` then took it for its own.

The value of map, select and foldl given to a call is released when the call returns (qore#5801), as the AST
interpreter releases it:

- the operator's source read from a local is released after the operator, as a temporary source is
  (`FunctionalSourceRelease`): a plain read (`qore_ir_is_plain_local_read()`) holds a reference of the frame, while
  the AST interpreter's operator borrows the variable's value; a read through a reference of a value whose lifetime
  can be observed, or a read from a closure-bound or top-level local, keeps its value until the statement ends. For a
  local that can hold a reference, the release (`ReleasePlainLocalRead`) distinguishes a plain read from a read
  through a reference at that execution of the load (qore#5959, qore#8702);
  a local whose type holds no object (a scalar, or a list or hash of scalars) is not released early
  either, as its release cannot be observed and would only cost instructions, unless the local is the target of a
  weak assignment or its container is designated by a weak reference (`LocalVar::isWeakAssigned()`,
  `isWeakSource()`): its source is released after the operator also for a list of scalars and in top-level code, so
  that a change to the variable or its container after the operator is seen through the weak reference (the load
  holds a reference of its own, `qore_rt_load_local_weak_owned()`, released by `ReleaseOwnedTemp` where the operator
  ends); a source of a list type, or of a list or
  NOTHING, gives a new container or NOTHING, never the source's value; any other source, and every fold, gives the
  operator's value a reference of its own (`RefSelf`) before the source is released, and the value's own slot then
  gives its reference up, so that the new value is its only owner;
- the iterator of map, select and foldl over an iterator is released at the operator's normal end
  (`IteratorRelease`), as a fused pipeline's is, when the source is released after the operator
  (`QoreIRLowering::functionalSourceReleased()`): it held the source; a source read through a reference keeps its
  value, and the iterator, to the end of the statement (`ReferenceReadLifetime.qtest`);
- the Phi of the operator's final block takes its accumulator over (the IR interpreter's
  `interpreter_phi_takes_incoming`, native code's `consumable_phis`) when the Phi's block cannot reach any other use
  of the accumulator without the accumulator being defined again: the loop's appends, and the exception cleanup's
  release, which only an exception before the Phi runs; the IR interpreter also lets the accumulator Phi of a fold
  take the result of an untyped addition or subtraction over, so that the previous accumulator is released for each
  element, as the AST interpreter's fold releases it.  The reachability is computed without check points, as the
  IR interpreter caches the result for every thread that runs the function.

A hash map and a hash map-select over an iterator have the same exception cleanup as map, with the hash built so far
as the partial result and the key and the value as the values the expressions gave; they had none, and an exception
released their iterator after the handler (qore#5830).  A hash map-select over a typed list has one too, with no
iterator, as a map-select over one has: its predicate's value was released after the source list.  The cleanup of a
hash map-select releases the Phis of the predicate that give the element, the value, the key, the predicate's value
and then the element, each once (`qore_ir_hash_map_select_cleanup_values()`), as the AST interpreter destroys their
holders; the key is live while the value expression runs (qore#8093).

`foldl` and `foldr` have it too over an iterator, and the code of every fold - over a list of scalars, over an
iterator and as the root of a fused pipeline - restores `$1` and `$2` on an exception as the code of the other
operators restores the implicit argument (`ImplicitContextExceptionBlock`), and an exception that leaves the function
restores them too (`SetImplicitArgv` is `restore_on_exception_exit`, see `qore_ir_find_open_implicit_contexts()`):
`$1` stayed set in the handler, the elements were released after it, and the exit of a function with no handler
restored an enclosing map's arguments in the fold's place, whose argument list was never released (qore#5830).  The
fold's argument list (`QoreIRLowering::insertFoldImplicitArgvSetup()`) is owned by the implicit arguments alone, as
the AST interpreter's `ArgvContextHelper` owns it: a `ReleaseOwnedTemp` after `SetImplicitArgv` releases its slot's
reference, so the `PopImplicitArg` that restores the arguments releases the list, for each element and on an
exception; and the reference that the IR interpreter's `SetImplicitArgv` keeps to the arguments that it replaces is
released once they are restored (`createFoldPopImplicitArg()`; native code holds it in no slot, and its
`PopImplicitArg` releases it).  With those references, the list outlived each element, and an inner fold's slot kept
the outer fold's list after the outer fold's restoration.  The interpreter's dispatch of `SetImplicitArgv` is
unchanged: an edit of that case changed the code that the compiler generates for the whole dispatch loop, which cost
every call of an IR-interpreted loop instructions.  An exception that the code raises then releases the accumulator
and the element in the order of the argument list (the initial accumulator, the accumulator, the element; the
accumulator before the element of a fused pipeline too), then the iterator and the source; an exception that the
iterator's `next()` raises releases the iterator and the source first and then the accumulator, as the AST
interpreter's functional iterator ends before the fold releases its value (`routeNext()`).  The accumulator's Phi of a
fold over an iterator takes the first element over from the slot of its `IteratorNext` (the IR interpreter's
`phi_takes_incoming`, native code's Phi fixup), so the first element is released when the accumulator is replaced, as
in the AST interpreter, and not when the frame ends.  A fold at the root of a fused pipeline gives its accumulator's
Phi the first element (the value of the last stage) as it gives it the value of its expression: a `RefSelf` gave the
first element a slot of its own, which kept it until the statement ended (qore#5883).  The IR interpreter's Phi takes
the element over from its slot or takes a reference of its own to it.  In native code, the Phi that gives the
accumulator its value (the first element or the value of the expression) has a slot of its own when the accumulator's
Phi has one (`QoreIRToLLVM::owning_phis`): it takes the value of the expression over and takes a reference of its own
to the first element, which the accumulator's Phi takes over in turn, so a fold costs no reference per element.  The
accumulator's Phi of a pipeline with a select stage has itself as an incoming value, on the path of an element that
the stage skips: in native code, the Phi's own value is not a use of it, and a Phi among its own incoming values has
a slot of its own unless all its values are constants (any other value can be released in the loop: an iterator's
element, the value of a call or of an operator, which the next execution of the instruction replaces in its slot, or a
value read from a variable, which code in the loop can assign), which keeps its value on that edge, and no call
consumes it; it had none, and borrowed the element that the next `IteratorNext` released, or the value that the next
element's operator replaced.  A loop header's Phi that can hold such a value owns it the same way when it is not a Phi
of temporaries.  The Phi that gives the accumulator its value releases nothing when it gets its next one, as the
accumulator's Phi took its slot over (`QoreIRToLLVM::emptied_phi_slots`), and a Phi that takes a reference of its own
to a value gives the value with the reference as its own, so that the code generator keeps one value in the loop.
Since the accumulator's Phi owns its value, the `IteratorNext` of a fold releases the values of its map stages before
a stage that can skip an element or stop the pipeline as it does for the other roots (`stage_values`): a value that a
select stage skipped is released before the next element, as the AST interpreter releases it, and not when the
statement ends.  A value read from a local of the function (not a top-level one) that no code in the loop assigns is
not released: the local holds it, so its release cannot be observed, and the IR interpreter's read, which takes a
reference of its own, keeps it when the next element's read gives the same value, where a release per element cost a
reference and a release (a write through a reference or by a closure is not an assignment there: the AST interpreter
keeps the value read until the next element).  The values of the map stages after the last stage that can skip an
element or stop the pipeline, which the fold gets, are released when the pipeline ends (`fold_last_values`, flagged as
`exception_cleanup_release`, so that the releases are not uses that keep the accumulator's Phi or a call from taking
them over); they were released when the statement ended, after the code that used the fold's value (qore#5883).
The releases of a functional operator's exception cleanup
(`QoreIRInstruction::exception_cleanup_release`, set by `FunctionalLoopExceptionCleanup`) are not uses that keep a
value from being taken over by a Phi or moved into a container (`qore_ir_is_exception_only_release()`, in the IR
interpreter's use counts and native code's Phis of temporaries): counted, they cost a fold a reference and a release
per element in the IR interpreter, and native code's accumulator Phi lost its own slot and borrowed the element that
the next `IteratorNext` released.  Native code's Phi of temporaries takes its incoming values over on its own edge: an
edge from a predecessor with other successors, such as the edge from a loop's header to the exit block whose Phi gives
the loop's value, gets a block of its own, as the reference otherwise moved on every edge, and the loop's accumulator
left its slot for the exit Phi's at each element.

A streaming operator that stops before its iterator is exhausted (`take` at its count, `takewhile` at an element,
`first`, `any`, `all`) releases the element it stopped at and its iterator when it returns, and its source like map
and select (`lowerWithSourceRelease()`). For a fused `first` over a direct local, the iterator takes its own source
reference. `ReleasePlainLocalRead` then releases the load's extra reference if the local held an ordinary value.
A value read through a reference remains a temporary of the enclosing statement if its lifetime can be observed
(#6638, #8702).

`examples/test/ir/streaming-element-cleanup/` compares the release order with the AST interpreter's in every mode
and with AOT.

## Leaving a `foreach` statement

The AST interpreter's `foreach` statement (`ForEachStatement::execImpl()`) destroys its iterator, which holds the
list, and then its loop variables when it ends, however it ends: so a `return`, a `break` or an exception that leaves
the loop releases the list and the variables before the code after the statement runs - the `on_exit` and `on_error`
handlers of the enclosing blocks, the statement after the loop, or the handler that catches the exception.  The IR
lowering does the same for a value `foreach` whose list or variables can hold an object (a typed loop over a list of
scalars needs nothing):

- `return`: a `ForeachSource` cleanup entry, below the `ForeachElement` entry and above an `Lvars` entry for the loop
  variables, makes `emitBlockCleanups()` release the reference that the loop holds to the current element, the
  iterator (`IteratorRelease`) and the list (`ReleaseOwnedTemp`), then the variables.  `break` and `continue` do not
  visit these entries.
- `break`: the loop exit releases the iterator, which an exhausted loop has released already, and the list before the
  variables.
- an exception that leaves the body for a handler of the function goes to `foreach.exception.cleanup`
  (`emitForeachExceptionCleanup()`), which releases them and goes on to the handler.  A block with handlers anchors an
  exception target when it encloses a scope with locals (`mayHaveNestedScopeLocals()`), which a `foreach` with loop
  variables now is.
- the lazily evaluated `foreach` over `map`, `select` and the other functional operators
  (`lowerForeachLazyPipelineFused()`) does the same for the source and its iterator.

The variables of a loop's head are also released when none can hold an object, if a handler of the function encloses
the loop, as the function can then run the statement again: on an exception, and on a `return`, which an exception
raised by an `on_exit` handler or a destructor can end. `QoreIRLowering::LoopHeadLocals` does it for every `for`,
`while`, `do`, `context` and reference `foreach` statement, and a value `foreach` when a closure binds its variable
(`qore_ir_has_closure_bound_local()`), whose container would otherwise be found on the stack by the next run. The body
of a handler that is a function of its own does it for a `return` in every loop, as the `return` ends only the
handler. The variables that the data, `where` and sort expressions of a `context` statement declare are released after
the context itself, as in the AST interpreter.

The list of a `foreach` statement that is `keys`, a slice (`seq[a..b]`) or a list of indices without a range
(`seq[i, j]`) is iterated by the AST interpreter with the iterator of the operator, which keeps the hash, or a list
sequence, until the loop ends, while the other temporaries of the list expression are released before the body runs
(the keys of an object are copied first, and a one-index or non-list value is made first).  The IR lowering
(`getForeachSource()`, `lowerForeachSourceIterator()`) creates the same iterator with `IteratorCreateSource`, from
the operand and indices that it evaluates in a temp scope of its own, which ends once the iterator is made; the
runtime helper calls the operators' own functions (`QoreKeysOperatorNode::getKeysIterator()`,
`QoreSquareBracketsRangeOperatorNode::getSliceIterator()`, `QoreSquareBracketsOperatorNode::getIndexesIterator()`),
and the iterator has the `ForeachSource` entries above.  Only an operand that can hold an object is iterated so: the
list of any other operand is built first, since its release cannot be observed (qore#5770,
`examples/test/ir/foreach-source-lifetime/`).

`IteratorRelease` and `ReleaseOwnedTemp` release on the path that they are on only, and clear the slot, so the
release at the end of the frame finds nothing; they do not change the native code generator's compile-time slot maps,
which the other paths of the loop still use, and do not check for an exception, since they also run on the path of
one.  A return statement that reads a variable that can hold a weak reference (a loop variable, or one assigned with
`:=`) has a temp scope of its own (`expressionReadsWeakCapableLocal()`): the load takes a strong reference, which is
released with the statement's temporaries, before the variable.

## Tests

`examples/test/qore/vars/temporary-lifetime/` runs every case in `temporary-lifetime-checks.qi` in this program, in a
worker in each execution mode, as an AOT program and from a compiled module, and compares the traces with the AST
interpreter's (`temporary-lifetime-results.qi`).  `examples/test/ir/ReferenceReadLifetime.qtest` runs the reads of
[Values read from variables](#values-read-from-variables) in every execution mode, on the IR tier and as a qcc
executable. `examples/test/ir/temp-release-points/` runs the release points of reads of locals that the statement
writes later and of the temporary arguments above (qore#5712), and of the values of casts, hash - key, map, select and
foldl given to a call (qore#5801).
