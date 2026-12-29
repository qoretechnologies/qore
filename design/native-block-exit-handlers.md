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
- AOT: `qore_rt_register_exit_block_aot()` registers the function with the AOT context of the function it belongs
  to, which it shares, as the helper of a background expression does (`background-helpers.md`): `buildAOTSlotMap()`
  walks the handler's IR without seeding its own slot ids, so its locals, expressions and nested handlers take slots of
  that function. Native code reports an exception by unwinding to the runtime with the exception already in the sink
  (`QoreJITException`).  `qore_rt_push_compiled_handler_aot()` does the same without the check of the stack below.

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

## The stack of an exit block

The code of an exit block releases what the code before it took, so it must be able to run where the stack is used up
(`qore_thread_intern.h`, group `exit_block_stack`; `lib/thread.cpp`).  All execution modes use the same functions:

- **Registration** (`qore_exit_block_check_stack()`): the block is registered, and then `STACK-LIMIT-EXCEEDED` is raised
  if less than `QORE_EXIT_BLOCK_STACK_RESERVE` is left (a quarter of a small stack or sandbox limit, at least the
  step).  A block runs in the frame that registered it, so a block whose registration succeeded has the reserve also
  at a normal exit.
- **Which block checks** (`StatementBlock::chooseExitBlockStackChecks()`, when the block is initialized;
  `OnBlockExitStatement::checksStack()`): a refusal leaves the exit blocks after it unregistered.  So of exit blocks
  that follow each other only the last `on_exit` or `on_error` block checks, and an `on_success` block with another exit
  block anywhere after it does not: in `lock(); on_success commit(); on_error rollback();`, the `on_error` block is
  always registered.  An empty statement or a `@debug` statement between them changes nothing.  An `on_exit` or
  `on_error` block with other statements between it and the next exit block checks: a refusal there leaves the
  function before the next one, as an exception of one of these statements does.  An `on_success` block among these
  statements changes nothing.  An `on_success` block never checks if another exit block follows: if the function is
  left between the two, it runs without the reserve (documented).
- **The step** (`QoreExitBlockStackHelper`): a block that runs because of `STACK-LIMIT-EXCEEDED` and starts with less
  than `QORE_EXIT_BLOCK_STACK_STEP` gets the step out of the stack guard, once for all nested blocks.  In a call into a
  sandbox with a stack size limit (`QoreSandboxBudgetStack::getExitBlockStepLimit()`):
  - if the thread's own limit is the one in force (the sandbox's is larger than what the thread has left), the step goes
    beyond it as without a sandbox, but not beyond the limit of any sandbox that the thread is in,
  - if the limit of the innermost entry into a sandbox is the one in force, the step goes beyond this one, but not
    beyond that of another entry; near the end of the thread's stack it can use a part of the stack guard, less than
    without a sandbox, as it is counted from where the block starts,
  - otherwise there is no step, and the block has only what is left: where the limit of another entry is in force, in
    code of a sandbox that the thread was in before the innermost entry (such a call makes no entry), beyond a
    sandbox's limit in code of a sandbox that a trusted build or a module's init closure calls (the innermost entry
    there carries a charge and does not say whose limit is in force; the trusted code of the build has made no entry,
    and gets the step as its caller would), and where a sandbox's stack is closed.

  A deferred deletion moves the limit that is in force (`QoreElidedStackHelper`); `call_stack_limit()` looks up the one
  that it replaced to find whose limit it is.  The slice of a destructor (`destructor_stack_floor()`) is counted from
  the limit that is in force, also a moved one, and has the same bounds, but for one: where the thread's own limit is
  in force, the limits of the innermost entry do not hold for it, as they can end a few bytes beyond the thread's.

  The frames of one entry are known by the number of their budgets (`QoreSandboxCallBudget::entry_id`): a thread that
  the code starts attaches the budgets of all calls of the starting thread at once, and the limits of its outer calls
  hold there as well.

  A block also gets less than the step if one of the limits that hold is less than the step away.  The limits of the
  code that loads a module do not count in the module's init closure (`suspendLoader()`), also in a destructor that
  runs there on its slice of the guard, but in code of the loader's sandboxes that the closure calls and in a trusted
  build that it runs.
- **Functions that an exit block calls** register their own blocks with the step instead of the reserve, as code on a
  destructor's slice of the guard does.  The block runs with the reserve at a normal exit, so what a function does that
  it calls is done, too, unless the block uses more than the difference before the call.  An exit block written in the
  body of another one, also in an `if`, a loop or a `try` in it, runs in the frame of that one and checks nothing
  (`PF_EXIT_BLOCK_BODY`); a closure in it is a function of its own.
