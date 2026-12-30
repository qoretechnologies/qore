# Module Code at the Program Barrier

Copyright (C) 2026 Qore Technologies, s.r.o.

## Status

Implemented.  This document records where user code runs when another Program calls it, which restrictions apply to
module code, and how calls into a module's code avoid the locks of the module's Program.

Relevant code:

- `lib/QoreClass.cpp` — `QoreSourceProgramHolder::setVariantSlow()`, `qore_get_function_pgm_context()`,
  `qore_get_method_pgm_context()`
- `include/qore/intern/QoreClassIntern.h` — `QoreSourceProgramHolder`, `qore_class_private::getSourceProgramForCall()`
- `lib/Function.cpp` — `QoreFunction::evalFunction()` and its siblings, `QoreCallProgramEntryHelper`,
  `CodeEvaluationHelper::init()`, `qore_get_module_call_runtime_po_override()`,
  `qore_set_user_call_runtime_po_override()`
- `lib/JITRuntime.cpp` — `qore_rt_function_execution_program()`, `qore_rt_method_execution_program()`,
  `qore_rt_call_needs_call_program()`
- `lib/thread.cpp` — `runtime_module_call_inherits_caller_restrictions()`, `runtime_module_call_override_in_effect()`,
  `ProgramThreadCountContextHelper::set()`, `qore_stop_module_uncounted_entries()`,
  `find_thread_sandbox_stack_ref_intern()`
- `lib/QoreIRInterpreter.cpp` — `ensureInterpreterInlineIRFunctionState()`, `tryExecuteInterpreterInlineIRFunction()`
- `lib/QoreSignal.cpp` — `QoreSignalManager::removeProgramHandlers()`; `lib/ModuleManager.cpp` —
  `QoreModuleManager::delUser()`
- `lib/QoreSandboxManager.cpp` — `qore_program_set_module_lifetime()`, `qore_release_module_program_pins()`
- `include/qore/intern/ThreadPool.h` — `ThreadTask`; `lib/QC_ThreadPool.qpp` — `ThreadPoolThread::worker()`;
  `lib/AsyncIoControllerPriv.cpp` — `capture_async_io_sandbox_context()`, `QoreCallDispatchLane::workerLoop()`
- `examples/test/ir/module-code-program-barrier.qtest`, `examples/test/ir/module-code-cleanup.qtest` and the tests
  named in them

## Where user code runs

User code runs in the Program that defines it, in every execution mode:

| Code | Program |
|---|---|
| a method (static or not) | the source Program of its class (`qore_class_private::spgm`) |
| a function | the Program that defined its variants (`UserVariantBase::pgm`) |
| a closure | the Program that created it |
| a builtin function | the Program of the call (explicit, else the caller's) |

A function and a method of a module therefore behave alike: both resolve the names they look up at run time
(`call_function()`, `create_object()`, `load_module()`, reflection) in the module's Program, use its thread-local data
and create objects owned by it.  A function imported with `Program::importFunction()` or inherited by a child Program
runs in the Program it comes from, as a method of an imported class does.

`QoreSourceProgramHolder` keeps that Program allocated while the thread enters and runs it: `set()` for a class,
`setVariant()` for a function (the Program is identified by address and ID, as it can have been deleted; a call after
its deletion raises `PROGRAM-ERROR`).  The holder is declared before the helper that enters the Program.

A call with an explicit Program that neither defines the function nor runs it (`QoreProgram::callFunction()` of an
imported function) enters that Program first (`QoreCallProgramEntryHelper`), so the call is made from it: its
restrictions and its sandbox apply.  The JIT and AOT fast paths take the slow path for such calls.  The explicit
Program of a call through a call reference is the Program that made the reference; when code of a third Program
makes the call, an AST call gives its argument expressions, which read the caller's locals: the helper evaluates them
in the caller's context before it enters the Program (see
`examples/test/qore/classes/Program/call-reference-program-args.qtest`).

