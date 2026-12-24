# Qore IR Design

## Status

The Qore IR is the shared execution representation for the IR interpreter,
LLVM JIT, and AOT compiler. It is implemented in:

- `include/qore/intern/QoreIR.h`
- `lib/QoreIRLowering.cpp`
- `lib/QoreIRInterpreter.cpp`
- `lib/QoreIRToLLVM.cpp`
- `lib/QoreIRVerifier.cpp`

The current branch uses IR for `%modern` code in `ir`, `jit`, `tiered`, and
AOT paths. Non-modern code remains on the AST interpreter.

## Semantic Contract

IR execution must preserve AST-visible behavior:

- Same values, exceptions, side effects, and reference-count behavior.
- Same local, closure, global, thread-local, and object member semantics.
- Same `on_block_exit`, `try` / `catch`, `context`, `foreach`, lvalue, and
  destructor ordering.
- Different diagnostics are acceptable only when behavior remains equivalent.

The implementation may choose different internal execution paths:

- IR interpreter uses `ExceptionSink` directly.
- LLVM JIT and AOT paths use runtime helpers and C++ exception unwinding where
  needed to preserve Qore exception cleanup semantics.
- Tiered mode promotes hot functions AST -> IR -> JIT, but debug attach can
  force dispatch back to AST.

## Value Model

IR values use the same 64-bit NaN-boxed `QoreValue` representation as the
runtime:

- Inline int, bool, null, nothing, short-string, and double values are carried
  directly in the 64-bit word.
- Node values carry owned or borrowed `AbstractQoreNode*` references depending
  on the instruction contract.
- Runtime helpers must document whether returned node values are owned.
- Cleanup instructions or cleanup lists must release every owned node exactly
  once on normal, return, and exception paths.

The IR must never invent a second value representation. This is required so
AST, IR, JIT, and AOT frames can interoperate during fallback, handler
execution, and native helper calls.

## Function and Block Model

An IR function contains:

- A signature and local-variable metadata.
- Basic blocks with explicit terminators.
- Value slots for expression results.
- Local slot IDs for runtime/JIT/AOT local-cache identity.
- Exception targets for instructions that can throw.

Every block must end in an explicit terminator. The verifier checks operand
validity, terminators, block targets, local slot references, cleanup metadata,
and instruction-specific invariants.

## Deserialized Instruction Metadata

An instruction field that holds a process address — a `QoreVarInfo*`, a
`QoreClass*`, a variant pointer — cannot be serialized into an AOT binary. The
binary records the name or path instead, and the address exists only once the
target is resolved in the running Program. IR read back from a binary therefore
arrives with those fields empty, and the resolution can still fail: a class that
is not loaded yet leaves a deferred reference that has to be retried at run time.

Such a field is a cache, not the source of truth. The instruction's serialized
expression is authoritative, and every consumer must be able to work from it:

- Resolve an empty field from the expression before use; never dereference it.
- Serve a reference that stayed deferred by name, through the by-path runtime
  helper.
- Treat metadata that is neither resolvable nor deferred as a lowering failure,
  so the JIT keeps the function on the IR tier instead of emitting a call that
  cannot work.

This applies to the LLVM lowering as much as to the interpreter. Deserialized IR
reaches the JIT whenever a function or closure loaded from a binary is promoted
to the JIT tier, and the JIT bakes these addresses into the generated code as
constants: an unresolved field becomes a null pointer in native code that faults
the first time the instruction is reached, which can be long after the program
started and only on the first execution that takes that branch.

Resolution happens per execution, so a consumer must keep the resolved address in
a local. Every thread executing a function shares one instruction, and writing
the resolution back races with the other threads' reads of the same field.

## Locals and Parent Slot Identity

Locals are mutable runtime locations, not SSA variables. IR uses explicit
load/store instructions and a per-function `local_var_slots` map.

Slot identity is significant:

- Deferred handler IR inherits parent locals by IR slot ID.
- AOT local tables preserve IR slot IDs so handler inheritance remains exact.
- Before each deferred IR handler, the parent releases its duplicate caches of
  runtime locals. A handler's assignment must release the value it replaces
  immediately, including when a preceding handler wrote that value back into the
  parent cache. An IR-only local that a handler uses (`handler_ir_locals`) is reached
  in the slots of the parent, or is put on the runtime stack for the run; see "The
  locals that a handler uses" in `native-block-exit-handlers.md`. Other IR-only locals
  keep their owners.
