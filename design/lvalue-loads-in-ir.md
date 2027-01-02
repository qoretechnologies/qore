# Lvalue Loads in Qore IR

## Status

This document defines the current IR/JIT/AOT lvalue invariant. It is referenced
from the interpreter and lowering code because violations produce lost
mutations, leaks, or incorrect copy-on-write behavior.

## Core Invariant

Lvalue operations must see the variable's natural refcount at the point where
copy-on-write is evaluated.

Therefore, any IR operation that reads a container for in-place mutation must
avoid creating an extra owned reference before the mutation helper checks
`is_unique()`.

## Borrowed Load Rule

Container mutation lowering must use borrowed local loads:

```text
LoadLocal(container, auto_ref=false)
```

This applies to direct mutation opcodes and to root values for lvalue paths.
The borrowed value must not be placed in owned cleanup lists.

## Operand Temp Scope Rule

The value operand of an assignment to a container path is evaluated before the mutation, and its evaluation can create temps that refer to the very container being changed: in
`h.x.y = h.x.a + 1` the operand loads `h` and projects `h.x`.  A statement's temps are released by its
`DiscardTemps`, after the mutation, so these temps would make `h` and `h.x` shared when copy-on-write is
evaluated, and the mutation would copy them.  The AST releases them when the operand's evaluation returns.

`QoreIRLowering::lowerMutationOperand()` therefore lowers such an operand in a temp scope of its own and
closes it with `DiscardTempsKeep`, right before the mutation.  The same applies to every operand lowered
before a mutation: the value of an assignment, compound assignment, `push`, or `unshift`, and the dynamic
keys and indexes of the path (`lowerExpressionInTempScope()`).  A compound assignment, `push`, or
`unshift` to a variable changes the variable's value in place, so its operand is scoped too unless the
variable's type holds no reference; a plain assignment to a variable replaces the value and is not scoped:

```text
push.temp.mark
load.local @h -> %6
hash.key.access.hash.guarded .x -> %7 %6
hash.key.access .a -> %8 %7
add.any -> %10 %8, %9
discard.temps.keep -> %11 %10
lvalue.path.assign %11
```

`DiscardTempsKeep` registers a reference to its operand in the enclosing scope, so the mutation can still
take the value over.  When the operand is a temp of the scope that owns its reference and this is its
only use, that reference is moved; otherwise a new one is taken before the scope's temps are released,
since the operand can be borrowed from one of them.  The move matters: releasing a real reference to a
new object (`hub.reg{k} = new Entry(hub)`) runs the recursive-reference scan that its constructor
deferred, which `examples/test/qore/misc/dgc-scan-avoidance` counts.  The operand scope is used only when the operand creates
temps besides its value and the statement has a temp scope of its own; its mark has no source location, so
it is not a debugger step.  A destructor that raises while the operand's temps are released branches to the
exception target with the enclosing scope, which is then the innermost one: the mutation is not made, as in
the AST.

Statements whose expression is evaluated before their body runs hold the expression's temps while the
body changes containers, for the same reason: the list of a `foreach` statement and the value of a `switch`
statement are lowered with `lowerExpressionInTempScope()`, so that only the value iterated or switched on
is kept, and the initializer of a `for` statement, whose value is not used, gets a temp scope closed with
`DiscardTemps` before the loop.  Without this, a `foreach` over `index.map{app}.pairIterator()` that writes
to `index.top` copied `index.top` in its first iteration (ProviderIndexUtil::mergeIndexedActions()).

The interpreter also releases its own cached references to the root local (slot cache and earlier load
slots) before it navigates any lvalue path, not only afterwards (see *Cache Invalidation Rule*).

Regression coverage: `examples/test/ir/lvalue-operand-temps/` checks container identity (with library
debugging) and values in every execution mode and in a compiled module.

## Paired Local Mutation Rule

An ordinary local can remain runtime-backed because another statement in the
same function uses indexed or structured lvalue access. A native
`LoadLocal` → mutation → `StoreLocal` sequence must not become quadratic merely
because that classification prevents the stronger fresh-local optimization.

For an uninterrupted paired local mutation, analysis marks the load, mutation,
and store as one guarded local-COW operation. Immediately before the runtime
uniqueness check, the interpreter and LLVM lowering remove only compiler-owned
slot-cache and reload references. The runtime local and any semantic aliases
remain owners, so the helper mutates a truly unique value in place or creates a
replacement when a real alias exists. A replacement is always stored back to a
runtime-backed local.

The guarded marker remains valid across AOT function outlining because helper
cache references are cleared before the check. Stronger in-place and redundant
store markers are removed when outlining changes local ownership.

List `push` also preserves the AST's exception-visible auto-vivification order:
when a typed local is `NOTHING`, lowering stores the correctly typed empty list
before validating the pushed element. A caught element-type error therefore
leaves an empty list in the local, and any tentative helper-owned COW result is
released on failure.