## Objects of a Program that is parsed

While code is parsed in a Program (`Program::parsePending()` before `Program::parseCommit()`, or after
`Program::parseRollback()` without `PO_ALLOW_REPARSE`), it refuses runtime entry
(`qore_program_private::refusesRuntimeEntry()`, `refusedByCommit()`).  Module code can create objects of the
Program's builtin classes meanwhile: module-python raises the exception of a failed module command with an object of a
Python class of the Program as its argument, and its `import` command adds constants with such objects.  Two operations
on such an object run none of the Program's code, and do not need runtime entry (qore#6752):

- the lookup of a method (`qore_class_private::getMethodForEval()`, also before a pseudo-method such as `type()` is
  called): `ProgramRuntimeParseAccessHelper` in its read-only mode enters such a Program without its context
  (`qore_program_private::enterForNativeCode()`, which decides and enters under one lock), only so that its teardown
  waits for the lookup
- a destructor implemented in C++ (a builtin or external destructor variant), which only releases the object's
  private data, as the core does without entering any Program for a builtin class without a destructor and for an
  object whose destructor was refused: `DestructorMethodFunction::evalDestructor()` runs it in the caller's Program
  instead, as the destructor of a builtin class without a source Program runs, while the thread holds the Program's
  thread count without its context (`QoreNativeDestructorProgramEntry`,
  `qore_program_private::enterWithoutContextIfParseRefused()`); the thread that deletes the Program needs no entry,
  as `qore_reference_program_needs_entry()` decides for a reference.  This covers the constants that the deletion of a
  Program whose parse was rolled back without `PO_ALLOW_REPARSE` clears while it still refuses runtime entry

The exemption covers the lookup and destructors only, not C++ code in general: a method of such a class, also one
implemented in C++, and a destructor in Qore code (of the class or of a Qore subclass) are code of the Program; they
still enter it and are refused, while the C++ destructors of the builtin classes in the hierarchy run all the same.  A
parse that another thread starts between the check and the normal entry of a destructor still refuses that entry.  As
for `enterWithoutContext()`, a thread counted by these entries makes a parse of a Program with `PO_ALLOW_REPARSE`
that another thread starts meanwhile fail ("threads are active in the Program")
(`examples/test/module-cpp-api/program-pending-objects.qtest`).

## Restrictions of module code