- **Which exit blocks run** is known in every mode: one that runs in a call of its own is counted by
  `QoreExitBlockStackHelper` (`q_exit_blocks_running`), and one that the IR interpreter runs as part of its function by
  the scope's entry (`IRScopeEntry::exit_block`).  Native code replaces the entry of a block in the thread's list of
  handlers by one that says that the block runs (`qore_rt_start_inline_exit_block()`, called where the lowering emits a
  trim, `QoreIRScopeExitInstruction::trim`).  Each entry holds the number of the blocks that run up to it, so a check
  reads the last entry only, and each way out of a scope or a function drops the entry with the handlers of the scope.
- **Bound**: a function that calls itself in its exit block would double its calls at each level.  The failures within
  an outermost block are counted; from `QORE_EXIT_BLOCK_STACK_FAILURES` on, a further block can use the reserve below
  its own start only, and after twice as many the step only.  Registering an exit block needs the step, so with the
  step alone no function that the block calls could have one.  An outermost block therefore keeps the reserve until it
  has exceeded the limit with all of it (`ThreadData::exit_blocks_repeated`); the same block gets the step at the
  levels after that.  The block is told by its code in the source (`QoreIRFunction::getHandlerIdentity()`), which
  is the same in every interpreter and in JIT code, as a function can change from one to the other between two levels
  and is lowered again for the JIT, and by its native function in an AOT program.  After
  `QORE_EXIT_BLOCK_STACK_REPEATED` such blocks each other one gets the step too, so the calls stay bounded for any
  number of functions that call each other.  They are not bounded if each level parses a new `Program` (its
  `PARSE-STACK-LIMIT-EXCEEDED` is not counted), or if a block and a block nested in it both call the function.
  Each level of such a function runs an outermost block in its turn: its count starts with a tenth
  (`QORE_EXIT_BLOCK_STACK_UNWIND_SHARE`) of the stack failures that the exception being raised has collected
  (`qore_es_private::countStackLimit()`, with those left out of the chain), or the calls would grow with the square of
  the stack size.  A rethrow copies the whole chain, and each copy keeps what the merge and this count need to know of
  it (`QoreException::rethrow()`), so a function that catches and rethrows is bounded, too.  One that catches the
  exception and goes on, or throws a new one, starts again: if its exit blocks call it too, its calls can double at
  each level (282,000 calls at 256 KB with the IR interpreter in a debug build).
- **The step is given once** to a block that runs because of the stack limit, with all that it calls.  A function that
  such a block calls near the end of the step can take a lock, register its exit block, be refused, and have too little
  stack left to run the block: the lock is kept (for a lock that is taken two calls below the block, in a debug build
  on AArch64: with the IR interpreter at 32 of the 488 depths tested nearest to the end of a stack of 1 MB, with the
  JIT at one, with the AST interpreter at none).
- **What the step leaves of the stack guard**: 28 KB below the step and the slice of a destructor that the block runs,
  for the frames of native functions and for raising the exception.  So a function of native code whose frame can be
  larger than 20 KB checks the stack before it allocates its frame (`QoreIRFrameCheck::getThreshold()`).  Where no
  slice of the guard has been measured (`QORE_DESTRUCTOR_STACK_SLICE` is 0), the step is not taken from the guard
  either, and the size is half of the guard.  The destructors of builtin classes run there too, also where the slice is
  used up, as their call makes no stack check (`QCEF_BUILTIN_DESTRUCTOR`).
- **Exceptions** (`qore_exit_block_merge()`): the exceptions of the exit block that the stack limit raised and that
  would make the chain longer than `QORE_EXIT_BLOCK_STACK_KEPT` exceptions are dropped, so the first ones are kept,
  and one more exception, the last of the chain, gives the number of all that were dropped.  A program gets the whole
  chain in the exception hash, so it sees the number.  Exceptions that the stack limit did not raise are always kept.
  Exceptions that reach the chain in another way (from a destructor, or a chain that the program itself makes with
  `set_exception_chain()`) are appended as before: they can follow the number, and have one of their own.
- **An exception with another name** (`on_error rethrow "OTHER"`) still counts as one of the stack limit
  (`stack_failures`), so the exit blocks that run after the rethrow get the step.
- **The sandbox's limit in the error**: a block's own limit is not one of a sandbox, so the limit that it replaced is
  looked up (`QoreExitBlockStackHelper::getReplacedLimit()`).

An AOT image is refused by a libqore of another build (the AOT runtime identity) before its records are read, so images
compiled before the check are compiled again; the functions that registrations with the check call are referenced
weakly, so that an older libqore can load the image and refuse it.  The feature bit describes the record
(`aot-feature-words.md`).