The native load/`list.push`/store sequence is linear only when
`qore_ir_mark_local_list_pushes()` proves the loaded list unique and marks the
push in place or the load as borrowed; otherwise the loaded value is a second
reference and the generic `ListPush` copies the list before each push. That
analysis is part of the IR optimization passes, which do not run for top-level
code (interpreted, JIT, or AOT), so `lowerPush()` uses the structured lvalue path
for every push in top-level code (`lowering_top_level`); it pushes in the
variable's own storage. `examples/test/ir/IRLocalListPushLinear.qtest` checks the
lowering and the scaling.

## Shared-Local Mutation Rule

Captured, closure-bound, and thread-safe locals must use the structured lvalue
path for container mutations. The path acquires the variable lock before it
evaluates copy-on-write, so compiler bookkeeping references are removed while
the mutation is serialized. Direct hash-store and list-push fast paths are only
valid for ordinary, non-reference locals.

For a structured mutation that throws, the interpreter must release the
`LValueHelper` (and therefore its lock) before cleaning up values or transferring
control to the instruction's exception target.

## Cache Invalidation Rule

Before any lvalue mutation that can write through `LValueHelper`, the
interpreter must invalidate cached local values for the affected variable:

- `locals` map cache.
- `locals_slot_cache`.
- value slots associated with prior loads of the same local.
- closure-cache entries when the lvalue root is a closure variable.

Invalidating after mutation is too late: the cache may already have inflated
the refcount and forced COW to mutate a temporary copy.

A statement that only reads the variable leaves such references behind.  In

```qore
if (!h{id}{msg}) {
    h{id}{msg} = (0, pos);
}
++h{id}{msg}[0];
```

the condition loads `h`, and the slot cache keeps a reference to its value after the condition's temps
have been released.  The interpreter's handlers for the unary path updates (increment, decrement, `pop`,
`shift`, `trim`, `chomp`, `remove`, `delete`) and the ternary ones (`splice`, `extract`) released the
cache only after the update, so every update of an existing element copied the outer hash, and a loop over
n keys took time quadratic in n, where the AST changes the containers in place.  Every lvalue path handler
(`LValuePathAssign`, `LValuePathCompound`, `LValuePathUnary`, `LValuePathBinaryMut`,
`LValuePathTernary`) now calls `invalidateLValuePathLocalCaches()` before it navigates the path; the
handlers whose operands are values (assignment, compound assignment, binary and ternary mutations) hold a
reference to them first, since an operand can be one of the values released.  Native code clears its own
cached references to the root local before every lvalue path helper (`clearLocalCachedValue()` and
`clearLocalReloadTracker()` in `QoreIRToLLVM.cpp`).

Regression coverage: `examples/test/ir/lvalue-update-in-place/` counts the hashes and lists copied
(`dbg_get_container_copy_count()`, with library debugging) by each of these updates after a statement that
reads the variable, at depths 2 to 4, for local, reference, closure-bound, list, object member, static and
top-level roots, and checks that a container that another variable holds is still copied; every execution
mode and a compiled module must report the AST's counts and values.

## Top-Level Variables Changed by User Code

A local variable of the top-level code can be changed by any function, method or closure body, without a reference to
it.  Containers, objects and values without a type are read from the runtime variable, but a value that is copied
(a number, a string, a date, a binary) is cached by the interpreter and by native code.

Not only calls run user code: a store or the end of a temporary that releases the last reference to an object runs its
destructor, and there are member and method gates (a read of a variable that holds a reference to a member runs one,
too), user iterators, and the initializers of members, hashdecl members and parameters.  A list of such operations
would have to be complete, and one that is forgotten gives a wrong value without an error, so the engines do not use
one: they check a cached value where they read it.

- `q_user_code_runs` (`lib/thread.cpp`) counts, for each thread, the bodies and initializers of user code that were
  entered.  Code that evaluates a user expression outside of `UserVariantBase::evalIntern()` must raise it.
  A direct call that runs the callee's IR or native code without `UserVariantBase::evalIntern()` does not raise the
  count: the calling frame drops its cached values at the call instruction (`invalidateExternalCaches()`), so neither
  of the two mechanisms can replace the other.
- The interpreter compares it with the count that the frame saw last before it reads a value from the slot cache of a
  local that is not IR-only (`checkCachedLocal()`), and drops the cached values if it changed.
- Native code does the same for each cached top-level local before it reads the cache
  (`QoreIRToLLVM::markTopLevelCacheStaleIfUserCodeRan()`); the address of the count is read once, at the entry of the
  function.