- Dirty parent slots are written back after IR handler execution.
- Native/JIT/AOT handlers access the runtime locals after the parent publishes
  them and releases its own cached references; the parent reloads them afterward.

Name-based lookup is not sufficient for handler execution because nested
functions and native frames can have colliding local names.

## Exceptions and Cleanup

Any instruction that can raise must either:

- Execute through the interpreter with `ExceptionSink` checks, or
- Lower to LLVM `invoke` / landing-pad cleanup, or
- Call a throwing runtime helper whose exception path reaches the active
  cleanup block.

Cleanup must cover:

- Owned value slots.
- Instantiated locals.
- Iterators.
- Closure re-instantiation state.
- `on_block_exit` handlers.
- AOT/JIT runtime temporaries.

SSA-direct cleanup is intentionally conservative. Where dominance cannot be
proven safely during lowering, values are promoted to cleanup allocas. See
`design/aot-eh-cleanup-dominance.md`.

## Lvalues and COW

Lvalue operations must not inflate container refcounts before copy-on-write
checks. Mutation paths that need the natural container refcount must use
borrowed loads and invalidate local caches before mutation, and the temps of a
value operand are released before the mutation (`DiscardTempsKeep`).

See `design/lvalue-loads-in-ir.md` for the precise invariant and current
handler rules.

### In-place integer list element compound assignment

Native code makes `local[index] += value` and `local[index] -= value`
(`LValuePathCompound` with a `LocalVar` step and a `ListIndex` step,
`qore_ir_is_int_list_compound_shape()`) on a local declared `list<int>` that is
neither read-only nor a closure variable, whose index operand is a native integer
(a constant index is one too), with `qore_rt_lv_path_int_list_compound()` (`_aot` in
compiled code) instead of the generic `qore_rt_lv_path_compound()`: the index is
given as it is, and no array of boxed dynamic operands is built.  The helper
changes the element in place only where the generic path would change the same
element of the same list and store the same value: the variable is on the
current thread's local variable stack and holds the list itself (not a
reference, a weak reference or a value assigned without a reference of its own),
the list is valid, of type `list<int>` and held by the variable alone (the
generic path would copy a shared list first), the index is that of an existing
element holding an inline integer, and the operand is an inline integer whose
sum or difference with the element is inline too.  The sum or difference of two
inline integers fits in an `int64`, an inline value replaced by another changes
no reference count and no count of values that the garbage collector scans, and
the element type takes it, so the change raises nothing.  Every other case
(a shared list, an index past the end or negative, a wide value or result, an
operand of another type) is made by the generic path with the same operand
handover rules (a consumed operand passes to the helper in every case).  The
code around the call is unchanged: the root's caches are cleared before it and
the root is reloaded after it.  `QORE_DISABLE_IR_IN_PLACE_INT_LIST_COMPOUND`
disables it.  `IRInPlaceIntListCompound.qtest` checks the hits and every kind of
miss in every execution mode and compiled code, with the compiled code's calls of
the helper.

### The store of a push to a list<int> local on the runtime stack

`push local, value` is lowered as a load of the local, the push and a store of
its result to the local (`list_push_local_cow` on the push and the store); a
local on the runtime stack (one that is not IR-only, for example because an
lvalue path such as `local[i] += 1` changes it) is pushed to with the
copy-on-write helper, which changes a list that only the variable holds in place
and returns it, and the store then coerces the result to the local's type and
assigns it to the variable.  For a local declared `list<int>` (a `Normal` store
that is not the store of a foreach variable, of a reference or of a closure
variable) native code makes that store with `qore_rt_coerce_int_list_value()`
and `qore_rt_assign_int_list_local()` (`_aot` in compiled code): the coercion
keeps a plain list of the local's type as it is, which
`QoreTypeInfo::acceptAssignment()` would accept unchanged (an `int` element is
accepted without a check, and the type is not one that a no-narrow lvalue
strips), and the assignment does nothing when the variable on the current
thread's local variable stack holds that list already with a reference of its
own, no weak reference designates the list (the store of a weakly designated
container can copy it) and the store is given no reference to take
(`qore_rt_take_store_value()`); the assignment of the same list would only take
and release a reference.  Any other value (the copy that the push made of a
shared list, a replaced variable) is coerced and assigned as with
`qore_rt_coerce_value()` and `qore_rt_assign_local_no_coerce_eval_weak()`.  The
cleanup of the coerced value and the reload of the local after the store are
unchanged.  `QORE_DISABLE_IR_INT_LIST_PUSH_STORE` disables it.
`IRIntListPushStore.qtest` checks pushes to unique, shared, weakly designated,
replaced and passed lists, wide values and a rejected value in every execution
mode and compiled code, with the compiled code's calls of the helpers.