A module is a capability: a module that is not library code is checked when it is loaded first (it inherits the
loader's restrictions), a library module is parsed with its own options whatever loads it first (qore#6874), and any
Program that imports it afterwards can use it.  Module code runs with its own Program's options; at run time only the
sandbox governs it.  `qore_get_module_call_runtime_po_override()` is the single boundary hook for every call into module
code (functions, methods, closures, call references, nested module calls):

- for a sandboxed calling context (`runtime_module_call_inherits_caller_restrictions()`: the caller's or the running
  Program is sandboxed, the thread runs for sandboxed code, or module code already runs for a sandboxed caller), the
  caller's restrictions are composed into the module code's effective options, as before; the override carries
  `QoreCallParseOptionsOverride::sandboxed`, so the restrictions pass on to the module code it calls even when its own
  options have them already
- otherwise module code runs with its own options; the caller's parse options restrict the caller's own code only

The QCF_OWN_PROGRAM_STATE, QCF_CURRENT_THREAD_ONLY and QCF_MODULE_OWNED relief and checks, the call-reference lockdown
and the per-application timer isolation all key on the composed override, so they apply to sandboxed callers exactly
as before.  The override is cleared when module code calls code of another Program.  `CodeEvaluationHelper` computes
it once per crossing; `UserVariantBase::eval()` does not compute it again.

The override records the module Program it was computed for (`QoreCallParseOptionsOverride::override_pgm`, kept in
`ThreadData::runtime_po_state.override_pgm`).  A call of module code by code of the same module, made in the module's Program
while that override is in effect (`runtime_module_call_override_in_effect()`), keeps it instead of computing it again:
the override it would compute is the same, as the caller's effective options already hold the module's options and the
restrictions it inherits, and it runs for the same application and sandbox.  Any other override (that of code of
another Program, `LoadTimeParseOptionsHelper`, an entry into the module's Program without a crossing such as a signal
handler) records no Program, so the next call computes the override.

The caller's restrictions are composed and recorded (`QoreCallParseOptionsOverride::caller_restrictions`) only for a
sandboxed caller; the hook records nothing for any other caller (the creator-restriction record of qore#5669 is not
part of this change).

## Calls into a module's Program without its locks

Entering another Program normally takes a reference to it (the class lock or the global Program registry lock),
its thread count (its `plock` and `tidmap`) and its thread-local data (its `tlock`).  All of these are shared by every
thread that calls into the Program, so concurrent calls into a popular module contend for them.

The Program of a registered user module (source or AOT) is deleted only by the module manager's cleanup:

1. **Module lifetime** (`qore_program_set_module_lifetime()`, called by `QoreModuleManager::addModule()`): the Program
   keeps a dependency reference until `qore_release_module_program_pins()`, which `qore_cleanup()` calls once no other
   thread can run Qore code (after the thread pool threads and the signal thread have ended, before the binary modules
   are deleted).  A call that has found, with a reference held, that the Program has module lifetime caches that in
   the variant (`UserVariantBase::pgm_module_lifetime`) or the class (`qore_class_private::spgm_module_lifetime`);
   later calls take no reference and no lock.
2. **Uncounted entries** (`ProgramThreadCountContextHelper::set()`): while allowed, entering a Program with module
   lifetime takes no thread count; each thread counts its own entries (`ThreadData::module_uncounted`).
   `QoreModuleManager::delUser()` calls `qore_stop_module_uncounted_entries()` before it clears the module Programs:
   later entries take the thread count (and fail once the teardown has started), and it waits on a condition variable
   until every thread has left the entries it made without it.  It checks the data of every thread, whatever its
   status (`QoreThreadList::anyThreadData()`): the signal thread (TID 0, not on the TID list) runs a handler set by
   module code in the module's Program, and a foreign thread being deregistered can still run module code.  The
   sequentially consistent increment-then-check of the thread and store-then-scan of the stopping thread guarantee
   that one of them sees the other.
3. **Thread data cache** (`ThreadProgramData::findModuleProgramData()`): during an uncounted entry, the thread's local
   data in the module's Program is cached in the thread, so the entry takes no lock of the Program; the cache is
   disabled when the thread's data is deleted at its end.  The top-level local variables added to the Program after
   the thread's first entry are instantiated for it as on an entry without the cache
   (`qore_program_private::instantiateThreadVarData()`).

4. **No debugger** (`qore_program_private::getDebugProgram()`): every entry into a Program checks whether a debug
   program is attached to it; a Program without one is checked without its `tlock`.  This applies to every Program.

## Cost of the barrier

A call within a Program, the usual case, must cost no more than it did before module code ran in its own Program; a
crossing pays for entering the Program, and nothing else:

- **Inline fast paths**: `QoreSourceProgramHolder::setVariant()`, `qore_class_private::getSourceProgramForCall()`,
  `qore_set_user_call_runtime_po_override()` and the holder's destructor are inline for the current Program, the
  explicit Program of the call (held by the caller of `QoreProgram::callFunction()`, so it takes no reference and not
  the registry lock), a Program with module lifetime and code that is not module code; the rest is out of line.  The
  caller's effective options are read only when an override is composed.
- **Sandbox lookup**: cancellation points run on every loop iteration and look up the sandbox manager of the thread
  (`find_thread_sandbox_stack_ref_intern()`), which checks the current Program and the Program left by every context
  on the thread's chain.  A lookup that finds none records that in the current context
  (`ProgramThreadCountContextHelper::sandboxChainClear()`) with the generation of the managers
  (`qore_sandbox_manager_generation`, incremented after a manager is set on any Program), so later lookups in the same
  context skip the chain; not under a module initialization or policy barrier, which end the walk early.
- **Context**: `ProgramThreadCountContextHelper` keeps the thread's data for its exit, and the override helper for its
  restore (`RuntimeParseOptionsOverrideHelper`, which is also embedded in `CodeEvaluationHelper` instead of allocated).
  The context leaves the members that `set()` writes before they are read uninitialized, as one is created on every
  call; the Program switch updates the data of the thread's `RuntimeConfig` directly (`rc_get_tls_impl()`, looked up
  once per thread) and checks the sandbox manager and sandbox flags of a Program inline.
