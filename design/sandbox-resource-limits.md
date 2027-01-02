# Sandbox resource limits

Copyright (C) 2026 Qore Technologies, s.r.o.

Issue: [qore#5581](https://github.com/qoretechnologies/qore/issues/5581).

## Overview

`SandboxManager` gets enforced limits on **wall time**, **CPU time**, **stack** and **memory**. Commit 2e12b303af
removed the earlier setters because nothing enforced them; this design puts them back only together with their
enforcement, in four phases:

| Phase | Limit | Exception | Status |
|---|---|---|---|
| 1 | wall time per call, plus interrupt reason codes | `SANDBOX-TIMEOUT` | implemented |
| 2 | stack size per call | `STACK-LIMIT-EXCEEDED` | implemented |
| 3 | CPU time per call, and in each period of a call | `SANDBOX-TIMEOUT` | implemented |
| 4 | memory, then the `q_sb_*` allocation API | `SANDBOX-MEMORY-LIMIT` | implemented |

It builds on [cooperative-cancellation.md](cooperative-cancellation.md) (how a request reaches a running or blocked
thread), [thread-sandbox-inheritance.md](thread-sandbox-inheritance.md) (which threads a sandbox governs) and
[sandbox-provenance.md](sandbox-provenance.md) (code that runs under a sandbox it was created in).

## Decisions

| Question | Decision | Reason |
|---|---|---|
| Scope of the time limits | **per call**: each entry into a sandbox from code it does not govern starts a new budget | a Program-lifetime limit is useless for long-lived Programs (services, request handlers); a per-call limit bounds each request |
| Work started by a timed call | shares the call's **absolute** deadline (and, in phase 3, its CPU budget) | otherwise `background` or a `ThreadPool` task would escape the limit |
| Who a timeout stops | only the threads of the expired call | other callers of the same sandbox are unaffected; a sandbox-wide interrupt is still available with `requestInterrupt()` |
| Nested timed sandboxes | every enclosing call's deadline stays in force | an inner sandbox cannot extend the time its caller was given |
| Memory passed out of the sandbox | stays charged until it is freed | otherwise a sandbox gets around its limit by handing data to the host |
| Memory that a trusted build allocates (`SandboxManager::createTrustedBuildCall()`) | charged to no caller; the caller's code that the build calls, and the arguments that the call converts to the parameter types, are charged to the caller, also while the build keeps them | the shared state of every caller; charging the first caller would bill it for as long as the state lives (see `design/sandbox-provenance.md`) |
| Nested memory limits | every ancestor with a limit is charged | as for time: an inner sandbox cannot use more than its caller was given |
| Limits of a sandbox that sandboxed code creates (qore#9420) | capped at the code's own: a new manager (constructor, `copy()`, presets) starts with each missing or looser limit set to the cap, and a looser limit or none is refused with `SANDBOX-ACCESS-ERROR` | the enclosing limits hold anyway; the cap keeps the limits that a sandbox reports the ones that hold. The cap of each kind is the tightest of the call budgets of the thread (`QoreSandboxBudgetStack::tightenLimitCaps()`) and of the manager that the code's threads count against (`qore_sandbox_limit_caps()`); trusted code is not capped |

## Waiting tasks and timers

`SandboxManager::setAsyncQueueLimits(max_tasks, max_timers)` limits the tasks and timers of the async I/O controller that
wait for the code of a sandbox (10000 each for a new sandbox, 0 = none); beyond it, `submitTask()` and
`addTimer*()` raise `SANDBOX-QUEUE-LIMIT`.  Only the work that the governed lane of the callback dispatcher runs is
counted (see [async-socket-io.md](async-socket-io.md)): work of the host, also with a sandbox's policy only, is not.
Completions, poll steps and releases are never refused, as the work that they end was accepted.

- The limits and the counts live in the memory account of the manager (`QoreSandboxMemoryAccount`), which outlives the
  manager as long as something counts in it.  Each pair is one atomic word: both limits are compared and set in one
  step, and a count carries its fork generation, so that a child process starts at zero without a fork handler.
- A `QoreAsyncQueueSlot` is one place.  It counts in the account of each governing sandbox, in those of the sandboxes of
  the calls that the code is in (`QoreSandboxContext::enclosing`, as a thread does), and in those of the sandboxes
  whose code created these, each once, so that a sandbox gets no more places by calling or creating others.  Its
  destructor gives the place back, on every path: a canceled timer, a task that is dropped at a stop, an exception of
  the callback.
- The code is not told the limits of the sandboxes around its own: a refusal names the limit only if the account is one
  of the governing sandbox, and the enclosing sandboxes become creators of a sandbox that the code creates (they count
  what waits for it and enforce their limits) without lowering the limits that this one starts with and shows.
- A task gives its place back when it starts; a timer keeps it until its callback has returned.  The first timer
  that the callback adds for the same accounts takes the place over (`running_timer_slot`), so a timer that is
  always set again is never refused, and no other thread can take the place between the two.  If the timer cannot be
  added, the callback has the place again.
- A refused task runs its cancel callback first, as at the end of the process (qore#7116).
- The library handles the error where it would otherwise lose state: the polling connection monitor sets the timer of
  the ping again, and the connection manager's races go on with the timeout of their watch operation.

## Phase 1: wall-time limit and reason codes

### API

| C++ (`QoreSandboxManager`) | Qore (`SandboxManager`) | Notes |
|---|---|---|
| `setWallTimeLimit(int64 ms)` | `setWallTimeLimit(int max_wall_time_ms)` | 0 = unlimited; a negative value raises `SANDBOX-CONFIG-ERROR` in Qore and is treated as 0 in C++ |
| `getWallTimeLimit()` | `getWallTimeLimit()` | for a composite (provenance) manager: the tightest constituent limit, as `getMaxThreads()` |
| — | `SandboxConfigInfo::wall_time_limit` | |
| `createLockdown()` | `createLockdown()` | 5 s wall time |
| `createWebSafe()` | `createWebSafe()` | 30 s wall time |
| `copy()` | `copy()` | copies the limit |

Changing the limit affects calls that start afterwards; a call in progress keeps the deadline it started with (as
lowering `setMaxThreads()` does not stop running threads).

### What a "call" is

A thread **enters** a manager `M` with a wall-time limit when it starts running code governed by `M` while it has
no active call budget for `M`. The entry points are the places where the governing sandbox of a thread changes:

| Seam | Where | Budget |
|---|---|---|
| a Program with `M` attached becomes current (`run()`, `callFunction()`, `callMethod()`, module and signal callbacks, AOT entry points) | `ProgramThreadCountContextHelper::set()` | **new** |
| code created under `M` runs elsewhere (methods of objects and call references with sandbox provenance) | `QoreSandboxProvenanceHelper::apply()` | **new** |
| a thread started by a timed call (`background`, `q_start_thread()`, `call_async()`, `parallel_map()`) | `QoreInheritedSandboxHelper` | **inherited** from the capture |
| work continued for a timed call on a shared thread (`ThreadPool` task, async I/O operation and callback, `QoreSandboxCapture`) | `QoreSandboxContextHelper`, `QoreSandboxCaptureHelper` | **inherited** from the capture |

A re-entry into `M` while the thread already has a budget for `M` (sandboxed code calling a module that calls back
into the sandbox) does not start a new budget: the deadline cannot be extended by bouncing through other Programs.

Provenance contexts do **not** capture budgets: a method of an object that the sandbox created, called by the host
long after the call that created it returned, is a new call with its own deadline, not a continuation of an expired
one. Continuation captures (`QoreSandboxContext` for threads, pool tasks and async I/O) do capture them.

A composite manager (an enforcement view of provenance) is expanded to its constituents: each constituent with a
limit gets its own budget.

### Data structures

```
QoreSandboxCallBudget  (include/qore/intern/QoreSandboxLimits.h, ref-counted, one per call)
    QoreSandboxManager* manager      the manager the budget belongs to (referenced); identity for re-entry checks
    int64 limit_ms, deadline_us      monotonic clock (q_get_monotonic_us())
    std::atomic<bool> expired
    std::vector<int> tids            threads attached to the budget        (guarded by the watchdog lock)
    heap position                    entry in the watchdog's deadline map  (guarded by the watchdog lock)

ThreadData::sandbox_budgets         QoreSandboxBudgetStack: frames {QoreSandboxCallBudget*, const void* owner}
QoreSandboxContext::budgets         budgets captured for a continuation (referenced); empty for provenance
```

- The thread's vector is only read and written by the thread itself. The owner token is the helper that attached the
  budget; the helper detaches it on exit. A public helper (`QoreSandboxProvenanceHelper`) needs no new member: it
  checks whether the top entry is its own.
- A budget is referenced by the frames and contexts that use it. The watchdog's map does not hold a reference: the
  destructor removes the budget from the map, and the watchdog takes a reference with a try-reference (increment
  only while the count is above zero) before it acts on a budget. A finished call therefore does not keep memory
  alive until its deadline.

### The watchdog

One process-wide thread (`QoreWatchdog` in `lib/QoreWatchdog.cpp`, named `qore-watchdog`), started on the first
timed event. It handles every timed event of the library: the budgets of sandbox calls and the deadlines of
cancellation scopes (see "Cancellation scopes" in design/cooperative-cancellation.md). Each implements
`QoreTimedEvent`:

- the thread waits on a condition for the earliest event in a `std::multimap<int64, QoreTimedEvent*>`; a new earliest
  event signals it. This is event-driven: there is no polling interval;
- the map holds no reference: at an event's time the thread references it with `tryRefEvent()` (an event whose last
  reference is gone waits in its destructor for the lock to remove itself, and is skipped), calls `onEvent(now)` under
  the lock, which returns the time of the next event or 0 for none, then releases the lock and calls `fireEvent()`,
  in the order of the events' times;
- the references that the thread holds are always in `firing` (handled, not fired yet) or `in_flight` (being fired),
  both changed under the lock, so that `afterFork()` drops them in a child created with `fork()`; a reference that is
  not the event's last is dropped under the lock (`derefEventNotLast()`, an atomic decrement that takes no lock), the
  last one without it (`derefEvent()`, as the destructor takes the lock), so only an event that nothing else
  references can be left unfreed in a child created in that window;
- a budget's `onEvent()` measures the CPU time of its threads (a CPU check that finds time left returns the next
  check), or at expiry sets `expired` and copies the attached TIDs under the watchdog lock; its `fireEvent()` then,
  under `thread_list.lck`, sets the **limit bit** in each thread's cancellation word and wakes the thread with the
  existing per-thread wake paths (`wakeCondWaiter()`, `signalWaitingFd()`);
- it is stopped by `qore_cleanup()`, and in a child created with `fork()` it is started again on demand, like the
  condition waker. The Qore `fork()` function restarts it at once in the child if calls are pending, so that a call in
  progress in the forking thread stays bounded. The forking thread looks for the requests that
  another thread of the parent had made but not told it yet (`qore_cancel_after_fork()`): a scope, a call budget, an
  interrupt, and a memory limit;
- lock order: the watchdog lock is a leaf (nothing is acquired while it is held). Expiry releases it before taking
  `thread_list.lck`. Fork handler (`watchdog`): `QFLM_ACQUIRE` at `QFLR_LEAF`.

### Reason codes

`ThreadEntry::cancel_requested` changes from `std::atomic<bool>` to a bit set:

| Bit | Set by | Cleared by | Exception |
|---|---|---|---|
| `QCR_THREAD_CANCEL` | `cancel_thread()` | `clear_thread_cancel()`, an out-of-scope drop | `THREAD-CANCELLED` |
| `QCR_SANDBOX_LIMIT` | the watchdog | the thread itself, when it has no expired budget left | `SANDBOX-TIMEOUT` |
| `QCR_SCOPE_CANCEL` | a cancellation scope's deadline (the watchdog) or `CancellationScope::cancel()` | the thread itself, when none of its scopes is requested | `THREAD-CANCELLED` (`arg.source` `"scope"`) |

- The hot path is unchanged: one seq_cst load of the word; waits that registered for a wakeup see any bit.
- `clear_thread_cancel()` clears only `QCR_THREAD_CANCEL`, so sandboxed code cannot clear a timeout. Catching
  `SANDBOX-TIMEOUT` inside the sandbox does not help either: the next cancellation point raises it again. It stops
  being raised when the thread leaves the expired call (the frame that attached the budget is popped).
- The bit is a hint; the truth is the thread's own budgets. On seeing the bit, `qore_check_cancel()` looks for an
  expired budget on the thread; if there is none (the thread left the call after the watchdog copied the TIDs, or the
  TID was reused), it clears the bit under `thread_list.lck` after checking again, and continues. A waiter woken that
  way resumes its wait, exactly as for an out-of-scope cancellation request.
- The sandbox-wide interrupt flag (`QoreSandboxManager::interrupt_requested`) becomes a bit set as well
  (`interrupt_flags`, with `QSB_INTR_REQUESTED`), and `checkIOInterrupt()` maps its bits to the exception, so phase 4
  can add the memory over-limit bit to the same word as the issue proposes.
- Order in `qore_check_cancel()`: the limit bit first (it cannot be cleared and ends the whole call), then a thread
  cancellation, then a sandbox-wide interrupt, then the request of the outermost requested cancellation scope (see
  "Cancellation Scopes" in [cooperative-cancellation.md](cooperative-cancellation.md#cancellation-scopes)): a scope,
  which sandboxed code can create without `THREAD_CONTROL`, never hides a limit, an interrupt or a host request.
  `clear_thread_cancel()` does not clear `QCR_SCOPE_CANCEL`; a scope's memory is charged to the memory limit of the
  call that creates it, and a thread can have at most 1024 scopes.
- Cancellation deferral in trusted code (`defer_thread_cancel()`, `QoreCancelDeferralHelper`, thread teardown)
  defers `SANDBOX-TIMEOUT` like the other reasons, so trusted cleanup code can finish.  Sandboxed code never runs
  under a deferral (qore#5634): entering a sandboxed Program suspends it, and `defer_thread_cancel()` called by
  sandboxed code defers nothing, so a sandbox cannot postpone its timeout, also with the `THREAD_CONTROL` domain
  (see "Sandboxed code never runs deferred" in
  [cooperative-cancellation.md](cooperative-cancellation.md#sandboxed-code-never-runs-deferred)).
- The deferral of a trusted class's destructor (qore#5634) never defers a limit: `qore_check_cancel()` checks the
  limit bit before that deferral, so a destructor in a sandbox call cannot run unbounded, and the destructor of a
  sandboxed class runs under no deferral at all (see "Destructors" in
  [cooperative-cancellation.md](cooperative-cancellation.md#destructors)).

### Exception

`SANDBOX-TIMEOUT`, description: `<operation>: the sandbox wall time limit of <N> ms was exceeded`. When several
budgets have expired, the outermost one is reported.

### Calls after an exceeded limit

Each call of user code (function, method, closure, call reference, constructor, destructor, in every execution mode) is
a cancellation point for the limits and the interrupt of the sandbox: recursion that branches makes any number of calls
without reaching a loop or a wait. The start of the member initializers of a class or a hashdecl that are code, the run
of a Program's top-level code (`Program::run()`), and each parse, commit and rollback of code for the calling code
(`qore_program_private::checkCallerParseRestrictions()`), count as calls. Calls of builtin code are not checked, and a
call does not report a cancellation of the thread or of a scope.

The check costs a call nothing, as it is part of the stack check that each call makes at its entry. That check compares
the stack position with `ThreadData::stack_guard`, which is normally the thread's stack limit. Whoever requests a limit
(the watchdog, or the thread's own memory refill) or an interrupt (`requestInterrupt()`, for every thread) closes the
guard after the request is visible (`closeStackGuard()`), so that every position is beyond it. The slow path
(`check_stack_guard()`) then compares with the real limit (`stack_limit`), and at a call of user code
(`check_user_call()`) looks for the limit or the interrupt (`check_user_call_limits()`). It opens the guard again only
when neither a limit of the thread nor any interrupt is requested, and looks again after it has opened it
(`openStackGuard()`), so that a request made meanwhile is not lost. While an interrupt of any sandbox is pending, the
calls of all threads take the slow path, as their other cancellation points do: a function that does little else runs
at about half its speed, or slower in a sandboxed thread that has entered many Programs, as the lookup of the sandboxes
goes over each switch to a Program on its stack.
Opening the guard of a thread that the interrupt does not concern would need a check wherever a thread enters a sandbox.
Native leaf functions that the JIT calls directly (`qore_ir_try_execute_native_leaf()`) make no calls of user code and
are not counted.

Cleanup code (`on_exit`, `on_error`, `catch`, the destructors of trusted classes) runs after a limit was exceeded and
may call functions, so the limit leaves it a rest (the destructors of sandboxed classes are skipped while a limit is
pending, see "Destructors" in [cooperative-cancellation.md](cooperative-cancellation.md#destructors)):

- The first call that finds the limit starts the rest (`QoreSandboxRest::find()`): `QORE_SANDBOX_REST_CALLS` (1000)
  calls of user code within `QORE_SANDBOX_REST_US` (1 second), whichever ends first. So a call does not report the
  limit while any are left: the limit can be exceeded in the last statement before a cleanup block, whose first call is
  the one that releases a lock, or before the first call of a thread, whose code handles the exception. Loops, waits
  and the other cancellation points raise the exception at once, as before; so do the checks between the elements of
  the operators and of `sort()` in sandboxed code, and those of the walks over nested values there (see "Walk limits"
  in [cooperative-cancellation.md](cooperative-cancellation.md)). A hash whose member initializers are code, its own
  or those of a parent hashdecl, is one call and no part of such a walk.
- The first report of the limit starts the rest anew for the cleanup (`QoreSandboxRest::start()`), once: at most 2000
  calls in two seconds in all.
- There is one rest for the whole sandbox call. Catching the exception, another cleanup block, or another thread of the
  call starts no new one. When it is used up, every call raises the exception.
- For the time limits, the budget of the call holds the rest (`QoreSandboxCallBudget::getTimeRest()`).
- A call must be granted by everything that is pending: by the rest of each call whose time has ended
  (`QoreSandboxBudgetStack::takeTimeRestCall()`), by the rest of each call whose memory limit is exceeded
  (`takeMemoryRestCall()`), and by the rest of each interrupted manager
  (`qore_sandbox_manager_ops::withInterruptRest()`). A limit or an interrupt that ends or starts anew gives no call that
  another one refuses: the worker of a pool has a call of its own around the task that it runs, whose time can end
  after that of the task. The report names what refused the call, and the outermost call whose time has ended for a
  time limit; it starts the rests of all of them anew (`startTimeRests()`).
- For a memory limit, the outermost budget that charges the exceeded account holds a rest of its own
  (`QoreSandboxBudgetStack::findMemoryRest()`), so that a call that goes on after a memory limit still has the rest of
  its time limit. A call takes from it only while the use exceeds the limit by no more than an eighth of it, or 1 MB
  if that is more (`isFarOverLimit()`). Code that frees memory until it is within the limit goes on, as before, and
  the rest ends (`resetMemoryRests()`): the next time that the limit is exceeded is reported as the first one was.
  This is part of clearing the thread's limit bit (`QoreSandboxBudgetStack::clearLimit()`), also when the thread
  leaves a Program, as code can release its memory after its last call. A trusted build, the init closure of a module
  and a continuation run under another charge, so they clear the bit also while the memory limit of the code that
  called them is exceeded: it is set again when that charge is restored (`QoreSandboxBudgetStack::flagOverLimit()`).
- For an interrupt, the manager holds a rest for each thread to which it was reported
  (`qore_sandbox_manager_ops::startInterruptRest()`), as the threads of an interrupted sandbox can run separate calls
  of the host. An interrupt of an enclosing sandbox (see
  [cooperative-cancellation.md](cooperative-cancellation.md#enclosing-sandboxes)) counts like one of the governing
  sandbox: `QoreInterruptedSandboxes` finds all sandboxes around the running code that are interrupted, each of them has
  to grant the call, and the first report starts the rest of each one anew, so that the interrupts of several sandboxes
  give the calls of one. A report has no call stack if the interrupt of one of them was reported before. The rest is
  held by the interrupted manager: a Program with a sandbox of its own that other callers use as well has no limit for
  their calls.
  A thread that started after the interrupt was requested has nothing to clean up and gets no calls, but for a thread
  that code of the host starts for its own code ("Threads of the host's code" below). For a
  thread or a task that sandboxed code starts, the time at which it was started counts
  (`QoreSandboxContext::interrupt_serial`), not the time at which it runs, nor the age of the pool or I/O thread that
  runs it. So the calls after an interrupt that sandboxed code pays for are bounded by the number of threads and tasks
  that existed when it was requested; the callbacks of the host for the tasks that are refused are calls of
  the host (see below). `clearInterrupt()` ends the rests.
- What a thread has found out about the limits of its code (`QoreLimitCallState`) belongs to that code: a task or an
  asynchronous operation has a state of its own while it runs (`ThreadData::enterContinuation()`), so that nothing
  stays on the thread for the next one. The context of the continuation keeps the time at which the time of the host's
  code ends, so that the many steps of one asynchronous operation do not start it again, and a continuation that is
  captured after the limit was found takes over the time of the code that captured it. The end of the time is kept
  only while a limit is exceeded, which is looked up when a continuation starts and ends
  (`ThreadData::checkLimitPending()`). The calls that running code of the host has left are those of its thread, so a
  continuation on the same thread (`with_call_context()`) does not give them again, also if it runs under other limits
  that are exceeded in it (`QoreLimitCallState::outer_ctx`). A context that is captured after
  an interrupt counts as started then, also when the capturing thread itself applies it (`with_call_context()`): the
  code that runs under it gets no calls.
- A call whose limits cannot be enforced ("Failing closed") has no budget of its own to hold a rest: its thread has
  1000 calls for up to 1 second (`QoreLimitCallState::lost_rest_calls`), before and after the report together. A
  thread or a task that it starts gets a half of what is left, which the starting thread loses, so that no calls are
  gained. A context that was captured before brings 1000 calls of its own when such code applies it; the second is
  not started again, and bounds them all.
- Code of the host that sandboxed code calls, or that called it back, has calls of its own
  (`ThreadData::takeHostRestCall()`), so that sandboxed code cannot use up the calls with which that code releases a
  lock or ends a transaction. Each time that sandboxed code calls code of the host counts as one call of the sandboxed
  code, and gives that code 1000 calls. It can make any number more until 1 second after the thread found the limit
  (`QoreLimitCallState::host_deadline_us`) or the interrupt (`qore_sandbox_manager_ops::noteInterruptFound()`: once for
  each interrupt and thread), or until the rest of the sandboxed code ends if that is earlier
  (`QoreSandboxRest::getDeadline()`; the first one, if more than one limit or interrupt is pending): the sandboxed
  code can decide how much there is to release, but it cannot start that time anew. Code of the host that is running
  when a limit is exceeded has these calls also before the limit is reported, and the sandboxed code does not pay for
  them. Whether it was running then is decided when its Program is entered: the thread looks for limits and interrupts
  before the switch (`ThreadData::noteEntry()`), and the switch keeps the answer
  (`ProgramThreadCountContextHelper::HostRestState`). It is not decided when the limit is found, as that can happen in
  a Program that the host's code calls back, where an interrupt of another sandbox is known already or a destructor
  hides one. What was found stays found until it ends: a trusted build does not see the memory limits and interrupts of
  the code that called it, but its calls do not end what was found. Nor does another limit or interrupt that is found
  meanwhile give new calls, also in a cleanup that goes on after the first one (`wasFoundBefore()`). After that a call
  raises the exception, and the code has 1000 calls again for its cleanup. Loops and waits in it raise the exception
  as everywhere, but for its exit blocks and destructors ("Calls" in [Cleanup after a limit](#cleanup-after-a-limit)).
  So a method of the host that sandboxed code
  calls can go on for a bounded time after the limit. Code of the host is code that runs in a Program that is not
  sandboxed, such as a user module; the switch to its Program (`ProgramThreadCountContextHelper`) identifies the call.
  The code of another sandbox counts as sandboxed code. The destructor of a trusted class is code of the host as well:
  it does not have to be paid for, and has the calls of the code of the host that it runs in. If sandboxed code releases
  the object, the destructor has 1000 calls of its own for each object, after the time that all cleanups of the call
  share: what bounds these calls is the number of objects of the host that the sandboxed code holds and releases, not
  a fixed number for the call. An interrupt does not end such a destructor (`ThreadData::inTrustedDestructor()`).
- Work that is started for the sandboxed code on another thread (a task of a thread pool, a step of an asynchronous
  operation, a call in a call context) is a call that the sandboxed code pays for, also when code of the host started
  it: the context does not record who did. Where the Program is entered before the sandbox of the work is applied, the
  answer of the entry is taken again (`ProgramThreadCountContextHelper::noteSandboxApplied()`). So a task that code of
  the host submits after an interrupt does not run. The cleanup of the owner of such work is the
  exception, as the answer of the entry is kept: the `abort()` and `onComplete()` methods of an operation, and the
  cancel callback and the error callback of a thread pool that code of the host set (`ThreadTask::CallbackScope`). They
  have calls of their own if they are code of the host: on a worker, for each operation or task; when one thread
  cancels several operations itself, as code of the host that deletes their Program does, for all of them together, as
  it has for its other cleanup. The cancel callback that is
  submitted with a task, and a callback of the pool that sandboxed code set, are paid for like the task, as sandboxed
  code chose them. The code that made the call of the setter counts (`qore_builtin_caller_is_sandboxed()`): it can be
  sandboxed code that a call reference of the pool's owner was lent to. Code of the host that sandboxed code called
  through a reference or closure that this code made counts as sandboxed here: the callback is then paid for, and has
  no calls of its own after a limit. Who created the pool does not tell, as a Program can get its sandbox afterwards.
- <a id="threads-of-the-hosts-code"></a>Threads of the host's code: a thread that code of the host starts with
  `background` after a limit or an interrupt runs, as that code can wait for its end (`HttpServer` stops its handler
  pool on such a thread, and waits). It gets nothing new. It shares what the starting code has left
  (`QoreLimitCallState::HostRest`, held by a `shared_ptr` in `QoreLimitCallState::root_rest`), as do the threads that
  it starts in turn, so that all of them together have no more calls than a direct call, in the time of the starting
  code. The start is decided in the starting thread (`qore_check_limited_thread_start()`):
  - It takes the first calls of the thread (`HostThreadRest::Calls`), so that a thread that was started runs its code
    and the exit blocks of this code, also after a thread entry handler. What the thread does not use is given back when
    it ends, or if it cannot be created, but for one call of a thread that ran. A start counts also in a critical
    section and in the destructor of a trusted class, where other calls do not, or a function that starts its successor
    there would never end; the time of the host's code then starts there. In the destructor of a trusted class the
    start also notes an interrupt as found, which other calls there do not (`noteLimitPending()`): the cleanups after
    the destructor have less time then, never more.
  - If nothing is left, the starting code gets the exception, and no thread is started: nobody waits for code that
    never ran.
  - A thread that calls a closure or a call reference that runs sandboxed code, or that such code made, as it chose
    the call (`qore_callable_is_sandboxed()`), is one of the sandboxed code: after an interrupt the start raises the
    exception, and after another limit it takes the first call from what is left to the sandboxed code
    (`QoreLimitCallState::paid_calls`), or raises it, also in a cleanup of
    trusted code that goes on after the limit, as the thread is not part of it. The same goes for a thread that
    sandboxed code starts. The paid call goes to the first call of the thread: a thread entry handler that is set gets
    it, and the code of the thread then has what is left to the sandboxed code.
  - Sandboxed code that is known only in the new thread (a method of a derived class) is refused there
    (`qore_check_background_direct_entry()`): code of the host must not wait without an end for something that only a
    method does that sandboxed code can replace, as this method can leave it out at any time. Sandboxed code that the
    thread calls later has no calls after an interrupt, and those that are left to the sandbox call after another limit.
  - Code of the host at the root of a thread that ran before has no switch that tells who pays for it: its calls are
    those of the sandboxed code. It pays with one of them for what it shares with the threads that it starts
    (`QoreLimitCallState::unswitched_rest`), as sandboxed code does that calls code of the host.
  - What is shared belongs to one limit or interrupt. For a later one, the thread is one that ran before
    (`ThreadData::noteRunningCode()`, `noteInterruptPending()` in a continuation).
- Cleanup blocks themselves are no calls: each one runs, also when the rest is used up, and what it does with builtin
  code (releasing a lock, rolling back a transaction, closing a file) is done.
- The parts of a compiled body that were outlined to functions of their own, which can be parts of a catch block, are
  no calls either.
- Expressions that builtin code evaluates again and again for the sandboxed code count as calls as well:
  `Expression::eval()` and the default value of a member that reflection returns.
- Only the first report of a limit or an interrupt has a call stack (`QoreLimitReportHelper`). An interrupt that
  sandboxed code requests of a sandbox of its own, after another one was reported to the thread, has none. The other
  exceptions that a thread raises while a limit is exceeded, or once an interrupt has been reported to it, have none,
  whoever raises them (a call, a loop, a `throw` statement, builtin code; `qore_exceptions_without_call_stack()`):
  there can be one for each call on the stack, and their call stacks would take memory with the square of the depth.
- Trusted code that the sandbox calls belongs to the call: the first report can be raised in it as well. In a cleanup
  critical section (`defer_thread_cancel()`) its calls do not count.
- The memory limit applies to these calls as to all code: an allocation of builtin code that would exceed it is
  refused, and calls end once the use is far over the limit (above).
- If there is no memory to look up the sandboxes that govern a call while something is pending, the call is refused
  with `SANDBOX-ERROR`.

### Failing closed

A frame that cannot be recorded (no memory for the budget or the frame, or the watchdog thread cannot be started)
must not let the call run without its limits. The stack records the helper that failed (`lost_owner`), the limits
of the call (`lost_kinds`: `QSB_LIMIT_WALL_TIME`, `QSB_LIMIT_STACK`) and their values, and sets the limit bit; with
a stack limit it also closes the thread's stack guard at the current position (restored when the helper leaves),
so that code without cancellation points stops as well. Until the helper leaves, every cancellation point, including
each call of user code (see "Calls after an exceeded limit"), and with a stack limit the next stack check, raises
`SANDBOX-ERROR` naming exactly the limits that cannot be enforced:

```
<operation>: the sandbox wall time limit of 300 ms and the sandbox stack size limit of 262144 bytes cannot be
enforced for this call: the resources to track them could not be allocated
arg: {"wall_time_limit": 300, "max_stack_size": 262144}
```

Nothing further is recorded meanwhile. A continuation captured meanwhile carries one of three static sentinel
budgets (`qore_sandbox_lost_budget(kinds)`, one per combination of limits), so the threads it starts fail the same
way; the values are not known there, so the description omits them and the `arg` keys have no value.

`SANDBOX-TIMEOUT` and the sandbox `STACK-LIMIT-EXCEEDED` carry the same kind of `arg` (`{"wall_time_limit": ms}`,
`{"max_stack_size": bytes}`), so code can tell which limit ended a call without parsing the description.

The debug-only builtin `dbg_sandbox_fail_next_budgets(count)` makes the next budget recordings fail, which tests
every fail-closed path deterministically (`testFailClosed()` in `sandbox-limits.qtest`).

### Limitations (documented)

- Native code that never reaches a cancellation point (a long regex, a blocking third-party call that is not a
  cancellable wait, a password hash or KDF derivation) is stopped when it returns, as with `requestInterrupt()`.  The
  password hashing functions and `scrypt()`, `argon2id()` and `pbkdf2()` check before they start a derivation, and
  their parameter caps bound one (see `design/password-hashing.md`).
- Memory that a library allocates itself for the duration of a call is charged with a `QoreSandboxMemoryReservation`
  (QoreSandboxMemory.h), which checks it against the limit like an allocation and releases it at its end: the memory
  that scrypt and Argon2 allocate inside OpenSSL is charged so (issue #8191).
- Cancel callbacks (`registerCancelCallback()`, used by database drivers to cancel a running query) are registered
  per manager, and a timeout targets threads, so a timeout does not invoke them; a thread blocked in such a query
  sees the timeout when the query returns.  A query of a cleanup runs to its end for the same reason.
  Thread-targeted cancel callbacks would serve `cancel_thread()` as well and are a follow-up.
- The wake-up latency is the scheduling latency of the watchdog plus the distance to the next cancellation point.
- Cleanup code that needs more calls of user code than the rest has is not completed: that of sandboxed code, `catch`
  blocks, and exit blocks and destructors of trusted code once their time or memory is used up.

### Tests (`examples/test/qore/security/sandbox-limits.qtest`)

- API: setters, getters, negative values, configuration key, presets, `copy()`.
- A busy loop (`while`, `for`, `foreach`, `do`) raises `SANDBOX-TIMEOUT` in the `ast`, `ir`, `jit` and `tiered`
  modes (`sandbox-limits-exec-modes.qtest`, through `ExecModeHarness`; with `jit`, the trace shows that each loop
  ran as native code), and in an AOT-compiled module called from the sandbox. A Program created at runtime does not
  take the execution mode of the command line, so the script sets it with `Program::setExecMode()`.
- Blocked waits end at the deadline: `sleep()`, `Queue::get()`, `Mutex`, `Condition`, `Counter`.
- Per call: two calls in sequence each get the full limit; a call that finishes in time leaves nothing behind; the
  host continues normally after catching the exception.
- Concurrency: a timed-out call does not affect another thread's call into the same sandbox.
- Escape attempts: catching the exception and continuing, `clear_thread_cancel()`, bouncing through another Program,
  a `background` thread, a `ThreadPool` task, all stopped at the original deadline.
- Nested sandboxes: the outer deadline stops code in the inner sandbox; the inner limit applies on its own.
- Provenance: a closure and an object method created in the sandbox and called later by the host get a new budget.
- Negative: a manager without a limit, a Program without a manager, and a manager whose limit was set to 0 never
  raise `SANDBOX-TIMEOUT`.

## Phase 2: stack limit

### API

| C++ (`QoreSandboxManager`) | Qore (`SandboxManager`) | Notes |
|---|---|---|
| `setMaxStackSize(int64 bytes)` | `setMaxStackSize(int max_stack_bytes)` | 0 = unlimited; negative: `SANDBOX-CONFIG-ERROR` in Qore, 0 in C++ |
| `getMaxStackSize()` | `getMaxStackSize()` | tightest constituent limit for a composite manager |
| — | `SandboxConfigInfo::max_stack_size` | |
| `createLockdown()` / `createWebSafe()` | same | 1 MB / 2 MB (the removed presets had recursion depths of 100 / 200) |

### Design

- The stack limit uses the **same call records** as the wall-time limit: a budget is started when the entered
  manager has a wall-time **or** a stack limit (`QoreSandboxCallBudget::stack_bytes`); only budgets with a wall-time
  limit are scheduled with the watchdog and track their threads. The re-entry rule is therefore the same: a thread
  that re-enters a sandbox it is already running a call of does not start a new measurement, so sandboxed code
  cannot gain stack by calling back into itself through trusted code.
- Each frame of `QoreSandboxBudgetStack` whose budget has a stack limit **tightens the thread's own guard**
  (`ThreadData::stack_limit`) to `entry position - stack_bytes` (stack growing down) if that is tighter, and
  restores the saved guard when the frame is popped (`qore_sandbox_tighten_stack()` / `qore_sandbox_restore_stack()`
  in `lib/thread.cpp`). The change is strictly scoped, so that such calls nest.
- `check_stack()` (interpreter, IR, JIT and AOT through `qore_rt_check_stack()`), `q_check_stack()` and
  `q_thread_stack_reserve_exceeded()` all read `ThreadData::stack_limit`, so every tier is covered with no new hook
  and no cost on the call path. Nothing caches the guard.
- A continuation (a thread the call starts, a pool task) attaches the call's budgets and applies the stack limit
  from its own position at that point: the limit bounds the stack the work uses, on whatever thread it runs.
- With nested sandboxes, every enclosing frame's guard stays in force, because a frame only ever tightens it.
- A thread with no stack guard of its own (`QTF_NO_STACK_GUARD`, guard 0) gets the sandbox guard.
- Exception: `STACK-LIMIT-EXCEEDED`, `this thread's stack has exceeded the sandbox stack size limit of <N> bytes`
  when the active guard is the one a frame set (`QoreSandboxBudgetStack::findStackLimit()`), otherwise the existing
  message.

### Tests

- API, configuration key, `copy()`, presets, negative value.
- Unbounded recursion raises `STACK-LIMIT-EXCEEDED` naming the sandbox limit; a moderate depth is allowed; without
  the limit the same code reaches a much greater depth, and the host has its whole stack again after the call.
- Re-entry: the sandbox recurses to two thirds of the depth it can reach and then re-enters itself through trusted
  code; the re-entered code reaches less than three quarters of the full depth (measured in the same mode, so this
  does not depend on frame sizes). Observed in a debug build with a 256 KB limit: full depth 93 (ast) / 44 (ir, jit),
  after the re-entry 29 / 23.
- A `background` thread started by the call, and an inner sandbox without a stack limit of its own.
- All execution modes and AOT-compiled module code (`sandbox-limits-exec-modes.qtest`).

## Phase 3: CPU-time limit

### API

| C++ (`QoreSandboxManager`) | Qore (`SandboxManager`) | Notes |
|---|---|---|
| `setCPUTimeLimit(int64 ms)` | `setCPUTimeLimit(int max_cpu_time_ms)` | 0 = unlimited; negative: `SANDBOX-CONFIG-ERROR` in Qore, 0 in C++ |
| `getCPUTimeLimit()` | `getCPUTimeLimit()` | tightest constituent limit for a composite manager |
| — | `SandboxConfigInfo::cpu_time_limit` | |
| `createLockdown()` / `createWebSafe()` | same | 1 s / 10 s (the values the removed presets documented) |

### Design

- **What counts:** the CPU time of every thread attached to the call's budget, from the moment it attaches (the
  thread that entered, threads the call starts, pool tasks and async I/O operations running for it). The same call
  records serve all three per-call limits; a budget is timed (managed by the watchdog) if it has a wall-time or a
  CPU-time limit.
- **Attachments:** a budget holds one `Attachment` per thread (`tid`, a reference `count`, the thread's
  `QoreThreadCpuClock` and its CPU time at attach as `baseline_ns`). A thread attached twice (a continuation of a call
  it is already running, such as an operation run at once on the thread that submitted it) is counted once. When a
  thread's last attachment ends, it adds `now - baseline` to the budget's `cpu_used_ns`, so the CPU time of threads
  that have left the call keeps counting.
- **Thread CPU clocks:** `pthread_getcpuclockid()` + `clock_gettime()` (Linux, BSDs; configure check
  `HAVE_PTHREAD_GETCPUCLOCKID`), or the Mach thread port + `thread_info(THREAD_BASIC_INFO)` on macOS. Another thread
  can read them, which the watchdog does under its lock; an attached thread is alive, because it detaches under the
  same lock before it ends. Where neither is available, `init()` fails and the call fails closed (`SANDBOX-ERROR`
  naming the CPU limit, `QSB_LIMIT_CPU_TIME`).
- **Scheduling (no polling):** each timed budget has one event in the watchdog's map: the wall deadline or the next
  CPU check, whichever comes first. A CPU check is due at the earliest point the CPU time could be used up:
  `now + (limit - used) / attached threads`, at least `QSB_MIN_CPU_CHECK_US` (1 ms) away. At a check the watchdog
  measures `cpu_used_ns + sum(clock - baseline)`; if the limit is reached it expires the budget (`expired_kind =
  QSB_LIMIT_CPU_TIME`, then the same limit bits and wakeups as the wall-time limit), otherwise it schedules the next
  check. The first thread's event is computed when it starts the call; a thread joining a call with a CPU limit
  schedules a check at once (the CPU time may now run out sooner); a call with no attached thread uses no CPU time
  and has no CPU check until a thread attaches.
- **Overshoot:** at most the 1 ms floor per attached thread, plus the scheduling latency of the watchdog, plus the
  distance to the next cancellation point. The CPU clock is never read at cancellation points.
- **Exception:** `SANDBOX-TIMEOUT`, `<operation>: the sandbox CPU time limit of <N> ms was exceeded`,
  `arg: {"cpu_time_limit": N}`; the wall-time one has `arg: {"wall_time_limit": N}`.

### CPU-time limit for each period, and the CPU time of running calls (qore#10150)

`setCPUPeriodLimit(limit, period)` limits the CPU time of a call in each period, for calls that run for a long time.
The budget, its attachments and its event are those of the CPU-time limit; `QoreSandboxCallLimits` holds the limits
that a call started with.

- **One value.** The manager keeps the limit and the period in one atomic (`QoreSandboxMemoryAccount::cpu_period`, 32
  bits each), so that a call cannot start with the limit of one setting and the period of another.
- **Periods** follow each other from the start of the call. `lookAtCpu()` reads the monotonic time before and after the
  thread clocks: a period starts before and ends after what is counted in it. If the period has ended, the look begins
  the next one, with the CPU time of the call as its start value.
- **Late looks.** A look can come long after the end of a period (a busy host, a suspended process).
  `isPeriodUsedUp()` then ends the call only if more than the limit was certainly used in one period: the threads
  cannot have used the surplus since the period ended, or the average over the periods is above the limit. A call is
  never ended for work that could have been within its limit.
- **Looks:** at the earliest point at which either limit could be used up, as for the CPU-time limit. A call that only
  has the limit for each period and that used less than 1% of the time since the last look is looked at after 100 ms
  at the earliest (`QSB_IDLE_CPU_CHECK_US`), as such calls live long and mostly wait. No look is planned after the end
  of the present period (`nextCpuLook()`): otherwise a call that waits, works just before the end and waits again could
  use nearly twice its limit in every period, as the time could belong to two periods at the late look. The setter
  takes at least 10 ms in at least 100 ms, which bounds the looks at a busy call.
- **`fork()`**: the clock of a thread is found by the thread's system ID, so a child cannot read any clock of the
  parent, not even that of the forking thread, which has another ID there (before qore#10150, no CPU-time limit ended
  a call in a child). `QoreTimedEvent::beforeFork()` records the CPU time of each call under the watchdog lock, which
  the fork handler holds anyway; `afterFork()` gives the forking thread its own clock and drops the threads of the
  parent, so the call goes on with the time that it had used, and a child gains no time.
- **Running calls:** `getCallCPUTimes()` reads the budgets with a CPU-time limit of either kind, which are linked in
  the sandbox's memory account under the watchdog lock. Threads attach and detach under this lock, so no clock of a
  thread that has ended is read. The memory for the result is allocated before the lock is taken.
- **Order of two limits:** neither of 10 ms in 100 ms and 50 ms in 1 s is tighter than the other. A limit is looser
  than a cap if it allows more time or has a shorter period; several caps combine to the lowest time with the longest
  period. A composition has a budget for each member; its getter gives the member with the smallest share of the time.
- **Tests:** `sandbox-cpu-period-limit.qtest`; `dbg_sandbox_age_cpu_period()` moves the present period back, so that no
  test waits for one, `dbg_sandbox_end_cpu_period_in()` lets it end soon, `dbg_sandbox_cpu_looks()` counts the looks,
  `dbg_sandbox_cpu_next_look()` gives the time of the next one, and `dbg_sandbox_cpu_period_used_up()` gives the
  answer of `isPeriodUsedUp()` for given values, as a test cannot make the watchdog late by an exact time.

### Tests

- API, configuration key, `copy()`, presets, negative value.
- A busy loop (`while`, `foreach`) is stopped with the CPU message and `arg`; it cannot be stopped before the limit
  in wall-clock time either.
- A call that sleeps for three times its CPU limit completes (waiting is not counted).
- The calling thread blocks on a queue while 4 threads it started spin: only their CPU time can end the call, so the
  test would hang if it did not count.
- With the debug-only `dbg_sandbox_cpu_used()` (the call's CPU time as the watchdog measures it): two tasks run one
  after the other on a one-thread pool; the second, which starts after the first has left the call, sees at least
  the total the first saw (observed: 1656.6 ms then 1656.8 ms; without the detach accounting it would be ~0.2 ms).
- Fail-closed: a CPU-only failure and a failure with all three limits name exactly those limits.

## Phase 4: memory

### API

| C++ (`QoreSandboxManager`) | Qore (`SandboxManager`) | Notes |
|---|---|---|
| `setMemoryLimit(int64 bytes)` | `setMemoryLimit(int max_memory_bytes)` | 0 = unlimited; negative: `SANDBOX-CONFIG-ERROR` in Qore, 0 in C++ |
| `getMemoryLimit()` | `getMemoryLimit()` | tightest constituent limit for a composite manager |
| `getMemoryUsage()` | `getMemoryUsage()` | the bytes charged to the sandbox, including what threads have borrowed |
| `getMemoryRefusals()` | `getMemoryRefusals()` | how many `SANDBOX-MEMORY-LIMIT` exceptions were raised for the sandbox; counted where they are raised |
| `getAccessRefusals(kind)` | `getAccessRefusals()`, static `getThreadAccessRefusals()` | how many accesses were refused (no limit, but kept beside the memory numbers); counted by `qore_raise_access_refusal()`, never by the text of an error code (#10461) |
| — | static `getThreadMemoryLimit()` | the smallest limit that the current thread's memory is charged to, enclosing sandboxes included; 0 = none |
| — | `SandboxConfigInfo::memory_limit` | |
| `createLockdown()` / `createWebSafe()` | same | 10 MB / 100 MB (the values the removed presets documented) |
| `q_sb_malloc(size, xsink)`, `q_sb_realloc(ptr, size, xsink)`, `q_sb_free(ptr)` | — | exported functions for modules; 16-byte header |

Unlike the time and stack limits, the memory limit is **per sandbox**, not per call: it bounds the sandbox's live
data across calls and threads.

### Objects (`include/qore/intern/QoreSandboxMemory.h`, `lib/QoreSandboxMemory.cpp`)

```
QoreSandboxMemoryAccount   one per QoreSandboxManager (created with it); atomic used and limit; referenced by the
                           manager and by every charge, so it outlives the manager while data is charged to it
QoreSandboxCharge          one per call into a sandbox with a memory limit: the accounts it charges (its own and
                           those of the enclosing call's charge, innermost first, referenced); one atomic word with
                           the one hold of the call's budget (2^44) and charged bytes; whoever takes it to zero
                           deletes it, so data keeps its charge alive after the call ended.  Nothing else holds it
                           without bytes: the number of whatever a sandbox can make is not counted here
QoreSandboxMemTls          thread_local {charge, balance}: the thread's current charge and the bytes it has borrowed
QoreSandboxChargeRecord    {charge, charged} in the private data of each piece of storage
```

- The call budget of phases 1-3 gets the charge (`QoreSandboxCallBudget::charge`); a budget is created if the
  manager has any limit, now including a memory limit. A frame whose budget has a charge makes it the thread's current
  charge and restores the previous one when it is popped (returning the borrowed balance), so continuations (threads,
  pool tasks, async I/O) charge the call that started them, and a re-entry keeps the charge.
- An inner sandbox without a memory limit of its own creates no charge: the thread keeps charging the outer call.

### Charging

- **Storage records what it charged** (`QoreSandboxChargeRecord`): `sync(size)` is called wherever the size of the
  storage changes, `release()` when it is freed or its buffer leaves it (`giveBuffer()`), `swap()` when buffers are
  swapped. Releases always use the recorded size, so a growth site that is not synced only makes accounting less
  precise; it can never unbalance an account or leave a dangling charge. Empty storage never records a charge.
- **Adoption:** storage without a charge that is synced with a non-zero size while the thread has a current charge is
  charged in full to that charge (the sandbox pays for a value it grew, even if the host created it). Storage with a
  charge charges every change to its own charge, whichever thread makes it (the host growing a string the sandbox
  returned charges the sandbox).
- **Where:** `qore_string_private` (`sb`, synced with `allocated` at every allocation site), `qore_list_private`
  (synced with `allocated * sizeof(QoreValue)`), `qore_hash_private` (an estimate per member: the member, its key
  and its list and map nodes, kept in `sb_bytes` always and synced on add, remove and clear; objects are hashes),
  `BinaryNode` (no private data and a public layout: a sparse table `node -> {charge, size}` under a leaf mutex,
  consulted only while the thread has a charge or charged binaries exist, `qore_sb_binary_count`),
  `qore_number_private_intern` (the node and the significand, synced when the precision is set), `TreeMapData` (an
  estimate per entry, as for hashes), `QoreChannel` (the places of its buffer).
- **Queues charge each entry** (`QoreQueueNode::sb`), not the queue: threads of different sandboxes and of the host use
  one queue, and with adoption the first sandbox that adds a value would pay for the entries of all others. The thread's
  charge pays, or without one the charge of the call that created the queue (`qore_queue_private::sb_owner`),
  so that a library thread or the host cannot fill a queue of the sandbox at nobody's cost. The size is
  fixed, and the bytes charged keep the charge alive.
- **Fast path:** `qore_sb_charge()` / `qore_sb_release()` against the thread's own charge only adjust the
  thread-local balance. A refill borrows `missing + chunk` (256 KB, shrinking to an eighth of the smallest remaining
  limit near a limit) with one `fetch_add` on the charge and each account; a release beyond 512 KB of balance returns
  all but 256 KB. Charging another charge (data of another call, or a thread outside any call) goes to the atomics
  directly. Code outside a sandbox call with a memory limit pays a thread-local load and a null check, and only where
  storage is (re)allocated, not on every append. The TLS uses the default model: libqore is `dlopen()`ed, and musl
  rejects initial-exec TLS there.
- **Nested:** a charge lists the accounts of every enclosing call with a memory limit, and charges/releases all of
  them; the inner and outer usage both rise and both fall when the data is freed, on any thread.

### Enforcement

- A refill that takes an account over its limit sets the thread's `QCR_SANDBOX_LIMIT` bit (the same bit as the time
  limits). At the next cancellation point, `qore_check_cancel()` (after the expired-budget check) returns the
  thread's balance and checks the accounts of its charge: if one is over its limit it raises
  `SANDBOX-MEMORY-LIMIT` (`<operation>: the sandbox memory limit of N bytes was exceeded (U bytes in use)`,
  `arg: {"memory_limit": N}`), otherwise it clears the bit. The bit is therefore cleared once usage is below the limit
  again: code that catches the exception and frees memory can go on (`clearSandboxLimit()` also checks memory).
- An allocation flags only the thread that makes it, as it can happen while the thread list's lock is held. The other
  threads of the call, which may allocate nothing, are told by that thread when it finds the limit, reports it or leaves
  the call (`qore_sb_pass_on_over_limit()`), and by `setMemoryLimit()` when it sets a limit below the memory in use.
  Each thread publishes the accounts that it is charged to as a bit mask without a lock
  (`ThreadEntry::sandbox_accounts`); accounts can share a bit, so a thread can be told without need: it then clears its
  bit at its next cancellation point. Waits are not woken. A host thread's wait on an object that belongs to the sandbox
  (such as a `Counter` that the sandboxed `Program` made) is a call in the sandbox: it can raise the limit, as it can
  be interrupted; a host that waits for sandboxed threads uses an object of its own. Memory that a thread outside any
  call of this sandbox adds to its data tells nobody until a thread of the sandbox next takes bytes from the account (a
  thread borrows up to 256 KiB at a time). A call that starts while the limit is exceeded, and code of the caller that
  a trusted build enters, is not told either: it finds the limit when it takes bytes from the account.
- A thread that goes on with a call checks the call's accounts again (`flagOverLimit()`), as the bit does not
  belong to an account: in a trusted build and in code that is not charged to the call, a cancellation point finds no
  limit exceeded and clears the bit. This is done when a trusted build or a module's init closure ends
  (`resumeCharge()`), when a nested call ends (`leaveIntern()`), and when a thread or an applied call context continues a
  call (`attach()`). It is not done when a new call starts or a destructor runs: they can do what needs no memory in a
  sandbox that is over its limit, such as releasing a lock, and are stopped once they need more.
- Where the size of a large allocation is known in advance with an `ExceptionSink`, `qore_sb_check_alloc()` raises
  `SANDBOX-MEMORY-LIMIT` before allocating: `strmul()`, `range()`, `q_sb_malloc()`, `q_sb_realloc()`, and every
  operation of the library whose result has a size that comes from a number or a product and not from data that
  exists:
  - formatting: a width or a precision (`sprintf()` and the others), the indentation of `%N` / `%Y` with containers,
    `format_number()` and number formats, a `number` with a large exponent as a string; the count is made with
    arithmetic that saturates, so a size that cannot be represented is refused too
  - `replace()` and `join()`, whose results are the product of a count and a length: the size is counted first.
    Compiled code checks `join()` of a `list<int>` with a format with what it reserves, 32 bytes for each element; the
    interpreter checks the size of the result. So close to the limit only compiled code can refuse it.
  - lists: assignment to an index, `+=` and `push` when the storage grows, `a..b` as a value, a range of a list or of
    a string with `%broken-list-range`
  - `get_random_bytes()`, `pbkdf2()`, `<binary>::toHexArray()`
  - sizes of buffers for reading: `File::readShortBinary()`, `File::startPollRead()`, `Socket::recv()`,
    `InputStream::read()` and the other reads of streams (`q_sb_check_large_alloc()`, inline in the public header),
    `PipeInputStream::read()`, `StreamPipe` and `BufferedStreamReader`, and the chunk sizes for sending streams with
    `Socket`, `HTTPClient` and HTTP/3

  The operations in this list check only a large size: widths and precisions above 4096, a list that grows by more
  than 1024 entries, an indentation above 1024 bytes (`qore_sb_check_indent()`: in a deep value with one element in
  each level nothing else is checked), and all others above 64 KiB (`qore_sb_check_large_alloc()`). A call that is
  over its limit has nothing left, so a check would refuse a few bytes as well, and trusted code could not finish its
  cleanup or report its error (`join()` in `defer_thread_cancel()`, the indentation of a value in the report of an
  unhandled exception). A small result is charged when it is allocated, and the next cancellation point finds the
  limit.
- The storage of a `buffer<T>` is charged. The record of the charge (`QoreSandboxChargeRecord`) is in a header of one
  alignment unit in front of the elements, not in the class, whose layout binary modules have compiled in. So the
  charge follows the storage: a copy that shares it charges nothing, copy-on-write charges the new storage, and it is
  released where the storage is freed, on any thread and after the Program is gone. Storage that replaces other storage
  of the same buffer takes over its charge, so a buffer stays charged to the call that made it, whoever changes it. The
  header counts too. `checkSize()` in
  `QoreBufferNodePrivate.h` is the one check before storage is made; it covers `sized()`, `filled()`, lists, parts,
  operators, copy-on-write, and what `ColumnarResult` makes. Storage that a module lends to a buffer is the module's.
- `InputStream::read()` and the other reads with a limit check it first, in the inline functions of the public header.
- For memory that a library allocates itself, a module has `q_sb_check_alloc()`, which only checks.
- The check acts on the charge of the current thread. The asynchronous I/O thread has none, so a size is checked in
  the method that the caller calls, not where the I/O thread allocates. What poll operations allocate on the I/O
  thread is charged when it is handed over:
  - `qore_sb_adopted()` charges a string or a binary, or those in a hash or list one level down, to the call that takes
    it. It is used where a result leaves the I/O thread's hands: at the end of `socket_exec_recv_poll()`, where
    WebSocket frames are taken, in the `getOutput()` methods of poll operations, where `PollPipeline` makes its result,
    where `FtpClient` and `Socket::recvAvailableBinary()` take the data, and where the methods of `QoreSocket` and
    `QoreSocketObject` return, so binary modules have nothing to do for data that they receive with these. The data in a
    `BinaryOutputStream` or `StringOutputStream`, also behind a transforming stream, is charged when the method that
    received it gives the stream back, with an error or without (`qore_sb_adopt_stream()`), and at the latest when
    `getData()` takes it. The nodes of a hash that the I/O thread made are not charged, and neither are strings more
    than one level down, such as header fields, whose size the limits for headers bound.
  - What the library puts in a `Queue`, a `Channel` or a `Promise` on an I/O thread is charged to the call that created
    the container (`qore_sb_adopt_put()`; also the places of a channel's buffer are charged to it if the thread has
    no charge). The container keeps that charge by its own memory, which is charged to it from its creation to its end
    (`QoreSandboxContainerCharge`): the code in the sandbox chooses the number of containers, so they take no reference
    that would have to be counted in a limited number of bits. Examples are server-sent events
    (`SseAction`), event-stream messages (`EventStreamAction`), WebSocket messages, the data of an FTP transfer
    on its way to a stream that only the calling thread can write (`FtpRelayOutputStream`), the data of HTTP/2 and
    HTTP/3 streams that have a queue (`registerStreamQueue()`, `registerStreamWithQueue()`), QUIC CONNECT streams and
    datagrams that have one, the events of an `HTTPClient`, and the results of completion actions. The rules:
    - A container that the host created, or that was created without a memory limit, is not charged, also if sandboxed
      code starts the operation: it carries the host's data. Putting a value in it costs one test.
    - Only the library's own way in charges: `pushAndTakeRef()`, `tryPush()` and `push()` without the queue's object,
      `trySend()` without a check and `trySendAndClose()`, and the `set()` and `setError()` of the C++ Promise. The
      methods that Qore code calls do not, so a value of the host is never charged to the sandbox. Other threads than
      I/O threads charge only where they hand over data that arrived earlier (`QoreSandboxReceivedData`): in the parsers
      of response streams and WebSocket messages, which can be installed when data has arrived, and where a QUIC stream
      or an FTP transfer gets its queue.
    - Charged are strings, binary values, and the storage of hashes and lists that only the value holds (so nothing
      below a hash or list that other code holds too), up to four levels down (`SB_PUT_DEPTH`): an error, the response
      in its argument, the fields of the response, and the list of the values of a field that was sent more than once.
      The frames of an event stream need two levels. If host code raised an error on an I/O thread, strings of the host
      in its argument count for the sandbox too, until they are freed.
    - Not charged: objects and what they hold; deeper levels; the storage of a hash or list that other code holds too
      (its strings are charged), as that code can change it at the same time; the `arg` of an event, which is the value
      that the program gave for its events; the text of an error in a promise, which is no Qore value; and the result
      hash of `AsyncIoController::submit()`, which has the objects, an error, and the submitter's own value: the data is
      taken from the operation with `getOutput()`, which charges it to the caller.
    - It is done before the container is locked. It runs no code and takes only the leaf locks of the accounting. The
      bytes charged keep the charge alive, so a value, and a container, can outlive the sandbox.
    - An I/O thread cannot be stopped for the limit, and it does not wake the threads of the call. A call that waits
      finds the limit when its wait ends (`qore_sb_recheck()`): a wait for the container ends with each value; `sleep()`
      or a wait for something else ends when it would end anyway. Until then, the usage can pass the limit by what the
      operation still delivers. That is bounded for response streams over HTTP/2 and HTTP/3 (the flow-control window, as
      credit is given when the consumer takes the data), for a bounded queue on a server's stream or a CONNECT stream
      (its maximum and one window), for datagrams (`DatagramLimits`), for WebSocket messages on an HTTP/2 or HTTP/3
      stream, and for a promise (one value, whose size the limits of the client bound). It is not bounded for a response
      stream over HTTP/1, for `WebSocketClientPollOperationBase`, for an FTP transfer while the program's own
      stream is being written (`FtpRelayOutputStream`: the calling thread empties the queue), and for a server's
      stream or a CONNECT stream with a queue without a maximum: these have no flow control of their own that waits for
      the consumer.
  - While a receiving call runs, its data is not charged; it counts at the end of the call. A call that receives without
    a size, such as `Socket::recvToOutputStream()` up to the end of the connection, is bound by the limits of the
    process until then, and by the maximum size options of the socket or the client. A chunked body that is written to a
    stream counts with each chunk.
  - An item that `PollPipeline::getQueueItem()` or `getQueueItemBlocking()` takes from a queue of the pipeline is
    charged to the call that takes it, as a step puts received data there (`addPushQueue()`). This is also so for a
    value from `pushQueueItem()` that has no charge.
  - Values in the `extra` hash of a pipeline's result are two levels down and not charged; they are short fields of a
    message, or values that the caller gave.
  - Data that has a charge keeps it, so data that a call passes to its host and gets back counts once. Data that the
    host took itself has no charge and gets none when it is passed to a call.
  - A string is shared between threads while it is charged, so `sb_adopt_lock` serializes the callers.
  - Storage that is charged to a call already can grow on the I/O thread (the text of a chunked body). Only the call's
    own thread can be stopped, so it looks for a limit that was exceeded after each cancellable condition wait
    (`qore_sb_recheck()`).
  - `Socket::recv()` and `Socket::recvBinary()` with a size check the size before they wait.
  - While a body or a message of unknown size arrives, only the options for its maximum size limit it.
- A conversion that has no `ExceptionSink` cannot refuse: a `number` whose digits do not fit is given in scientific
  notation there, which is the same value.
- Decompression asks before each growth, as a small input can have a very large result:
  - The one-shot functions share `DecompressionOutput` (`lib/ql_compression.qpp`), so they, the bodies that the HTTP
    client and server decode as a whole and compressed WebSocket messages have the same check. The buffer is charged
    while it grows, so threads of one sandbox see each other's buffers. A growth needs the new buffer beside the old
    one; if both do not fit, the buffer is freed, the rest of the data is only counted, and a second pass gets a
    buffer of exactly the right size. The count ends with the exception as soon as the data does not fit. A size that
    a Zstd frame declares is treated like any other growth.
  - LZ4 needs its whole buffer in advance. If the estimate (or the maximum that the caller gives) does not fit, the
    size is read from the lengths in the block, without decompressing it.
  - What the decoders allocate for themselves is charged and checked too (`QoreDecoderMemory`), also in the
    transforms of streams, because the data declares it (a Zstd window can be 128 MB). Zstd has no allocation
    functions in its stable API: `QoreZstdDecoderMemory` limits the window to what fits and charges what the decoder
    reports. The limit is a power of 2, so a window can be refused that would just fit. It is set when the header of
    a frame is complete, as the decoder allocates the window then; the transform collects the header for that.
    Formats from before Zstd 0.8, which the library may read too, ignore this limit and are not reported, so such
    frames are refused with `ZSTD-ERROR` while a memory limit applies. The decoder of LZ4 frames, which only streams
    use, has buffers of a size that follows from the header of the frame (up to 8 MB); the transform reads it, and
    checks and charges the size before the decoder gets the header.
    A stream transform that has raised an exception refuses every later call, also without a limit: a decoder that
    goes on after an error can take later input for the start of a frame, which has not been checked.
  - The transforms of streams have output buffers of a fixed size, which are not charged.
  - The `avro` module decompresses blocks itself, into an `AvroBuffer` on `q_sb_realloc()`. Its zlib
    decoder allocates a small fixed amount (about 40 KB) for the time of the call, which is not charged.
- The allocator never fails because of a limit. Overshoot: one operation plus the balances threads have borrowed;
  for the operations above, which check first, only what other threads allocate between the check and the charge.
- Fail-closed (phase 1-3 mechanism): a charge that cannot be allocated fails the call with `SANDBOX-ERROR` naming
  the memory limit (`QSB_LIMIT_MEMORY`).

### Benchmark (Release builds, 2026-11-05)

Hot loops in a `Program` (minimum of 5 runs, 4 rounds each; a `Program` created at runtime runs in the default
tiered mode): `develop` (3c7407bc10) against this branch without a sandbox, and this branch in a sandbox with a 4 GB
memory limit (accounting active).

| Loop | develop | branch, no sandbox | branch, memory-limited sandbox |
|---|---|---|---|
| `s += "x"` (100k) | 10-11 ms | 10-11 ms | 11-12 ms |
| `string s = "abcdefgh" + i` (1M) | 340-366 ms | 333-354 ms | 353-378 ms |
| `l += i` (2M) | 298-338 ms | 290-306 ms | 303-318 ms |
| `h{"k" + i} = i` (500k) | 371-395 ms | 373-389 ms | 381-393 ms |
| `b += binary("abcd")` (2M) | 312-339 ms | 293-312 ms | 323-340 ms |

Without a sandbox the branch is within the noise of `develop`. With accounting active the cost is a few percent,
about 10% for binary appends (the sparse table's mutex at each reallocation, the price of not changing the public
layout of `BinaryNode`).

Found on the way, not related to this work: `s += "x"` on a local string in a function is quadratic on `develop`
(about 5 us per append at 400k appends, 2.6x the time for 2x the appends at 10k-20k), in all execution modes.

### Tests

- `sandbox-limits.qtest`: API and presets; string, list, hash, binary and object growth stopped (usage back to 0 after
  each call); `strmul()` / `range()` refused in advance; data returned to the host stays charged and is released when
  the host frees it, growth by the host is charged, host data passed in is not; recovery after catching the
  exception and freeing; a thread started by the call; an inner sandbox without a limit, with a higher one and with a
  lower one (charged to both, released from both); an account that outlives its manager and Program.
- `module-cpp-api/sandbox-memory/sandbox-memory.qtest`: `q_sb_malloc()` / `q_sb_realloc()` / `q_sb_free()` through
  the `cppapiuser` test module: charged in a call, resized and freed by the host, refused beyond the limit (and the
  buffer unchanged), not charged outside a sandbox call.
- `decompression-memory-limit.qtest`: every format to binary and to string, above and just within the limit, with the
  peak of the process measured in a child process; damaged data, claimed sizes, threads, streams, HTTP bodies and
  WebSocket messages. `modules/avro/AvroMemoryLimit.qtest`: container files.
- `buffer-memory-limit.qtest`: buffers are refused above the limit, and their charge is released with the storage: after
  copy-on-write, on exceptions, in another Program and in another thread. `sandbox-memory.qtest` has the functions for
  modules.
- `size-memory-limit.qtest`: every operation above, refused above the limit with the peak of the process measured in a
  child process, with the same result as without a limit just within it, and usable again after the exception.

## Cleanup after a limit

Trusted code that a sandboxed call runs can hold a lock or a transaction when a limit runs out.  Before, the first
check point of its destructor or exit block raised the exception of the limit again, so the cleanup was lost for the
host, not only for the call.  Now the cleanups of trusted code go on for a bounded time and with a bounded amount of
memory.  The guide has the rules (`sandbox_limit_cleanup`); this section has the mechanism.

### Which code is a cleanup

`ThreadData::dtor_cancel_defer_count` counts what runs: the low half the destructors of trusted classes
(`QoreDestructorCancelHelper`), the high half (`CLEANUP_EXIT_BLOCK`) the exit blocks of trusted code.  One counter,
because every entry into a sandboxed Program must hide both: `ProgramThreadCountContextHelper::suspendDeferral()` takes
the whole value away and gives it back at the exit, so sandboxed code that a cleanup calls has nothing of it.

An exit block is marked where it starts (`qore_exit_block_cleanup_begin()`) and only if the thread runs in a call of a
sandbox and the code of the block isn't restricted.  In a process that has never seen a sandbox it costs one load
(`qore_sandbox_seen_flag`); once one was created, every exit block asks whether the thread is in such a call.  The marks
end on every way out of the block:

|!Code|!Start|!End
|AST and IR interpreter, handlers out of line in native code|`QoreExitBlockRunning::start()`|its destructor or `end()`
|handlers inline in native code (JIT and AOT)|`qore_rt_start_inline_exit_block()`, recorded in the block's entry| \
    `drop_native_exit_blocks()`: every removal of entries goes through it, also when an exception leaves the block

The entries in native code keep the number of marks at and below them (`cleanups`), so that a removal of several entries
subtracts once.  No instruction of the IR and no code of the AOT format is needed for it.

`qore_thread_in_cleanup()` answers for the check: a mark is active and the code that runs isn't that of a sandboxed
class or closure that runs in a trusted Program.

### Whose cleanup it is

The code of a sandbox that trusts it (`setUncontrolledApiPolicy(True)`) is trusted code for the marks, but after a time
limit of its own sandbox it already has a second budget (qore#9788).  The two do not add up: `findExpiredInCleanup()` asks
`qore_cleanup_is_governed()` for each expired budget, and a cleanup of code that the budget's sandbox governs ends with
the budget, or with its second one.

`ThreadData::cleanup_marks` has an entry for each cleanup that began in a call of a sandbox: the Program context of the
thread at that time, and the Program of the cleanup's code if it was current already.  The cleanup is that of governed
code if this Program is governed, or one that the thread has entered since.  So a function of the host that a governed
cleanup calls belongs to that cleanup, and a destructor or an exit block of the host that runs in it is a cleanup of its
own.  Nothing is asked before a limit has run out.  The code of a Program is governed by the Program's own sandbox and
by that of the code that created it, not by the sandboxes of its callers: under the limit of a caller's sandbox, its
cleanups have the time.  The memory limit and an interrupt have no second budget, so nothing changes for them.

If the system has no memory left for the entry of a cleanup that runs in another one, the entry around it counts.  A
governed destructor in a cleanup of the host can then use what is left of the host's time, which is given only once.

### Time

`QORE_SANDBOX_CLEANUP_TIME_US` (5 seconds) in `QoreSandboxLimits.h`.  `QoreSandboxBudgetStack::findExpiredInCleanup()`
asks every expired budget of the thread for its time (`QoreSandboxCallBudget::cleanupTimeLeft()`).

- The first question starts the time (`cleanup_deadline_us`), and the watchdog gets an event at its end.  The budget is
  shared by all threads and tasks of the call, and so is its time.  Nothing gives the time a second time.
- The thread keeps its `QCR_SANDBOX_LIMIT` bit while the time runs, so every check asks again, and the code after the
  cleanup ends at its first check.
- At the end of the time, the event sets the bits of the call's threads and wakes their waits, as the limit did.
- The budget that an uncontrolled sandbox gets for its cleanup after a limit (`getOrCreateCleanupBudget()`) stands in
  for the expired one while it is on the frames of the thread (`QoreSandboxBudgetStack::findEnding()`). The limit is
  passed over then, not forgotten: `findExpired()` tells it (`superseded`), so that the rest of calls of the thread does
  not start anew with each cleanup, also when the code of the cleanup exceeds another limit for a moment
  (`QoreSandboxBudgetStack::clearLimit()`). When that budget is used up too, it is a limit of its own, with a rest of
  calls and a time for cleanups of its own. An expired budget gets one such budget, which holds the rest itself, so the
  rest exists once for the threads and all cleanups of the call: each later destructor or exit block runs under the same
  used-up budget and takes from the same calls. The rest is for calls only: a loop or a wait in such a call asks the
  budget and ends at once. The call of a destructor itself takes none of them (`QoreDestructorEntryHelper`), and it
  enters the Program of its class where other calls are refused (`QoreDestructorProgramHelper`), so that no existing
  object of the sandbox goes without its destructor when its time is over (qore#9788); its code can create no new object
  of its classes with a destructor once the second budget is used up, so their number is bounded from then on, and
  until then by the time of that budget. This holds whichever sandbox's limit around the call ended first, so such a
  call can last longer by the second budget of each of them. A sandbox can have several expired budgets around a
  destructor (that of the deletion of a Program, and that of a destructor of the host in it): the destructor has the
  second budget of each of them (`QoreSandboxBudgetStack::attachCleanupOrCheckRefuse()`). The deletion of a Program that
  began without a time limit has no second budget; if the host sets a time limit while it runs and that ends in a
  destructor, the deletion is used up as well and shares the second budget of that destructor
  (`QoreSandboxCallBudget::setUsedUpBy()`). The call of a destructor is counted like all others where this end is not
  certain: in a trusted build, where a destructor in the current Program gets no second budget, and with a second budget
  that has only a CPU time limit for each period, which starts again with each period
  (`QoreSandboxBudgetStack::hasEndingCleanupForAll()`, which asks for each expired budget of the two sandboxes of the
  Program, also those of the members of a combined sandbox); for an object that code of another sandbox created, if the
  Program of its class is the current one already, as only the budget of that other sandbox is attached then; and where
  the limits of the call could not be recorded. If a memory limit is exceeded or an interrupt is requested as well, the
  calls of destructors are counted like all others, and so are those of all other code (the host's, or another sandbox's
  whose own time has not ended), once the time that cleanups have after a limit is used up. The second for the calls of
  sandboxed code is normally over then as well, so they are refused; the code of the host has its calls after the report
  (see above).
- With several expired budgets, the first time that ends counts.  A budget that could not be recorded has no time, and
  if the event cannot be scheduled there is none either.
- The longest way: under an open sandbox, whose call gets a second budget (qore#9788), the host's cleanups have the time
  after each of the two.  They end after twice the limit and twice the 5 seconds at the latest, however many calls and
  sandboxes they make.

### Memory

`QORE_SANDBOX_CLEANUP_BYTES` (1 MB) in `QoreSandboxMemory.h`.  `QoreSandboxCharge::cleanupAllows()` takes what the call
itself has charged at the first check of a cleanup and allows 1 MB more (`cleanup_limit`), also for the checks before a
large allocation (`qore_sb_check_alloc()`).  A check before an allocation that would be the first to exceed the limit
sets no value, as the allocation may not be made; if it is made, the 1 MB is counted from the bytes in use with it, so
the cleanups of a call can exceed the limit by up to about 2 MB for one thread, and by about 1 MB more for each further
thread that asks at the same moment.  The value is forgotten when no account of the charge is over its limit any more.
A call with a memory limit only has no time that ends: its cleanups are bound by their memory.

The limit ends the code of the other threads meanwhile.  Without a cleanup the report passes it on to them; here the
first check of the cleanup does (`qore_sb_cleanup_allows()`), as does the first call of a thread that has found another
limit before (`ThreadData::noteLimitPending()`), once for each account and each time that its limit is
exceeded (`QoreSandboxMemoryAccount::takePassOn()`), as this takes the lock of the thread list.

### Calls

The calls of a cleanup are granted while it has time, or memory, like its loops and waits: `QorePendingLimits` and
`QoreInterruptedSandboxes` leave out what the running cleanup goes on after, for the check of a call
(`check_user_call_limits_pending()`) as for every other check.  Such a call takes nothing from the calls of "Calls after
an exceeded limit" and starts none of their times, and the limit stays pending: `QCR_SANDBOX_LIMIT` is not cleared and
the stack guard stays closed.  When the time or the memory is used up, those calls apply, also for a cleanup further out
that begins only then.  Sandboxed code that a cleanup calls has only those, as the marks are hidden from it.  A `catch`
block of the host is no cleanup in this sense: its calls count from the start.

The exceptions that a cleanup raises in this time have no call stack, like all others after a limit: there can be one
for each object that the calls on the stack release.

### Interrupt

`QoreSandboxInterruptCleanup` (`QoreSandboxProvenance.h`) gives exit blocks the same time after a request at the
sandbox or an enclosing one; the time belongs to the request, not to a call.  Trusted destructors defer an interrupt
entirely, as before.  A cancel callback that a driver registers in an exit block of trusted code
(`registerCancelCallback()`) is held until the time ends, so that a commit or rollback that has begun can finish; the
callbacks of all other operations are called at once.  One case stays open: if a block passes its last check just
before the end of the time and registers its callback just after it, nothing calls the callback any more, and an
operation that makes no check itself runs to its own end.  `clearInterrupt()` and a new request reset the time.  The
class is the only place that knows about it: with a `timeLeft()` that returns false and a `holdCallback()` that does
nothing, interrupts behave as before.

A cancellation of the thread (`cancel_thread()`) ends an exit block as before.

### Tests

- `examples/test/qore/security/cleanup-after-limit/cleanup-after-limit.qtest`: the same rows in every execution mode and
  as a compiled program: each form of a cleanup with each limit and with an interrupt, with a lock that is free, held
  for a time and never given back; the calls in and after a cleanup; what sandboxed code gets; nested sandboxes;
  threads; no mark that is left behind.
- `examples/test/module-cpp-api/sandbox-cancel-callback/sandbox-cleanup-operation.qtest`: an operation of a driver that
  still runs when the time ends.
- `sandbox-memory-limit-resumed-call.qtest`: a call over its limit goes on after a trusted function (with and without a
  check, nested, ended by an exception), after a nested call and in an applied context; a new call and a destructor
  over the limit that need no memory complete.

## Documentation

- `doxygen/lang/222_sandboxing.dox.tmpl`: the limits, the per-call model and its limitations.
- `design/module-sandboxing-audit-guide.md`: `SANDBOX-TIMEOUT` reaches modules through `qore_check_cancel()`.
- `design/cooperative-cancellation.md`: the reason bits of the cancellation word.
- Release notes: the 3.0 sandbox entry mentions the enforced wall-time limit (the API is unreleased, so this is not a
  separate entry).