## Lowering Coverage

The current implementation supports the language constructs needed by the
standard library module AOT build, including:

- Function, method, static method, closure, and call-reference calls.
- Typed and dynamic arithmetic, comparisons, string, regex, hash, list, date,
  object, and pseudo-method operations.
- `try` / `catch`, `throw`, `rethrow`, `on_block_exit`, `foreach`, `context`,
  loop control, and returns.
- Lvalue assignment, compound assignment, path mutation, slices, delete/remove,
  and pattern-based path operations.

Unsupported parse-tree forms must fail explicitly during lowering or remain on
AST because the program is not eligible for IR execution. Silent semantic
fallbacks in `%modern` IR/JIT/AOT paths are bugs.

## Debugging and Instrumentation

IR interpreter debug hooks track source-line progress and support debugger
single-step behavior. Native JIT debug instrumentation is intentionally
limited: when debugging requires AST semantics, dispatch can force AST
execution for affected variants.

For deadlock or livelock investigations, use the existing SIGUSR1 stack-trace
instrumentation on Qore tests and services where enabled.

## Maintenance Rules

- Add verifier coverage with every new opcode or operand shape.
- Keep IR slot IDs stable across interpreter, JIT, and AOT paths.
- Resolve pointer-valued instruction metadata from the serialized expression
  before use, and keep the result in a local.
- Do not add runtime fallbacks that hide missing lowering in `%modern` code.
- Every owned value path needs a normal-exit and exception-exit cleanup.
- Any lvalue mutation must preserve the COW invariant.


### Scalar common expressions and temporary ownership

Scalar common-expression elimination distinguishes execution dominance from the
lifetime of the interpreter's `QoreValue` slots. A native IR integer outside the
inline range and a double whose bits collide with a value tag own boxed nodes.
`DiscardTemps` and `DiscardTempsKeep` can release those nodes even when all
explicit consumers are non-consuming. Such expressions and forwarded loads
remain available only within their current basic block, up to the next cleanup
boundary. Separate scoped maps make clearing them linear in the removed entries.
Only proven inline integers, booleans and non-colliding float constants are
published for cross-block reuse. Non-consuming-use checks remain necessary.
`IRScalarCSETemporaryLifetime.qtest` compares signed integer boundaries, computed
large products, boxed finite doubles, empty loops and ordinary small values in
AST, IR, tiered, JIT and AOT at optimization levels zero and three.

