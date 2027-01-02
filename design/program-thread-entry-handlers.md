# Program Thread Entry and Exit Handlers

Copyright (C) 2026 Qore Technologies, s.r.o.

## Purpose

An application that embeds Qore code in `Program` objects often keeps a context of its own for each Program: the
identity of the code, the restrictions that apply to it, the tenant it belongs to. A natural place for that context
is a `thread_local` variable of the embedding Program, set when a thread starts running a child Program's code.

`Program::setThreadInit()` cannot keep such a context correct. Its code runs only on a thread's first entry into a
Program (`ThreadProgramData::saveProgram()` returns true once per thread and Program). Threads are shared: an async
I/O callback worker (`AsyncIoController::submitTask()`, timer and socket callbacks, and every qlib dispatcher built on
them) or a `ThreadPool` worker runs the callbacks of every Program that uses it. A worker that runs a callback of
Program A, then one of B, then one of A again keeps B's context for A's second callback: A's thread initialization
code does not run again. If A is sandboxed and B is not, A's code runs with B's privileges.

`Program::setThreadEntryHandler(*code on_enter, *code on_exit)` runs code on every entry into a Program and on the
matching exit, so the embedding code can save its context, set the Program's, and restore the saved one.

## API

```
bool Program::setThreadEntryHandler(*code on_enter, *code on_exit)
    [dom=THREAD_CONTROL,EMBEDDED_LOGIC; flags=NAMED_ARGS]
```

- `on_enter` is called with no arguments; its return value is kept by the entry and passed to `on_exit`.
- `on_exit` is called with one argument: that value (or `NOTHING` when there is no `on_enter`).
- Both null clears the handlers. The return value is true if the Program had handlers before, as for
  `setThreadInit()`.

The name parallels `setThreadInit()`: both are per-Program, per-thread hooks installed by the embedding code. "Entry
handler" names the pair, as every exit belongs to an entry. One method sets both handlers, so a pair is replaced
atomically: a thread never runs an entry handler of one pair and the exit handler of another. The token passed from
`on_enter` to `on_exit` lets the handlers save and restore without a stack of their own, and keeps nested entries
correct by construction. The parameters are `*code` rather than typed callables (`code<auto()>`), as typed code
parameters change how a closure argument's return type is checked at parse time.

There is no function form like `set_thread_init()`: a function acts on the calling Program, and code must not set its
own handlers (see Sandboxing).

## Semantics

### Entry

A thread *enters* a Program when it starts running that Program's code while its *entered Program* is another one or
none. The runtime keeps the entered Program per thread (`ThreadData::entry_pgm`); it differs from the current Program
(`ThreadData::current_pgm`), which is also set without running a Program's code: to parse or commit a Program, to look
up its metadata (`QoreProgramContextHelper`, `ProgramRuntimeParseContextHelper`, `ProgramRuntimeParseAccessHelper`).

Entries:

- a call that switches to the Program (`ProgramThreadCountContextHelper::set()`): functions, methods, constructors,
  destructors, closures, call references, `Program::callFunction()` and friends, signal handlers, async I/O
  callbacks, debugger callbacks, module initialization;