- **Override**: a call of code that is not module code clears the caller's override without building an override
  (`RuntimeParseOptionsOverrideHelper::setCleared()`); a crossing into module code builds it in place
  (`qore_set_user_call_runtime_po_override_slow()`).
- **Function Program**: a call without a resolved variant (a call reference, `call_function()`) takes the Program of
  the function from a user variant that the function keeps once it has looked one up
  (`QoreFunction::getProgramVariant()`).
- **IR inlining**: the IR interpreter inlines the body of a function of another Program as it does a static method of
  another Program: it takes the function's Program with `setVariant()` and enters it.  A call with an explicit Program
  that did not define the function is not inlined, and a call into another Program is never evaluated as a native leaf
  without entering it.

## Entries into module code at the module cleanup

A signal handler that module code sets belongs to the module's Program and stays installed until that Program is
deleted, while the signal thread runs until the end of `qore_cleanup()`.  `QoreModuleManager::delUser()` therefore
removes the handlers of every Program with module lifetime (`QoreSignalManager::removeProgramHandlers()`) right after
`qore_stop_module_uncounted_entries()`, before Phase 1 clears the module Programs' data: otherwise a handler could enter
a module's Program between the wait for its threads (`waitForTermination()`) and `clearNamespaceData()`.  A handler of
one of them that is running when they are removed ends first, with the release of the signal thread's local data
after it, unless the signal thread itself runs the cleanup.

Consequences:

- a module's Program does not count the threads running its code for calls made this way: `Program::getThreadList()`,
  the idle and active transitions of the module's Program (`ProgramThreadHub`) and the debugger's view of the threads
  in the module's Program (`getThreadsInProgram()`, `breakProgram()`, `breakProgramThread()`, which use the thread
  count's `tidmap`) do not include them; they are threads of the calling Programs, which count them
- the module cleanup waits for every thread in module code before it clears any module's data, where it used to wait
  for the threads of each module's Program just before clearing that Program.  A thread that is not ended before the
  cleanup (an asynchronous I/O, foreign or signal thread) and waits in one module's code for another module's data to
  be destroyed now keeps the cleanup waiting; before, that depended on the order in which the modules were cleared.
  A thread blocked in module code with nothing to release it kept the cleanup waiting before as well
- thread entry handlers and thread initialization of the module's Program still run

The handlers are not the only way in: a signal handler of a Program that is not a module's (one that module code
created and keeps in the module's data), a thread pool or asynchronous I/O thread and a foreign thread run outside the
threads that `qore_cleanup()` waits for.  So the cleanup also closes the Programs with module lifetime to every thread
but its own (`qore_close_module_programs()`, right after `qore_stop_module_uncounted_entries()`): a later entry from
another thread (`ProgramThreadCountContextHelper::set()`) raises `PROGRAM-ERROR` instead of taking the thread count.
The threads that entered before are waited for by `waitForTermination()` in Phase 1, as on develop.  That wait is not
bounded: a thread blocked in module code for good keeps the cleanup waiting, as clearing the data under it would
destroy what it uses; the close ensures that only entries made before it can do so.

The work that the cleanup hands to other threads is part of the cleanup, and the module Programs stay open to it
(`qore_module_cleanup_delegation()`, `QoreModuleCleanupDelegateHelper`, `ThreadData::module_cleanup_delegate`):