Values with a native representation (`NativeInt` and `NativeFloat` facts) are
owned by their slot in the interpreter, not by the temporary scope of the
statement that computes them: fixed-aggregate scalar replacement forwards them
across statements, around loops and into phis, as native code keeps them in
registers. `buildInterpreterAnalysis()` marks these slots
(`QoreIRFunction::interpreter_slot_owned_values`), and `IRCleanupSlots` keeps
their cleanup entries in a separate list that `DiscardTemps`, `DiscardTempsKeep`,
`UnwindTemps` and exception unwinding do not drain; a boxed node is released when
its slot is overwritten or when the function's values are cleaned up. Such
values have no destructors, so the later release is not observable. The result
of a compound or increment operation does not inherit the integer range of the
value it replaces. `IRScalarReplacementTemporaryLifetime.qtest` checks integers
outside the inline range and boxed doubles in fixed hashes and lists, including
loop-carried and branch values, in every execution mode and compiled code.
Since the slot ownership follows the final facts, the local loads that the
scalar replacement forwards with a native representation keep it when
`qore_ir_refine_local_value_facts()` runs after the replacement: the replacement
forwards only a value whose facts are native and never NOTHING, which the
lowering gives a local load only where the read itself is assigned (the parse
records the assignment state of each read; a read that may be unassigned, or of
a local that delete or remove can clear, has its type or NOTHING and stays
boxed), and the refinement's dataflow is less precise (a
handler entry starts with nothing known), so it found such a load after a try
statement only possibly assigned and gave it boxed facts; the interpreter then
kept the value as a temporary of the statement that loaded it, and the reads of
the members in later statements gave NOTHING (qore#7356).  The removal of the
dead loads of a local initialized with a constant keeps a load whose value
replaces a member's reads: after a try statement, the load is not forwarded from
the store, and the member's value is the load's.
`IRHandlerJoinScalarReplacement.qtest` checks members built after try, on_exit,
on_error and on_success statements in every execution mode and compiled code.
Native code keeps such a value as a native double or integer: a local whose
storage there is boxed (a local that may be unassigned somewhere, a parameter,
a local of the runtime stack) gives a read that is borrowed from the local, or
a reference of its own released with the temporaries of the statement, which a
later write to the local or the end of its statement releases.  The lowering
(`QoreIRToLLVM::findNativeLocalReads()`) therefore unboxes every read of a local
with native facts where it is read (qore#7372), including the read of a
weak-assigned local, which holds an int or a float as a normal assignment
does and is read with a reference of its own instead of the borrow of a weak
reference's target (qore#7764); in a debug build,
`QoreIRToLLVM::assertNativeLocalReadsUnboxed()` asserts it after the function's
blocks are lowered.  The facts must therefore be exact: the refinement takes a
local whose type accepts NOTHING as assigned only after a store of a value that
cannot be NULL, as such a local stores NULL as NOTHING.
`IRForwardedLocalRead.qtest` checks
members whose local is written after the aggregate is built (compound
assignments, increments, assignments, writes through a reference and by a
closure, writes in loops and branches, member and element stores) or goes out of
scope, in every execution mode and compiled code.

### Constant locals and fused instructions

Fixed-aggregate scalar replacement resolves a selector through a local that has
one store dominating its loads (`constant_local_assignments`), and removes the
store and the loads of such a local once the replacement leaves no read of it.
The fused integer instructions name their locals in their own fields instead of
taking the value of a `LoadLocal` as an operand: `BranchIfLtLocalInt` reads both
of its locals, `AddAssignLocalInt` reads its source and reads and writes its
target, and `IncrementLocalInt` reads and writes its local.  Their writes make a
local variable (`otherwise_written_locals`), and the removal keeps the store of
every local that one of them accesses (`fused_accessed_locals`, qore#7634), which
would otherwise be removed as unused (the bound of a loop or the source of an
addition then read a local that was never assigned).  A local that they only
read still holds its one value, so it can still resolve a selector.
`qore/misc/fixed-list-fused-locals.qtest` and `IRScalarFusedLocals.qtest` check
loop bounds and counters, additions and increments next to replaced lists and
hashes in every execution mode and compiled code.

### Integer pairs read with a bounded index

A local `list<int>` of two members whose reads have an index that is not a
constant but can only be 0 or 1 (a native integer with a known range of 0 to 1,
or the result of an AND with the constant 1, such as `pair[x & 1]`) is replaced
like a list read with constant indexes: the list is not built, and each such read
becomes `first ^ ((first ^ second) & -index)`, which selects a member without a
branch; `-index` is 0 or -1, so no operation can overflow, whatever the members'
values.  The members are native integers, which the interpreter's slots own
whether they are inline or boxed (see above), so the selection can use them in
later statements and loops.  Any other index (an AND with another mask, or an
index that can be negative or larger), other element types and every condition
of the replacement of a list read (one store of the list, no mutation, alias,
capture, reference or handler on the read) keep the list.
`QORE_DISABLE_IR_BOUNDED_PAIR_SCALAR_REPLACEMENT` disables it.
`IRBoundedPairScalarReplacement.qtest` checks members in and out of the inline
range, reads in one or more blocks and in a loop, and the lists that must stay,
in every execution mode and compiled code, with the optimizer's statistics and the
compiled code's calls to build lists.

### Hash reads with a key chosen from literal keys

A read of a local hash whose key is not a constant but a phi of literal keys of
the hash (`h{c ? "a" : "b"}`, or through string locals with one store that
dominates their loads, as in `string key = c ? "a" : "b"; h{key}`) is replaced by
a phi of the values of the selected members on the same edges, when:

- the members are native scalars (int, float or bool) of one representation and
  type: they are owned by the interpreter's slots (see above), so the phi can
  take them after the statement that built the hash;
- the store of the hash dominates the phi, which dominates the read, so on every
  path to the read the last join of the phi follows the last store of the hash;
- the phi has two to four incoming edges, from distinct predecessors that it does
  not dominate, each with a literal key that the hash has and whose member's
  value dominates the end of the predecessor;
- the function has no handlers: the graph that the replacement uses has no
  exception edges, so its joins are not every path to the read.

The reads with the same phi of keys share one phi of the members' values.  The
hash is then removed as for constant keys.  The phi of keys, its literals and
the string local that holds it (with its store, loads and releases) are removed
too when nothing else uses them (`finite_hash_selector_removable()`); a key that
is used otherwise (measured, copied, read through another local) stays.  A key
computed before the hash, a key that the hash does not have, nested conditionals,
hashdecls and hashes that are changed, aliased, captured or passed by reference
keep the hash.  `QORE_DISABLE_IR_FINITE_HASH_KEY_SCALAR_REPLACEMENT` disables the
replacement, `QORE_DISABLE_IR_FINITE_HASH_KEY_SELECTOR_ELISION` only the removal
of the keys.  `IRFiniteHashKeySelectorElision.qtest` checks integer members in
and out of the inline range, float and bool members, `hash<auto>`, loops, keys
that stay and hashes that must stay, in every execution mode and compiled code,
with the optimizer's statistics and the compiled code's calls to build hashes and
keys.
`IRWeakAssignedNativeRead.qtest` checks the reads of weak-assigned locals in
the same way.

### Native float accumulation

`local += value` on a local declared exactly `float` (not `*float`,
`softfloat`, an enum or a union type) of the current frame (not a closure
variable, and not one that `delete` or `remove` can leave without a value or
whose reference is taken, `LocalVar::everDeleted()`; nor a shared, foreach,
weakly assigned or weakly designated variable, which
`QoreIRLowering::changesThroughLValue()` sends to the lvalue path) is lowered
as a load of the local, `AddAssignFloat` and a store of the sum
(`QoreIRLowering::lowerPlusEquals()`), instead of the generic
`LValuePathCompound` (`qore_rt_lv_path_compound()`), when its right operand is
proven to be a float, an int or a bool whatever the code executed
(`QoreIRLowering::isExactFloatAddOperand()`):

- the facts that the builder gave the lowered operand say `float`, `int` or
  `bool` exactly, assigned and never `NOTHING`: a constant, the result of a
  typed arithmetic, comparison or conversion opcode, or the read of a variable
  of that type whose facts say so (a local that the parse knows to be
  assigned; the read of a global or thread-local variable normally has no such
  facts), which holds no other value (a `float` or `int` variable refuses a
  char, and a `bool` variable converts it);
- or the operand is the call of a user function or static method of the same
  Program whose variant is fixed at parse time (not chosen at runtime, not
  generic, no receiver type) and returns `float`: the variant converts or
  rejects its return value in every execution mode, so the call gives a float.

The AST operator adds `qore_plus_equals_float_operand()` of the operand to the
value of the lvalue (`LValueHelper::plusEqualsFloat()`); for any value but a
char that is `QoreValue::getAsFloat()`, which `AddAssignFloat` applies, so the
sum is the same IEEE 754 double add of the same two values (signed zeros,
infinities, NaN and overflow included; an int is rounded to the nearest double
in both).  The operand is lowered before the local is read, as the AST operator
evaluates it first.  A local that the parse does not know to be assigned where
it is read gets its type's default value `0.0` first (the `NOTHING` to default
coercion of `lowerPlusEquals()`), as the AST operator assigns it.  The add is a
plain `fadd`: the IR has no fast-math or contraction flags, so a product in the
operand is rounded before the add, as the AST operators compute it.  An
untyped operand and any other float lvalue keep the lvalue path.
`QORE_DISABLE_IR_FLOAT_LOCAL_ADD` disables it.  `IRFloatLocalAdd.qtest`
checks the native and the generic cases, with edge values, in every execution
mode and compiled code (`qcc -O0` and `-O3`), with the compiled code's calls of
the lvalue helper.

A call reference's result is not proven by its signature: a `code<float()>`
value can return an int, a string, `NOTHING`, an object or a char.
`AddAssignFloat` therefore converts its right operand as the AST operator
does, with `qore_plus_equals_float_operand()` (a char as its one-character
string): the IR interpreter calls it, and native code
(`QoreIRToLLVM::ensurePlusEqualsFloatOperand()`) calls
`qore_rt_plus_equals_operand_to_float()` for a boxed operand whose facts do
not exclude a char, and converts any other operand as before.  The callback
form `sum += fn()` is then lowered as a load of the local, `AddAssignFloat`
and a store of the sum too, when:

- the local is such a float local and the parse knows it to be assigned (both
  at the end of its scope and where `+=` reads it), so its value is never
  `NOTHING`, and it is not changed through its lvalue
  (`changesThroughLValue()`);
- `fn` is a local of this frame of exactly `code<float()>` type (no
  parameters, no variable arguments, not `*code`), not changed through its
  lvalue, called without arguments;
- the function has an exception temp scope.

The call's result gets a temp scope of its own (`PushTempMark` before the
call, `DiscardTempsKeep` of the sum after the store): the AST operator
releases its operand when the operation ends, before the enclosing expression
is evaluated, and the release of an owned result (an object that the callee
returned) can run a destructor that raises an exception, which goes to the
handler of the enclosing try block.  `QORE_DISABLE_IR_FLOAT_CALLBACK_ADD`
disables only this form.  `IRFloatCallbackAdd.qtest` compares the output of
the IR interpreter, the JIT, tiered execution and compiled code (`qcc -O0` and
`-O3`) with the AST interpreter's, with and without the native addition, for
results of every type (int, bool, char, enums, number, strings, `NOTHING`,
signed zeros, infinities, NaN), owned results with throwing destructors,
borrowed results, and the excluded forms (a reference parameter, a weakly
assigned or opaque local, an argument, a computed callee, a `*float` or
unassigned local, and the variable of a `foreach` over a reference, which the
lowering stores through its lvalue path without marking it assigned).  It checks the selection of the form in the IR of top-level
code (`qore --ir-dump`, which prints no function's IR), and in the LLVM IR of
the functions that the JIT (`QORE_DUMP_LLVM_IR`) and `qcc -O3`
(`QORE_DUMP_IR_AFTER_OPT`) generate: a selected function must not call the
lvalue helper and must add natively (an `fadd`, unless LLVM removes the
addition of an unused result or folds it to a constant), and an excluded one
must call the helper; the IR interpreter's selection in functions and tiered
execution's are not inspected.  `IRFloatCallbackProgram.qtest` checks
callbacks of another Program, whose context the call must restore, in every
execution mode and in compiled code.

### Generic arithmetic and bitwise opcodes in the interpreter

The generic opcodes `AddAny`, `SubAny`, `MulAny`, `AndAny`, `OrAny` and
`XorAny` (`+`, `-`, `*`, `&`, `|` and `^` on operands whose types are not
known, or that may both be `NOTHING`: `typedOpNeedsNothingFallback()`) give
the result of the AST operator.  `QoreIRInterpreter::evalBinary()` computes
them without an operator node (`ir_generic_arith_fast()`) when both operands
are inline ints, inline floats or `NOTHING`, as the bits of the values say (an
int out of the 48-bit inline range, a float stored as a node and every other
type take the node path), with the cases of the operators' `evalImpl()` in
their order:

- `x - NOTHING` is `x` itself (a float `-0.0` stays `-0.0`);
- `+`, `-` and `*` with a float operand: the double operation on
  `getAsFloat()` of both operands (`NOTHING` is `0.0`, so `-0.0 + NOTHING` is
  `0.0`);
- `+`, `-` and `*` of `NOTHING` and `NOTHING`: `NOTHING`;
- `+`, `-` and `*` with an int operand: the int64 operation on `getAsBigInt()`
  of both operands (`NOTHING` is 0), wrapping on overflow;
- `&`, `|` and `^`: the int64 operation on `getAsBigInt()` of both operands
  (a float converted saturated, `NOTHING` as 0: `NOTHING & NOTHING` is 0); the
  operators apply a plugin operation only to an object or a plugin value.

The operators' int64 operations wrap in the code that the compilers generate
for them, as the native code of the opcodes does
(`QoreIRToLLVM::emitAnyArithFastPath()`); the fast path wraps with unsigned
arithmetic, without the undefined behavior of a signed overflow.  Every other
operand pair is given to an operator node on the stack.  Debug builds count
the two paths (`dbg_ir_generic_arith_fast_evals()` and
`dbg_ir_generic_arith_node_evals()`);
`qore/operators/generic-arith-operands.qtest` compares the results for every
pair of operands of every type in every mode with the AST output and checks
the counters.