- a call into the current Program when it is not the entered one (same helper, the path that used to return early);
- a thread started in the Program by `background`, for its whole life;
- a parse commit started from another Program (`ProgramRuntimeParseCommitContextHelper`), which runs initializers;
- a call reference that a Program created, also one to a method of another Program's object or class or to a builtin,
  or one from `Program::getCallReference()`, called from outside the Program (qore#9709; see "Call references").

A call within the entered Program is not an entry and runs no handler ("re-entry into the same Program").

The runtime evaluates the body of a closure that only computes a value without entering the closure's Program
(`tryExecClosureNativeLeaf()`), but not if that call is an entry and the Program has handlers.

### Nesting

Entries nest. A calls the embedding code (core), which calls B, which calls core, which calls A:

```
enter A  (saves none, sets A)
  enter B  (saves A, sets B)
    enter A  (saves B, sets A)
    exit A   (restores B)
  exit B   (restores A)
exit A   (restores none)
```

The code of core runs in the context of the Program that called it; that is intended (embedding code called by a
child sees which child called it). Exits run in the reverse order of entries, including when an exception propagates.

### Call references

The target of a call reference can belong to another Program than the one that created the reference, or be a builtin.
`QoreCallReferenceCreatorEntry` (`lib/thread.cpp`) gives the creating Program its part in the call all the same, if this
Program is sandboxed, has thread entry handlers, or had them when it was deleted. For other Programs nothing changes,
and the test for it costs an ordinary call a few loads.

**A sandboxed creating Program** makes the call, whoever calls the reference: the thread enters it for the length of the
call as it does for a closure of the Program (`ProgramThreadCountContextHelper`), and the target is called from there.

- Every question about the calling code (the caller Program, the isolation domain, the policy of SQL text, the
  application of timers and asynchronous operations, the owner of what is registered or created) is answered for this
  Program because it is the one that is on the stack. No walk over the thread's Program contexts knows about
  references, and a new one needs no rule for them.
- `ThreadData::call_program_context` is the Program too, as in the body of its functions (qore#7394), so that a builtin
  target is called by the Program's code and not by the code that calls the reference; and what the caller of the
  reference passed on to module code (`QoreRuntimePoState`) does not reach the target.
- The entry sets the run-time parse options of the Program, and restores those of the caller. A function of the Program
  would set them with its first statement, but a builtin target runs no statement, and is not given a Program to run
  in either, because the thread is in it already: a builtin that checks the options (`create_object()`,
  `CancellationScope::cancel()`) would find those of the last statement of the code that calls the reference, which
  are the rights of a library when its trusted build makes the call.
- If the Program is that of a module, the options for its code are determined before it is entered, as
  `CodeEvaluationHelper::initImpl()` does it: a module that a sandboxed Program loaded has its sandbox, and once
  entered would be found as the code that calls it.
- A Program that was deleted is not entered: the call raises `PROGRAM-ERROR`, as that of its closure does.
- `SandboxManager::getImmediateCaller()` in the target names the Program too.

**A creating Program without a sandbox** has only its handlers run; the target is called by the code that calls the
reference, with the answers that it had without handlers.

- The Program is current only while one of its handlers runs. Kept during the call are only the thread count of the
  Program, the entered Program and the frame that runs the exit handler.
- If it was deleted and had handlers, the call raises `PROGRAM-ERROR`. If it had none, a target that needs nothing of
  the deleted Program is still called.
- If the Program cannot be entered again for its exit handler, the handler is skipped and the error is raised. So that
  the stack limit is not such a case, the entry handler runs with `QORE_CREATOR_ENTRY_STACK_MARGIN` bytes less of the
  stack than the exit handler: near the limit the entry fails with `STACK-LIMIT-EXCEEDED` and the target is not called.
  If there is only an exit handler, `QORE_CREATOR_EXIT_STACK_RESERVE` bytes must be left. A larger reserve is not
  required, as an exit block at the stack limit has only `QORE_EXIT_BLOCK_STACK_STEP` bytes for all its calls. If the
  target reaches the limit, the Program is entered again and its exit handler runs with the stack of an exit block, as
  for a closure (see "Exceptions"). An exit handler whose own calls go deeper than those of the entry handler can still
  reach the limit when the target did not; its error is raised.
- The thread initialization code runs after the entry handler if this is the thread's first entry into the Program. If
  it fails, the target is not called, and the exit handler runs.

For both:

- The arguments are evaluated before, in the Program of the caller, and before it is decided if the call needs the
  creating Program: an argument can give this Program its sandbox or its handlers, or take them away.
- The call takes the evaluated arguments over as if it had evaluated them itself (`QoreCallArgsOffer`), so that a write
  to a parameter destroys a temporary argument at once, as in a call within one Program.
- The entry handler, like the evaluation of the arguments, can run any code, which can delete the object of a method
  reference or the Program of its class: the call itself, made after them, refuses it (`OBJECT-ALREADY-DELETED`,
  `PROGRAM-ERROR`).
- The entry is made in a function of its own (`qore_call_in_creator_entry()`), so that a call without one has none of
  its data on the stack; references can call references to any depth.
- A reference that a Program creates in a detached call which leaves its own sandbox out does not bind to the Program
  (`qore_thread_detach_omits_program()`); one that it creates there while another sandbox is left out does.

`dbg_caller_decisions()` of debug builds gives the answers to all these questions at once.
`examples/test/qore/classes/Program/callref-creator-decisions.qtest` compares them for creating Programs with and
without restrictions and handlers, callers and targets, and each reference of a sandboxed Program with a closure of the
Program that calls the same target.

### First entry and thread initialization

On a thread's first entry into a Program, `on_enter` runs first and the thread initialization code second, so the
initialization code runs in the context `on_enter` set. `ThreadProgramData::saveProgram()` no longer runs the
initialization code; its callers do, after the entry handler:

- `ProgramThreadCountContextHelper::set()` runs it after the switch is complete (current Program, local data,
  context helper chain, runtime configuration, sandbox call budget) and after the entry handler; before this change
  it ran inside `saveProgram()`, before the context helper chain and runtime configuration were updated. A first
  entry whose `on_enter` fails has already created the thread's local data for the Program, so later entries are not
  "first" any more: `ThreadLocalProgramData::thread_init_pending` is set when a runtime entry creates the data and
  cleared when the initialization code runs, so it runs on the thread's first entry that succeeds.
- A background thread runs it in `op_background_thread()`, after the thread has been registered in its Program, under
  the inherited sandbox (`design/thread-sandbox-inheritance.md`), and after the entry handler; before this change it
  ran in `QoreThreadList::activate()`, before the inherited sandbox was applied. Its exceptions are still handled at
  once and do not stop the thread.

### Thread exit

A background thread started in the Program exits its entry after its expression has returned, its object references
have been released and its thread resources purged, and before it releases the Program's thread count. Its
thread-local data is destroyed after that; destructors that run then enter their Program as any call does. No handler
runs because a thread ends: every exit is paired with an entry.

### Exceptions

- If `on_enter` raises an exception, the entry fails: the switch is undone (thread count, local data, context chain,
  sandbox budget), no `on_exit` runs, the exception is raised in the caller's sink, and the Program's code does not
  run (callers of `ProgramThreadCountContextHelper` already abort on an exception after `set()`, as for a failed
  `incThreadCount()`). A background thread whose entry fails runs nothing and releases its expression.
- `on_exit` runs even when an exception is pending (an entry ending by an exception, a destructor run while the stack
  unwinds). Its exceptions are appended after the pending ones; the exit always completes.
- At the stack limit, `on_exit` runs as an exit block does (`QoreExitBlockStackHelper`): if `STACK-LIMIT-EXCEEDED` ends
  the entry and less than `QORE_EXIT_BLOCK_STACK_STEP` is left, it gets that much from the stack guard, where an exit
  block would get it (`QoreSandboxBudgetStack::getExitBlockStepLimit()`). Without it, `on_exit` failed whenever it
  needed more of the stack than `on_enter`: because its calls go deeper, or because `on_enter` was compiled already and
  `on_exit` was not. Unlike an exit block, it is not limited to a part of the stack that is left after many failures of
  exit blocks: the Program's code causes these, and `on_exit` belongs to the embedding code.
- An entry made from within a running exit block has the limits of that block: the step is given once, to the outermost
  block that needs it, together with everything that it calls, and the outer block's failures count.
- If the entry ends otherwise near the limit (the Program's code caught the exception, for example), `on_exit` has only
  what is left of the stack.
- Each handler runs with a sink of its own, so a pending exception in the caller's sink neither stops it nor is
  mistaken for its failure. C++ `AbstractException`s are converted.

### Recursion

While a handler runs on a thread (`ThreadData::entry_handler_depth`), entries run no handlers. A handler normally
calls into the embedding Program, which can have handlers of its own; without this rule two Programs whose handlers
are each other's code would recurse without end.

### Replacement and thread safety

Handlers are an immutable, reference-counted `QoreThreadEntryHandlers` object, stored in
`qore_program_private::thread_entry_handlers` (atomic, written under `tlock`). An entry references the object under
`tlock` and keeps the reference until its exit, so the exit handler that runs is the one paired with the entry handler
that ran, with its token. A replacement applies to later entries. The old object is released outside the lock, as
releasing closures can run destructors.

### Program destruction

- A thread cannot enter a Program being destroyed: `incThreadCount()` fails before the entry handler runs. A
  background thread exits its entry before it releases the thread count, and a thread inside the Program holds the
  count until its exit handler has run, so deletion waits for exit handlers.
- The destroying thread can still enter the Program to run destructors of its data
  (`waitForTerminationAndClear()`); those entries run the handlers. The handlers are cleared after
  `clearNamespaceData()`, next to the thread initialization code, and again in `del()`.
- A handler belonging to a Program that has been deleted fails as any call into it does (`PROGRAM-ERROR`); the entry
  fails and the child's code does not run.
- The Program holds strong references to its handlers and to its thread initialization code in C++ members, and its
  Program object reports them to the garbage collector as Pattern B private data (`design/dgc.md`), so a cycle
  through them is collected like any other (issue #5590); see "Garbage collection" below.

## Garbage collection

A handler or thread initialization closure that refers to the Program object, directly or through other objects or
Programs (two Programs whose handlers call each other's Program, or an application object that owns its Program and
that its handlers refer to), forms a reference cycle through C++ members of the Program. The Program object reports
those members to the scanner, so the cycle is found and collected when nothing outside it refers to it:

- **The reporting object.** `qore_program_private::scan_holder` is the Program object that holds the Program as its
  private data, set by the `Program` constructors and `ProgramControl::createEvalProgram()`
  (`qore_program_private::setScanHolder()`). It is cleared (`clearScanHolder()`) wherever the object releases the
  Program or hands it out: every such path goes through `KeyList` (`derefAll()`, `getAndClearPtr()`,
  `getAndRemovePtr()`), which calls `qore_object_private_data_released()` for the entry first. That covers the
  destructor, the methods that hand the Program to a user module (`loadApplyToUserModule()` and the others), the
  `!Program` parameters that take it from its object (`load_user_module_with_program()`,
  `Program::loadUserModuleWithProgram()`, and the C++ API `QoreObject::getAndClearPrivateData()`), and an object
  whose constructor failed, which releases its private data without a destructor. `qore_program_private::del()`
  clears the holder if the object still holds the Program when its data is deleted (a Program cleared at the end of
  the process by `qore_cleanup()` while its owner holds the object, #6088). It is held with a weak reference and changed under `tlock`. Only this object reports the values, so each value is
  reported once. A Program without a Program object (the main Program, one created in C++) reports nothing: no
  object of the cycle could hold it.
- **Scanning.** `qore_object_private::scanMembers()` probes `CID_PROGRAM` and calls
  `qore_program_private::scanMembers()`, which tries `tlock` (a held lock makes the scan due again,
  `RSetHelper::containerContended()`) and reports `thr_init`, `on_enter` and `on_exit`. The object counts in
  `scan_private_data` (`scan_registered`) only while one of them needs a scan, so a Program with no code, or with
  function references only, costs scans nothing.
- **Changes.** `setThreadInit()` and `setThreadEntryHandler()`, under `tlock`, mark the object with
  `RObject::edgesRemoved()` when they give up a value that needs a scan (it is released after the lock), and mark
  each value stored with `qore_dgc_value_stored()` (`scanValuesChangedIntern()`), as a Queue does.
- **Threads running the handlers.** A thread that ran the entry handler holds a reference to the
  `QoreThreadEntryHandlers` until it has run the exit handler. Each reference to that object holds a reference to
  each handler as well (`QoreThreadEntryHandlers::ref()`), so the thread's hold is a reference from outside the
  cycle: `RSet::canDelete()` keeps the cycle and watches the closure, and the thread's release when it leaves the
  Program rechecks it. The cycle is then collected on that thread, while it still runs in the Program: the
  Program object is deleted at once and the Program is kept until the thread has left it (`Program::destructor()`). The thread initialization code is referenced by the thread while it runs
  (`doThreadInit()`), which has the same effect.

`examples/test/qore/classes/Program/program-code-cycles.qtest` builds each cycle - handlers, thread initialization
code set with `setThreadInit()` and with `set_thread_init()`, a handler referring to its own Program, an object that
owns its Program, a Program created by `ProgramControl::createEvalProgram()` - releases the last outside reference,
and checks through destructors that the Programs and the values the code refers to are destroyed; it also checks
that a cycle held from outside or by a thread running the handlers is kept until that reference goes, and that a
Program taken from its object by a call, or released by an object whose constructor failed, is released. It is clean
under valgrind.

## Sandboxing

The method has the functional domains of `setThreadInit()` (`THREAD_CONTROL`) and of creating Programs
(`EMBEDDED_LOGIC`): a Program restricted with either cannot call it, at parse time or through a dynamic call. The
handlers decide the context in which every thread entering the Program runs, which is a decision of the code that
embeds the Program.

The calling code also cannot set the handlers of the Program it runs in (`THREAD-ENTRY-HANDLER-ERROR`). Code normally
has no Program object for itself, but embedding code could pass one; replacing or clearing its own handlers would let
child code run with whatever context the thread had before, the defect the handlers fix.

Handlers run in the thread's current context, including the sandbox of the calling code (sandbox resolution walks the
context helper chain, which includes the entry), so a handler cannot be used to run code without the caller's
restrictions.

## Performance

- No handlers: a switch into a Program reads `thread_entry_handlers` once (relaxed atomic load) and stores the entered
  Program twice (entry and exit); a call within the entered Program compares one pointer
  (`td->entry_pgm != pgm`). The JIT fast paths that skip `ProgramThreadCountContextHelper` for calls within the
  current Program add one relaxed atomic load.
- With handlers: each entry takes `tlock` to reference the handlers, calls `on_enter`, allocates a one-element
  argument list and calls `on_exit` on exit. A handler in another Program is itself a Program switch.

## Hook points and switch-path audit

All points that change `ThreadData::current_pgm` or `tlpd` were classified:

| Site | Runs the Program's code? | Handling |
|---|---|---|
| `ProgramThreadCountContextHelper::set()` / destructor (`lib/thread.cpp`) | yes | entry frame; used by AST (`CodeEvaluationHelper`, `UserVariantExecHelper`), the IR interpreter, every JIT and AOT runtime call helper (`lib/JITRuntime.cpp`, `lib/QoreAOTRuntime.cpp`), signals, async I/O, logging, reflection, debugger, module manager, `QoreExternalProgramContextHelper` |
| same helper, current-but-not-entered path | yes | entry frame without a switch |
| `op_background_thread()` | yes | entry frame for the thread's life |
| `ProgramRuntimeParseCommitContextHelper` | yes (initializers) | entry frame |
| JIT direct calls that skip the helper when `exec_pgm == caller_pgm` (`qore_rt_call_fast*`, `qore_rt_call_direct_aot`) | yes | also take the helper when `thread_entry_pending()` |
| a binary module that skips `QoreExternalProgramContextHelper` for a call within the current Program (ex: module-jni) | yes | also takes the helper when `qore_program_thread_entry_pending()` (exported; `_QORE_HAS_PROGRAM_THREAD_ENTRY_PENDING`) |
| the evaluation of a closure's body without a call (`tryExecClosureNativeLeaf()`) | no (the library evaluates it) | not used when `thread_entry_pending()`, as the handlers must run and can refuse the call |
| IR inline calls, JIT/AOT self-recursive and same-program direct native calls (`isApproachBEligible()`) | yes, but only from code already running in the same Program | none needed: the caller's entry covers them |
| `QoreProgramContextHelper`, `ProgramRuntimeParseContextHelper`, `ProgramRuntimeParseAccessHelper`, `CurrentProgramRuntime*ParseContextHelper`, `thread_ensure_local_program_data()` | no (lookups, parsing, lazy IR build) | none; a call into the Program made under them is an entry through the not-entered path |
| `QoreThreadList::activate()` | no (sets up the thread's data) | thread initialization moved to the background thread's entry |

The not-entered path makes the audit robust: whatever sets the current Program without entering it, the next call
into that Program's code enters it.

Helpers that are kept beyond `set()` keep the sink given to `set()` for their destructor; the async I/O worker and the
logger bridge gave a sink that went out of scope first, which is fixed (the sink now outlives the helper).

## Tests

- `examples/test/qore/classes/Program/callref-thread-entry-handler.qtest`, `callref-creator-decisions.qtest`,
  `callref-creator-questions.qtest` and `callref-argument-release.qtest` (the release of the arguments): call
  references (qore#9709); see "Call references".
- `examples/test/qore/classes/Program/thread-entry-handler.qtest`: single entry through every call kind, no re-entry,
  A-B-A on one `submitTask()` worker and on one timer worker (`setMaxCallbackWorkers(1)` before the pools exist),
  nesting, first entry and thread initialization (also after a failed first entry), threads started in the Program,
  exceptions in both handlers and during unwinding, deleted handler Programs, deletion while a thread is inside,
  release of replaced handlers, replacement while inside and under concurrency, clearing with `NOTHING` while inside,
  the exit handler getting the value of its own entry's handler, parse commit, functional domains, own Program. CI
  runs it in every execution mode.
- `examples/test/qore/security/thread-sandbox-inheritance.qtest`: the entry handler and the thread initialization code
  of a thread started for sandboxed code run under the inherited sandbox.
- `examples/test/ir/ThreadEntryHandlerModes.qtest`: a driver and a fixture module run in AST, IR, JIT and tiered mode
  with native compilation checked, and with the module and the driver compiled by `qcc`.
- `examples/test/qore/classes/Program/program-code-cycles.qtest`: cycles through the handlers and the thread
  initialization code are collected (issue #5590); see "Garbage collection".
- `examples/test/module-cpp-api/program-thread-entry-pending.qtest`: `qore_program_thread_entry_pending()` as a binary
  module sees it: without and with handlers, from another Program, from inside, from another thread, and for a
  Program made current with `QoreProgramContextHelper` but not entered.