- a ThreadPool task that the cleanup thread submits (`ThreadTask` records it when it is created, in the submitting
  thread), while it runs, is cancelled or released, until the worker has cleared the thread-local data the task
  created
- a background thread that the cleanup thread starts (`BGThreadParams`), for its whole life up to the deletion of its
  data
- a timer or an asynchronous I/O operation that the cleanup thread adds to the asynchronous I/O controller: the
  context captured for it (`QoreSandboxContext::module_cleanup_delegate`, kept by
  `capture_async_io_sandbox_context()` also without a sandbox) makes `QoreCallDispatchLane::workerLoop()` apply the
  delegation around each of its callbacks and the release of the work item's own references.  The controller's own
  references to the work (a timer's callback, an operation's objects, Queues and data) are released later, off the
  I/O thread (`releaseOffIoThread()`), by a `DT_RELEASE` item, a synchronous caller or the thread that ends a debug
  hold: the flag is copied into those references (`AsyncIoDeferredRelease::module_cleanup_delegate`, taken from the
  context before it is moved or released), and `AsyncIoDeferredRelease::release()` applies the delegation wherever it
  runs, so the destructor of an object of a module class that only the controller still references runs.  A
  ThreadPool task records the flag in the same context (`ThreadTask::sandbox_context`)
- an asynchronous I/O operation that another thread submitted and the cleanup cancels, directly or with a command it
  queues to an I/O thread (`Command::module_cleanup_delegate`, taken when the command is created and applied while
  the I/O thread processes it): `applyModuleCleanupCancel()` gives the operation a copy of its context with the flag
  (`QoreSandboxContext(const QoreSandboxContext*, ModuleCleanupWork)`, which keeps its sandbox), so its `abort()`, its
  `onComplete()` and the release of its references, which run on a callback worker, are part of the cleanup.  It is
  applied by `doCancelIntern()` and also when the cancel finds a `continuePoll()` step of the operation in flight and
  waits for its result (`pending_aborts`): the deferred cancel keeps the context, whether the command that brings the
  step's result (which the worker that made the step creates without the flag) completes it or the I/O thread does
  when it stops (the test holds such a result with the `dbg_async_io_hold_step_results()` hook of a debug build).
  This is the connection of an HTTP client connection manager that a module keeps until the end of the process: the
  cleanup deletes the manager with the module's data, and its `closeAll()` cancels the connection's poll operation,
  which, submitted with the context of the thread that made the request, was refused entry into the HttpClientIo
  module's Program and reported `PROGRAM-ERROR` on stderr at every exit (qore#6510,
  `examples/test/qlib/HttpClientIo/ModuleCleanupCancel.qtest`).  An operation that ends on its own after the close,
  without the cleanup canceling it, is still refused, as is one that another thread canceled in its step before the
  cleanup stops the I/O thread (its deferred cancel is completed then with the context it had).
  The cleanup waits for that work before it goes on with the next module (qore#6928): the cancel is processed on an
  I/O thread and the operation's `onComplete()` runs on a callback worker, with the references of the operation
  (whose release ran the manager's destructor), so under load it ran after the HttpClientIo module's Program had
  passed its teardown barrier (`AsyncIoControllerPriv::cancelByProgram()`, a point in time) and been deleted, and
  `PROGRAM-ERROR` was printed.  The work is counted while it exists (`QoreModuleCleanupWorkFlag`: the commands that the
  cleanup and its delegates create, the operation's context that `applyModuleCleanupCancel()` creates, which its work
  items share, and the deferred releases with the flag), and `qore_module_cleanup_drain_work()` waits until the count
  is zero after the data of each module is cleared in Phase 1 and after each module is deleted in Phase 2.  An
  operation whose context is delegated but not counted (submitted by work of the cleanup, which captured its context)
  gets a counted copy when the cleanup cancels it; a command that an I/O thread creates while it processes a command
  of the cleanup is the cleanup's too; a counted work item that no callback worker can run (none runs and none can be
  started) has its references released at once, as `stop()` releases them, as `stop()` comes after the cleanup; and a
  child process created with `fork()` starts with no work counted; the placeholder command that each I/O thread's
  command queue keeps (`MpscQueue`'s sentinel node) is not counted, also when the cleanup creates the controller
  itself (a destructor that submits the first operation of the process, or that sets the number of I/O threads).
  Operations, timers and tasks that the cleanup's own work starts (qore#7027, `ModuleCleanupCancel.qtest`, follow-up
  and deadline cases; documented under `asynciocontroller_module_cleanup`):
  - an operation that the cleanup thread (a destructor) or work that it handed over submits is counted, whatever its
    own timeout (`AsyncIoControllerPriv::submit()` gives it a counted context,
    `QoreSandboxContext::ModuleCleanupWork::Submitted`), and waited for until the deadline of the cleanup: one
    deadline for the whole cleanup, measured from `qore_close_module_programs()`, 5 s by default
    (`QORE_MODULE_CLEANUP_TIMEOUT`, read and validated by `qore_init()`; `qore_set_module_cleanup_timeout()`, which
    the `--module-cleanup-timeout` option of `qore` calls, takes precedence).  The drain's wait is one timed
    condition wait (`qore_module_cleanup_wait_work()`); when it times out, the cleanup sets
    `qore_module_cleanup_deadline_passed()` and runs one cancel round of everything of its work that it has not
    canceled (`async_io_module_cleanup_cancel_match()` with `deadline`), whose `onComplete()` then runs as counted
    work; after the deadline, its waits are not timed, and an operation that the work that it handed over submits is
    canceled when an I/O thread admits it (`cancelAdmittedAfterModuleCleanupDeadline()`, where the operation enters the
    cache: the flag is set before the round sends its commands, so an operation that an I/O thread admits after the
    round's command, or while it does not read commands yet, sees it; a later round alone would run only when the
    drain's untimed wait ends, which a synchronous wait for that operation in counted work would prevent; the
    `Command`'s `submit_module_cleanup_handed_over`, `qore_module_cleanup_handed_over_work()` in the submitting thread);
    an operation of the cleanup thread itself is canceled by its next round, which it runs after the destructor that
    submitted it, so a synchronous wait of that destructor keeps the operation's own timeout; the operations canceled at
    or after the deadline are named in a warning on stderr (`qore_module_cleanup_report_canceled()`).  An operation
    whose own timeout is renewed as it makes progress (`renewsTimeout()`) does not extend the deadline
  - a timer that such work adds, and an operation that the controller starts for it without `submit()`, have a
    delegated but uncounted context: each drain, once the count is zero, cancels them for the cleanup
    (`AsyncIoControllerPriv::cancelModuleCleanupUncounted()`: the timers first, then a `CancelByProgram` command
    without a Program on each I/O thread, which also reports the operations whose step is in flight), and repeats; it
    ends when a round cancels nothing and the count is still zero after it: the round is a command round-trip with
    every I/O thread, so an operation that completed on its own and a timer that fired before an I/O thread processed
    it have their completion items queued, and counted (`AsyncWorkItem::module_cleanup_work`, set when an
    `abort()`, `onComplete()`, timer callback or native task item with a delegated but uncounted context is queued;
    the steps of such an operation are not counted, as the cleanup cancels the operation)
  - a timer that the cleanup cancels runs its cancel callback, if it was added with one (`addTimer*()` with an owner
    and a cancel callback; `TimerInfo::cancel_cb`, dispatched by `cancelTimerForModuleCleanup()` as the work of a
    canceled operation), and a task that the cleanup refuses runs its cancel callback, so that an owner that counts
    its scheduled timers or tasks balances its count (`PollingConnectionMonitor`'s ping timers; qore#7116)
  - a task that such work submits with `AsyncIoController::submitTask()` is counted until it ends (`ThreadTask` with
    `count_module_cleanup`); it is not canceled; the `dbg_async_io_hold_module_cleanup_work()` hook holds such
    tasks too, and the cleanup releases those that it counts when it waits for its work
  - the work of an operation that the cleanup canceled (its `abort()`, its `onComplete()` and the destructors that
    the release of its references runs, marked by `QoreSandboxContext::module_cleanup_canceled`, which
    `applyModuleCleanupCancel()` sets with `ModuleCleanupWork::Canceled`, and by
    `AsyncIoDeferredRelease::module_cleanup_canceled`; also an `abort()` that `doCancelIntern()` calls on the thread
    that cancels, as when the cleanup tears down a module's Program), and the cancel rounds themselves, cannot start
    new
    asynchronous work: the %Qore-level `AsyncIoController::submit()`, `addTimer*()` and `submitTask()` raise
    `ASYNC-IO-SHUTDOWN-ERROR` (`checkModuleCleanupNewWork()`), so an `onComplete()` that re-arms itself, a timer that
    re-adds itself or a destructor that resubmits cannot make the end of the process wait forever; nor can the work
    that the cleanup handed over add a timer after its deadline (a timer callback or a heartbeat that re-arms itself),
    nor a task of the cleanup submit a task then (`qore_module_cleanup_task_running`: a task that submits itself);
    its operations are canceled when admitted and its tasks waited for (a message delivery), and the cleanup thread
    itself can do all of it (its operations are canceled by its next round).
    Synchronous I/O and `AsyncIoController::exec()`, which use the internal `submit()`, are not refused
  - work that the cleanup counts and that module code hands over to a thread that is already running, or to a thread of
    its own, stays counted until that thread has done it (qore#7239, qore#7339): the work takes a handle with
    `AsyncIoController::holdModuleCleanupWork()` (`qore_module_cleanup_hold_work()`; 0 outside of counted work, which
    `QoreModuleCleanupCountedWorkScope` marks on a dispatcher worker, in `releaseWorkItem()`,
    `QoreCallDispatcher::stop()` and `AsyncIoDeferredRelease::release()`, and `qore_module_cleanup_task_running` in a
    task), which the other thread releases with `releaseModuleCleanupWork()`, or runs the code with
    `runModuleCleanupWork()`, which marks it as counted work while it runs (so that it can hand work over in turn) and
    releases the handle when it returns (or not, with `release` False, for a thread that releases its handles itself).
    Code given to another thread is wrapped with `AsyncIoController::wrapModuleCleanupWork()`: outside of counted work
    it returns the code as it is (and code it wrapped already), and in counted work it checks the code with
    `qore_check_thread_callable()`, takes a handle and returns a native call reference
    (`ModuleCleanupWorkReferenceNode`) that runs the code as counted work and releases the handle when the code returns,
    raises an exception, or when the reference is destroyed without having run.  The wrapped code runs once: the first
    call takes the code and releases it (with what only it keeps alive) as counted work before it releases the handle,
    and a later call raises `MODULE-CLEANUP-WORK-ERROR`; unrun code is released as counted work too.  Code is wrapped in
    the thread that hands it over, into a local, before `background` (which evaluates its whole expression, the wrap
    included, in the new thread, where it is not counted work); and a closure handed over from a method that can run in
    its object's destructor is created by a static method (`ResponseAfterSendNotifier::getCall()`,
    `HttpAsyncSocketIoController::getSendResultCall()` and `getPoolStop()`, `LlmAsyncSseRequest::getStop()`), as
    `background` refuses a closure that refers to an object being destroyed (`BACKGROUND-CLOSURE-INVALID-CAPTURE`),
    which the wrap returns as it is outside of counted work.  The handover sites: the admission gates that leave a
    notification to the thread already processing (`WebSocketStreamProcessor::notifyIo()`,
    `HttpWebSocketPollOperation::onPollComplete()` and `onComplete()`, WebSocketClient's delivery task, the draining
    gate of QoreLlmTypes' `LlmAsyncOperation`, whose posted tasks carry their own handles), which push a handle and run
    each pass (or frame, or message round) as counted work under the first handle left to them, then release the
    handles; and the code given to another thread through `wrapModuleCleanupWork()`:
    `HttpAsyncSocketIoController::submitToHandlerPool()` and `submitDispatchToHandlerPool()` (HTTP/1.1 requests;
    centrally), `runOnThreadOfItsOwn()`, `runOnHandlerPool()`,
    `dispatchResponseSendResult()` (after_send), the end of an HTTP/1.1 WebSocket connection
    (`HttpWebSocketPollOperation::scheduleDoneCallback()`), `HttpPersistentRequestEnd::notify()`, the pool stop in the
    controller's `stop()`, HttpServer's handler-pool submitter and `ResponseAfterSendNotifier`, QoreLlmTypes' transport
    stop and McpClient's server-request thread.  The gates release the handles left to them when their object is
    destroyed.  Each handle is counted in the cleanup's count and listed with who took it and where; after the deadline
    the cleanup waits for handles at most the grace period (`qore_get_module_cleanup_handover_grace()`:
    `QORE_MODULE_CLEANUP_HANDOVER_GRACE` or `--module-cleanup-handover-grace`, by default the deadline but at least 5 s,
    measured from the deadline); then it names the handles still held in a warning, stops counting them, and sets
    `qore_module_cleanup_abandoned()`, after which `delUser()` deletes no further module and `qore_cleanup()` leaves the
    modules and their Programs as they are, as for a foreign thread in module code, instead of tearing them down under
    the threads that hold the handles.  Other counted work is waited for as before.  `ModuleCleanupCancel.qtest` checks:
    the servers case (the end of the canceled server connection runs with a handle held); the gate cases (HTTP/2 and
    HTTP/1.1: the held notification of the next frame hands the cleanup's work over at the gate, the frame is processed
    as that work and before the next module's data is deleted, and the end of the connection is handed over); the
    WebSocketClient delivery gate, the LLM post and the after_send cases; and the handover cases (release twice, a
    handle outside counted work, a handle never released, discarded handed-over code, wrapped code run on another thread
    and wrapped code that raises an exception)
  - the three windows of the drain (a step in flight at the cancel, an operation that completes after the wait and
    before the cancel round, a timer that fires after the scan of the timers) are pinned by debug hooks
    (`dbg_async_io_module_cleanup_drain_releases()` with the step-result and timer-callback holds; the first two at
    the deadline, with a deadline of 0): their work ends before the cleanup goes on with the next module, which a
    drain that does not report in-flight cancels or does not check its count after the round gets wrong
  A debug test that holds step results or releases
  with the other test hooks must release them before the end of the process, as the cleanup waits for the work they
  keep.  A debug build's `dbg_async_io_hold_module_cleanup_work()` hook holds the `onComplete()` items until the
  cleanup releases them, when it waits for its work (or else after the user modules have been deleted), which makes
  the race deterministic (`ModuleCleanupCancel.qtest`, hold cases, which check that the item runs and ends before the
  user modules have been deleted)
- in turn, such work of a thread that runs such work

The destructors that the cleanup runs (of the objects in the module Programs' data in Phase 1, and of the objects in
the Programs that a native binary module deletes in Phase 2) are module code that can hand work to a ThreadPool and
wait for its result, as the destructor of an object that makes a REST call does: refusing that work would make the
destructor wait forever, which is a hang, not a refusal
(`examples/test/module-cpp-api/program-owner/program-owner-teardown.qtest`).  Such work runs while the cleanup thread
waits for it, as the cleanup thread would run it itself.  Work handed over by any other thread (a ThreadPool task or
a background thread of a foreign thread, a task that was submitted before the close) is refused, as is a foreign thread
itself, which the cleanup cannot have started (`examples/test/ir/module-code-cleanup.qtest`).
