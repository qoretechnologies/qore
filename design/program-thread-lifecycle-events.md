# Program Thread Lifecycle Events

Copyright (C) 2026 Qore Technologies, s.r.o.

Issue: [#5633](https://github.com/qoretechnologies/qore/issues/5633)

## Purpose

An embedder (QoreRepl, an IDE, a supervisor) needs to know when threads started in a Program by `background` start
and end, and how they ended: normally, by an exception, by cancellation. Active Program code blocks parsing, loading
and resetting, so the embedder also needs to know when the Program becomes idle.

The existing mechanisms do not provide this:

- `Program::getThreadList()`, `getThreadCount()` and `waitForThread(s)()` give snapshots and blocking waits, not
  events. `getThreadCount()` counts Program *entries* (`qore_program_private::thread_count`), not threads: nested
  entries count twice, and any thread calling into the Program (an evaluation worker, a pool worker, an I/O
  callback) is counted while it is inside.
- `Program::setThreadEntryHandler()` (`design/program-thread-entry-handlers.md`) runs code on every entry and exit,
  not on a thread's start and end, receives no outcome, and its exit handler runs while the thread still holds the
  Program's thread count.
- The outcome of a background thread is only visible when `ExceptionSink::handleExceptions()` prints it to stderr at
  the end of `op_background_thread()`.

This design adds a native, Program-scoped event stream delivered to Qore `Queue` objects, and the QoreRepl and
`module-ncurses` consumers built on it. Existing thread entry handlers are unchanged.

## Decisions

| Question | Decision |
|---|---|
| Delivery | The runtime pushes typed event hashes into subscriber `Queue`s; no subscriber code runs on the emitting thread |
| Queue size | A subscription queue must be unlimited (`Queue::max() == -1`), so a push never blocks; checked at subscription (a Queue's maximum is fixed at construction) |
| Completion boundary | `FINISHED` is published after the thread has left the Program and its thread-local data has been destroyed, and before its TID is released |
| Descendants | Threads started in the subscribed Program, including by its background threads; each event carries the parent thread's identity. Threads started in other Programs (including child Programs created by the code) are not included |
| REPL default verbosity | `summary` |

## Core API

### Methods

```
hash<ProgramThreadSubscription> Program::subscribeThreadEvents(Queue queue,
        *hash<ProgramThreadEventOptions> opts) [dom=THREAD_CONTROL,EMBEDDED_LOGIC; flags=NAMED_ARGS]
bool Program::unsubscribeThreadEvents(int id) [dom=THREAD_CONTROL,EMBEDDED_LOGIC]
```

- `subscribeThreadEvents()` raises `PROGRAM-THREAD-EVENT-ERROR` when the queue has a maximum size, when the `events`
  option is 0 or has bits other than the `PTE_*` constants, when the calling code runs in the target Program (as for
  `setThreadEntryHandler()`: code must not observe or control its own embedding), or when the Program is being
  destroyed. `unsubscribeThreadEvents()` raises it when the calling code runs in the target Program.
- The returned `ProgramThreadSubscription` holds the subscription `id` (unique in the process), the `program_id`,
  the hub sequence number `seq` of the snapshot, `idle` (the Program's activity state at the snapshot), and the list
  of live background threads (`threads`, `list<hash<ProgramThreadInfo>>`, in the order they started, each with
  `cancel_requested` set if a `CANCEL_REQUESTED` was published for it). The registration and the snapshot are taken
  atomically under the hub lock: every event with a sequence number greater than `seq` is delivered to the queue,
  and no event at or below it is.
- `unsubscribeThreadEvents()` returns `False` if the subscription does not exist (already removed, or ended by
  `CLOSED`). Events already pushed stay in the queue; the consumer discards them by `subscription_id`.
- `ProgramThreadEventOptions` has one key, `events`: a bit mask of `PTE_STARTED`, `PTE_CANCEL_REQUESTED`,
  `PTE_FINISHED`, `PTE_ACTIVITY` and `PTE_CLOSED` (`PTE_ALL` for all). The default, `PTE_DEFAULT`, is every event
  but `ACTIVITY`, which a Program that is called often publishes often.
- The queue is held as the Queue's private data, as `Socket::setEventQueue()` holds its queue: the Program never
  keeps the consumer's `Queue` object alive, so no garbage-collection cycle can run through it. If the consumer
  deletes the `Queue` object, the private data stays alive and receives the events until the subscription is
  removed or the Program is destroyed, so a consumer removes its subscription when it stops reading.

Hashdecls (`ProgramThreadSubscription`, `ProgramThreadEventOptions`, `ProgramThreadInfo`, `ProgramThreadEvent`) are
declared in `lib/QC_Program.qpp` and initialized in `StaticSystemNamespace::StaticSystemNamespace()` so they appear
in the documentation; the `PTE_*` constants are declared in the same file.

### Thread identity

Only threads started by the `background` operator are background threads of the Program. The threads of
`call_async()` and of thread pools are not registered in the Program (their `Future` or pool reports their end) and
call its code as callbacks do: they make the Program active, which `ACTIVITY` reports.

TIDs are reused (`QoreThreadList::get()` scans for free entries once the array has been used), so each background
thread also gets a process-unique `thread_id` (64-bit, from a global atomic counter) when it is created. Events and
snapshot entries carry both. `parent_tid` and `parent_thread_id` identify the thread that ran `background`
(`parent_thread_id` is 0 when the parent was not itself a background thread of the same Program, ex: the main
thread, an evaluation worker or a background thread of another Program, which the Program's subscribers never see).

### Event hash

`hash<ProgramThreadEvent>`:

| Key | Type | Description |
|---|---|---|
| `subscription_id` | `int` | the subscription the event was delivered for |
| `program_id` | `int` | the Program's ID |
| `seq` | `int` | the hub sequence number; strictly increasing across all events of the Program |
| `event` | `string` | `STARTED`, `CANCEL_REQUESTED`, `FINISHED`, `ACTIVITY` or `CLOSED` |
| `tid` | `*int` | the thread's TID (thread events) |
| `thread_id` | `*int` | the thread's unique ID (thread events) |
| `parent_tid`, `parent_thread_id` | `*int` | the starting thread (thread events) |
| `name` | `*string` | the thread's name when available (`STARTED`: as created; `FINISHED`: as last set) |
| `start` | `*date` | when the thread started (thread events) |
| `end`, `duration_us` | `*date`, `*int` | when it finished and the elapsed time (`FINISHED`) |
| `running` | `int` | the number of background threads that have published `STARTED` and not `FINISHED`, after the event |
| `idle` | `*bool` | `True` if the Program became idle, `False` if it became active (`ACTIVITY`) |
| `outcome` | `*string` | `COMPLETED`, `EXCEPTION`, `CANCELLED`, `INTERRUPTED`, `EXITED` or `START_FAILED` (`FINISHED`) |
| `error` | `*hash<ExceptionInfo>` | the first exception that ended the thread (see "Event values" below) |
| `exception_count` | `*int` | the number of exceptions that ended the thread |
| `cleanup_error` | `*hash<ExceptionInfo>` | the first exception raised by the thread's teardown, if any |
| `cancel_reason` | `*string` | the reason given with the request (`CANCEL_REQUESTED`) |

## Lifecycle

### Order

For each thread exactly one `STARTED` and one `FINISHED` are delivered, in that order, with zero or more
`CANCEL_REQUESTED` between them. All events of a Program are delivered to each queue in `seq` order.

### Start

- **Parent side** (`do_op_background()` and its IR/JIT/AOT twin `do_op_background_helper()` in `lib/thread.cpp`): the
  `thread_id` and the parent identity are recorded in `BGThreadParams`. If preregistration in the Program or native
  thread creation fails, the thread never existed: no event is published, and the exception is raised to the code
  that ran `background`.
- **`STARTED`** is published by the new thread after it has registered in the Program (`startThread()` /
  `registerNewThread()`), before the entry handler and thread initialization code run. From this point the thread
  is in the hub's live set and in snapshots.
- If the entry handler fails, the thread's expression does not run; it publishes `FINISHED` with outcome
  `START_FAILED` and the handler's exception in `error`.

### Outcome

The outcome is taken immediately after the thread's expression returns (`btp->exec()`), before
`end_thread_cancellation()`, the debugger detach (`dbgClearTermination()` can remove `THREAD-CANCELLED`) and the
teardown steps that append to the same `ExceptionSink`:

| Outcome | Condition |
|---|---|
| `COMPLETED` | no exception; includes a thread that caught a cancellation and returned normally |
| `EXITED` | the thread called `thread_exit` |
| `CANCELLED` | the first exception is `THREAD-CANCELLED` |
| `INTERRUPTED` | the first exception is `PROGRAM-INTERRUPTED`, or a sandbox limit ended the thread (`SANDBOX-TIMEOUT`, `SANDBOX-MEMORY-LIMIT`) |
| `EXCEPTION` | any other exception |
| `START_FAILED` | the entry handler failed |

A cancellation request does not determine the outcome; only the exception that ended the thread does. Exceptions
raised after the snapshot (object release, `end_thread_resources()`, the exit handler, thread-local destructors)
are reported in `cleanup_error` and do not change the outcome.

### Finish

`op_background_thread()` ends with: thread resource handlers (`end_thread_resources()`), exit handler
(`entry_frame.exit()`), Program deregistration (`btp->del()`), release of the Program that compiled the thread's code,
if it is another one (`releaseProgram()`, see below), thread-local data destruction (`end_thread_data()`),
thread cleanup functions, the release of the captured values and of the sandbox (which frees the thread's slot in the
thread limit of its sandbox), `FINISHED`, and TID release (`thread_list.deleteDataRelease()`). The thread keeps its slot
in the thread limit of its sandbox until its data has been released, so that the destructors of its data cannot run
outside the limit; `Program::waitForThreads()` returns when the thread has left the Program, which can be before the
slot is free, and `FINISHED` comes after it (qore#9751).

The exceptions of each step are reported (`handleExceptions()`) before the next step, not once at the end: reporting an
exception destroys its values, whose destructors run Qore code. Such code enters its Program, and needs the thread's
Program data (`ThreadData::tpd`) for that; it can also raise new exceptions, take thread resources and save
thread-local data. `end_thread_data()` therefore releases the thread's data, reports the exceptions of that and
releases the thread resources, until a round finds nothing. The thread keeps its (empty) Program data until
`ThreadData` is deleted, the main thread until its last release (`delete_thread_local_data()`) (qore#9699).

The rounds are bounded, as code can leave something new in each one, such as a thread resource handler that sets itself
again: each round is a pass of the bound of the end of the thread (`ThreadData::end_bound`), which all steps of the end
share, and so are the passes of the loops that a round runs (`ThreadProgramData::del()`, `freeAllThreadData()`,
`end_thread_resources()`, `ThreadResourceList::purge()`). What counts is thread-local data, thread resources,
and first entries into a Program: a destructor that gives a top-level local variable of its Program a new value enters
the Program for the first time again, as the thread's data there has been released, so these values are bounded too.
The code of a Program that stores new values in too many passes is refused its stores (see
`design/release-loop-bounds.md`); the code of the other Programs is not refused for it, but each is bounded by its own
per-owner caps. The resources whose cleanup can run Qore code
are refused with an exception before they are taken (`qore_check_set_thread_resource()`): in the Qore function
`set_thread_resource()`, in `ConnectionPool::acquire()` (`resetResource()`), and where an
action that uses a connection takes the transaction lock of a `Datasource` or a connection of a `DatasourcePool` that
the thread does not hold already (the rollback runs the mutation observer); an action that needs none, such as the
close of a statement, is not refused. The C++ function `set_thread_resource()` never refuses: a lock that is taken but
not tracked would stay held with a pointer to the deleted `ThreadData`. A class of the library whose cleanup can run
Qore code must therefore call the check first; the check is not exported to modules.

At the limit, the resources that are left are cleaned up by `end_thread_data()`, in a background thread after the exit
handler and `btp->del()`: if another thread has deleted the Program meanwhile, its code cannot run, and a call reference
that is such a resource ends with `PROGRAM-ERROR`.

The data is released after `btp->del()`, so the thread does not count in its Program any more when the destructors of
the data run. The values of the exceptions of the thread's code, its resource handlers and the exit handler are
destroyed before `btp->del()`, as they were part of the code's work in the Program.

The other thread ends (`q_run_thread()`, foreign threads, the main thread, the signal handling thread) use
`end_thread_data()` in the same way. The threads that run the thread cleanup functions while they have their data
(`tclist`; not the main thread and the signal handling thread) call it again after them. `op_background_thread()` and
`q_run_thread()` then release what they captured from the starting code: its caller Program, its run-time parse options
and its sandbox. No Qore code may run there, as the options and the sandbox do not govern the thread any more: the
captures hold their Programs with dependency references only (debug builds assert that nothing is left). A Program that
compiled the thread's code, but is not the one that it runs in, is held with a thread count
(`QoreForeignCodeProgramHold`), whose release can complete a deletion and run destructors. It is therefore released
before the thread's data (`QoreThreadRuntimeParseOptionsHelper::releaseProgram()`), like the Program of the thread.

As the exceptions of each step are reported separately, a thread whose code raises an exception and that also holds a
lock at its end writes two reports, not one with a chained exception.

`cleanup_error` is the first exception that a step added to the thread's sink. An exception raised by the destructor of
a value of another exception is reported by the sink that clears that one (`clearIntern()`), and is not in the event;
nor is one raised by the release of the Program that compiled the thread's code.

`FINISHED` is published after the thread's data has been released and before `deleteDataRelease()`:

- the thread no longer counts in the Program and its thread-local destructors have run, so the event means the
  thread's work is over;
- the TID is still held, so a later thread reusing it cannot publish `STARTED` before this `FINISHED`.

The Program may be destroyed once the thread has deregistered, so the thread holds a reference to the Program's
hub (see below), not to the Program, until it has published.

### Cancellation requests

`CANCEL_REQUESTED` is published when a request is delivered to a background thread of the Program while its code
runs, from `Program::cancelThread()`, `Program::cancelThreads()` (including threads caught by the cancellation wave
as they start) and `cancel_thread()` / `qore_cancel_thread()`. "Requested" never means "terminated": the outcome is
reported by `FINISHED`. Each request is published once, and always before the thread's `FINISHED`.

- **Claims.** The thread records its hub, `thread_id` and Program ID in its `ThreadEntry` (`lifecycle_hub`,
  `lifecycle_thread_id`, `lifecycle_pgm_id`) under `thread_list.lck` after publishing `STARTED`
  (`QoreThreadList::setLifecycleHub()`), and clears them when its code has ended, right after its outcome is taken
  (`clearLifecycleHub()`). `QoreThreadList::cancelThread()` claims a new request (one that applies to the thread's
  Program while no such request was pending: neither an unscoped one nor one scoped to the thread's Program) under
  the lock: it gives it the thread's next claim generation and records the claim (`QoreLifecycleCancelClaim`:
  generation and reason) in the entry. Further requests while one is pending claim nothing; a pending request
  scoped to another Program does not count; a request after `clear_thread_cancel()` claims again.
  `CANCEL_REQUESTED` is therefore published once per pending episode, with the reason of the first request that
  applies to the thread's Program; the request finally raised in the thread can be another one, with another
  reason (an unscoped request is raised before one scoped to the thread's Program, for example).
- **Publication.** The canceller publishes its claim after it releases the lock, holding a reference to the hub,
  and then removes the claim from the entry (`releaseLifecycleCancelClaim()`), so that the claims of a thread that
  is cancelled many times do not accumulate. The thread publishes the claims made before the hub was set (a
  cancellation wave in `startThread()`, or a canceller that had the TID from the starting thread) right after
  `STARTED`, and the claims still in the entry when it clears the hub, before its teardown and so before
  `FINISHED`. A canceller can therefore be preempted between releasing the lock and publishing while the thread
  ends: the request is still published, by the thread. The hub publishes each claim generation once
  (`ThreadRecord::cancel_gens`), so the canceller's and the thread's publications of a claim produce one event, and a
  canceller that publishes after `FINISHED` finds no record. A canceller that removes its claim after publishing
  it tells the hub to forget the generation (`cancelClaimReleased()`), as only the thread could have published it
  again; the hub keeps only the generation of a claim made before the hub was set and those of the claims that the
  thread took before their canceller removed them, so the set stays bounded for a thread that is cancelled and
  clears the request in a loop. Publishing under `thread_list.lck` is not an option: a queue's waiters take the
  queue's lock and then `thread_list.lck`, and the hub pushes to queues under its lock.
- **Scope.** A request scoped to another Program (a sandboxed requester's, or another Program's
  `cancelThreads()` while the thread runs that Program's code) applies only while the thread runs that Program's
  code; it is not claimed, as it is not a request to end the thread's own work. `FINISHED` reports whether it ended
  the thread.
- **Tests.** `dbg_cancel_thread_after_end()` (DEBUG builds) makes the canceller publish after the thread has ended,
  which otherwise happens only by chance (about 1% under load).

### Activity

With `PTE_ACTIVITY`, `ACTIVITY` is published when the Program's thread count (`thread_count`, the value
`getThreadCount()` returns and `waitForThreads()` waits on) becomes zero (`idle: True`) and when it leaves zero
(`idle: False`).
Every function that changes `thread_count` - `incThreadCount()`, `decThreadCount()`, `preregisterNewThread()` (a
parent starting a background thread), `cancelPreregistration()` (a thread that failed to start),
`enterWithoutContext()` (a thread releasing its thread_local values of the Program or using a lvalue of the Program
through a reference) and `incThreadCountForCopy()` (`ProgramControl::createEvalProgram()` copying its code) - detects
the transition under `plock` and publishes after releasing it; `parse_count`, which `waitForThreads()` also waits on, is
not part of it: the event reports code running in the Program, not parsing. This is what lets an embedder resume a
request blocked by active Program code without a waiting thread; as an idle event does not reserve the Program, the
embedder must still recheck before parsing.

- Each transition increments the Program's `activity_gen` under `plock`. The transition is published after `plock`
  is released by a `ProgramThreadActivityPublisher` declared before the lock, which holds a reference to the hub, as
  another thread can destroy the Program once its thread count has been released. Transitions published by
  different threads can reach the hub out of order; the hub keeps the generation of the last one recorded and drops
  older ones, so the last state delivered is the Program's state.
- The cost without an `ACTIVITY` subscription is the increment and one atomic load (`hasActivityInterest()`). A
  subscription records its interest before it reads the Program's state (`activity_gen` and `thread_count` under
  `plock`): a transition whose publisher read no interest was made under `plock` before the subscription read the
  state, so the snapshot's `idle` includes it.
- A subscription can read a state whose transition has not been published yet. Its snapshot then has the newer
  state, and it records that generation for itself (`Subscription::activity_gen`): when the transition is
  published, it reaches the other subscriptions but not this one. Only publication advances the hub's generation;
  otherwise a subscription made in that window, even a snapshot taken and removed at once, would keep the
  transition from every existing subscription. `dbg_run_program_thread_hub_tests()` (DEBUG builds) tests this on
  the hub directly, as the window cannot be hit reliably from Qore code.
- A background thread leaves the Program before it publishes `FINISHED` (see "Finish"), so the `ACTIVITY` event of
  the Program becoming idle can come before the `FINISHED` of its last thread, whose `running` still counts it.
- A call into the Program from outside (`Program::callFunction()`, for example) can make more than one transition:
  the Program can become active and idle more than once for one call.

### Program destruction

When the Program is destroyed (`waitForTerminationAndClear()`, or `qore_program_private::del()` for a Program that
was not cleared), the hub is closed: no subscription can be made, and `CLOSED` is published once all background
threads have published `FINISHED` (by the last of them if some had left the Program but not published yet), and the
subscriptions are removed. A destroyed Program publishes nothing else.

### Event values

Events refer to no objects or code: an event must not extend the life of the thread's values, and pushing one to a
queue must need no garbage-collection scan (the hub pushes with `QoreQueue::pushAndTakeRef()`, which does not count
values for the scanner, as `Socket` events do). `error` and `cleanup_error` are built by
`program_thread_event_error()` from the exception (`QoreException::makeExceptionObjectWithoutChain()`), without
chained exceptions (`next`), and with `err`, `desc` and `arg` left empty when their value needs a scan
(`needs_scan()`). Releasing an event therefore never runs Qore code, which is why it can be released under the hub
lock.

### fork()

In a child process, only the forking thread exists. `qore_program_private::fixupAfterFork()` calls
`ProgramThreadHub::forkChild()`, which reinitializes the hub lock, drops the records of the other threads without
events (with the hub references they held), sets the activity state to the child's, counts the interest in `ACTIVITY`
events anew from the subscriptions (a thread of the parent may have changed one but not the other yet), and publishes
`CLOSED` if the Program was being destroyed and none of its threads remain (also if a thread of the parent was
publishing it, so that a queue can have it twice in the child, but never not at all). `fork()` waits for the changes of
the records in progress, which are made under a stripe lock as well (`ProgramThreadHub::recordLock()`).
`ThreadEntry::abandonAfterFork()` clears the entries'
hub fields. Subscriptions are kept: the queues are the child's copies.

## Implementation

### The hub

`ProgramThreadHub` (`include/qore/intern/ProgramThreadHub.h`, `lib/ProgramThreadHub.cpp`) is reference-counted and
owned by `qore_program_private` (created with the Program). Each background thread references it from
`BGThreadParams` until it has published `FINISHED`. It holds:

- a mutex: no other lock is taken while it is held but the lock of a subscription's queue and the stripe lock of the
  records, and no Qore code runs while it is held;
- the sequence counter;
- the live set: `thread_id` → `{tid, identity, name, start, zone, cancel_requested}`, maintained whether or not
  there are subscribers so that a late subscription gets a correct snapshot (one insert and one remove per
  background thread);
- the subscriptions: `{id, Queue*, events}`;
- the activity state: the generation and `idle` flag of the last transition recorded, and an atomic count of the
  subscriptions that take `ACTIVITY` events.

Dates use the time zone of the Program when the thread started (`currentTZ()` in the new thread, whose current
Program is the thread's Program).

### Publication

The event hash is built before taking the hub lock. Under the lock the sequence number is assigned, the live set is
updated, and the event is pushed to each matching queue with the subscription ID; releasing values happens after the
lock. Pushing under the lock gives one total order across threads. A push to an unlimited queue takes only the
queue's own mutex and does not block or run Qore code; a queue in an error state discards the event. Publication
raises no exceptions, so nothing reaches the thread's `ExceptionSink`: it must not change the evaluated program's
behavior. Releasing the queues of removed subscriptions happens after the lock: it can run the destructors of values
that the consumer pushed to its queue, if it holds the last reference to the queue's data.

With no subscribers, publishing a thread event costs the live-set update; publishing `CANCEL_REQUESTED` and
`ACTIVITY` costs one atomic load.

### Garbage collection

A subscription references the queue's private data, not the `Queue` object, so the Program holds no reference that
the scanner would need to follow: the `Queue` object, and any values the consumer pushed to it, are released when
the consumer releases the object, as for a `Socket` event queue.

## QoreRepl

### Session events

`QoreRepl` (`qlib/QoreRepl/QoreRepl.qc`) delegates to a `ReplEventDispatcher` (`qlib/QoreRepl/QoreReplEvents.qc`),
created with the session. While the session has listeners, a `ReplEventDelivery` subscribes the session's Program
to its thread events (`STARTED`, `CANCEL_REQUESTED`, `FINISHED`, `CLOSED`) and runs one thread that reads the
subscription's queue, keeps the state of the background threads (in the order they started) and calls the
listeners in order, without a lock held. `ACTIVITY` is subscribed to in a second subscription to the same queue
only while a listener asked for activity events (`addEventListener(listener, True)`,
`setEventListenerActivity()`), as every call into the Program from outside makes it active and idle, which would
otherwise wake the delivering thread for nothing; `program-busy` and `program-idle` reach only those listeners, and
a `ReplEvent`'s `idle` is set only while the Program's activity is subscribed to. When the last listener is removed,
the delivery unsubscribes and its thread ends, so a session without listeners runs no thread, and reports its state
from a snapshot (a subscription made and removed at once).

A process waits for its threads before it destroys its global variables and the local variables of its top-level
code, whose destructors would stop a delivery: a session kept in one with a listener would keep the process from
ending. The module's `init` closure therefore registers an exit hook (`register_exit_hook()`, through
`ReplDeliveryRegistry::init()`): every live delivery is registered in `ReplDeliveryRegistry`, and the hook tells
each to stop (`requestStop()`: unsubscribe and push the stop message, without waiting) before the process waits for
its threads; a delivery started after the hook ran stops at once. A Program governed by a sandbox cannot register
exit hooks; the module then loads without the hook, and its sessions keep the process from ending while they have
listeners, until they are closed. The thread belongs to the module's
Program, so it, a frontend's evaluation worker and any capture threads are never reported as user threads: only
`background` threads started in the evaluated Program are.

```
int QoreRepl::addEventListener(code<nothing(hash<ReplEvent>)> listener, bool activity = False)
bool QoreRepl::setEventListenerActivity(int id, bool activity)
bool QoreRepl::removeEventListener(int id)
list<hash<ProgramThreadInfo>> QoreRepl::getBackgroundThreads()
bool QoreRepl::isProgramIdle()
QoreRepl::close()
```

`hash<ReplEvent>`: `event`, `program_id`, `running` (background threads running after the event), `idle`,
`thread` (the Program's `ProgramThreadEvent`, for thread events), `threads` (`program-replaced`) and `input`
(evaluation events). Events: `thread-started`, `thread-cancel-requested`, `thread-finished`, `program-busy`,
`program-idle` (from `ACTIVITY`), `eval-started` and `eval-finished` (around requests that run code in the
Program: code, and the commands that need an idle Program; pushed to the same queue, so they are ordered with the
thread events), and `program-replaced`. A listener's exception is ignored, so that it stops neither the other
listeners nor the delivery.

- **Lifetime.** The delivering thread holds the delivery and the dispatcher, not the `QoreRepl` object, so a
  session that is released is destroyed, and its destructor stops the dispatcher (`stop()`: unsubscribes, pushes a
  stop message and waits for the thread to end, unless it is called by the thread itself, from a listener). Each
  delivery has a queue of its own, so a delivery started after another ended never reads its messages. A listener that refers to
  the session keeps it alive until it is removed or `close()` is called; frontends call `close()` when they end.
  After `close()`, the methods that deliver events or report threads raise `REPL-ERROR`; evaluation goes on.
- **Reset.** `/reset` calls `setProgram()`: under the dispatcher's lock it unsubscribes the old Program, subscribes
  the new one (taking its snapshot) and queues `program-replaced`; events of the old subscription still in the
  queue are discarded by `subscription_id`. The new Program has run no code, so no event of it can come before
  `program-replaced`.
- **State.** While events are delivered, `getBackgroundThreads()` and `isProgramIdle()` report the state as of the
  last event processed (the subscription's snapshot at first): a thread that has just been started can be missing.
  Without listeners they report a snapshot taken when called. Lock order: the dispatcher's lock, then the
  delivery's; the delivering thread takes them one at a time.
- **Commands.** `/threads` lists the threads that block parsing (`Program::getThreadList()`, as the
  `REPL-THREADS-ACTIVE` guard counts entries); background threads are listed with how long they have run, the
  thread that started them and whether cancellation was requested, other threads as calling the Program's code.
  `/cancel` and `/join` keep their semantics.

### Notices

`QoreRepl::formatThreadNotices(list<hash<ReplEvent>> events, string level = "summary")` (static) and
`getThreadNotices(events)` (at the session's level) turn a batch of events into notice lines
(`ReplThreadNoticeFormatter`). Only thread events produce notices. In `summary`, starts, ends (`COMPLETED`,
`EXITED`), cancellations and cancellation requests are grouped by kind within the batch (ex:
`3 threads started (17, 18, 19)`); a thread that starts and finishes within one batch is reported once, as
finished; a request whose thread was cancelled in the batch is reported by the cancellation; failures
(`EXCEPTION`, `INTERRUPTED`, `START_FAILED`) and errors in a thread's cleanup are reported one by one, after the
grouped notices. Grouping uses the batch the consumer drained; there is no timer.

Verbosity is the `thread_notifications` option, `setThreadNoticeLevel()` and the `/notify [level]` command
(`/notify` alone shows it); an invalid level raises `REPL-ERROR`:

| Level | Notices |
|---|---|
| `all` | every thread event, one line each |
| `summary` | grouped starts, ends, cancellations and requests; failures one by one (default) |
| `failures` | `EXCEPTION`, `INTERRUPTED` and `START_FAILED`, and errors in a thread's cleanup |
| `off` | none |

Examples:

```
Thread 17 started
Thread 17 finished (40.0s)
Thread 18: cancellation requested
Thread 18 cancelled
Thread 19 failed: ERR: description (<repl:3>:1)
```

The linenoise `run()` loop adds a listener (unless the level is `off`) and prints the notices of the events
received before each prompt.

### Other frontends

- `QoreReplActionSession::setEmitter(*code<nothing(hash<auto>)> cb, bool activity = False)`
  (`design/action-session-services.md`) adds a REPL listener while a callback is set and emits `repl-thread`
  (`kind`: `started`, `cancel-requested` or `finished`, the thread's identity, `running`, `notices` for the event at
  the session's level, and for `finished` the outcome, `duration_ms` and a summary of `error`/`cleanup_error`: `err`,
  `desc`, `file`, `line`, without the call stack), `repl-program-replaced`, and `repl-activity` (`idle`, `running`)
  only when enabled (the argument, or `setActivityEvents()`). `setEmitter()` with no callback
  removes the listener (ending the delivering thread); `close()` ends the events and closes the REPL. The callback
  is called on the delivering thread; its exceptions are ignored.
- `QoreReplWebSocketConnection` sets an emitter in `registered()` and closes the session in `connectionClosed()`:
  only a registered connection is closed with `connectionClosed()`, so an emitter set in the constructor would leak
  its thread when the handshake fails. It sends `thread` messages (camelCase keys) as they happen and
  `programReplaced` on `/reset`; `activity` messages, of which every evaluation makes at least two, are sent only
  after the client enables them with `{"type": "subscribe", "activity": true}` (answered by `subscribed`), which
  enables them in the session (`setActivityEvents()`). `QoreReplApi.asyncapi.yaml`
  documents the messages and operations.

## module-ncurses (`bin/qrepl`)

- The listener posts each event to an `Application::createEventScope()` scope; the UI thread formats each drained
  batch with `formatThreadNotices()` and appends a `notice` transcript block, which keeps the editor draft, cursor,
  focus and the transcript's reading position.
- The status bar shows `Threads: N` (compact `T<N>`) while N is greater than zero.
- `program-idle` closes the running-threads and `/join` dialogs and resubmits the pending request through
  `start_evaluation()`, which rechecks the Program first; the `thread_monitor` task and its `waitForThreads()` call
  are removed.
- View > Threads, a `--thread-notices=<level>` option, and `/notify` set the verbosity.
- `close_session()` removes the listener and closes the scope before the backend closes.

## Tests

- `examples/test/qore/classes/Program/thread-lifecycle-events.qtest` (`# test-platform: macos` for thread creation
  and cancellation): each outcome; caught and deferred cancellation; a request published once while pending and
  again after it was cleared; a cancellation wave that cancels a thread before its `STARTED`; entry handler failure
  (`START_FAILED`); a teardown exception (`cleanup_error`); the snapshot; nested background threads (parent
  identity); short-lived threads; concurrent subscriptions while threads start and finish (no missed or duplicate
  events, by snapshot and `seq`); TID reuse (more threads than the thread list holds, the events of each TID
  alternating); event masks; activity transitions; unsubscription; several subscriptions; a queue deleted by its
  owner; Program destruction with and without threads running (`CLOSED` last); a limited queue, invalid events and
  self-subscription rejected; sandbox restrictions. Counters and gates only, no sleeps. Clean under valgrind with
  `qore -b --exec-mode=ir`.
- `examples/test/ir/ThreadLifecycleEventModes.qtest`: the events of threads started by code in each execution mode
  (`ExecModeHarness.qm`), as compiled code starts threads through `do_op_background_helper()`.
- `examples/test/qlib/QoreRepl/QoreReplThreadEvents.qtest`: listener delivery and order, evaluation and activity
  events, cancellation, the threads' state and `/threads`, nested threads, reset and stale events, exclusion of
  the embedding application's threads, listener exceptions and removal, a listener calling the session, `close()`
  (also from a listener) and the destructor, and the notices at each level and `/notify`.
- `QoreReplActionSession.qtest`: emitted thread events (started, finished, cancellation request with its reason,
  cancelled and failed outcomes with the error summary and notices), activity and `program-replaced`, removing
  the emitter, an emitter that raises exceptions, and `close()`.
- `QoreReplWebSocket.qtest`: `thread` messages over a connection, the `activity` subscription (invalid parameter,
  enabling, messages, disabling), and the AsyncAPI schema loaded with `AsyncApi3Loader`; the test process ends
  only if closing the connections ends their delivering threads.
- `module-ncurses/test/ncurses-qrepl-live.qtest`: notices preserve the draft and cursor, live status count, dialogs
  close on idle and resume or cancel the right request, `/notify`, quit with threads active.

## Phases

1. Core: hub, `STARTED`/`FINISHED` with outcomes, subscription and snapshot, Program destruction,
   `CANCEL_REQUESTED` and `ACTIVITY` (phases 1 and 2 of the plan were done together, so that no event constant was
   published without its events).
2. QoreRepl: session events, state, notices, verbosity, reset handling.
3. QoreRepl: action session emitter, WebSocket messages, AsyncAPI.
4. module-ncurses: qrepl notices, status count, dialog dismissal, settings.
5. Documentation and release notes.

Each phase's tests pass, without warnings, before the next starts.