Two decisions still need a static answer, which `qore_ir_runs_no_user_code()` gives with a list of the operations that
are known to be safe.  A new opcode that is not in it costs time, not a wrong value; one that is wrongly in it gives a
wrong value.  The read of a variable is safe only if its type can hold no reference and, for a global or a
closure-bound variable, no object: another thread can replace the object while the value read is in use, and its
destructor then runs in the reading thread.

- the optimizer moves the read of a top-level variable out of a loop only if no operation of the loop can run user code;
  a store to an element of a local container counts as safe if the container cannot hold an object (ex:
  `hash<string, int>`, but not `hash<auto>`), so the types of the variables decide the speed of such a loop;
- a value read from a top-level variable borrows the cached value, which a later read of the variable can replace.  If
  an operation that can run user code comes before the last use of the value, the read takes a reference of its own
  (`qore_ir_find_local_reads_overwritten_before_use()`), as in `f(str, obj.a, str, obj.b, str)` with a member gate that
  changes `str`.

## Current Mutation Families

The rule applies to:

- Hash and list direct stores.
- Compound assignment lvalue opcodes.
- Pre/post increment and decrement.
- `push`, `pop`, `shift`, `unshift`, `splice`, `trim`, `chomp`, `remove`,
  `delete`, regex substitution, transliteration, and extract mutation paths.
- Lvalue path assignment, compound assignment, unary mutation, slice mutation,
  and pattern-based mutation.
- Invoke instructions whose embedded operation is an lvalue mutation.

## Interpreter Responsibilities

When handling a borrowed lvalue load:

- Do not add the loaded value slot to owned cleanup.
- Do not add the loaded value slot to `local_load_slots`.
- Invalidate caches before entering `LValueHelper` or AST-delegated lvalue
  evaluation.
- If COW creates a replacement container, write it back to the runtime local and
  update subsequent IR-visible values to the replacement.

## JIT and AOT Responsibilities

Native mutation helpers must:

- Receive enough local-slot identity to write COW replacements back to the
  runtime local.
- Return or publish the updated container when subsequent IR instructions can
  observe it.
- Use JIT and AOT variants where process-local pointers must be replaced by
  `QoreAOTContext` slot indices.

After a helper that can replace the root container, LLVM lowering must reload or
refresh the cached root value before later uses.

## Parent Handler Interaction

Deferred handlers can mutate parent locals, which they identify by their LocalVar
and slot identity rather than by name. The IR interpreter releases its duplicate
caches of runtime locals before each handler and accepts the handler's dirty-slot
writeback afterward. Native/JIT/AOT parents publish the locals to the runtime
stack, release their own cached references before the handlers, and reload them
afterward. Keeping a duplicate owner across a handler would delay destruction of
the value that its assignment or removal replaces.

## Removal Semantics: `remove` and `delete`

The AST engine implements both operators with `LValueRemoveHelper`, and that class defines the
behaviour every other engine has to reproduce.  Two parts of it are easy to lose in a reimplementation:

- **`delete` runs destructors; `remove` never does.**  `LValueRemoveHelper::deleteLValue()` calls
  `QoreObject::doDelete()` on the removed value when it is an object, and raises `SYSTEM-OBJECT-ERROR`
  for a system object.  Clearing the slot and letting the reference count collect the object later is
  not the same thing: `delete` is defined to destroy it immediately however many references remain.
- **The "direct list" form.**  A list index slice or range slice removes a *set* of elements, and the
  removed value is a synthetic list holding them rather than a value that was stored in the container.
  `delete` applies to each element of such a list.  A hash slice and an object member slice remove a
  *hash* instead, which `deleteLValue()` does not iterate, so those release their values without
  deleting them.

Destructors are Qore code, so they must run with the lvalue locks released - see the same rule in
`design/dgc.md`.  `~LValueHelper()` drops its locks before discarding its own temporaries, and
`LValueHelper::saveTemp()` defers a removed value's dereference to that point; a removal that has to
run `doDelete()` defers it until after the `LValueHelper` has been destroyed.

Regression coverage: `examples/test/qore/misc/lvalue-delete-semantics.qtest` pins every shape in
whatever engine it is run under, and `examples/test/qore/misc/lvalue-delete-cycle-scan.qtest` covers
the lock-release requirement.

## Review Checklist

When adding a new lvalue opcode or helper:

- The lowering path uses borrowed loads for mutation roots.
- A value operand that can read the container is lowered with `lowerMutationOperand()`.
- Paired local mutations clear only compiler-owned references before COW.
- Shared local roots use lock-held structured lvalue navigation.
- Interpreter cleanup never owns borrowed roots.
- Exception edges release lvalue locks before cleanup or catch transfer.
- Caches are invalidated before mutation.
- COW replacement writes back to the runtime local.
- JIT and AOT variants preserve the same writeback behavior.
- Removal opcodes match `LValueRemoveHelper` semantics, including which forms run
  destructors, and run them with the lvalue locks released.
- Tests cover unique and shared-container mutation.
