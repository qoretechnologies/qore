# on_block_exit handlers in native code

The body of an `on_exit`, `on_error` or `on_success` handler is lowered to its own IR function
(`QoreIROnBlockExitInstruction::handler_ir`, see `QoreIRLowering::compileBlockHandlerIRs()`). On the normal exit of
its block the handler is also lowered inline, so most executions run the inline code; the handler function runs when
the block is left by an exception, and when the block's handlers are not lowered inline (a `ScopeExit` that is not
`inline_lowered`).

The lowering can reuse a compiled handler when another registration of the same body sees extra parent locals
(#6701). The inherited slots must keep their numbers. Any additional slots must hold plain scalars and the
handler's statements and IR, including nested handlers, must use only the original slots. A closure cell, a value
whose lifetime the handler frame could extend, or an unknown local dependency requires the original layout.

## Registration and execution

Native code (JIT and AOT) registers each handler when its statement is reached (`OnBlockExit`) on a thread-local
stack, and runs the handlers registered since a scope or function was entered at its exit
(`qore_rt_exec_on_block_exit_impl()`, `lib/JITRuntime.cpp`), in reverse order of registration, with the exception of
an `on_error` handler as its implicit argument.

The handler function is always native code, emitted with the function it belongs to by
`QoreIRToLLVM::lowerNestedFunction()` and named `<function>_obe_<n>` (deterministic: `n` counts the handlers of the
function, and a nested handler is named after the handler containing it, such as `<function>_obe_1_obe_0`):

- JIT: `qore_rt_push_compiled_handler()` registers the function, which is called with the exception sink;
- AOT: `qore_rt_push_compiled_handler_aot()` registers the function with the AOT context of the function it belongs
  to, which it shares, as the helper of a background expression does (`background-helpers.md`): `buildAOTSlotMap()`
  walks the handler's IR without seeding its own slot ids, so its locals, expressions and nested handlers take slots of
  that function. Native code reports an exception by unwinding to the runtime with the exception already in the sink
  (`QoreJITException`).

  Body-local metadata uses this complete shared AOT slot table, including slots added by deferred handlers.
  The parent IR's own slot table does not include every handler-local declaration. Using it can leave a handler
  local without a slot identity and bind it by name to an earlier declaration in another lexical scope.

  The runtime binds the local slots of a native closure body to the variables of the closure's serialized IR by
  slot index (`AOTClosureRuntimeBinding::local_slots`), so the compiler prepares the closure's IR slots before it
  builds the slot map (`qoreAOTPrepareClosureIRLocalSlots()`, as the serializer does: parameters, `argv`, then the
  captures by name). A captured variable that only a handler of the closure uses has no IR slot of the closure
  otherwise, and would take a slot in walk order that binds another variable.

The handler reads the locals of its function from the thread-local variable stack, to which the function publishes
them before it runs its handlers (`syncLocalsToRuntimeForHandlers()`), and the function reloads them afterwards.

The analysis of writes used for parameter ownership and native local reloads follows the handler functions reachable
from the enclosing function. Registrations in inline and out-of-line copies can share the same handler IR. Because the
analysis accumulates a set of written locals, it scans each distinct handler body once per collection (#6647).
`QORE_IR_OPT_STATS=1` reports that count as `scans` in the function's `IR-OPT-HANDLER-WRITES` line.

At each pending handler call, `finalizeHandlerSites()` releases the parent's cached owners of locals that its
handlers can access. This includes the entry-time owner of a pre-instantiated local, as well as its reload tracker
and deferred reload value: an inherited local of an outlined handler can have all three. The runtime local must
be the only owner contributed by these caches when a nested handler replaces it, so its old value is destroyed at
the replacement. The cache is then reloaded into an existing tracker or entry owner. Finalization creates no
storage, and this work stays on the pending-handler path; an ordinary exit runs its handlers inline.

If a handler cannot be lowered, the function cannot be compiled: there is no other way to run the handler. The IR
interpreter runs handlers only as part of IR it executes itself (the IR tier, and the debug IR of a compiled module
under a debugger).

## The locals that a handler uses

A local of a function is in one of two places:

- **on the runtime stack**, as a variable that every piece of code finds by its `LocalVar`; or
- **in IR storage** ("IR-only", `QoreIRFunction::ir_only_locals` and the related sets of `hasIRStorage()`): a slot of
  the IR interpreter's frame or a native variable. The stores and loads then cost no call, and the optimizer can
  remove them.

A handler is a function of its own. Since #5951 a local that a handler uses can be IR-only too, if the handler reaches
it only through the instructions that read and assign a local where it is stored. It is then in `handler_ir_locals`:

- the IR interpreter's handler frame inherits the slots of the function and writes back those that it changed;
- native code puts the local on the runtime stack while handlers run out of line (`materializeHandlerIRLocals()`) and
  takes it back afterwards (`retireHandlerIRLocals()`). A handler's native function loads its locals before its first
  statement: if the variable is not there, `LVALUE-ERROR` is raised and no statement of the handler runs. The
  exception is chained to the one that left the block.

### Which locals can be IR-only: one visitor for both scans

`computeIROnlyLocals()` (`lib/QoreIRVerifier.cpp`) scans the instructions of the function, and
`collectLocalsFromIRFunction()` those of its handlers and of the handlers in them. Both use
`qore_ir_visit_instruction_locals()`, which names each local of an instruction and how the instruction reaches it
(`QoreIRLocalAccess`). An access that assigns or resolves the variable on the runtime stack keeps the local there, such
as the container of an element store (which can copy or create the container and then assigns it) and a step of an
lvalue path. When the scans had a list each, that of the handlers did not know the element stores: the interpreter
assigned the changed container on the runtime stack, and the handler read its slot (#9848).

A new instruction class must be added to the switch of the visitor, which has no default, so that the compiler reports
a class that is missing. The author decides for each local of the instruction:

- is it read, updated or assigned where it is stored? Then it is `Slot`, `Store` or `ElementStore`;
- does the instruction, or a runtime function that it calls, assign or resolve the variable on the runtime stack, also
  only sometimes? Then it is `WeakStore`, `ContainerStore` or `Path`.

A debug build checks the first answer where the IR interpreter assigns a local on the runtime stack
(`qore_ir_check_on_runtime_stack()`).

`qore_ir_get_written_local()` (`lib/QoreIRAnalysis.cpp`) is a second list of the instructions that write a local, with
a default that answers "none": the caches of values that were read from a local are dropped by it. A new instruction
that writes a local must be added there as well; the compiler does not report it.

### What the optimizer can do with an IR-only local

The instructions of a function do not show what its handlers do when they run out of line. "IR-only" says where a
local is stored, not that only the function uses it. So a pass that **removes, moves or reuses** the stores and loads
of a local asks `qore_ir_is_own_ir_only_local()` (`lib/QoreIRAnalysis.cpp`): IR-only, and used by no handler. A pass
that only asks where a local is stored asks `ir_only_locals`. The places that ask the first question (#9875):

|!place|!what it removes, moves or reuses|!shown by
|`qore_ir_scalar_replace_fixed_aggregates()`, constant locals|the variable of an index|a test
|`qore_ir_scalar_replace_fixed_aggregates()`, candidates|a hash or list made from a literal|a test
|`qore_ir_is_forwardable_scalar_load()`|a load that repeats an earlier one|by the rule: the value facts are empty at the entry of a catch block, where the function goes on after a handler
|`qore_ir_is_hoistable_load()`|a load in a loop|by the rule: as above
|`qore_ir_mark_local_list_pushes()`|the copy of a list before a push|a test
|`qore_ir_mark_in_place_string_appends()`|the copy of a string before an append|a test
|`qore_ir_promote_native_local_loads()`|the stores and loads of an int, float or bool local|a test
|`qore_ir_fuse_aggregate_return_projections()`, stored closures|a closure in a local whose result is projected|a test, together with the stored closures of the lowering
|the same, results of method and closure calls|a hash or list in a local|a test
|the same, results of function calls|a hash or list in a local|a test
|the same, results of a conditional|a hash or list in a local|by the rule: no failing program is known
|`qore_ir_fuse_string_producer_consumers()`|a string in a local|by the rule: no failing program is known

The same question is asked where a lowering has searches of its own: closures and function call references that a
local is assigned once and locals that are never assigned (`lib/QoreIRToLLVM.cpp`), and objects that do not escape
(`lib/QoreAOT.cpp`). They ask `handler_ir_locals` beside the set that they use; `isAstVisibleLocal()` does not include
it.

A local that a handler uses and that is on the runtime stack is in `ast_referenced_locals`: it stays there when the
optimizer has removed the function's own element stores and lvalue paths of it.

A debug build checks at the end of the lowering of a function that every IR-only local that its handlers reference has
native storage (`finalizeHandlerSites()`), which a pass that removed the local's stores and loads without the question
would leave it without.

### Weak assignments

A local that holds a weak or an opaque reference (`:=`, `@=`) has no native copy: it is read from the runtime stack on
every access (`weak_assigned_locals`). Two functions add a local to that set. `recordWeakOrElementStore()` takes an
instruction of the function; `recordHandlerWeakStores()` calls it for each instruction of the block exit handlers nested
in the function (at any depth), and, when the function is itself a handler, adds the locals of the set of the function
that encloses it (`enclosing_weak_locals`) that the handler does not declare. `recordWeakOrElementStore()` takes the
stores (StoreLocal and StoreClosure in any mode but Normal, and an lvalue path whose only step is the local in any mode
but Normal), and also every local that the parser marks as assigned with `:=` or `@=` (`LocalVar::isWeakAssigned()`) and
that gets a native cache (LoadLocal and StoreLocal, which a declaration makes, and the fused int instructions,
AddAssignLocalInt, IncrementLocalInt and BranchIfLtLocalInt; see `collectLocals()`), unless it is IR-only: code that the
AST interpreter evaluates for the native code (the expressions of find and context, the lvalue of a foreach loop over a
reference) stores without an instruction, and puts the reference on the runtime stack. qcc compiles no such store. A new
instruction that assigns a local weakly, or that gives a local a native cache, must be added there.

Every read of a local of the set goes to the runtime stack: LoadLocal reads it weakly, the fused int instructions read
it as an int (`load_local_int_for_fused()`), and the cache is not reloaded for it (`canReloadLocalFromRuntime()`). A
debug build checks that no boxed read of a cache (`loadLocalCacheValue()`) is made for such a local, and that none of
the locals that the function's own instructions put in the set is IR-only or has a native int, float or bool copy,
whose raw reads have no check of their own, except a captured local that a closure's fast entry receives as an
argument, whose LoadClosure reads that argument first; the locals that the stores of handlers add are not checked
(a weak store in a handler keeps its local on the runtime stack too, but a handler takes over the set of the function
that encloses it). With handlers
(#9848):

- a store in a handler counts for the function and for its other handlers, and a store in the function counts for its
  handlers and theirs (`recordHandlerWeakStores()`, `enclosing_weak_locals`);
- a handler does not load such a local when it starts: the loaded value would be a second holder of the container until
  the handler ends, and a container that a weak reference designates is copied for a second holder (#7342), so that a
  change through the source local would not be seen through the weak one;
- for the same reason, a container that a weak reference designates is put on the runtime stack for the handlers as it
  is, not as a copy (`qore_rt_sync_local()`): the variable is the same local, whose native storage gives up its
  reference.

The parts of a function that qcc or the JIT splits (`QoreAOT.cpp`, the analysis of the regions) do not share a local
that is assigned weakly: the stores of the function's handlers are taken from their IR
(`aotOutlineCollectHandlerWeakStores()`), a local that the parser marks as weakly assigned and that code of the AST
interpreter references is refused in any part that names it, and a handler whose locals are known only in part counts
as using every local of the function.

A weak store through a reference (`r := x`, where `r` refers to `w`, also in a called function) marks `r`, not `w`;
`w` is then bound to a closure variable, so every access reads it from the variable and no stale value is possible,
but a read keeps the target until the end of its statement, not only until its last use.

## History

AOT-compiled code used to run these handlers with the IR interpreter: each function record carried a statement slot
per handler with the handler's serialized IR, which the runtime read back when it built the function's context, and
the JIT ran a handler with the IR interpreter if it could not lower it. Since AOT binary format version 20 a function
record has no statement slots (the `num_stmts` field of the native function descriptor is kept and is 0), and a record
with statement slots from an older version is refused.

## Regression coverage

- `examples/test/ir/AOTNativeBlockExitHandlers.qtest`: handlers on the normal and the exception path, nested, with
  locals of their own, closures, a change to a local of their function, a background expression, `rethrow` and a new
  exception, and the handlers of a closure using captured variables that its body does not use, in each execution
  mode and from a source-stripped compiled module, whose image must contain the native handler functions.
  A deferred handler also reuses a completed loop's variable name and type; it must finish without a chained
  exception and use its own variable.
- `examples/test/ir/handler-local-changes`: changes of a handler to locals of its function (#9848).
- `examples/test/ir/handler-literal-containers`, `handler-scalar-locals` and `handler-local-rows`: locals that the
  optimizer keeps out of their storage, and what handlers give back (a lock, a counter, a saved value) (#9875).
- `examples/test/ir/handler-weak-locals`: weak assignments in handlers and in the functions that have them (#9848).
- The many `examples/test/ir` tests with handlers in compiled code.
