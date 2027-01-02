# Async Socket I/O Design

## Overview

The AsyncSocketIo module provides a shared async socket I/O controller that powers HttpServerAsyncIo, HttpClientIo,
and other components that rely on non-blocking socket polling. The core abstraction is a SocketPollOperation that
represents a unit of work (accept, read/write, handshake, etc) executed by the I/O thread that polls
all active sockets via a shared EventLoop (kqueue/epoll/poll).

This document describes the controller's internal model, the HttpClientIo client module, and the supported
integration points for other code.

## Components

- AsyncSocketIoController (qlib/AsyncSocketIo/AsyncSocketIoController.qc)
  - Owns the I/O thread and an EventNotifier for cross-thread signaling.
  - Maintains a cache of SocketPollOperation instances and an EventLoop for efficient polling.
  - Processes commands (Add, Cancel, CancelOwner, Quit, Wake) from a command queue.
  - Delivers Qore callbacks through the callback dispatcher worker pool; Queue results are pushed directly.

- HttpServerAsyncIo (qlib/HttpServerAsyncIo)
  - Uses AsyncSocketIoController to perform accept and I/O operations.
  - Provides higher-level HTTP request handling and response writes.

- HttpClientIo (qlib/HttpClientIo)
  - Connection manager, connection, stream handle, and poll operation classes for HTTP/2 client multiplexing.
  - Integrates with AsyncSocketIoController for event-driven I/O, or runs standalone with sync polling.

- SocketPollOperation (C++ and Qore types)
  - A pollable operation that exposes state and poll interests.
  - Includes SSL/TLS negotiation state for accept operations where needed.
  - SocketHttp2ClientMultiplexPollOperation (C++) handles HTTP/2 client multiplexing at the frame level.

## Canonical Socket I/O Model

The async I/O controller is the canonical dispatch path for socket I/O.  Synchronous socket APIs are blocking
facades: they create the same controller-backed poll operations used by async APIs and wait for completion from
the caller thread through `AsyncIoController::exec()` or Future/Promise completion.  This applies to raw
`Socket` / `QoreSocket` operations, HTTPClient connection-manager operations, and line protocol clients such as
FTP, SMTP, and POP3.

Direct socket helpers are reserved for code that is already running inside controller poll operations, or for
teardown paths after ownership has moved to the I/O thread.  Socket ownership is derived from active controller,
non-blocking, and directional sequence claims; there is no separate direct synchronous I/O mode.  Overlapping
same-direction operations fail instead of mixing direct caller-thread I/O with controller-owned I/O.

Blocking sync wrappers and user Qore code must not run on the I/O thread.  Qore poll operations and completion
callbacks are worker-dispatched, while the I/O thread only drives controller commands, readiness, and pure C++
poll-state work.

The rule covers destructors too.  An operation submitted without the caller keeping a reference (for example a
`DelegatingPollOperation` wrapper) is owned by the controller alone, so the controller's release of its entry can
be the last reference to the operation and everything it holds.  A destructor reached that way runs arbitrary Qore
code; one that waits on the controller (`HttpClientConnectionManager::closeAll()` -> `flushCallbacksByOwner()`,
whose callbacks in turn issue controller commands) can never be satisfied on the I/O thread, which stalls it and
every other controller user, including shutdown.  The I/O thread therefore never drops such references itself:
`PollInfo::cleanup()`, abandoned submissions, results that are dropped in `deliverResult()`, owner-barrier discards
in `QoreCallDispatchLane::enqueue()` and timer user data go through `AsyncIoControllerPriv::releaseOffIoThread()`,
which hands them to a callback worker as a `DT_RELEASE` item.  So do the registration of an object in the event loop
(also when the thread ends: these references go before those of the operations), the poll info and the exception of a
step whose operation is gone, a timer callback that was replaced while the thread called it, and the private data of
an object that was deleted meanwhile (`releaseObject()`, `releaseStepResult()`, `releasePollable()`,
`releasePollOperation()`).  To save the worker, `releaseObject()` and the last two release a reference at once if it
is not the last one; for an object only `RObject::tryDerefNotLast()` can tell, as an object in a cycle can be
destroyed by the release of any reference.  Without memory for the hand-over a reference is left unreleased on
purpose: released on the I/O thread, it could run a destructor there, which can block every operation of the thread.
The release runs with the context of the submitter of the operation: its C++ code has no sandbox context on the I/O
thread, so `AsyncIoWorkScope` names the operation while its code runs, and a `CloseSocket` command that nobody waits for
carries the context of the operation that queued it.  The references that the I/O thread takes itself for a short time
(to look up what an operation waits for, to register it and to take it out of the event loop) are released with the
context of that operation, which the functions of the registration get as a parameter: another thread can delete the
object meanwhile, and the reference is then the last one. A release item is not owner-tracked, so no owner barrier waits
for or discards it; it is released on the calling thread only when the dispatcher is stopping (after the I/O threads
have exited) or the objects' program is shutting down. Builtin objects whose destruction is pure C++ (e.g. `Promise`,
`EventNotifier`) may still be released on the I/O thread.

The controller's references to an operation whose result goes to a result `Queue` are handed over before the result
is pushed: `PollInfo::cleanup()` runs before `deliverResult()` on the completion paths, and `deliverResult()` releases
its own reference to the operation (which the push does not use; the result holds one) before the push.  A thread
that receives the result, drops its own references to the operation and calls `flushCallbacks()` (which waits for
the `DT_RELEASE` items dispatched before it) therefore sees the operation destroyed, whatever the I/O thread does
after the push; before, the reference of `deliverResult()` was released after the push, and such a thread could see
the operation still alive (module-code-cleanup.qtest, rarely, under load).  Only the references to the result
`Queue`'s object, which the push uses, are released after it; the receiving thread holds the `Queue` itself.
The callback worker that runs a `continuePoll()` step releases its own reference to the operation before it sends
the step's result to the I/O thread (`enqueueContinuePollResult()`): `flushCallbacks()` does not wait for
`continuePoll()` items (`QoreCallDispatcher::waitForIdle()`), so a reference the worker released after sending the
result could still be held when the receiving thread checks.  While the operation is in the controller's cache this
release is not the last one; when a cancellation has removed it, the destructor runs there as it would at the end of
the item (in the item's Program, with the module cleanup delegation, as a callback worker).
`asyncio_result_release_order.qtest` checks these with the `dbg_async_io_pause_after_delivery()` and
`dbg_async_io_pause_after_step_result()` debug hooks, which make the I/O thread wait after the push, or the worker
wait after it sent the step's result.

After a step that leaves the operation pending, the callback worker calls the operation's
`getAndClearDataReadyStreams()` and dispatches `onStreamData()` for each stream key that it returns
(`Http3ServerPollOperation` and the %Qore classes that implement the method).  Only an operation whose class has a
public method of the name is called (`PollInfo::hasDataReadyStreams()`, looked up by the I/O thread once per
operation, the first time it dispatches a step of the operation to a worker, and passed with the `DT_CONTINUE_POLL`
item): before, the worker called it by name on every operation, and for most of them, which have no such method,
it raised a missing-method exception and dropped it on every step (qore#8132); neither a `methodGate()` of the class
nor a member of the name that holds a call reference is called for it any more.  `asyncio_data_ready_streams_probe.qtest` counts the exceptions dropped there with the
`dbg_async_io_data_ready_streams_dropped()` debug hook.

Likewise, the controller's reference to the user data of a fired timer (its callback) is handed over before the
callback is dispatched, after the dispatched callback has taken its own: a thread that sees the callback's work done
and then flushes the callbacks sees the reference released.  Before, it was handed over after the dispatch, and with
`dbg_async_io_hold_releases()` it could land among the references held for the next operation of a test (the
module-code-cleanup.qtest case waited for the wrong releases then).

The controller's lock `m` is not recursive, and the cleanup of a command that will not be processed
(`cleanupAbandonedCommand()`: the commands after a Quit in an I/O thread's batch, those drained when a thread stops
for good, a submission refused while the controller shuts down) delivers a canceled result, logs, releases
references and can create the callback dispatcher, which take `m`.  It is therefore called without `m` and takes it
itself to signal waiters; an exiting I/O thread collects the commands and the references of its timers under `m`
and cleans them up after releasing it.  `AsyncIoAbandonedCommandLockTest` holds an I/O thread in the
`dbg_before_poll` hook so that a submission follows a Quit in one batch, on a controller that has no callback
dispatcher yet.

## Thread Model

An operation's `abort()` callback performs transport cleanup for both timeout and explicit cancellation.
The terminal reason is delivered separately in `onComplete(result)`, and either worker callback may run first.
Operations that publish a Future or observable error must therefore leave error publication to `onComplete()`;
publishing cancellation from `abort()` can mask a timeout or suppress the later notification entirely.
RestClientIo request and SSE startup operations follow this rule, translating the controller's `SOCKET-TIMEOUT`
to their public `HTTPCLIENT-TIMEOUT` error. Explicit Future cancellation still publishes cancellation immediately.

- **I/O threads** — one or more per controller instance (see [Thread Scaling](#thread-scaling))
  - Each I/O thread has its own event loop, EventNotifier, command queue, operation cache and socket
    registrations; no I/O thread reads or changes another thread's state.
  - Every operation on one pollable I/O object runs on the same I/O thread, whatever its cache key (see
    [I/O Thread Routing](#io-thread-routing)), so with several I/O threads each socket behaves as it does with one.
  - Blocks in EventLoop::poll() over its registered sockets plus its EventNotifier.
  - Wakes on socket readiness or EventNotifier activity.
  - Processes commands and drives pure C++ `continuePoll()` work on operations.
  - Qore poll operations and `onComplete()` callbacks are dispatched to callback workers; Queue results are pushed
    without executing Qore code on the I/O thread.
  - The three-phase loop (snapshot → continuePoll → update/deliver) releases the lock during
    `continuePoll()` so worker threads can `submit()` concurrently.
  - At the end of Phase 1 (cache snapshot), `processed_seq` is set to `submit_seq` and
    `processed_cond` is broadcast.  This allows `waitForProcessing()` to block until the I/O
    thread has captured all previously submitted operations in its poll set.
  - The events of a poll are reported once: the Phase 1 that follows the poll queues their operations and clears
    them.  When a command arrives before the next poll, the loop goes round without polling; the events it already
    reported must not be reported again, as an operation continued for an event may have consumed it (read the data,
    or acknowledged an `EventNotifier`), and `continuePoll()` is only called again for an event received after the
    operation returned its poll info.  `AsyncIoStaleReadinessTest` in the C++ unit tests pushes a command just
    before the poll with a debug hook (`IoThreadContext::dbg_before_poll`) and checks that the operation is not
    continued again.

  - The I/O threads of the global controller are external-lifecycle threads (`QTF_EXTERNAL_LIFECYCLE`, set by
    `setExternalLifecycleThreads()` when the global controller is created): the cleanup at process exit waits for
    those after it stops the controller, and only for those, as it waits for the other threads before it starts.
    This includes a thread that the controller starts during the cleanup, as `stop()` does to deliver its quit
    command when an I/O thread has stopped while another one runs; a debug-build assertion in `q_start_thread()`
    checks that no other thread is started after the cleanup has started.

- **Worker threads**
  - Submit operations via `submit()` or `exec()`.
  - Callback dispatcher workers execute Qore callbacks; Queue waiters receive results through the result Queue.
  - `submit()` increments `submit_seq` under the lock before waking the I/O thread.

- **Delivery threads of an application** (`AsyncSocketIo::ApplicationDelivery`,
  `qlib/AsyncSocketIo/ApplicationDelivery.qc`)
  - Code of an application that is called for an event (a message callback or observer of a `WebSocketClient`, an
    observer of an `SseObservable`) can take any time, so it does not run on the callback workers: they serve every
    client and server of the process.
  - One `ThreadPool` for each application: the isolation domain of the sandbox, one for all sandboxes without a domain,
    one for each Program of other code.  The two limits are constants of the class; there is no limit for all
    applications together.
  - The registry keeps the pool as long as the application has an object of the class or a delivery that has not ended.
    A pool released with the last object would let an application that makes new clients while its callbacks run exceed
    its limit.
  - The threads of a pool that is not used any more are ended by a thread of the module (`endThreads()`): the thread
    data of a delivery is released after the delivery has ended, and the code that deletes the last object (a callback
    worker, or a thread that holds a lock) must not wait for a destructor of the application.  There is one such thread
    for an application: a second pool made meanwhile is ended after the first, so an application that holds its old
    threads has those of two pools at most.  At the end of the process, `stop()` waits for these threads, and pools
    released later are ended by the releasing thread, as the static data of the module is destroyed then.
  - The registry changes a pool through a capability of the module (`SandboxManager::createTrustedBuildCall()`): the
    threads do not count against the thread limit of the sandbox whose client happens to be first.  Each change runs
    in `defer_thread_cancel()`, as the capability does not lift the caller's limits: its time limit and interruption
    cannot end a change halfway.  The delivery itself runs with the call context of the code that submitted it.
  - A delivery that waits can be taken back.  The destructor of the client does so: with all threads of the application
    in use, a destructor on another thread would otherwise wait until one of their callbacks returns.
  - The destructor of a `WebSocketClient` on a thread that runs a delivery (`onDeliveryThread()`) waits for no other
    callback: two callbacks that delete each other's client would otherwise wait for each other.  It can return while
    another thread is in a section of the client, so each section keeps its mutex in a local variable.
  - `SseObservable::stopEvents()` does wait for a running observer of its stream, on every thread: two observers must
    not stop each other's stream.
  - A pool made before `fork()` has no threads in the child: the registry forgets it there with the deliveries of the
    parent, and makes a new one for the first delivery.  The registry's lock can be held by a thread of the parent at
    the moment of the fork, so the child uses a lock of its own (`DeliveryPools::getLock()`), and a ticket is claimed
    with one atomic operation instead of a lock.
  - A delivery task that wants to give way to others keeps the delivery slot of its connection or stream until the next
    task is submitted, and goes on itself if the submission fails.
  - At the end of the process, the module's `del` code ends the threads, also those of deliveries that follow each
    other, until `MaxStopTime` has passed; it waits for a delivery that has begun without a limit.  A cancellation of
    the main thread that is pending then is deferred, as it would end these waits (qore#10197).  The data of the
    modules is destroyed after it, and a destructor can still connect a client: its deliveries get new threads.
  - The callback of a raw frame stays on the callback workers: it decides on the frame for the operation.
  - `SseObservable` has one delivery task at a time (`delivery_active`).  Its poll operation only asks for one
    (`scheduleDrain()`), and never calls an observer; the task reads the queue of the stream (`drainEvents()`) and ends
    the stream (`finishNotifier()`), also if the poll operation ended first (`pollEnded()`).  `stopEvents()` takes a
    task back that has not begun and does its work, so that it needs no thread of the application.

### Logging is the one Qore call made on the I/O thread

`AsyncIoControllerPriv::log()` runs on the I/O thread, and the logger it calls is a Qore object
(`LoggerInterfaceBase`), so its `isEnabledFor()`/`logArgs()` methods execute there.  The I/O thread is
started with `q_start_thread()` and never enters a program, so it has **no program context**: the
current program is `nullptr`, and any %Qore machinery that reads program state from the thread —
`q_sprintf()` reading `PO_BROKEN_SPRINTF` to render the message, above all — has nothing to read.

`QoreLoggerBridge` therefore enters the logger object's program for the duration of each call, which
also contributes to that program's thread count so it cannot finish teardown mid-log.  A logger whose
program is already past its teardown gate cannot take the message: `QoreLoggerBridge::logV()` reports it as not
logged, and the message goes to the next logger (the controller's logger after the global async I/O logger), and
then, for an error such as the exception of a callback, to stderr (qore#7698).  Anything else that calls into
%Qore from the I/O thread needs the same treatment.

Because the I/O thread reuses one `ExceptionSink` for a whole loop iteration, an exception raised by
a helper that reports through it and is not checked at that call site survives to the next check —
which then reports it as its own failure and logs it.  Every phase clears the sink with
`logAndClearStrayException()` for this reason.

### The controller's logger and HttpServer

The global controller has a single logger for the whole process (`AsyncIoController::setLogger()`, read back with
`AsyncIoController::getLogger()`); it holds a strong reference to it through its `QoreLoggerBridge`.  Besides the
controller's own messages, it receives the messages of `qore_async_io_log()` (QUIC, HTTP/2, protocol negotiation) when
no global async I/O logger is set (`set_async_io_logger()`).

Each `HttpServer` created with a logger sets it on the controller in `init()` (`setControllerLogger()`), so that an
application that configures only its server's logger, as qorus-core does, gets these messages too.  A server created
without a logger leaves the controller's logger alone: its own logger has no appender, and the controller's messages,
such as the exception of a callback, would be discarded instead of going to the controller's logger otherwise or to
stderr (qore#7698).  The server records the logger it replaced, and `stop()` gives it back
(`restoreControllerLogger()`), under the static `HttpServer::controller_logger_lck`:

- if the controller's logger is still the server's, it gets back the logger that the server replaced;
- if a later server replaced the server's logger, that server gets the logger to restore when it stops;
- if anything else replaced it since (the application calling `AsyncIoController::setLogger()`), it is left alone.

So the controller's logger is that of the server created last of those still running with a logger, or the one it had
before the servers set theirs.  Before this, a server's logger stayed on the controller until the next server replaced
it: the controller kept a stopped server's logger and its appenders (open files, a log callback) and, through an
appender that refers back to the server, the server itself, which was then destroyed only at Program teardown, after its
Program had been deleted (its destructors failed with `PROGRAM-ERROR`).  An application's own controller logger was
replaced for good by the first server.

The logger is still one for the process: with more than one server running, the messages about every server's
connections go to the newest server's logger.  Routing a message to the logger of the operation's owner would need
the owner at the `qore_async_io_log()` call sites.  `examples/test/qlib/HttpServer/HttpServerControllerLogger.qtest`
tests the restoring.

## EventNotifier and Command Queue

The controller uses an EventNotifier (registered in the persistent EventLoop) to wake the I/O thread
whenever a command is enqueued. This replaces the previous pipe-based approach.

### Enqueueing (worker thread)

1. Push the command to the lock-free `MpscQueue` (`cmdq`).
2. Call `notifier.notify()`.

No lock is needed — the `MpscQueue` (Vyukov MPSC algorithm) is wait-free for producers.

### Processing (I/O thread — `processCommands()`)

There are two race conditions between enqueueing and notification:

**Race 1 — interleaved acknowledge:** The I/O thread drains `cmdq`, the worker enqueues and
notifies, then the I/O thread acknowledges — consuming the notification without processing the
new command.

**Race 2 — Vyukov MPSC push visibility window:** The Vyukov MPSC push is two-step:
`tail.exchange()` (makes the node the new tail) then `prev->next.store()` (links it into the
chain). Between these two steps, `drain()` and `empty()` see the queue as empty even though a
push is completing. If `acknowledge()` runs during this window, it consumes the notification
while the command is still invisible. The command then sits unprocessed until the next `poll()`
timeout (up to 10 seconds on idle connections).

The fix is a **post-processCommands re-check** in the main I/O loop: after `processCommands()`
returns, re-check `cmdq.empty()`.  If a late-arriving command from the Vyukov visibility window
has become visible, loop back to `processCommands()` instead of entering `poll()`.

Note: conditionally skipping `acknowledge()` when the batch is empty was considered but rejected
— it causes a busy-loop because stale eventfd/pipe notifications keep waking `poll()` every
iteration.  The re-check approach adds just enough delay (a few instructions between `cmdq.empty()`
in `processCommands` and `cmdq.empty()` in the main loop) for the producer's `next.store()` to
complete in the common case, while preserving the correct `acknowledge()` semantics.

### Async I/O Trace Instrumentation

`ASYNC_IO_TRACE(...)` logging is compiled out by default in optimized builds. Setting the runtime
environment variable alone is not enough unless the build was configured with trace instrumentation.

Enable tracing in any build type, including `Release` or `RelWithDebInfo`, by configuring CMake with:

```sh
cmake -S . -B build -DENABLE_ASYNC_IO_TRACE=ON
cmake --build build
```

Then enable trace output for a run with:

```sh
QORE_ASYNC_IO_TRACE=1 QORE_MODULE_DIR=qlib build/qore -penable-debug <test-or-program>
```

Trace output is written to stderr and can be large. For race diagnosis, redirect it to a log file
and keep `QORE_MODULE_DIR=qlib` set so tests load the in-tree qlib sources being debugged.

### Commands

Commands are members of the `IoCommand` enum:

| Command       | Description                                    |
|---------------|------------------------------------------------|
| `Add`         | Add a new SocketPollOperation                  |
| `Cancel`      | Cancel a specific operation by key             |
| `CancelOwner` | Cancel all operations for a given owner       |
| `Quit`        | Stop the I/O thread                            |
| `Wake`        | Wake the I/O thread to re-poll (e.g., flush HTTP/2 frames) |

## Integration Guidelines

### submit()

```qore
*Queue submit(hash<SocketPollOperationInfo> info, *bool replace)
```

Submits an operation to the controller. The `SocketPollOperationInfo` hashdecl:

| Field         | Type                       | Description                                             |
|---------------|----------------------------|---------------------------------------------------------|
| `sock`        | `Socket`                   | Required. The socket to poll.                           |
| `spop`        | `AbstractPollOperation`    | Required. The poll operation to drive.                  |
| `poll_info`   | `*hash<SocketPollInfo>`    | Last poll info (normally omitted on first submit).      |
| `to`          | `date`                     | Timeout (default: 30s). Negative = no timeout.          |
| `owner`       | `string`                   | Required. Owner ID for `cancelByOwner()`.               |
| `other`       | `*hash<auto>`              | Free-form data returned with the result.                |
| `resultQueue` | `*Queue`                   | Optional shared result Queue; must not have a maximum size. |
| `stateQueue`  | `*Queue<hash<SocketPollStateInfo>>` | Optional Queue for the operation's state events (see [State Events](#state-events)); must not have a maximum size. |
| `notifyStates`| `*softlist<string>`        | The states to report on `stateQueue` (default: every change); requires `stateQueue`. |
| `key`         | `*string`                  | Optional custom cache key (default: `sock.uniqueHash()`). |
| `thread_key`  | `*string`                  | Accepted for source compatibility and ignored: an operation always runs on the I/O thread of its `sock` (see [I/O Thread Routing](#io-thread-routing)). |
| `has_on_complete` | `bool`                 | Forces `onComplete()` dispatch when the override cannot be detected. |

When the operation's class overrides `AbstractPollOperation::onComplete()`, the result is passed to it on a callback
dispatcher worker.  When `resultQueue` is provided, results are pushed to that Queue (as well).  Otherwise a new
Queue is created and returned.

No queue the controller pushes to may have a maximum size: `submit()` raises `ASYNC-IO-ERROR` for a `resultQueue`
or `stateQueue` created with one, as a push to a full Queue would block the I/O thread.

### State Events

A caller that has to wait for an operation to reach a state (for example a QUIC client that is ready for a request
once its handshake and HTTP/3 setup are done) must not poll `getState()`: that is a wait bounded by wall-clock time,
and it reads a field that the I/O thread writes without synchronization (`SocketQuicClientPollOperation::qcs_state`
is a plain enum).  It submits the operation with a `stateQueue` and blocks on that Queue instead; the events are
`hash<SocketPollStateInfo>` (`sock`, `spop`, `state`, `done`, `other`).

- **Where the state is read.**  After each `continuePoll()` call (a *step*), whatever its outcome (more polling,
  completion or an exception), on the thread that ran the step: the I/O thread reads `getStateImpl()` in Phase 2 for
  pure C++ operations; for Qore operations and C++ operations that need a worker (`needsWorkerDispatch()`), the
  `DT_CONTINUE_POLL` worker calls `getState()` right after `continuePoll()`, under the same
  `qore_continue_poll_lock`, and sends the string back in the `ContinuePollResult` command.  The state is therefore
  read on the thread that writes it, with no new lock and no change in the operation classes.  A field an operation
  also writes from another thread is read by its own `continuePoll()` on the I/O thread anyway, so this read adds no
  race of its own.
- **What is reported.**  The I/O thread keeps the state read after the previous step in the operation's `PollInfo`
  (`last_state`, `state_seen`): the first state read is always reported, a later one when it differs
  (`noteOperationState()`).  Changes within one step are merged into one.  With `notifyStates`, only changes into one
  of the given states are pushed; the comparison is with the last state *read*, so a state left and entered again is
  reported again.
- **The last event.**  Every submission ends with exactly one event with `done` set and the last state read (none if
  the operation ended before its first step): `deliverStateEnd()` is called by `doCancelIntern()` before it delivers
  the canceled result, and by `PollInfo::cleanup()` before the deliver-exactly-once backstop; `PollInfo::cleanup()`
  runs in Phase 3 and in the `ContinuePollResult` handler before the deferred result delivery.  An abandoned
  `SubmitOp` (`cleanupAbandonedCommand()`) pushes it before its canceled result.  `state_end_delivered` makes it
  exactly once.
- **Ordering.**  An operation's events are pushed by the I/O thread in step order, and all of them, the last one
  included, before its result is pushed or dispatched to `onComplete()`: the state of a step is noted in Phase 2 or
  in the `ContinuePollResult` handler before the result of that step is delivered, and the last event precedes the
  result on every path above.  A caller that received the result can drain the state Queue without blocking; a caller
  that received the last event gets the result from the result Queue.
- **Cost.**  Without a `stateQueue` the controller does not read the state at all (one null check per step).
- **References.**  An event references the operation, its pollable object and its `other` data.  The controller
  keeps the Queue's object as well as its private data and pushes each event with it, as `Queue::push()` does from
  Qore code, so the deterministic garbage collector sees the references held by the queued events: an operation that
  references its own state Queue (a member, or a callback's closure) and leaves events in it is part of a cycle
  that is collected once nothing outside the cycle references it.  Results are pushed to the result Queue the same
  way (`deliverResult()` with the Queue's object, which `PollInfo::queue_obj` holds next to the Queue): a result left
  in a Queue the operation references is collected likewise.
- **Constraints.**  The push never waits (the Queue has no maximum size).  An exception from a Qore `getState()` ends
  the operation with that exception.  An operation whose `continuePoll()` runs in C++ on the I/O thread cannot have a
  `getState()` implemented in Qore (a Qore subclass override, or a `DelegatingPollOperation` around such an
  operation): `submit()` rejects it with a `stateQueue`, as Qore code does not run on the I/O thread.  A
  `DelegatingPollOperation` around a C++ operation reads the inner state with `getStateImpl()`, without a Qore
  method call.
- **Resubmission.**  A new submission of the same operation object has a new `PollInfo` and reports its first step
  again; a submission replaced by another one with the same key ends with its last event.

The `replace` flag allows replacing an existing operation on the same key (used for connection
re-polling patterns like HTTP/2 persistent connections).  Keys are looked up in the cache of the operation's I/O
thread, so an operation replaces one with the same key on the same I/O object; operations with the same key on
different sockets can coexist on different I/O threads.

### exec()

```qore
hash<SocketPollResultInfo> exec(hash<SocketPollOperationInfo> info, *bool replace)
```

Blocking variant of `submit()`. Submits the operation and waits for the result via `Queue::get()`.
Cannot be used with callback mode.

### wake()

```qore
wake()
```

Sends a `Wake` command to the I/O thread, causing it to re-evaluate poll state. Used primarily
for HTTP/2 frame flushing when handler threads queue outbound frames while the I/O thread is
blocked in `poll()`.

### cancelByOwner()

```qore
int cancelByOwner(string owner)
```

Cancels all operations belonging to the given owner. Returns the number of operations canceled.
Blocks until all cancellations are complete (uses a Condition variable to synchronize with the
I/O thread). Used for bulk cleanup during shutdown (e.g., connection manager `closeAll()`).

### waitForProcessing()

```qore
bool waitForProcessing(*timeout to)
```

Blocks until the I/O threads have processed (taken into their Phase 1 cache snapshot) every operation submitted to
them before the call. Returns `True` if all of it has been processed, and `False` if the timeout expired or if the
result cannot change any more: work of the call was abandoned, or belongs to an I/O thread whose start failed. Whether
an I/O thread runs does not decide the result: a thread that stopped when it was idle processed its work.

This provides a stronger guarantee than `waitReady()`: not only is the I/O thread running,
but it has actually polled all pending operations at least once. This is critical for test
and setup code where clients connect immediately after submitting accept operations — using
`waitReady()` alone allows a race where the I/O thread is running but hasn't yet entered
its poll loop with the new operations, causing clients to connect before the server is
listening.

**Mechanism**: `submit()` increments the target thread's `submit_seq` under the controller lock. At the end of
Phase 1, the I/O thread sets its `processed_seq` to its `submit_seq` and broadcasts `processed_cond`.
`waitForProcessing()` takes a `ProcessingSnapshot` under the lock: for each thread, its `submit_seq` as the target
(or, for sandboxed code, the sequence number of its application's last submission to the thread). Each target is
pending until it is decided:

- **Processed** when the thread's `processed_seq` reaches it (`processingDone()` marks it, so that a later end of the
  thread's run does not undo it).
- **Decided at the end of a run**: a run of an I/O thread ends with its counters reset (or with work abandoned), so the
  counters can no longer decide the targets that the run had. While a call waits, its snapshot is registered with the
  controller (`processing_waiters`, `ProcessingWaitRegistration`), and `resolveProcessingTargets()` decides its pending
  targets on the thread at the end of the run, under the lock: a target that `processed_seq` reached is processed;
  the rest was abandoned if the run abandoned work, and processed otherwise (a run that abandons nothing ends with its
  work processed: an idle thread stops only when it has none). A run abandons work when, as it stops, it cancels
  timers or operations that it had admitted (also the operations that a `Quit` command cancels, and the submissions
  that follow `Quit` in its batch), or drops submissions at shutdown. `stop()` decides the targets of the
  submissions kept for a thread that it releases (abandoned), and `setMaxIoThreads()` those of the contexts that it
  replaces, so no snapshot refers to a replaced context. A run whose kept submissions the next run processes with the
  same counters does not end for its targets, unless it abandoned other work.
- **Pending on a thread that is not running**: work kept for a stopped thread is processed when the thread is started
  (a submission and the end of a run start it with the lock released in between), so the call waits; the result is
  final only if the start failed (`IoThreadContext::start_failed`, set for every thread that is not running when a
  start fails, and cleared when the thread starts). The caller of `exec()` whose submission is kept there gets the
  error of the start and takes its submission back, as nothing else would end its wait
  (`noteIoThreadStartFailed()`); a submission of `submit()` stays kept for the next start.

An abandoned target is decided per thread: work of the call that was processed stays processed, but a target that was
not reached when the run ended with work abandoned is abandoned even if the work abandoned was submitted by another
caller, as the counters do not say which operations a target covers.

**Edge case**: If called before any `submit()`, both counters are 0 and it returns `True` immediately. This is correct
— there is nothing to wait for.

### flushCallbacks() and waitOutsideCallback()

`flushCallbacks()` (`QoreCallDispatcher::waitForIdle()`) waits until no callback item is queued and no worker runs
one, in both lanes at one moment (see [Two lanes](#two-lanes)), with three exceptions, all of callbacks that cannot
end before the flush returns:

- the callback of the calling worker, when a callback flushes (qore#6508);
- for a callback caller, the callbacks of the other workers of its lane that flush at the same time
  (`callback_idle_waiters`, qore#7509);
- for the thread that a callback names in `AsyncIoController::waitOutsideCallback()`, that callback while it waits
  (`outside_waits`, qore#8182).

`waitOutsideCallback(flusher_tid, code)` lets a callback wait for work of another thread that flushes the callbacks:
the destructor of an `HttpAsyncSocketIoController` or an `HttpServer` that runs in a callback while another thread
stops it must not return before that stop has ended (the object's members are freed when it returns), and the stop
flushes the callbacks.  While the code runs, the worker has an entry in `outside_waits` (the flushing thread, the
owner of its item from the thread-local `counted_callback_owner`, set with `counted_callback_dispatcher`, and a
`flushing` count); `waitForIdle()` called by that thread subtracts it from the callbacks that it waits for, and
`waitForOwnerIdle()` called by that thread for that owner from `active_per_owner`.  The flushes of every other thread
still wait for the callback: an exemption from every flush let another teardown (a stop of another server, a
`removeListener()` or the destruction of a connection manager for the callback's owner) return while the callback was
suspended, and the callback resumed into what that teardown had freed.  The controller's `joinStop()` names the thread
of the stop that runs (`stop_tid`), `HttpServer` the thread of its `runStop()` (`stop_tid`, known once the stop runs;
`stopNoWait()` starts it in a thread of its own, which has flushed nothing before).

A callback that flushes while it waits counts as a callback that flushes (`callback_idle_waiters`, qore#7509) as
before; its entries are marked `flushing`, so that a callback caller that its entries name does not subtract it twice
(`outsideWaitsLocked(tid, own)`).  Each change of the list broadcasts `idle_cond` and `owner_idle_cond`, and so does a
decrement of `active_per_owner` while the list is not empty (`decOwnerActiveLocked()`), as the flushes of the owner may
then wait only for exempt callbacks.  A nested call for the same thread adds no entry, one for another thread adds one
(thread-local `outside_wait_stack`); a guard removes the entry on every exit (an exception, a cancellation), not in a
child that the code forked; outside a callback, and for the calling thread itself, the code is just called.
`waitForProgramIdle()` (Program teardown) is not affected: it still waits for a Program's callbacks.  The builtin
requires `THREAD_CONTROL` (`MODULE_OWNED`): restricted code cannot exempt its callbacks from the flushes of other code.

The exemption is per thread, not per teardown: code that F runs (a stop hook, a log appender, a destructor that the
stop runs) and that flushes for another teardown also skips the callback.  The thread is identified by its TID only:
if F ends between waking the callback and the end of its wait, and a new thread gets the same TID, a flush of the new
thread can skip the callback in that moment (a per-thread generation would close it; there is none to pair the TID
with).  The builtin rejects a `flusher_tid` that is not positive or does not fit an `int`, which would be truncated
to another thread's TID.

What remains: a callback that waits for the work of thread F is still waited for by a flush of another thread that F
waits for (F joins a stop in another thread, or waits for a callback that flushes while the callback waits for F), so
these wait for each other, as every such wait did before qore#8182.  The cost for F is the flush guarantee: the
callback counts as done for F and resumes after F's flush has returned, which is sound only when the wait ends once F's
work no longer uses what the callback goes on to use; `joinStop()` waits for `stop_running` to be cleared, which the
stop does as its last access to the controller, and `HttpServer` for `stopping` to be cleared at the end of
`runStop()`.

### cancel() / cancelByKey()

Cancel a single operation by socket unique hash or custom key.

An operation's I/O thread follows its socket, not its key, so with several I/O threads `cancelByKey()` sends the
Cancel to every live I/O thread and waits on a shared completion until all of them have processed it.  Called
from an I/O thread, it cancels an operation in the calling thread's own cache directly and only queues the Cancel
for the other threads (see [I/O threads never wait for each other](#io-threads-never-wait-for-each-other)).

### I/O Thread Routing

The I/O thread of an operation is chosen by the route key of its `sock` (`AsyncIoControllerPriv::getRouteKey()`),
hashed over the I/O threads (`AsyncIoControllerPriv::getThreadIndex()`): normally the I/O identity hash of the object
(`AbstractPollableIoObjectBase::getIoIdentityHash()`).  Routing by the socket keeps a socket, its TLS state and its
HTTP/2 or QUIC session on one thread: a connection's long-lived operation and the short operations that synchronous
Socket calls run on the controller for the same socket (each with its own cache key) all run on that thread, and
wakes for the socket reach it.  Routing by the cache key would spread them over threads, so that one thread used
the socket while another one ran a synchronous call on it, and wakes went to the wrong thread.

There is no exception: the route depends only on the socket, so all operations on one socket run on one thread in
the order the thread processes them.  The `thread_key` of `SocketPollOperationInfo` is accepted for source
compatibility and ignored; it used to route an operation by a caller-chosen key, which could put it on another
thread than the other operations on its socket.

- **Socket wrappers**: C++ socket methods run controller-backed calls through lightweight wrappers
  (`QoreSocketControllerPollable`, `Http2SocketControllerPollable`) whose identity is that of the
  `qore_socket_private`, not that of the Socket object.  A Socket object stores its own identity in
  `qore_socket_private::async_io_route_key` when it is created; the wrappers are `AsyncIoRoutedPollable` objects
  whose route key (`getAsyncIoRouteKey()`) is that key, so their operations run on the I/O thread of the socket's
  other operations.  Closes from a wrapper and the HTTP/2 data wake (`qore_socket_wake_async_controller()`) use the
  same key.
- **`Socket::poll()`** submits one readiness operation per socket and event, each on the thread of its socket, and
  waits until each of those threads has processed its operations (`waitForProcessing()` with the thread indexes
  that `submit()` returns) before it arms them.
- **Results of worker-dispatched `continuePoll()` calls** carry the index of the I/O thread that dispatched them
  (`AsyncWorkItem::thread_idx`) and return to that thread; the operation key does not identify it.
- **Submits from an I/O thread** go straight into the cache only when the calling thread is the operation's own I/O
  thread of the same controller (`ownIoThreadIndex()`); any other thread, including another I/O thread, sends a
  SubmitOp command.
- **Controller timers** are spread over the I/O threads by timer ID; `cancelTimer()` finds the same thread, as the
  thread count cannot change while an I/O thread runs.
- **Wakes** (`wakeSocket()`) go to the thread recorded in `sock_to_thread` for the socket hash, or without a record
  to the thread the hash routes to. `wakeSocket()` never throws, and its wake is not lost: without memory to queue
  or record it, the thread runs all of its operations again (`IoThreadContext::wakeAll()`), and a caller without
  memory for the hash wakes the sockets of all threads (`wakeAllSockets()`).
- **Cancels and closes of a socket** (`cancel()`, `cancelAndClose()`, `close()`, and the wake after the close,
  `wakeSocketAfterClose()`) ask only the threads that can run the socket's operations
  (`AsyncIoControllerPriv::getSocketThreadIndexes()`: the thread recorded in `sock_to_thread` and the thread of the
  socket's route key), not every I/O thread.  They asked all of them, and `close()` waited for all of them, so each
  close of a socket woke every I/O thread and its cost grew with the number of I/O threads: a single-threaded
  `Socket` accept/recv/send/close loop spent most of its CPU in the I/O threads, none of which had work for the
  socket (measured: about 40% less CPU per request on a Linux x86_64 release build with 8 I/O threads).
  `cancelBySocketHash()` without targets still asks every thread, for a caller that has only the hash.
- **A close that is not called on an I/O thread, for a socket with one candidate thread** (the thread recorded in
  `sock_to_thread` is also the thread of the route key, or there is no record), is one command,
  `CancelAndCloseSocket`, to that thread (`AsyncIoControllerPriv::cancelAndCloseOnThread()`), with one wait.  It used
  to be a cancel command with a wait for its barrier and then a `CloseSocket` command with a second wait.  The thread
  cancels the socket's operations and, when no worker `continuePoll()` of them is still running, closes the socket at
  once.  Otherwise the close is parked with the barrier (`PendingSocketCancel::closes`) and `completePendingSocketCancel()`
  runs it when the last of those calls has returned, so a descriptor is never closed under a running worker, as with the
  two commands.  A socket with two candidate threads, a close during teardown, and a close from an I/O thread keep the
  two steps.

### Timeout Heap

Each I/O thread keeps the deadlines of its operations in a min-heap (`IoThreadContext::timeout_heap`) of
`{deadline, operation ID}` entries (see [Operation IDs](#operation-ids)): the operation timeout (`PollInfo::timeout_date_us`, armed when the operation is first
polled) and the protocol-level poll timeout (`PollInfo::poll_timeout_deadline_us`, from a `poll_timeout_ms` in the
poll info, used by QUIC timers and heartbeats).  Phase 1 Step C pops the entries that are due and decides from the
operation's current deadlines whether it timed out, its protocol timer fired, or the entry is stale.

- **One entry per operation**: `armTimeoutHeap()` pushes an entry only for a deadline earlier than the operation's
  earliest entry already in the heap (`PollInfo::heap_deadline_us`); an entry popped before the operation's current
  deadline re-arms that deadline.  Every continuePoll() result re-arms the deadlines, which used to push an entry
  - with a copy of the key - each time, so an operation with a 30 s timeout added one entry per I/O event.
- **Compaction**: entries are removed lazily, so a finished operation leaves its entry until it reaches the top.
  When the heap holds more than `2 * cache.size() + TIMEOUT_HEAP_COMPACT_SLACK` entries, it is rebuilt from the cache
  with the entry of each operation that has a deadline armed.  An operation queued for continuePoll() at that point
  has none and is re-armed with its result, so no deadline is lost.
- **A hint of 0 is due now**: a `poll_timeout_ms` of 0 or less arms the protocol-level deadline at the current time
  (`getPollTimeoutDeadline()`), so Step C of the next iteration continues the operation even if no I/O event arrives
  for it.  An operation returns 0 when its own deadline expires while its continuePoll() runs - a QUIC handshake
  deadline (`clampPollTimeoutToDeadline()`), the HTTP/1 and HTTP/2 connect deadlines - or to be continued at once
  (the QUIC packet budget).  A hint of 0 used to make the I/O thread poll its event loop once without blocking and
  drop the deadline, so such an operation was continued only by an I/O event: a QUIC handshake with a silent peer
  was never timed out, and the happy-eyeballs race of HttpClientIo.qtest's "async HE waits for HTTP/3 after a refused
  TCP connection" never ended (`AsyncIoZeroPollHintTest` in the C++ unit tests and
  `examples/test/qlib/AsyncSocketIo/AsyncIoTimeoutHeap.qtest` check both result paths).
- `getInfo()` reports each thread's heap size (`threads[].timeouts`).
- **Waits are never shorter than the time to the next timer**: `QoreEventLoop::poll()` keeps the wait in
  microseconds and waits with the resolution the system provides - `kevent()`'s timespec on macOS, `epoll_pwait2()`
  on Linux 5.11 and later (the raw system call where the C library has no wrapper, as with musl), `ppoll()` for the
  `poll()` fallback, `nanosleep()` for a loop with timers only - and rounds up to whole milliseconds only where
  nothing finer exists (`epoll_wait()` before Linux 5.11).  It used to round the time to the earliest timer down to
  whole milliseconds, so a timer due in less than a millisecond made the wait 0 and the I/O thread polled without
  blocking until it was due (thousands of polls for one timer), and a wait of 1.5 ms ended 0.5 ms early and did the
  same; `ut_event_loop_sub_ms_timer_wakeups` in the C++ unit tests counts the polls that return no event before a
  timer's.

### Operation IDs

The operation cache of an I/O thread (`IoThreadContext::cache`, an `OpCache`) gives each operation an integer ID
when it is inserted, and keeps an index by ID next to the map by cache key.  The I/O loop refers to operations by ID
only: Phase 1 queues them by ID, Phase 2 and Phase 3 look them up again by ID, the timeout heap, the list of new
operations and the per-iteration ready events of extra fds hold IDs, and the event loop registrations of an operation
(`registered_sockets`, `key_events`, `key_extra_fds`, `extra_fd_to_key_events`, and the per-socket sets of
`sock_hash_to_ops`) are made for its ID.  A lookup hashes an integer instead of a key string, and no copy of a key or
owner is made per I/O event.  The key is kept for the APIs that take one (`submit()`, `cancelByKey()`, commands) and
for diagnostics (`getInfo()`, traces).

- **IDs are not reused**, so a lookup by ID never finds another operation that took over the key of a removed one:
  Phase 2 skips, and Phase 3 drops the result of, an operation that an earlier `continuePoll()` in the batch removed
  or replaced with another poll operation (the key-based lookups applied that result to the replacing operation).
- **An operation that replaces itself keeps its ID** (`OpCache::emplaceWithId()`): the same poll operation submitted
  again for its key, and a direct submit with `replace` on the I/O thread, keep the event loop registrations of the
  replaced entry, as they did when the registrations were made for the key.  A different poll operation submitted
  for the key through a command has its predecessor's registrations released first and gets a new ID.
- **An operation never leaves the cache with a registration**; see "An operation's registrations" below.
- `OpCache::erase()` finds the ID of an entry by its node, so an entry whose `PollInfo` was reset before it is removed
  (as several removal paths do) leaves no stale index entry.
- **A step run on a callback worker is identified by its operation's ID**: the `DT_CONTINUE_POLL` item and the
  `ContinuePollResult` command carry the ID, and the result is applied to the operation with that ID, or delivers the
  deferred cancellation in `pending_aborts` (keyed by ID).  It was found by its key, so an operation that replaced
  another one while the replaced one's step was in flight received the replaced one's result (a completion it never
  reached, or another operation's poll info).
- **An operation replaced while its step is in flight is canceled when the step returns**, as a Cancel does: a
  different poll operation submitted for the key moves the replaced one to `pending_aborts` instead of calling its
  `abort()` concurrently with its `continuePoll()`, and gets a new ID (the direct submit on the I/O thread too, which
  otherwise keeps the replaced ID).  The same poll operation submitted again while its step is in flight keeps its ID
  and is marked in flight, so no second step of it is dispatched before the first one returns; the step's result is
  the new submission's.  `asyncio_replace_in_flight.qtest` replaces an operation whose step blocks until the test
  releases it.

### An operation's registrations

The invariant, whose source of truth is `AsyncIoControllerPriv::retireOp()`: **an operation never leaves the cache with
a registration in the event loop**, neither of its socket nor of an extra fd.  Registrations are made for the
operation's ID, which no later operation has, and they are level-triggered.  Nothing runs for the event of a registration
left behind, so a descriptor that stays ready makes the I/O thread poll, discard the event and poll again at 100% CPU, and
the registration's hold keeps the descriptor open for as long as the thread runs.  This happened: the CancelOwner and
CancelByProgram commands removed only the socket registration of an operation, and a connection attempt of happy
eyeballs left behind by a canceled connect, whose peer later closed it, was write-ready in `CLOSE_WAIT` for hours.

- **One path out.** Every path that ends an operation uses `retireOp()` (`unregisterOp()`, then
  `IoThreadContext::takeUnregisteredOp()`).  A finished operation that is still processed in place calls
  `unregisterOp()` first and is removed with `IoThreadContext::removeUnregisteredOp()`.  `OpCache::erase()` and `eraseId()`
  are private to `IoThreadContext`, so another path does not compile, and removing an operation with registrations fails
  an assertion.
- **The exceptions.** An operation replaced at once by one that keeps its ID (`takeOpKeepingId()`; see above) keeps what
  is registered for the ID.  The cancels of a thread that is not running find nothing to remove: an exiting I/O thread
  removes all of its registrations.
- **A step on a worker.** While a callback worker runs a step of an operation, `unregisterOp()` has removed its socket and
  its extra fds: the I/O thread cannot run the operation for an event meanwhile, so a ready descriptor would make it spin
  until the step returns.  The step's result registers what the operation waits for again.  An owned extra fd that the
  step gives up is closed at once then, with no registration left to hold it.
- **A deleted object.** `IoThreadContext::registered_hashes` records the hash each operation's socket is registered under,
  because a deleted object has no private data to ask: without it, the registration of the object's descriptor stayed.
- **The backstop.** The events of a poll are read right after it, before anything can change the registrations, so an event
  for a registration that no operation in the cache or known socket has is never a late event of an operation that has
  just left: it is a registration that was left behind.  Discarding it would mean a spin, so
  `removeOrphanRegistration()` removes it with the hold of its descriptor, logs it once at debug level and counts it in
  `orphan_registrations`.  A registration of a running operation is never removed this way.

A submit made on the I/O thread (a `continuePoll()` in Phase 2) queues the new operation in `new_entry_ids`, for which no
event comes, so the thread does not block in its poll while the list has entries: before, the operation's first step
waited for the next unrelated event, or forever.  The result of an operation that another step of the same batch canceled or
replaced is dropped in Phase 3 and its hashes are cleared (`runDirectReplaceExtraFd()` covers both).

`AsyncIoController::getInfo()` reports per I/O thread `extra_fds` (the extra fds registered now) and
`orphan_registrations` (not 0 only if a retire path has a defect).  Tests: `asyncio_extra_fd_retire.qtest`, and
`runCanceledExtraFd()`, `runWorkerStepExtraFd()`, `runDirectReplaceExtraFd()` and `runOrphanRegistrations()` in
`AsyncIoDescriptorHoldTest` and
`runDeletedObject()` in `AsyncIoClosedPollableTest`, which read the same counters, so they need no timing.

### Poll Info Reuse

A C++ operation's `continuePoll()` returns a new `SocketPollInfo` hash for every I/O event it waits for, which
replaces the operation's previous one (`PollInfo::poll_info`) in Phase 3.  Creating the hash and releasing the
previous one allocated and freed the hash and its members on every event, which for small HTTP/2 requests took about
a tenth of the I/O thread.  Phase 2 therefore lends the previous hash to the call (`SocketPollInfoLender`): when
nothing but the operation references it and it is a `SocketPollInfo` hash, it is moved out of the operation, and
`SocketPollOperationBase::getSocketPollInfoHash()` takes it and sets its members as a new hash has them (the events,
the operation's socket, the extra fds if any, no poll timeout) instead of creating one.  A hash that the call does
not take is released when the call returns, as Phase 3 would have released it; the operation's poll info is replaced
or the operation finishes after every such call, so nothing reads it in between.  A hash that anything else
references - one passed to `submit()` that the caller still holds, for example - is never lent, and calls outside
the I/O thread's Phase 2 (Qore-language operations on workers, `continuePoll()` called by a program) always get a new
hash.

### I/O threads never wait for each other

An I/O thread must never block waiting for another I/O thread: two I/O threads waiting for each other would
deadlock, and every socket on a waiting thread stalls meanwhile.  When `cancelByKey()`, `cancelByOwner()` or
`cancel()` / `close()` of a socket (`cancelBySocketHash()`) is called on an I/O thread, the calling thread's own
operations are canceled directly and the other threads get their commands without a waiter, so the returned count
only includes the calling thread's operations.  A close from an I/O thread is queued to the socket's thread after
those commands (`closeSocketOnController()`), so it runs after the cancellation on that thread.

### Stopping I/O threads

I/O threads stop independently (autostop when idle, or a `Quit` command), so one thread stops while others run or
stop themselves.  The stop state is therefore per thread (`IoThreadContext`, guarded by `m`); nothing a stopping
thread does may change another thread's state:

- `exiting` is set when the thread decides to stop and cleared when it has stopped (`tid = 0`).  `startIntern()` waits
  until no thread is stopping before it starts the stopped ones; a submit or timer for a stopping thread restarts it
  that way.
- `commands_closed` is set when the stopping thread has drained its command queue for the last time and moved its
  cache to the operations it cancels on exit, and cleared when it is started again.  A command pushed from then on
  would never be processed, and a caller waiting for it would wait forever.
- The fan-outs (`cancelByOwner()`, `cancelByProgram()`, `cancelByKey()`, `cancelSocket()`, `getInfo()`,
  `cancelTimer()` and the `Quit` of `stop()`) send their command to the threads that read commands
  (`readsCommands()`: `tid && !commands_closed`) and walk the cache of the others under `m` (empty for a closed
  thread, whose operations its exit cleanup cancels).  A stopping thread that has not drained its queue yet still
  completes the commands pushed to it then.
- A stopped thread resets its own sequence counters only, and `ready_flag` is cleared only when the last thread stops.

These used to be controller-wide: a single `io_exiting` flag gated every fan-out, so while one thread stopped,
`cancelByOwner()` canceled nothing on the running threads; and the thread that finished stopping cleared it and reset
every thread's sequence counters, so a fan-out then sent its command to another thread past its last drain, where it
stayed forever, with `cancelByOwner()` waiting for it (a hung `quic_comprehensive_test` on canoe).
`AsyncIoStoppingThreadTest` in the C++ unit tests holds a thread after its last drain with a debug hook
(`dbg_hold_after_drain`) to check both cases.

### A socket closed while an I/O call uses it

Not every close of a socket is ordered with its I/O calls.  The `abort()` of a poll operation closes the socket on
the thread that calls it, which can be a callback worker running %Qore code (`Http2PollOperation::abort()` in
HttpServerAsyncIo, for example) while the socket's I/O thread sends HTTP/2 frames for another operation; an HTTP/2
client abort on the I/O thread and a close by an application thread do the same.  `close_m` serializes the closers
with each other, not with the I/O calls, so a close can happen at any point of an I/O call on another thread:

- every I/O call takes a `qore_socket_private::IoUseHelper` before it uses the socket's descriptor or its TLS
  connection, and uses them only through it (`getDescriptor()`, `getSsl()`).  It is taken with `close_m` held, so it
  has the descriptor and the TLS connection of one open connection, or neither if the socket was closed;
- the close shuts the descriptor down at once, which makes the I/O call fail, but the descriptor is closed by the
  last I/O call using it (`SharedDescriptor`): the system gives the lowest free number to the next socket or file
  opened by any thread, so a call still using a closed descriptor's number could read from or write to another
  connection;
- the TLS connection (`SSLSocketHelper`) is reference counted with an atomic count, and the I/O call holds a
  reference, so it is freed by its last holder.  The close calls `SSL_shutdown()` only when no other thread holds the
  connection, as the calls of one SSL object must not run concurrently; the descriptor is already shut down, so the
  close notification could not be sent anyway;
- other uses of the TLS connection (the cipher, ALPN, `pending()` in `hasPendingData()`) take a reference with
  `qore_socket_private::getSsl()`;
- the descriptor number itself (`qore_socket_private::sock`) is atomic: it is read without a lock, for example by
  `Socket::isOpen()`, while the close sets it with `close_m` held.

Before this, the I/O call read the connection before taking its reference and the count was not atomic, so a close
could free the connection under the call (an assertion failure in `SSLSocketHelper::sslError()` in debug builds, a
use-after-free in release builds).  The debug-only `dbg_close_socket_at_next_ssl_io()` builtin closes a socket from
another thread at the start of its next SSL I/O call; see
`examples/test/qore/classes/Socket/ssl-close-during-io.qtest` and the `ut_socket_close_during_io_keeps_descriptor`
unit test in `lib/ql_debug.cpp`.

### A socket closed while the I/O thread registers its descriptor

The I/O thread registers a socket's descriptor with its event queue (kqueue on macOS, epoll on Linux) when an
operation on the socket starts waiting for I/O, and changes the registration when the events it waits for change.
The `abort()` of a poll operation closes the socket on the thread that calls it, for example in the destructor of an
`HttpRequestPollOperation`, so a close can run at the same time as the registration.

On macOS that race can hang the process for good.  `kevent()` takes a reference to the descriptor before it attaches
the registration (a knote) and gives it to the knote; `close()` first removes the descriptor's knotes and then waits
for the other references to be released (`fileproc_drain()`, wait channel `fpdrain`, uninterruptible, no timeout).
A knote attached between those two steps keeps its reference until it is deleted or its kqueue is closed: the
close waits forever, the process ignores `SIGKILL`, and it stays a zombie in `close()` until the machine restarts.
In the hang that was seen, the I/O thread that would have deleted the registration also waited for the socket's lock,
which the closing `abort()` held.  This is how `HttpAsyncRequestTest.qtest` hung (kernel stack `close` -> `fileproc_drain` -> `msleep`
-> `lck_mtx_sleep`; XNU `bsd/kern/kern_event.c` `kevent_register()` / `kq_add_knote()`, `bsd/kern/kern_descrip.c`
`fp_close_and_unlock()` / `fileproc_drain()`).  Linux's `close()` does not wait for epoll, so it does not hang, but a
descriptor number registered after its close can belong to another connection there as well.

A descriptor can be registered for more than one object in one event loop: a socket and a controller wrapper of it
have I/O identities of their own, `Socket::poll()` polls a pollable implemented in %Qore or an extra fd by number, and
an operation's extra fd can be another object's descriptor.  The event loop therefore keeps each registration of a
descriptor separately (`QoreEventLoop::addRegistration()`, by key): the descriptor is polled for the union of their
events, `poll()` reports each registration's events with its key and user data, and removing a registration polls
the descriptor for the events of the others, removing it from the system only with the last one.  The controller
gives each socket hash its own key (`IoThreadContext::reg_keys`) and each operation's extra fd the key
`op_id | ExtraRegKeyBit`, and delivers an event to the socket or the operation its key names.  Before, the loop kept
one registration per descriptor: the second replaced the first, so one object got no events, and removing either
removed the descriptor for both (`runSharedRegistration()` in `AsyncIoDescriptorHoldTest`).  An exiting I/O thread
removes its registrations, as the loop outlives the thread's run.

The I/O thread therefore holds a descriptor open for as long as it has it registered: `addSocketFd()` takes a hold
with `AbstractPollableIoObjectBase::holdPollableDescriptor()` before it adds the descriptor to the event queue and keeps
it in `IoThreadContext::fd_holds`, and `eraseRegisteredFd()` releases it after `releaseFdIfOwner()` has removed the
descriptor from the queue.  The holds are kept by registration (the hash of the registered object), not by
descriptor: one descriptor can be registered for more than one object, such as a socket and a controller wrapper of
it, or a number that `Socket::poll()` polls for a pollable implemented in %Qore or for an extra fd, and such a
registration, which has no hold, must not release the hold of the owner's registration (`runSharedDescriptor()` in
`AsyncIoDescriptorHoldTest`).  An exiting I/O thread releases the holds of all its registrations.  Every registration, change of the registered events and removal (`EV_ADD`, `EPOLL_CTL_MOD`,
`EPOLL_CTL_DEL`, ...) thus acts on the object's own descriptor, and the number cannot be given to another object
before the descriptor has been removed: a close made by any thread meanwhile closes the object for its users and
shuts the descriptor down, which wakes the operations waiting on it, and the descriptor is closed when the hold is
released.  An operation that runs after the close finds the object without a descriptor, so the registration is
removed (with the kernel call, on the still open descriptor) and the hold released; the descriptor never stays
registered without a hold, so no level-triggered event of a shut-down descriptor can wake the I/O thread over and
over.  When the object was closed after its descriptor was read, `holdPollableDescriptor()` fails, the descriptor is
not registered and the object's operations run again and see the close.  When it was closed before its descriptor was
read, by a thread that closed it without the controller (a module's object closed through the module's own API, such
as an SSH disconnect), the object has no descriptor: no event can come for it, and nothing else would continue the
operations waiting for it before their timeout, so `updateEventLoopRegistration()` and `applyEventUnion()` make them
run again too.  An operation that waits for the closed object again
(`PollInfo::descriptorless_waits`) would only run again and again; the next time it runs, it ends with
`SOCKET-CLOSED` instead (`makeDescriptorlessWaitException()`), and its next wait is always registered in full, so the
fast path of Phase 3 cannot skip the check.  An operation that waits only for its extra fds or its poll timeout while
its object has no descriptor (a connection that resolves its host name) reports no events for the object and is not
affected.  `AsyncIoClosedPollableTest` in the C++ unit tests closes a module-style pollable before its first
registration, before a registration made again, and before a registration that another operation shares, and runs
operations on the I/O thread and on a worker that see the close or wait for the closed object again.

The controller uses its `QoreEventLoop` on one thread, without a lock.  The Qore class `EventLoop` can be used by
several threads: `EventLoopPriv` holds its lock for each call and polls the native loop only without a wait.  A thread
that has to wait does so without the lock, for the descriptors of `QoreEventLoop::getWaitDescriptors()` and a notifier
of its own, which other threads notify when they add something or delete the loop, and then looks again.  The events are
therefore always those of the current registrations, also when a descriptor was closed and its number reused during the
wait.  The poll takes references to the objects before it releases the lock, and no reference is released with the lock
held, as the destructor of an object runs any code (qore#9678).  A poll that waits therefore makes at least three system
calls (a native poll without a wait, the wait, and a native poll for the events) instead of one; a poll that times out
makes the first two, and a poll that finds events, or that does not wait, still makes one.

The HTTP/2 and HTTP/3 server operations release no reference to a Queue or a notifier registered with them while they
hold a lock (qore#9678): the references that leave the operation's maps are collected
(`Http2PollOperationPriv::ReleasedRegistrations`, `Http3QueueRefList`) and released after its locks, as a destructor
can call the operation.  The same applies to what the methods for handler threads replace: the inner operation, which
can be of a Qore subclass or hold the InputStream of a response body, and the request (`ReplacedRefs`).  Each registration
has references of its own, also if a Queue is registered twice.  A Queue
that is deleted while it is registered stays registered until its registration ends as that of any other Queue does:
what would be pushed to it, the data and the end of the stream, is discarded, and neither the stream nor the
connection is reset.  What the listener of such a stream is told differs: the HTTP/2 operation, which moves the data
from the stream to the Queue itself, notifies it of discarded data and of the end of the stream; the HTTP/3 operation
asks the Queue, and a deleted Queue has no values, so its data and the reset of its stream by the client cause no
notification; the listener is notified when the stream's registration is released (the session closes or gives up the
stream's records, or a drain ends the tunnel) and when the whole operation closes.  A listener must therefore not take
a notification for data in its Queue.

The rule that I/O threads run no Qore code is not kept in one respect: if such an operation has the last reference to
a registered object when it releases it on the I/O thread, the destructor runs there, without the operation's locks.
The HTTP/2 operation releases a Queue or a notifier there when its registration ends (the stream or the connection
ends, the request body exceeds its limit, or a drain ends the tunnel) or is replaced, a stream of a persistent session
is reset, or the controller aborts the operation; the HTTP/3 operation releases the Queues of persistent sessions
there when the controller aborts it.  Such a destructor must not wait for a lock that a caller of
`AsyncIoController::exec()` can hold, as an interrupted call waits for the I/O thread, and, if that thread is stopping,
for all the operations that it cancels then; the code that registers the objects should keep a reference.

Socket objects, the controller's socket wrappers and `QoreSocket::holdDescriptor()` implement the hold with
`qore_socket_private::DescriptorHold`, a reference to the socket's `SharedDescriptor` like the one an I/O call takes
(`IoUseHelper`): `close_and_reset_locked()` then sets `close_on_release`, and the last reference closes the
descriptor.  A descriptor that `replaceDescriptor()` replaces (a QUIC connection migration) is closed by its last
hold too.  Event notifiers keep the descriptor they are polled with in a reference that `closeFd()` releases (the
Qore object can be destroyed while an operation waits on it).  File objects use the default implementation, which
takes no hold: `File::close()` fails while a non-blocking operation runs.  The extra descriptors of an operation
(`extra_fds`) are registered by number, and held when their owner made them owned descriptors (see below).  A
pollable object implemented in Qore or in a module that implements only
`AbstractPollableIoObject::getPollableDescriptor()` is polled by number as well; a module whose pollable descriptor
can be closed while an operation uses it implements the C++ base class and `holdPollableDescriptor()`, for example
with `QoreSocket::holdDescriptor()`.

The extra fds that their owner closes while an operation can still have them registered are owned descriptors
(`qore_owned_descriptor_create()`, a `QoreSharedDescriptor` in a registry by number): the connection attempts of
happy eyeballs (`SocketConnectInetHappyEyeballsPollState`) and the sockets of the c-ares channels of the resolvers,
which make them with their own socket functions (`QoreCaresSockets`, `ares_set_socket_functions_ex()`).
`updateExtraFds()` takes a hold of an owned descriptor (`qore_owned_descriptor_hold()`) before it registers it, kept
in `IoThreadContext::extra_fd_holds` until the registration is removed; the owner gives the descriptor up with
`qore_owned_descriptor_release()`, which closes it now, or with the last hold.  A connection attempt that becomes the
socket's descriptor is handed over to the socket (`qore_owned_descriptor_adopt()`, `setDescriptor()`,
`replaceDescriptor()`), whose `shared_fd` it becomes, so the holds count as uses of it and a close of the socket defers
its close (`runOwnedExtraFd()` in `AsyncIoDescriptorHoldTest`, `QoreCaresSocketsTest`).  An extra fd that the event
loop refuses (a descriptor that epoll cannot wait for, or a number that a close and a reuse gave to such a file) is
not waited for: `updateExtraFds()` removes any registration of the operation's for it and releases its hold
(`runRefusedExtraFd()`).

%Qore's own connect operations read these descriptors and the state's timers from the happy-eyeballs state directly
(`getExtraFds()`, `getPollTimeoutMs()`, `getPrimaryPollEvents()`).  A module's operation that makes a connection with
`QoreSocket::startConnect()` sees only the public `AbstractPollState` API, so the state reports them there as well:
`getExtraWaitFds()` returns the resolver's sockets while the host name is resolved, when the socket has no
descriptor, and the other attempts while they race, and `getPollTimeoutMs()` the resolver's retransmission timer and
the RFC 8305 connection attempt delay.  Before, the public API reported neither, so a module's operation had nothing to
wait for while the name was resolved asynchronously (module-ssh2's `SftpPollOperation` failed), and waited for the first
attempt only while they raced.  `HappyEyeballsLayeredConnectTest` in the C++ unit tests drives a connection with the
public API only, against a DNS server that the test runs (`dbg_cares_set_servers()`, which also gives the channels a
fixed timeout and number of tries): a lookup answered at once, one whose first query the server drops, and an IPv6
address whose listener drops the connection requests before the IPv4 one.

`AsyncIoRegistrationCloseTest` in the C++ unit tests closes the socket from another thread at the point where the
event loop is about to register its descriptor (the debug hook `QoreEventLoop::dbgSetBeforeRegister()`), for the
first registration and for a change of the registered events, and checks that the descriptor is still the
socket's when it is registered, stays open while it is registered, and is closed once it has been removed.
`AsyncIoDescriptorHoldTest` closes a socket whose descriptor a running I/O thread has registered from another thread,
without the controller (as an HTTP/2 client abort does), and checks that the descriptor stays open and its number is
not given to another socket until the I/O thread has removed it.

### Periodic work owned by a Qore object

`AsyncIoController::addTimer(date deadline, auto user_data, string owner)` is the correct mechanism
for a recurring task owned by a Qore object (a heartbeat, a keep-alive ping, a buffered-log flush).
A dedicated `background` thread is **not**, because of a shutdown cycle:

- a `background` call keeps a reference to the object for the life of the thread, so the object's
  destructor cannot run while the thread is alive;
- `qore_program_private::waitForTerminationAndClear()` waits for **all** program background threads
  to terminate *before* it destroys the program's objects;
- if it is the destructor that stops the thread, the program can never exit.

`OpenSearchLoggerAppender`/`ElasticSearchLoggerAppender` hit exactly this (issue #5406): any program
that opened a search-log appender and did not call `close()` explicitly hung forever in shutdown.
Controller timers do not have this problem — they are dispatched by the controller's own worker
threads, which are library threads and not program background threads, so program termination is
never blocked by a pending timer.

The pattern:

```qore
private scheduleTimerLocked(int generation) {
    if (stopped || generation != timerGeneration) {
        return;
    }
    # a strong reference here would keep the object (and so its Program) alive until the timer fires
    MyClass wself;
    wself := self;
    timerId = AsyncIoController::addTimer(now_us() + milliseconds(interval_ms), sub () {
        try {
            wself.timerCallback(generation);
        } catch (hash<ExceptionInfo> ex) {
            # OBJECT-ALREADY-DELETED: the owner is gone; nothing to do
        }
    }, timerOwner);
}
```

Three properties are required and each has a reason:

- **weak self-reference** (`:=`, needs `%allow-weak-references`): the controller holds the callback
  closure, so a strong capture would keep the object alive until the timer fired — which for a
  self-rescheduling timer means forever. With a weak reference, dropping the last user reference
  runs the destructor immediately, and a callback that loses the race throws `OBJECT-ALREADY-DELETED`
  and exits.
- **generation counter**: `cancelTimer()` also cancels a fired timer whose callback has not yet been
  claimed by a worker (`claimDispatchedTimer()`), preventing that callback from running. However, a
  narrow residual window remains between a worker claiming the dispatched timer and the callback body
  pinning the target object, during which `cancelTimer()` returns `False` and the callback still runs.
  The callback therefore still re-checks its generation under the object's lock and returns if the
  timer has since been stopped or restarted, and users without an owner tag (such as `Http2SseStream`
  and `Http3SseStream` heartbeat timers, and `WebSocketHandler` and `WebSocketClient` heartbeat and
  close timers) wrap their weak method references in a `private static` callback helper outside the
  object's scope so pre-entry `OBJECT-ALREADY-DELETED` is caught while exceptions thrown after entering
  the handler are rethrown.
- **owner tag + `flushCallbacksByOwner()`** on teardown: this discards still-queued (unclaimed)
  callbacks of the owner and drains any callback that has already been claimed by a worker or is in
  progress, closing the window between `cancelTimer()` and the destructor returning. It is safe from
  a destructor, including one running on a callback worker, where `waitForOwnerIdle()` returns
  immediately.

Teardown then also has to wait for a callback that is already *inside* the work (a `WaitGroup`
incremented for the callback's whole duration is enough), so that the object is not destroyed under
an in-progress flush.

## HTTP/2 in HttpClientIo

The [unified client](HttpClientIo.md) includes an HTTP/2 multiplexing stack that integrates with
AsyncSocketIoController for event-driven I/O or runs standalone with synchronous polling.

### HttpClientConnectionManager

`qlib/HttpClientIo/HttpClientConnectionManager.qc`

Connection pool manager with:

- **Connection pooling**: `hash<string, list<HttpClientConnection>> pool` keyed by `getPoolKey()`.
  Protected by `RWLock pool_lock()`.
- **Load balancing**: `getConnection()` finds a connection with available stream capacity or creates
  a new one.
- **Controller integration**: All managers share the global AsyncSocketIoController singleton
  (via `getGlobalAsyncIoController()`). New connections are submitted to the controller with
  a manager-scoped key, `to = -1s` (no timeout), and callback delivery. The callback re-submits
  the connection after handling each result, keeping it alive in the event loop. The explicit key
  avoids default socket `uniqueHash()` reuse while the controller still has recent-cancel key
  tombstones.
- **Cleanup**: `closeAll()` calls `controller.cancelByOwner(owner_id)` for bulk cancellation
  of all managed connections. `owner_id` is a stable per-manager id with a monotonic suffix;
  it must not be derived solely from `self.uniqueHash()`, because object identity strings can
  be reused while the controller still holds recent-cancel tombstones.

### Http2ClientConnection

`qlib/HttpClientIo/Http2ClientConnectionImpl.qc`

Wraps a Socket + Http2ClientPollOperation pair.

- **Thread safety**: `Mutex lock()` protects all state. `Condition ready_cond()` for waiting on
  connection readiness.
- **Single-driver pattern**: `bool driving` — only one thread drives the poll loop at a time.
  Other threads wait on `ready_cond` with a timeout.
- **Sync mode**: `drivePoll(timeout)` performs a single poll iteration. `driveToReady(timeout)`
  loops until the HTTP/2 handshake completes. Uses `EventNotifier poll_notifier()` to wake the
  blocked poll when new requests are submitted.
- **Controller mode**: when `setControllerRef()` has installed a controller reference,
  `submitRequest()` calls `controller_ref.wake()` after submitting to nghttp2, waking the I/O
  thread to pick up the new stream.
- **States**: `Connecting` → `Ready` → `Draining` (GOAWAY received) → `Closed`.

### Http2ClientStreamHandle

`qlib/HttpClientIo/Http2ClientStreamHandleImpl.qc`

Per-request handle providing three usage patterns:

- **Synchronous**: `request(method, path, headers, body)` — submits a request and blocks until
  the response arrives via `Condition response_cond()`.
- **Asynchronous**: `submitAsync(method, path, headers, body, callback)` — submits a request
  with a callback. The callback receives `(hash<auto> response, *hash<auto> error)`.
- **Streaming**: `startStreaming(method, path, headers)` initiates a streaming connection (e.g.,
  SSE). `readData(timeout)` reads from an internal `Queue data_queue`. An `end_stream` sentinel
  signals stream completion.

### Http2ClientPollOperation

`qlib/HttpClientIo/Http2ClientPollOperationImpl.qc`

Qore-level state machine wrapping the C++ multiplex poll operation.

**States:**

```
CONNECTING → SSL_UPGRADE → READING ⇄ WAIT_READ → CLOSED
```

| State           | Description                                                         |
|-----------------|---------------------------------------------------------------------|
| `connecting`    | TCP connection in progress (inner op: SocketPollOperationConnect)    |
| `ssl_upgrade`   | SSL/TLS handshake with ALPN for h2 negotiation                     |
| `reading`       | HTTP/2 connection active; reading frames and dispatching responses   |
| `wait_read`     | Paused after callback dispatch; `continueReading()` transitions back to `reading` |
| `closed`        | Connection closed (GOAWAY, error, or max empty reads)               |

`closed` is final, in the HTTP/1.1, HTTP/2 and HTTP/3 client poll operations and in the HTTP/3 server poll operation.
`abort()` runs on any thread (the Qore-level `abort()` method, or a close or cancel of the connection from the caller's
thread), and the HTTP/3 client records a refused submission from the submitting thread; the I/O thread checks the
state and then sets the next one.  The client operations set every other state with a compare-exchange that never
replaces `CLOSED` (`setStateUnlessClosed()`, `setOpenState()` for HTTP/3), so a close between the I/O thread's check
and its store is not undone; a plain store made the closed connection ready again, and it took requests and was never
closed by the I/O controller.  The HTTP/1.1 client operation also writes its `current_op` and `send_op` pointers with
`op_lock` held and nulls them before it releases them, as `abort()` and `getOutput()` reference them from other
threads; the WebSocket client and the HTTP server keep-alive and accept operations do the same for their inner
operations and accepted socket, and `abort()` only aborts the inner operations, with a reference of its own, and never
releases them.  The WebSocket client's close code and reason are changed under a lock, and an `abort()`'s are kept.
An HTTP server keep-alive operation that was closed is not made idle again by `resetForIdle()`, and a connection that
an accept operation accepts after an `abort()` is closed.  The same rule holds for the WebSocket client operation (a close handshake does not leave `CLOSED` or
`ERROR`) and for the HTTP server idle, keep-alive and accept operations (an aborted one reports no data, reads no
request header and starts no TLS handshake): their I/O thread sets the next state with a compare-exchange from the
state it found.  The HTTP/3 and HTTP/2 server operations and the HTTP server WebSocket operation set every state with
their lock held (`op_lock`, `m`), as `abort()` does, so their I/O thread cannot interleave with it (the HTTP/2 server's
state is atomic, as its accessors read it without the lock); the HTTP/3
server's `getOutput()` does not reopen an operation that `abort()` closed.  In debug builds, `dbg_poll_close_before_open_state()` closes an
operation on its I/O thread right before a given state store (or, for the HTTP/1.1 client, while it releases its
operation), which makes the race deterministic in tests.

**Callback dispatch pattern:**

1. `continuePoll()` calls `current_op.getOutput()` to get completed responses.
2. Looks up the stream callback under `stream_lock`.
3. Calls the callback outside the lock to prevent deadlock.
4. Sets `callback_dispatched = True` to signal the caller.
5. Transitions to `wait_read`. The caller checks `checkAndClearCallbackDispatched()` to decide
   whether to skip the next poll timeout (since a response was already delivered).

**Key methods:**

- `submitRequest(method, path, headers, body, callback, ctx)` — registers callback under
  `stream_lock` **before** submitting to nghttp2 (prevents race where response arrives before
  callback is registered).
- `continueReading()` — resumes reading after callback dispatch (`wait_read` → `reading`).
- `checkAndClearCallbackDispatched()` — returns true and clears the flag if a callback was
  dispatched during the last `continuePoll()`.

### SocketHttp2ClientMultiplexPollOperation (C++)

`include/qore/intern/QC_SocketPollOperation.h`

Low-level C++ poll operation for HTTP/2 client multiplexing.

**States (C++):**

| Constant           | Description                              |
|--------------------|------------------------------------------|
| `H2C_NONE`         | Initial state                            |
| `H2C_SEND_PREFACE` | Sending connection preface (SETTINGS)    |
| `H2C_RECV_PREFACE` | Receiving preface response               |
| `H2C_READING`      | Reading HTTP/2 frames                    |
| `H2C_CLOSED`       | Connection closed                        |

**Response queue**: `std::deque<QoreHashNode*> completed_responses` protected by `response_lock`.
`getOutput()` pops the front; `goalReached()` checks non-empty.

**CallbackGuard** — safe destruction pattern:

```cpp
struct CallbackGuard {
    std::mutex mutex;
    bool destroyed = false;
};
std::shared_ptr<CallbackGuard> callback_guard;
```

The `onStreamComplete` callback captures `callback_guard` by shared_ptr. The destructor sets
`destroyed = true` under the mutex. The callback checks the flag under the mutex before accessing
`this`, eliminating use-after-free when the poll operation is destroyed while a callback is
in flight.

**Session reuse**: At construction, checks `sock->priv->h2_session`. If it exists, the session
is reused (avoids recreating the nghttp2 session). The session is stored back on the socket for
the next poll operation on the same connection.

### Lock Hierarchy

The following lock ordering must be respected to prevent deadlocks:

1. `HttpClientConnectionManager::pool_lock` (RWLock)
2. `Http2ClientConnection::lock` (Mutex)
3. `Http2ClientPollOperation::stream_lock` (Mutex)
4. `AsyncSocketIoController::m` (Mutex)
5. `SocketHttp2ClientMultiplexPollOperation::response_lock` (QoreThreadLock)

Key design decisions that prevent deadlock:
- Callbacks are delivered **outside** all locks.
- The I/O thread never calls back into the connection manager.
- `submit()` does not hold the caller's lock when calling into the controller.

## HTTP/2 Frame Flushing

HTTP/2 connections use nghttp2, which queues outbound frames (RST_STREAM, SETTINGS_ACK, GOAWAY, response
headers/data) in an internal buffer. These frames are not written to the wire until `sendPendingData()` is
called on the Http2Session. Failure to flush at the right points causes deadlocks where the remote peer waits
for a frame that is queued locally but never sent.

### Flushing in continuePoll() (C++ I/O thread)

`SocketHttp2ServerPollOperation::continuePoll()` processes inbound HTTP/2 frames via `receiveData()`. The
nghttp2 callbacks triggered during receive processing may queue outbound frames (e.g., SETTINGS_ACK in response
to SETTINGS, RST_STREAM for rejected streams). When `hasCompletedStreams()` returns true and the operation
transitions to `H2S_REQUEST_READY`, `sendPendingData()` **must** be called before returning. Otherwise, the
queued frames remain buffered and the client may block waiting for them.

This follows the nginx pattern: `ngx_http_v2_read_handler()` always calls `ngx_http_v2_send_output_queue()`
after processing received frames, ensuring all response frames generated during receive processing are flushed.

Reference: `~/src/nginx-1.29.4/src/http/v2/ngx_http_v2.c`

### Flushing from handler threads (Qore coordinator/handler threads)

When handler threads submit HTTP/2 responses via `submitHttp2Response()` (e.g., 501 for rejected WebSocket
CONNECT, 503 for handler pool failures), the response frames are queued in nghttp2 but the I/O thread may be
blocked in `poll()`. The handler thread **must** call `controllers[cinfo.controller_idx].wake()` after
submitting the response to wake the I/O thread and trigger a flush cycle.

The `wake()` call must be placed **outside** any try/catch block around the `submitHttp2Response()` call so
that the I/O thread is woken regardless of whether the submit succeeded or threw an exception.

### Client-side flushing

HTTP/2 clients (e.g., `sendHttp2Connect()`) must also flush pending data after each `receiveData()` call.
Processing received SETTINGS frames triggers SETTINGS_ACK generation in nghttp2, and the server may not
proceed until it receives the ACK. Without `sendPendingDataBlocking()` after receive, the client and server
can deadlock — each waiting for the other to send data that is queued but unflushed.

HTTP/3 clients do not flush QUIC packets from caller threads.  Request submission, streaming
send data, and trailers only queue data into the `QuicSession` and wake the async I/O controller;
the controller's `SocketQuicClientPollOperation::continuePoll()` is the only path that produces
and sends UDP packets.  This keeps QUIC socket ownership with the I/O thread and avoids races
between app-thread `sendto()` and controller-driven receive/write processing.

### Protocol enqueues from the async I/O execution path

Some protocol operations are pure, mutex-protected session enqueues that perform no socket I/O:
`Http2Session::submitRequest()`, `sendStreamData()`, and `submitRstStream()`, and the equivalent
`QuicSession` submissions.  Routing those through the blocking controller facade is only correct
on an ordinary caller thread; from the I/O thread it deadlocks the controller, and from a
controller-owned `continuePoll()` worker it creates a nested wait that steals readiness
registration from the outer poll operation — which is exactly what
`SocketSyncPoll::assertNotOnIoThread()` rejects.

Therefore every such entry point takes a fast path when
`qore_on_async_io_thread() || qore_in_async_io_continue_poll_worker()` holds: enqueue directly on
the session, then

- **on the I/O thread**: queue a wake of the socket and return if the call can concern the socket of another operation
  than the one whose step runs, as the end of a stream or a session can (a cancel, a reset, a cleanup, a GOAWAY): the
  socket's own thread, which can be another I/O thread, sends the frame in its next round, and nothing waits.  Data
  frames and requests are submitted by the operation of the socket itself or wake the controller themselves: the
  surrounding `continuePoll()` cycle flushes them to the wire after action dispatch;
- **in a continuePoll worker**: wake the controller and return.  The worker does **not** own the
  socket, so it must not call `sendPendingData()`; the next controller cycle flushes, because both
  `SocketHttp2ClientMultiplexPollOperation::continuePoll()` and the server-side HTTP/2 poll
  operation flush pending session data at the top of every cycle.

Ordinary caller threads keep the facade, which additionally flushes synchronously from the I/O
thread — required by the SSE per-chunk latency fix in
`QoreSocketObjectHttp2EnqueuePollOperation::continuePoll()`'s `StreamData` branch.

### Steps made for another thread

The steps of the HTTP/2 server, HTTP/3 server and HTTP/2 client operations read and write the session of their socket,
which the I/O thread owns.  When a program calls `continuePoll()` of such an operation itself, the call hands the whole
step to the I/O thread as one internal operation (`qore_socket_object_private::continuePollOnIoThread()`) and waits for
it.  It holds no lock of the operation meanwhile: the I/O thread takes these locks when it continues, renews or aborts
the operation, if the operation is submitted too.  Two calls are served one after the other.  The check is at the start
of the native `continuePoll()`, so that it also covers a step made through a `DelegatingPollOperation` or a
`PollPipeline`.

- **on the I/O thread**, the step runs directly;
- **in a continuePoll worker**, the step is refused with `SOCKET-SYNC-ON-IO-THREAD-ERROR` before it changes anything;
- a step that is canceled before the I/O thread makes it (another thread closed the socket, or the I/O thread stopped)
  returns nothing if the operation has ended, and otherwise raises `SOCKET-CLOSED`, as other synchronous calls do.

The network policy for the connection of the HTTP/2 client operation is taken from the code that creates the operation.
An operation that was created without a sandbox therefore connects with the authority of its creator also when code in a
sandbox makes the step, as it does when that code gives it to `submit()`.

The exceptions of the step are kept in the internal operation and raised on the waiting thread.  An exception that a
destructor raises when such a reference is released is treated as in a step of the controller
(`QorePollStepReleaseErrors`): raised, discarded, or, where the release has an `ExceptionSink` of its own, reported as
unhandled, and then the waiting thread still gets the poll information.

The references that such a step gives up are kept there as well, and the waiting thread releases them when it has the
result (`QorePollStepRelease.h`): the release can run a destructor of the program, which must not run on the I/O thread.
If the waiting thread has given up, they are released with the internal operation: by that thread, or by a callback
worker if the controller drops its own reference later.  A step uses `qore_poll_step_release()` for the Queues and
notifiers of the registered streams (also the Queue of a WebSocket frame state), the actions of requests, and the
notifiers that wait for a connection.  In the steps of the controller this releases at once, as before.  Not kept for
the waiting thread:

- the bodies of streamed responses: only streams of the library are read by the I/O thread
  (`InputStream::isIoThreadSafe()`), whose release runs no code of the program;
- the reference of the client connection that a step holds while it tells the connection that it is ready, draining,
  idle or closed (`fireReadyCallback()`, `handleReading()`, `qore_http_poll_idle_close_allowed()` and
  `closeConnectionPriv()` of the HTTP/2 client operation, and `AbstractHttpPollConnectionPriv::setClosed()`, which holds
  one of its own while `onClosedHook()` runs).  It can be the last one, and then the connection is destroyed there.  The
  connection of an operation that a program can continue is the private data of an `AbstractHttpPollConnection` or
  `HttpClientConnectionBase` object, which holds no object of the program after its notifiers have been taken.  The
  connections implemented in C++ (`Http2ClientConnection`) hold their socket and their operation, and with it the
  actions of its requests, but give the operation to no program: only the controller makes its steps, in which this
  release is as it was;
- the event sink of a request (`HttpClientEventSink`), whose last reference releases the event and warning Queues of an
  `HTTPClient` object with their arguments, in `handleReading()` and `syncClientSendProgress()`: only requests on the
  connections implemented in C++ have one;
- a reference for which there is no memory to keep it.

`onClosedHook()` itself releases nothing: `HttpClientConnectionBase` tells its connection manager, whose
`onConnectionClosed()` records the connection and wakes the waiting threads.  The manager gives its reference up on the
thread that asks for a connection later (`processClosedConnections()`).  A binary module can override this hook;
what its implementation releases is not covered here.

In a child process created with `fork()`, the step is made by the I/O thread of the controller that the child creates.
The child shares the connection with its parent: its step reads what the peer has sent, and sends what the copied
session holds unsent, and a close of the socket in the child shuts the connection down for both.  Only a step that finds
nothing to read or to send leaves the connection of the parent as it is.

### What other threads read of a poll operation

`getOutput()`, `goalReached()` and `getState()` can be called in any thread while another one makes a step or an abort.
A step keeps what it works on for itself.  A value with a reference, or one that is larger than a machine word, is given
to these methods with `QorePollOutputLocker` held (`QorePollOutput.h`): a small lock that belongs to the address of the
operation, as the layout of the exported operation classes cannot change.  Nothing else is done while it is held: no
other lock is taken, no value is released and no other code runs, so a step that waits in a blocking call or a callback
never holds up a getter.  An output is given only when the operation does not change it any more.  It is complete then,
except that an FTP transfer that ends with an error gives the data that it received until then.  `fork()` waits for the
holders of these locks (`design/fork-handlers.md`, rank 1097).
`PollPipeline` publishes its whole state in the same way with a lock of its own (`QC_PollPipeline.h`).

### Steps and aborts of an operation that runs other operations

`qore_socket_poll_op_continue()` and `qore_socket_poll_op_abort()` are the entries for every caller outside of an
operation.  They make the steps and the aborts of an operation one at a time: a step is refused while another thread
makes one, and an abort that comes while a step runs is made by the thread of the step when it ends.  An operation that
claims a socket keeps the state for it itself.  One that runs other operations, or works on a stream, has
`QorePollStepGate` (`QorePollStepGate.h`) as a second base class: the FTP operations, the read of the body of an HTTP
message, the read of a QUIC stream, the write to an output stream, and the read of a file.  A new operation of this kind
that keeps a pointer to an inner operation, and has no lock of its own for it, needs it too.  A change of such an
operation that is not a step, as `FtpControlPollOperation::submitCommand()`, is made with a `QorePollStepGate::Change`.

The operation that negotiates the protocol of an HTTP client connection (`NegotiatingConnectionPollOpPriv`) has no gate,
because it is never given to code: the connection submits it without a queue or a callback, the controller steps and
aborts it in one I/O thread, and the connection aborts it itself only if it was never submitted.

The Qore-language methods `continuePoll()` use `qore_socket_poll_op_continue_from_code()`: if code that runs in the step
of an operation continues another one, and is refused, the refusal is an exception of that call only.

### Waits that stay guarded

Operations that genuinely block stay guarded and must **not** grow a fast path —
`Socket::waitForHttp2StreamDrain()` and `Socket::waitForQuicClientStreamDrain()` being the
examples.  A continuePoll worker that hits `HTTP2-FLOW-CONTROL` therefore cannot wait for drain
and must surface the error to its caller.

`AbstractStreamContext::sendDataWithTimeout()` is the bounded form of that wait for stream contexts:
`Http2StreamContext` retries `sendHttp2StreamData()` after `waitForHttp2StreamDrain()` and
`Http3StreamContext` retries `submitQuicStreamData()` after `waitForQuicStreamDrain()`, waking the
controller before each wait, until the data is accepted or the timeout expires
(`STREAM-SEND-TIMEOUT`).  `WebSocketHandler` uses it for HTTP/2 and HTTP/3 sends when no
`max_queue_size` is set, with the handler's send timeout, and closes the connection when it expires;
its sends run on handler-pool threads, where the wait is legal.  Called in a continuePoll worker or on
the I/O thread, the wait raises `SOCKET-SYNC-ON-IO-THREAD-ERROR` as above.

A thread that ends a WebSocket stream does not wait for such a send: `AbstractStreamContext::endSendWaits()` ends it
with `STREAM-SEND-ENDED`, and no send waits on the stream afterwards.  It sets a flag that a send checks before it
waits, then calls `Socket::endHttp2StreamDrainWaits()` or `Socket::endQuicStreamDrainWaits()`, which wake the drain
wait in progress through the stream's `WebSocketCloseRecord`; the drain wait returns -1 then, as it does when the
client has ended the connection.  Only after that does the thread take the lock that the send held.

The end of a stream (`END_STREAM` or `FIN`) is queued behind the data sent before, so it does not reach a client that
takes none of it.  `forceStop()` therefore resets the stream.  After every other end, `WebSocketHandler` checks
the stream every 5 seconds (`getEndedStreamTimeout()`), and resets it when the client has taken nothing in between
(`getPeerTakenBytes()`), so that the stream and its data do not stay for as long as the client's connection.  A
client that takes something in each interval keeps the stream until it has all the data.

## HTTP/2 Extended CONNECT Rejection (RFC 8441)

When the server does not advertise `ENABLE_CONNECT_PROTOCOL` in its SETTINGS, extended CONNECT requests (i.e.,
CONNECT with a `:protocol` pseudo-header, used for WebSocket over HTTP/2) must be rejected. Different nghttp2
versions handle `:protocol` differently across platforms, so rejection is enforced at four layers:

### Layer 1: nghttp2 auto-rejection (some builds)

Some nghttp2 builds reject extended CONNECT at the frame level before calling application callbacks. The stream
is reset automatically, `onStreamCloseCallback` fires with `reset=true`, and `markStreamComplete()` adds the
stream to the completed queue.

**Handled by**: `SocketHttp2ServerPollOperation::getOutput()` in `lib/QoreSocket.cpp` skips streams where
`stream_info->reset` is true, preventing RST'd streams from reaching the application layer.

### Layer 2: onFrameRecvCallback (other builds)

Some nghttp2 builds accept the frame and deliver it to `onFrameRecvCallback`. When the stream has a
`:protocol` header but `ENABLE_CONNECT_PROTOCOL` is not set, the callback explicitly submits RST_STREAM via
`nghttp2_submit_rst_stream()`. `onStreamCloseCallback` sets `reset=true` when the RST_STREAM is sent during
`sendPendingData()`, and the stream is filtered by the same `getOutput()` check in Layer 1.

**Handled by**: `onFrameRecvCallback()` in `lib/Http2Session.cpp`.

### Layer 3: onInvalidHeaderCallback (defense-in-depth)

If nghttp2 considers `:protocol` an invalid header when `ENABLE_CONNECT_PROTOCOL` is not set, it calls
`onInvalidHeaderCallback`. The callback stores the `:protocol` value in `stream->connect_protocol` so that
Layer 2 (`onFrameRecvCallback`) can detect and reject the extended CONNECT. Without this, the header would
be silently dropped and the CONNECT processed without `:protocol`.

**Handled by**: `onInvalidHeaderCallback()` in `lib/Http2Session.cpp`.

### Layer 4: Client-side SETTINGS check (primary fix for silent drop)

On some nghttp2 versions (e.g., Alpine nghttp2 1.68.0), `:protocol` is silently dropped by the server's
nghttp2 without calling any callback — neither `onHeaderCallback` nor `onInvalidHeaderCallback`. The server
then processes a bare CONNECT (without `:protocol`), no RST_STREAM is sent, and the client times out.

The client detects this by checking the server's SETTINGS after they are received. If `ENABLE_CONNECT_PROTOCOL`
is not advertised, the client throws `HTTP2-CONNECT-ERROR` immediately instead of waiting for a response.
The check runs both before submitting the CONNECT (if SETTINGS have already been received) and in the receive
loop (after each `receiveData()` call processes incoming frames, which may include the server's SETTINGS).

**Handled by**: `sendHttp2Connect()` in `lib/QoreHttpClientObject.cpp` using
`Http2Session::isExtendedConnectRejected()`.

### NOTHING from getOutput()

When `getOutput()` returns NOTHING (because a RST'd stream was filtered or the read was empty),
`handleHttp2RequestReady()` in `HttpAsyncSocketIoController.qc` continues reading on the connection rather
than closing it. This allows the HTTP/2 connection to remain active for subsequent streams.

## HTTP/2 Server: Responses Before the Complete Request

A server can answer a request before the client has sent all of it: an error found in the headers, a handler that
does not read the body, or a body over `max_request_body_size`.  The client must receive that response, so the
server never resets such a stream before the response is out.

### Request body over the limit

`Http2Session::onDataChunkRecvCallback()` compares the undelivered body buffered in `Http2StreamInfo::body` (not the
total received) with `max_body_size`.  When it is exceeded, the stream is marked `body_too_large`: the buffered bytes
are kept, so every consumer sees more than the limit, and later DATA is discarded while flow control is still
credited.  The stream is **not** reset.  A reset there would discard the 413 the handler thread sends, and
`REFUSED_STREAM` tells the client that the request was not processed and can be retried (RFC 9113 section 8.7);
with a handler thread slower than the client it was the common outcome, not a corner case.

Consumers learn about the overflow from the body queue: `Http2PollOperationPriv::drainStreamQueues()` ends the
stream with a hash `{"err": "HTTP-BODY-TOO-LARGE", "desc": ...}` instead of the `NOTHING` end-of-body sentinel, so a
streaming consumer can never take a truncated body for a complete one.  `HttpServer` answers it with 413;
`AbstractStreamRequest` and interactive streams raise it.  Extended CONNECT tunnels are the exception: tunnel data
is not a request that is answered, so an overflowing tunnel is still reset.

### Stopping the client after the response

`Http2Session::onFrameSendCallback()` calls `stopRequestAfterResponse()` for every server HEADERS or DATA frame
with END_STREAM.  If the client has not sent END_STREAM on the stream, it submits `RST_STREAM(NO_ERROR)`, which
asks the client to stop sending without error (RFC 9113 section 8.1).  Submitting it from the send callback, after
the frame that ends the response has been written, is what makes it safe: it can never cancel a response that is
still queued.  Extended CONNECT streams are excluded, as each side of a tunnel closes independently.

Without it, a client keeps uploading a body nobody reads, and after `cleanupStream()` the server discards that DATA
crediting only the connection window.  `examples/test/qlib/HttpServer/HttpServerHttp2StopRequest.qtest` checks the
frames on the wire; `HttpClient`-based tests cannot see the difference, because the client reads the response while
it is still sending.

DATA the client already sent when it receives the RST_STREAM still arrives on a stream the server has closed.
nghttp2 consumes it without any callback, and in the server's manual window update mode it credits it only through
its own consumed-bytes accounting, when the consumed bytes reach half the window.  The server therefore credits all
received DATA with `nghttp2_session_consume()` (`Http2Session::consumeReceivedData()`), never with WINDOW_UPDATE
frames submitted directly, which reset that accounting: every reset stream then lost up to half a window of the
client's connection window, and after a few oversized requests on one connection the next request could not send its
body.  `HttpServerHttp2StopRequest.qtest` ("the connection window is credited for data on reset streams") sends DATA
on reset streams within the window it tracks from the server's WINDOW_UPDATE frames.

## HTTP/3 Server: Responses Before the Complete Request

The HTTP/3 counterparts of the HTTP/2 rules above, in `lib/QuicSession.cpp`:

- `cleanupStream()` (the handler is done with the request) calls `stopReadingStreamLocked()` for a request stream
  whose body the client has not finished: STOP_SENDING with `H3_NO_ERROR` (RFC 9114 section 4.1.2).  Without it, a
  client that does not finish its request leaves the stream half-open on both sides, and the stream counts against
  the connection's `QUIC_INITIAL_MAX_STREAMS_BIDI` (100) until the connection closes: the 101st request fails with
  `HTTP3-CAPACITY-ERROR`.  `HttpServerH3Streaming.qtest` ("early responses to unfinished requests") runs 150 of them
  on one connection.
- `max_request_body_size` reaches the HTTP/3 operation per listener (`addQuicListener()`), as it reaches HTTP/1.x and
  HTTP/2 connections.  Dispatched streams need no I/O-layer check: flow control is extended only as the handler
  consumes data, which bounds the buffer.  A body buffered before dispatch (all of it with `quic_headers_only`
  disabled, the part received before dispatch otherwise) that exceeds the limit is marked `body_too_large`: the
  buffered bytes are kept (so HttpServer answers 413 instead of dispatching an empty body, which the previous code
  did after clearing them), the rest is not read (STOP_SENDING `H3_NO_ERROR`), and `readQuicStreamDataBlock()`
  raises `HTTP-BODY-TOO-LARGE` after the buffered bytes.

## HTTP/2 and HTTP/3 Clients: Sending After a Reset or a Response

What has been read of a response does not decide whether the request of a client stream can still be sent: a server
can send its complete response before the request is complete and keep reading the request (RFC 9113 section 8.1,
RFC 9114 section 4.1).  `Http2ClientStreamHandle::sendData()` and `Http3ClientStreamHandle::sendData()` refuse a send
on their own only for a stream that was not started or that the caller cancelled; otherwise the session decides, so
a send has the same result before and after another thread read the response:

- the data is sent if the stream is open for sending;
- `HTTPCLIENT-STREAM-CLOSED` (from `HTTP2-STREAM-CLOSED` / `QUIC-STREAM-CLOSED`) if the server closed it without an
  error, where an empty half-close is a no-op;
- the typed reset (`HTTP2-STREAM-RESET`, `HTTP2-STREAM-REFUSED`, `QUIC-STREAM-RESET`) if the server reset it; the
  handle remembers the reset it reported and raises it for every later send, as `Http2Session::sendStreamData()`
  reports a reset of an erased stream once.

The QUIC session records a server's STOP_SENDING when the frame arrives (ngtcp2's `recv_stop_sending`, ngtcp2 1.24
and later; `QuicSession::recordPeerStopSending()`): with an error code as a reset, with `H3_NO_ERROR` as a stream
closed for sending.  ngtcp2 answers the frame by resetting the send side itself, and closes the stream (the
`stream_close` callback, which recorded the stop before) only once the peer has acknowledged that RESET_STREAM: a
response sent after the STOP_SENDING could be read whole before the reset was known, and a send in that window was
queued and silently dropped.  A server learns of a client's STOP_SENDING at the same point.

## HTTP/2 and HTTP/3: Stream Records of Long-Lived Sessions

A session serves any number of streams, so it keeps nothing per finished stream:

- QUIC tells a closed request stream from an unknown one by the stream-ID watermark: stream IDs of a type are opened
  in increasing order (RFC 9000 section 2.1), so a client-initiated bidirectional stream at or below the highest one
  opened that is not in `QuicSession::open_bidi_streams_` (filled when ngtcp2 opens a stream: locally after
  `ngtcp2_conn_open_bidi_stream()`, remotely in `stream_open`; emptied in `stream_close`) is closed
  (`isClosedStreamLocked()`).  The set of closed streams that this replaced grew by one entry per request, on clients
  and servers.  HTTP/2 already used nghttp2's stream-ID watermarks (`Http2Session::isClosedStreamIdUnlocked()`).
- The record of a reset by the peer outlives the stream, so that a send reports it; it is released when the
  application is done with the stream: on a client when a stream without a streaming consumer completes, and when the
  stream handle of a streaming request is destroyed (`releaseStream()` on the HTTP/2 and HTTP/3 poll operations); on a
  server in `cleanupStream()` (the handler is done); an HTTP/2 record also by the first send that reports it.
- The one-shot reports of peer resets (`pending_peer_reset_reports`) are kept on server sessions only, whose poll
  operations drain them.
- An HTTP/2 server stream can outlive its handler: a response body sent from an InputStream or by a dedicated sender
  (a Server-Sent Events connection) is sent after the handler returns, and the request body can be delivered to a
  Queue that the handler registered (full-duplex streaming, as in Bedrock's bidirectional event streams).  So
  `Http2Session::cleanupStream()` (the handler is done) removes a stream only once it is closed and no registered
  Queue still has to receive the end of its request body; until then it marks it (`Http2StreamInfo::handler_done`),
  and the stream is removed when it closes (`onStreamCloseCallback()`, which also queues the report of a reset for
  the poll operation) or when the poll operation has delivered the end of the body to the Queue
  (`releaseStreamBodyConsumer()`; the Queue's registration marks the stream with `setStreamBodyConsumer()` before
  the handler is done), whichever is last.  The rest of a request body that no Queue receives is discarded once the
  handler is done.  Removing the stream when the handler returned discarded the rest of a streamed request body, ended
  the response of a full-duplex stream, and lost the report of a reset that arrived afterwards, so a Server-Sent
  Events connection stayed registered (`HttpServerHttp2StreamAfterHandler.qtest`, `SseAllProtocols.qtest`).
- `dbg_socket_stream_records()` (library-debug builds) returns the size of each kind of record of a session;
  `HttpClientIoStreamRecords.qtest` checks that none grows with the number of requests made on one connection,
  including full-duplex streams that outlive their handlers.

## HTTP/2 Client: Stream Queue Registrations and Listener Signals

A WebSocket client over HTTP/2 (RFC 8441) registers its stream's queue on its own thread
(`Http2ClientPollOperationPriv::registerStreamQueue()`): the registration is pending
(`pending_stream_registrations`, under `sq_lock`) until the connection's I/O thread applies it in
`drainStreamQueues()`, which runs at the end of a read cycle, after the responses of the cycle have been dispatched
(so the end of a stream reported in its queue follows the stream's last data).  The stream's data is decoded into the
queue by its frame state when the I/O thread dispatches it, and `drainStreamQueues()` does not read the data of such
a registration (`StreamQueueInfo::frame_state`), so it never signals it: the stream's listener (`notifyIo()`, through
`onStreamData()`) is told of decoded data only by the dispatch, if the stream is registered then.  A pending
registration counts as one: it was made before the data was dispatched.  Otherwise data that arrives before the next
drain after the registration (the answer to the client's first message can arrive in the first read cycle after it)
reaches the queue unsignaled and waits for the stream's next data, such as the answer to the heartbeat PING 20 seconds
later (WebSocketH2Scan.qtest, CI pipeline 61208, 0.2% of its runs on macOS).

Debug builds expose `dbg_h2_client_hold_stream_registrations(bool)` (in `lib/ql_debug.cpp`), which keeps every HTTP/2
client stream queue registration pending while it is set;
`examples/test/qlib/WebSocketClient/WebSocketH2PendingRegistration.qtest` uses it.

## HTTP/2 and HTTP/3 Server: Incomplete Request Bodies

A request body ends cleanly only when the client ends the stream: `END_STREAM` (HTTP/2) or `FIN` (HTTP/3).  A stream
closed any other way (the client resets it, the connection is closed, the server stops) leaves the handler with a
part of the body, and a clean end would make it take that part for the complete body; a handler that commits what
it receives at the end of the body would commit a truncated upload.  Closure alone does not tell the cases apart:
nghttp2 and ngtcp2 close a stream after a clean end too, and `body_complete` is set for every close.  So the peer's
end is recorded separately: `Http2StreamInfo::end_stream_received` (set only for `END_STREAM` on HEADERS, trailing
HEADERS or DATA) and `QuicStreamInfo::fin_received` (set in `h3EndHeadersCallback()` with `fin` and in
`h3EndStreamCallback()`).

- HTTP/2: `Http2PollOperationBase::registerStreamQueue()` takes `request_body`; HttpServerAsyncIo's
  `register_body_queue` closure passes `True`, CONNECT tunnels (raw and WebSocket frame-state) keep `False`.  When a
  request body's stream closes, `drainStreamQueues()` delivers the data received and then pushes the NOTHING sentinel
  only if `END_STREAM` was received; otherwise it pushes an `HTTP-BODY-INCOMPLETE` error hash (`err`, `desc`), the
  same form as `HTTP-BODY-TOO-LARGE`.  A tunnel always ends with NOTHING, which its consumers treat as the close.
- An HTTP/2 server operation closes in one place, `Http2PollOperationPriv::setClosed()`: the client ended the
  connection, a read or send failed, a step raised an exception, the operation was aborted, or another thread closed
  the socket while the operation waited for it (`endWithError()`, called by the asynchronous I/O controller, which
  does not continue the operation after that).  It ends every registered stream (`endStream()`): the data that the
  stream still has goes first, then a body that the client completed ends with NOTHING, and any other with the error;
  a Queue that is registered after that gets the same at once.  The frame state of a WebSocket stream decodes the rest
  of the data first; when another thread than the I/O thread ends the operation, the control frames in it are not
  answered.
  A bounded Queue takes more than its maximum only for a completed body.  The operation keeps the session of its
  connection: the session leaves the socket when the connection is closed, and the socket can have another one then.
  A registration that replaces another one takes over the stream and the data held back for it; the Queue that it
  replaces gets no end.  The operation of an HTTP/3 listener ends the streams of all its sessions when it closes; a
  tunnel that the client ended before can get a second NOTHING then.
- HTTP/3: `readQuicStreamDataBlock()` raises `HTTP-BODY-INCOMPLETE` after the buffered data when the stream is complete
  without `FIN` (`QuicSession::getStreamBodyIncompleteReason()`): the peer reset it, it was closed, or
  `shutdownStreamReads()` aborted the reads of all streams (`stream_data_aborted`). The close of the connection by the
  peer, by an error or by the idle timeout closes no stream: the read then ends the same way after the buffered data
  (`QuicSession::isClosed()`), and the thread that sees the close wakes the readers (`endReads()`). A close by the
  server itself, by the operation of a listener that ends or after an error of one connection, ends the read on the
  server in the same way (`{"ended_by": "server"}` and `{"ended_by": "connection"}` in the argument), whether the read
  runs before or after the session is marked closed; a client's read raises `QUIC-ERROR` then. A read
  canceled for one stream with `cancelQuicStreamRead()` still returns a clean EOF, as documented: its caller knows it
  canceled the read and tells the cancel from the end of the body by its own state (`AbstractStreamRequest`'s
  `h3_body_aborted`). A dispatched stream stays in the session until its handler cleans it up, so a stream that is gone
  while its body is read ends with the error too.

Every consumer treats an error hash as an exception: `AbstractStreamRequest` throws it without telling the handler
that the body ended (as for `HTTP-BODY-TOO-LARGE` on HTTP/1.1 chunked bodies), HttpServer's buffered-body path throws
it instead of calling the handler, and `AsyncHttp2ServerStream::read()` raises it.  `HttpServerTruncatedBody.qtest`
covers each consumer with a client that resets the stream or closes the connection mid-body.

## HTTP/1.x Lingering Close

Closing a TCP socket with unread received data makes the kernel send RST instead of FIN (RFC 1122 section
4.2.2.13), and a client that has not yet read the response when the RST arrives loses it: `recv()` fails with
`ECONNRESET`.  An HTTP/1.x server closes with unread data whenever it answers before reading everything: an error
response to a request whose body it does not read, a handler `close` with a pipelined request behind it, or the 501
for an HTTP/2 connection preface, where the rest of the preface and the client's frames stay unread.  The race is
wide on a loaded machine (the macOS CI VM has 2 CPUs): 12 of 1800 HTTP/2-client-to-HTTP/1-server requests saw the
reset under CPU saturation.

`Socket::startPollLingeringClose()` (`SocketLingeringClosePollOperation` in `lib/QoreSocket.cpp`) closes the way
Apache and nginx do:

1. On TLS, send `close_notify` (`SocketShutdownSslPollState`; the peer's alert is not awaited).
2. `shutdown(SHUT_WR)`: the client receives the FIN right after the response, so HTTP/1.0 clients that read until
   the end of the stream finish at once.
3. Discard everything received, including bytes already in the socket's read buffer, with raw `recv()` (after
   `close_notify`, the TLS records are not decrypted), until EOF, an error, or the optional byte limit.
4. Close.  After EOF there is no unread data, so the close sends FIN, not RST.

The operation has no timeout of its own.  `HttpAsyncSocketIoController::lingeringClose()` registers the connection in
the `LingeringClose` state and submits the operation with the `lingering_close_timeout` server option (default 5s) as
the controller timeout; a timeout or cancel aborts the operation, which closes the socket
(`abortNeedsClose()`/`needsCloseOnComplete()`), and is not reported as an error.  Server stop closes lingering
connections through the usual `cancelAndClose()` sweep.  `lingering_close_timeout: 0` restores the immediate close.

It is used for every HTTP/1.x close after a response in the controller: `result.close` after a handler-thread
response, the `SendStreamResponse` completion, and the streamed `send_callback`/`InputStream` responses.  A persistent
connection's dedicated thread, which sends its responses itself, hands a connection that must close to
`HttpServer::closeConnectionAfterResponse()` (`HttpAsyncSocketIoController::closeConnection()`), in the same way as it
hands a connection that stays open to `returnConnectionToAsyncIo()`; the initial persistent response returns
`close` to the controller.  A response that a handler writes to the socket itself (an `AbstractStreamRequest`
returning `reply_sent`) is covered as well: on HTTP/1.x, `handleRequest()` marks it sent and `translateToRequestResult()`
returns `close` or keep-alive as for any other response.  The empty result that `processNativeRequest()` returns for
a response "sent directly by the handler" is only reached for HTTP/2 and HTTP/3 streams (the connection stays open),
and a WebSocket upgrade is a dedicated connection that closes itself.  HTTP/2 connections are not affected: the server
never closes one after a response (no GOAWAY is sent), and responses travel on streams.

`examples/test/qore/classes/Socket/SocketLingeringClose.qtest` tests the operation; `HttpServerLingeringClose.qtest`
tests the server, asserting on the controller's DEBUG record of each lingering close (bytes discarded, whether the
client closed), because a client cannot distinguish the two closes deterministically.

## Platform-Specific Fixes

### Accepted sockets are non-blocking

File: `include/qore/intern/qore_socket_private.h`

On macOS/Darwin, `accept()` makes the accepted socket non-blocking when the listening socket is.  When TLS
handshakes still ran on the calling thread with blocking reads, that made a handshake read part of a TLS record and
fail with `SSL_R_PACKET_LENGTH_TOO_LONG`, so `O_NONBLOCK` was cleared on every accepted descriptor, and the first
operation on the I/O thread set it again.  Every handshake is now a non-blocking poll operation step that handles
`SSL_ERROR_WANT_READ` / `SSL_ERROR_WANT_WRITE`, so an accepted socket is non-blocking from the start, as every socket
of the library is: `qore_accept_nonblock()` uses `accept4(SOCK_CLOEXEC | SOCK_NONBLOCK)` on Linux and sets the flag
where the platform does not; see "Sync I/O on Born-Non-Blocking Sockets".

### Closing a Socket While It Is Polled

Files: `include/qore/intern/qore_socket_private.h`, `lib/AsyncIoControllerPriv.cpp`

On macOS, closing a descriptor that a kqueue monitors removes its registration without delivering an event, and on
every platform a descriptor number that is closed while it is registered can be reused by another file or socket.
So the I/O thread never waits on a descriptor that a close can release:

- while a socket's descriptor is registered in an event loop, the async I/O controller holds it open through
  `AbstractPollableIoObjectBase::holdPollableDescriptor()`; a close in another thread meanwhile finds the hold, so
  `close_and_reset_locked()` sets `close_on_release` instead of closing the descriptor, and the descriptor is closed
  when the last hold is released;
- `close_internal()` always calls `::shutdown(sock, SHUT_RDWR)` before it releases the descriptor, so the descriptor
  that the event loop still monitors becomes readable with an end of file or an error, which wakes the waiting
  `kevent()`, `epoll_wait()` or `poll()` call; the waiter then finds the socket closed and reports `SOCK_POLLERR`.

**Caller contract**: a wait on a socket that another thread closes ends with a result for that socket (an error or
an end of file), not with a timeout.  All callers handle this:
- `AsyncSocketIoController` builds a `ready_sockets` presence map from the poll result list.
  A socket with `SOCK_POLLERR` is correctly treated as "ready", and `continuePoll()` detects
  the error state.
- `Http2ClientConnection::drivePoll()` ignores the `Socket::poll()` return value entirely.
- Test code checks for result presence, not specific event types.

## Failure Modes

Known failure modes include:

- **EventNotifier race**: Commands enqueued but notification consumed without processing. The nested
  acknowledge-and-recheck loop in `processCommands()` and the post-processCommands re-check prevents this (see "EventNotifier and Command Queue").
- **Operations not resubmitted or removed correctly**, leading to hangs or timeouts.
- **HTTP/2 frames queued in nghttp2 but not flushed** to the wire (see "HTTP/2 Frame Flushing" above).
- **Handler thread submitting HTTP/2 responses without calling `wake()`**, leaving frames buffered until the
  next unrelated poll wakeup.
- **RST'd HTTP/2 streams reaching the application layer** (see "HTTP/2 Extended CONNECT Rejection" above).
  All four rejection layers must be maintained for cross-platform correctness.
- **Single-driver starvation** (client-side): If the driving thread blocks for too long in `drivePoll()`,
  other threads waiting on `ready_cond` may time out. Controller mode avoids this by delegating to the
  shared I/O thread.
- **SSL race after submit** (server-side): If clients connect immediately after `submit()` but
  before the I/O thread's Phase 1 snapshot captures the accept operation, the accept may not be
  polled in time. Combined with macOS `O_NONBLOCK` inheritance on accepted sockets, this can
  produce invalid TLS handshakes. The required controls are (1) `waitForProcessing()` for
  deterministic readiness, (2) clearing `O_NONBLOCK` on accepted fds, and (3) the hold and the
  shutdown that wake a wait on a socket that is closed (see "Closing a Socket While It Is Polled"). Callers that need to connect immediately after submitting accept operations should use
  `waitForProcessing()` rather than `waitReady()`.
- **Callback dispatch ordering** (client-side): Stream callbacks are dispatched in the order responses
  complete (FIFO from `completed_responses` deque), not in submission order. Callers must not assume
  request-order delivery.
- **Use-after-free in stream callbacks**: The `CallbackGuard` pattern in
  `SocketHttp2ClientMultiplexPollOperation` prevents this — the destructor sets `destroyed = true` and
  callbacks check the flag before accessing the object.

- **I/O thread autostop race**: When the cache is empty for 2s, the I/O thread sets `io_exiting=true`
  and breaks out of the main loop.  A concurrent `submit()` could pass the lock-free `running` check
  (still true), push a `SubmitOp` to the cmdq, and the exiting thread would silently drop it during
  cleanup.  The controller prevents this by: (1) setting `running=false` atomically with
  `io_exiting=true`, (2) re-queuing `SubmitOp` commands during exit cleanup instead of dropping
  them, (3) post-push verification in
  `submit()` — if the I/O thread exited during the push, `startIntern()` restarts it.
- **PROGRAM-ERROR shutdown race**: During program shutdown, `cancelByProgram` cancels all ops and
  flushes workers.  But the I/O thread could enqueue new callbacks between the flush and `ptid`
  being set, causing workers to hit `PROGRAM-ERROR`.  `markProgramShuttingDown()` /
  `clearProgramShuttingDown()` on `QoreCallDispatcher` cover this window: workers check the set before calling
  `evalMethod` and silently discard callbacks for dying programs.
- **`releaseCurrentOp` leak**: `HttpAcceptPollOperationPriv` and `Http2PollOperationPriv` obtained
  their inner poll operation's private data via `getReferencedPrivateData()`, which adds an
  independent ref.  `releaseCurrentOp()` set `current_op = nullptr` without deref, leaking the
  private data (and all its indirect data: sockets, SSL sessions, H2 streams).  Wrappers that use
  `getReferencedPrivateData()` must call `current_op->deref(xsink)` before nulling the pointer.
- **`SocketPollOperationBase(self)` tRef rule**: The `QoreObjectWeakRefHolder self` member already
  calls `tRef()` in its constructor, so subclass constructors using the
  `SocketPollOperationBase(QoreObject* self)` form must NOT call `self->tRef()` again — that
  double-tRef is never matched by a second tDeref and leaks the QoreObject's C++ memory.
  The `setSelf()` method is safe because `QoreObjectWeakRefHolder::reset()` stores the pointer
  without tRef, then adds exactly one tRef in the body.
- **`setValue` vs `setMemberValue` in QPP constructors**: Both APIs now have consuming ownership
  semantics (as of %Qore 3.0), so either may be used to initialize Qore members from a QPP
  constructor body.  `setValue` is the simpler call when the member is not `private:internal`
  — it uses `runtime_get_class()` as the access context, which from inside a constructor is the
  class being constructed and therefore has access to every member.  `setMemberValue(cls, ...)`
  is required only when the caller needs an explicit class context for `private:internal`
  members, e.g. from external code like reflection.  Historical note: prior to the ownership
  unification, `setMemberValue` was non-consuming in the `cls != nullptr` path, which silently
  leaked freshly-allocated heap values passed by callers that assumed `setValue`-style consume
  semantics — this caused the `Http1ClientPollOperationBase_constructor` leaks flagged by
  valgrind on `OpenApi3DataProvider.qtest`.
- **Avoid duplicate Qore member refs to the same object**: If a composite poll operation wraps an
  inner operation that already holds a Qore "sock" member pointing to a Socket, the outer operation
  must NOT also store the same Socket as its own "sock" member.  During member hash cleanup,
  `doDelete` on the Socket from the outer object sets status to `OS_DELETED` before the inner
  operation releases its ref, leaving the Socket with a non-zero ref count.
- **Inline handler dispatch**: `onHttpRequest()` must never run inline on a `call_dispatcher` worker.
  Body-reading requests call `processNativeRequest()`, whose Socket calls now delegate to the async
  I/O controller but still block the caller while waiting for controller completion.  That wait must
  run on a handler thread, not on the dispatcher or I/O thread.  All requests without an inline result
  from `tryInlineRequest()` must be dispatched via `handler_pool`.
### Socket Lifecycle Guarantee

The C++ layer guarantees correct socket fd cleanup — Qore-level code must not be required to call
`close()` for correctness.  Two mechanisms enforce this:

1. **Poll operations close on EOF:** When `recv(MSG_PEEK)` returns 0 (EOF) or a fatal error in
   `continuePoll()`, the operation calls `closeIo()` / `close()` immediately before returning the
   terminal state.  This prevents CLOSE_WAIT fd accumulation — the kernel holds fds in CLOSE_WAIT
   indefinitely until the application explicitly closes them.

2. **Controller auto-close via `needsCloseOnComplete()`:** `SocketPollOperationBase` provides a
   virtual `needsCloseOnComplete()` (default: false).  Poll operations override it to return true
   for terminal states (CLOSED, TIMEOUT, ERROR) where the connection is dead.  After removing a
   completed operation from the cache, the controller checks this method and auto-closes
   the socket if true.  This is defense-in-depth: even if a poll operation's `continuePoll()` forgets
   to close, the controller catches it.

SOCK_DGRAM sockets (HTTP/3 QUIC shared UDP) are exempt — closing them would break other sessions
sharing the fd.

### Poll Operation Reference Lifecycle

A poll operation wrapper class typically holds two kinds of state with overlapping lifetimes:

1. A `unique_ptr<AbstractPollState> poll_state` that owns whatever inner connect/read/write/SSL/QUIC
   poll state is currently driving the operation.  Inner poll states commonly capture **raw pointers**
   into the underlying socket (e.g. `qore_socket_private*`) and dereference those pointers from
   their destructor (e.g. to close racing fds, release SSL handles, or trim QUIC sessions).
2. A refcounted reference to the owning object (`QoreSocketObject* sock`, `QoreHttpClientObject*
   client`, etc.) whose private data the inner poll state's raw pointers refer to.

**The wrapper's `deref()` (or any other path that releases the owning reference) must release
`poll_state` BEFORE deref'ing the owning object.**  Concretely:

```cpp
void MyPollOperation::deref(ExceptionSink* xsink) {
    if (ROdereference()) {
        // ... any non-pointer cleanup (clearNonBlock, etc.) ...
        poll_state.reset();      // (1) destroy inner poll state while sock is still alive
        sock->deref(xsink);      // (2) may free sock
        delete this;             // (3) safe — poll_state is already null
    }
}
```

If steps (1) and (2) are reversed, `delete this` runs `~unique_ptr<AbstractPollState>` after `sock`
has already been freed, and the inner poll state's destructor dereferences a dangling pointer.
The same rule applies to `abort()`-style paths and any other code that releases the owning
reference: `poll_state.reset()` first, then drop the ref.

This contract is required for **every** wrapper that holds both a `poll_state` and a refcounted
owning reference, including HTTPClient-level wrappers, WebSocket/SSE wrappers, and any future
poll-op composition.

### PollPipeline: Steps, Aborts and Readers in Several Threads

The object of a `PollPipeline` has a `QoreSyncPollPipeline` (`QC_PollPipeline.h`), a subclass of the exported
`PollPipelinePriv`, whose layout does not change.  The steps work on the members of the base class without a lock,
because one thread at a time makes a step or an abort:

- `continuePoll()` marks the pipeline as being continued.  A second caller is refused with the exceptions of a socket
  poll operation, and the refusal is reported to the wrapper of the step (`qore_socket_poll_step_report_rejected()`);
  this is also what ends two
  pipelines that delegate to each other.  `addDelegate()` refuses the pipeline itself.
- `abort()` while a step runs sets a flag, which closes the pipeline for all readers, and the thread of the step makes
  the abort when the step ends.  A pipeline that was aborted is not continued again.
- The methods that add or change steps, Queues or the result action take the lock (`QorePollPipelineBuildGuard`) and are
  refused while a step runs, as they change the tables that the step reads.
- The methods that only read use a copy of the state with references of its own (`QorePollPipelineState`).  The thread
  of the step replaces it with the lock held (`publish()`): at the end of the step, and before anything that another
  thread can wait for, which is the result action, the item of an `addPushQueue()` step, and the step of a delegate
  operation.  The answers to WebSocket control frames go to the send Queue from a transform, without this.

Rules for a change of the steps:

- The lock is never held while a value is released or other code runs.  A state that was replaced is kept until the step
  has ended and is released then, as its values can be the last references to objects.
- A value in the context that is changed in place must not be one that was given out.  The steps replace all values
  except the `extra` hash: call `prepareExtra()` before it is changed, which copies it if it has another reference.
- A new step that another thread can learn of before it ends calls `publish()` first.
- A loop of steps that receive nothing ends with an error after a number of steps that depends on the size of the
  pipeline: the step would otherwise never return to the I/O thread.

### HTTP Server References the Collector Does Not Follow

`HttpAsyncSocketIoController` holds every open connection of a server, and every request writes to it.  A scan
(see `design/dgc.md`) walks the whole graph reachable from its root, so two shapes made every request's scans grow
with the number of open connections (issue #5561):

- a write to `connections` scanned every connection's entry, because the entries are hashes held by the controller;
- anything in a cycle with the controller was in one recursive set with every connection, and the poll operations
  referred back to it.

The references that close those shapes are **opaque** (`@=`, `QoreValue::makeOpaqueObject()`): owned as usual, but not
followed by the collector.  Each is safe because the controller owns, and removes, what holds the reference, so the
edge cannot keep a cycle alive after the controller releases it:

- `HttpAsyncSocketIoController::connections{uh}` (every write): the controller owns the entry and removes it when
  the connection is closed and in `stop()`, so an entry that leads back to the controller (through its listener, when
  a handler refers to the server) can hold that cycle only while the connection is registered.
- `completion_controller` of the poll operations (`HttpConnectionPollOperationBase`, `HttpAcceptPollOperation`,
  `Http3ServerPollOperation`): the controller keeps an operation for as long as its listener or connection is
  registered.
- `header-info.async_io_controller` of an HTTP/1.x WebSocket connection's context: the controller keeps the context
  in the connection's entry.
- `async_ctrl` of a request context: the process-wide `AsyncSocketIoController` never refers to a request context.

A value read from an opaque reference is an ordinary reference, so every write must use `@=` again; a write with `=`
is not an error but brings the scans back.  `examples/test/qlib/HttpServer/scan-size/HttpServerScanSize.qtest` counts
the nodes the scans enter per request with 4 and with 32 open connections, with a handler in a cycle with the server.

`HttpServer::asyncIo` stays an ordinary reference.  Once the entries are opaque the controller's own graph no longer
grows with the connections, so a handler in a cycle with the server - which puts the controller in that cycle too -
does not make the scans grow.  An opaque `asyncIo` would hide a cycle that the collector needs to see: a server whose
logger refers back to it (a log callback that refers to the server, for example) would then not be collected after
`stop()` until its Program is torn down.  `examples/test/qlib/HttpServer/HttpServerLoggerCycle.qtest` checks that
such a server is collected without another server being created: the process-wide controller logs through a server's
logger only while the server runs (see [The controller's logger and HttpServer](#the-controllers-logger-and-httpserver)).

### Sync I/O on Born-Non-Blocking Sockets

Since the AsyncIoController redesign, sockets are born **non-blocking** — the I/O thread expects
`O_NONBLOCK` to be set on every socket it owns, and worker code that calls into a socket while the
controller still owns it inherits that state.  Any sync code path that calls a raw I/O primitive
on such a socket — `::recv`, `::send`, `::accept`, `SSL_read`, `SSL_write`, `SSL_peek`,
`SSL_connect`, `SSL_accept` — must handle the non-blocking return values explicitly:

- Plain TCP: `EAGAIN` / `EWOULDBLOCK` — must wait via `isDataAvailable(timeout, ...)` /
  `isWriteFinished(timeout, ...)` and retry, not raise an error.
- SSL: `SSL_ERROR_WANT_READ` / `SSL_ERROR_WANT_WRITE` — must wait on the same primitives (or via
  `doSSLUpgradeNonBlockingIO()` for handshake paths) and retry.

Both `isDataAvailable()` and `isSocketDataAvailable()` accept `timeout_ms < 0` as "wait forever",
which preserves the historical "no explicit timeout" semantics.

A socket of the library is non-blocking from its creation (`qore_socket_cloexec_nonblock()`,
`qore_accept_nonblock()`: `SOCK_NONBLOCK` where the platform has it) and stays so on every thread;
`qore_socket_private::fd_nonblocking` records it, so `OptionalNonBlockingHelper` and
`set_non_blocking(true)` make no system call for it.  A descriptor that came from elsewhere is made
non-blocking once, at its first operation.  No path makes a socket blocking again: it used to be
restored on threads other than the I/O threads, which cost two `fcntl()` calls per operation and left
the I/O thread a blocking descriptor until its next operation.

`SSL_MODE_AUTO_RETRY` does **not** make a non-blocking socket behave like a blocking one — it only
covers internal TLS bookkeeping (NewSessionTicket, post-handshake renegotiation).  Sync SSL code
that relies on AUTO_RETRY for I/O retry on a non-blocking socket is incorrect.

#### Invariant: sync Socket APIs must never run on the async I/O controller thread

Sync Socket APIs block the caller until the controller-backed operation completes.
Running any such call on the async I/O controller's own I/O thread would deadlock
the controller: the wait primitives block the very thread that is supposed to
deliver the readiness events.

The sync Socket entry points now delegate socket I/O to the async I/O controller and then
block the caller on controller completion.  The central primitive is
`AsyncIoController::exec()` / `AsyncIoControllerPriv::exec()`: sync wrappers build the same
`SocketPollOperationBase` / `AbstractPollState` operations used by async APIs, submit them
to the controller, and wait for the operation result on the caller thread.

Representative bridges:

- `QoreSocket` wraps a bare `QoreSocket` in `QoreSocketControllerPollable` and runs
  `QoreSocketControllerPollOperation` through `qore_socket_exec_poll()`.
  `QoreSocket::connect*SSL()` uses a single controller connect operation that
  performs both the TCP/UNIX connect and the client TLS handshake, avoiding a
  caller-thread gap where another operation could claim the socket between the
  connect and TLS phases.
  `QoreSocket::acceptSSL()` similarly performs accept and the server TLS
  handshake inside one controller operation; the accepted socket is not returned
  to the caller until TLS negotiation has completed.
  `QoreSocket::acceptAndReplace()` also accepts and swaps the accepted descriptor
  into the target socket in one controller operation.
  Lifecycle calls such as `bind*()`, `listen()`, `shutdownWrite()`, and `close()` use
  controller-backed execution. `shutdown()` does not: it shuts the descriptor down in the
  calling thread with only the close lock held (`qore_socket_private::shutdown_direct()`),
  so that it works while another thread uses the socket, in a cancelled thread and on an
  I/O thread; the operations in progress then end by the state of their descriptor. Close
  runs a socket-scoped controller cancel that waits for any deferred worker
  `continuePoll()` aborts and then closes the descriptor on the socket's I/O thread (one
  command when the socket has one candidate thread; see [I/O Thread
  Routing](#io-thread-routing)); direct helpers remain direct only after ownership has
  moved to the I/O thread.
  Calls that only read or set an option of the socket (the *config actions* of
  `SocketSetupPollOperation`: `setNoDelay()`, `getNoDelay()`, the timeouts, `getPort()`,
  the maximum body sizes, the SSL verify mode, ...) and `getPeerInfo()` / `getSocketInfo()`
  without a host lookup run in the calling thread.  Each is one `setsockopt()`,
  `getsockopt()`, `getpeername()`, `getsockname()` or private-data update, finished in a
  single `continuePoll()` call under the socket's mutex, which is the lock every operation
  of the controller on the socket takes as well; so they need not hop to the I/O thread
  (two thread switches per call, which for an accepted socket was `setAccept()` and
  `setNoDelay()`).  A host lookup waits for the resolver and still runs on the controller.
  An operation can be submitted between the cancellation barrier and descriptor
  close. After closing the descriptor, the controller explicitly wakes matching
  operations on every live I/O context, as the thread of a socket's operations cannot
  be derived from its hash. Closing a descriptor removes its epoll/kqueue registration without
  delivering a readiness event; this explicit wake lets the existing descriptor
  generation check complete a late operation with `SOCKET-CLOSED`. For example,
  closing a listening socket while another thread enters `accept()` must release
  that caller even when its operation has no timeout. The native close regression
  forces this interleaving with a processing barrier and verifies exactly one
  completion with both one and two I/O threads.
  Each I/O context owns its event loop and notifier and releases them when the
  context is destroyed. Resizing a stopped controller constructs a complete
  replacement before swapping contexts, so setup failure retains the previous
  usable configuration. Running controllers reject resizing.
  HTTP promise completion actions retain the descriptor-owning `EventNotifier`
  Qore object as well as its private data until action cleanup. Releasing an
  abandoned poll operation can therefore precede late response or cancellation
  delivery without closing the descriptor that the completion action signals.
- `QoreSocketObject` uses `qore_socket_object_exec_poll_operation()` to run existing
  Socket poll operations through the controller.
- The QPP `Socket`, `QoreSocketObject`, and raw C++ `QoreSocket` bridge helpers
  call `SocketSyncPoll::assertNotOnIoThread()` before `AsyncIoController::exec()`,
  so all sync-over-controller variants fail fast if they are accidentally invoked
  from the controller I/O thread.
- `Socket::poll()` maps each list entry to a controller-backed poll operation and waits
  for controller processing/cancellation instead of running a raw caller-thread `poll()`.
- The TLS cipher name and version (`getSSLCipherName()`, `getSSLCipherVersion()`) are read on the
  socket's I/O thread, where the TLS connection may be used, and cached in `qore_socket_private` for
  other threads together with the TLS state generation (`tls_state_gen`) they were read in.  The
  generation advances after every change of `qore_socket_private::ssl` (created, replaced by a layered
  connection, released) and when a handshake on the connection starts or completes
  (`SSLSocketHelper::infoCallback()`, installed on every `SSL` object), so a cached value is used only
  while the TLS state it was read in is current, and a call on another thread makes a controller round
  trip once per TLS connection and handshake instead of on every call.
- Setting a body size limit to the value the socket already has (`setMaxChunkedBodySize()`,
  `setHttp2MaxRequestBodySize()`) returns without a controller round trip: the limits are atomics that
  only the socket's operations read, and the limit of the socket's HTTP/2 session always has the effect
  of the socket's limit.  The HTTP server sets both limits for every request so a changed listener
  limit applies to the next request; a request on a connection whose limits did not change costs no
  round trip.
- Object-backed and raw `QoreSocket` multi-step sync helpers that submit several
  controller operations in sequence (`readHTTPChunkedBody*`, SSE reads, HTTP
  chunked send callbacks/input streams, `sendFromInputStream`, and
  `recvToOutputStream`) hold an async ownership guard for the whole logical
  operation.  Descriptor forwarding is a single controller poll operation that
  wraps the descriptor as a `FileInputStream` / `FileOutputStream`, so it uses
  the operation's normal directional non-blocking ownership rather than an outer
  sequence guard.
  The guard also reserves the active socket direction (`NB_SEND`, `NB_RECV`, or
  `NB_ALL`) for the caller thread while allowing the helper's nested controller
  submissions to claim transient non-blocking ownership.  Individual syscalls
  still run in controller poll operations; same-direction async operations from
  other threads are rejected while the sequence is active, while opposite-direction
  full-duplex operations remain possible.
- Bare `QoreSocket` instances do not have the `QoreSocketObject` mutex or
  non-blocking flag state, so raw sync bridge helpers use `qore_socket_private`
  directional controller ownership to provide the same same-direction exclusion
  for controller-backed send, receive, accept, connect, setup/lifecycle, and SSL
  bridge sections.
- Receive-side controller peeks such as `QoreSocketObject::checkIdleData()` also
  claim `NB_RECV`, so they cannot bypass a receive sequence reservation.
- `Socket::poll()` treats closed/deleted entries as `SOCK_POLLERR` both inside
  the readiness operation and during final result assembly after cancellation,
  covering the race where a close does not wake the controller operation before
  the caller's timeout path starts cancellation.
- `HTTPClient` sync sends/connects use the connection manager path; the connection
  manager owns controller-backed H1/H2/H3 connection operations, including UNIX sockets
  and HTTP/2 / HTTP/3 extended CONNECT tunnels.
  Connection close paths cancel controller-owned sockets via the controller first; the
  socket-scoped cancel barrier waits until the I/O thread has stopped polling the fd and
  any worker-side `continuePoll()` has returned before the controller close command
  releases the fd.
- `FtpClient` sync commands and data transfers use FTP control/data poll operations and
  controller `execOnController()` waits.

`SocketSyncPoll` no longer drives sync I/O.  It remains only as a fail-fast guard:
sync entry points that block on controller completion call
`SocketSyncPoll::assertNotOnIoThread()` before waiting.  Violation raises
`SOCKET-SYNC-ON-IO-THREAD-ERROR` in both debug and release builds; debug builds additionally
`abort()` so the core file points at the offending frame.

The previous direct-sync claim state has been removed from `my_socket_priv`:
there is no `SocketIoMode`, `sync_io_count`, `startSyncIo()`, `clearSyncIo()`,
or `SyncIoGuard`. Synchronous socket APIs are represented as async controller
ownership while they are executing, so the only active ownership state is
derived from async/non-blocking claims and directional async sequence
reservations.

In the current architecture this invariant is held **structurally**: Qore poll operations
are always worker-dispatched, `onComplete` callbacks go to the worker pool, and queue
pushes are non-blocking.  User Qore code therefore never runs on the I/O thread and the
assertion is defense-in-depth — it catches misuse introduced by future refactors or by
C++ poll states that accidentally call into a sync Socket path.

#### Controller wait fd-generation checks

The async controller snapshots `qore_socket_private::fd_generation` when a submitted
sync-backed operation enters a socket wait.  After readiness is delivered, the controller
verifies the generation before continuing the operation.  If the fd was closed or swapped
while the operation was waiting, the controller reports `SOCKET-CLOSED` instead of letting
the poll state retry on stale state.

`fd_generation` is bumped in every code path that closes or swaps the fd:

- `qore_socket_private::close_and_reset()` on every close
- `SocketQuicClientPollOperation::migrateConnection()` after the migration fd swap

Debug builds expose a `dbg_force_fd_swap_next_wait(Socket)` builtin (in `lib/ql_debug.cpp`)
that arms a one-shot flag on the Socket.  The next controller wait on that Socket bumps
`fd_generation` inside the wait window, so the controller detects the simulated swap and
the sync I/O operation aborts with `SOCKET-CLOSED`.  See
`examples/test/qore/classes/Socket/Socket.qtest` `fdGenerationTest` for the regression
test.  The hook is DEBUG-only; the builtin is not registered in release builds.

The controller ends such an operation without calling `abort()`, which can close the descriptor
that the socket has now.  An operation's claim on its socket (the direction flags set with
`setNonBlockFromAsyncController()`, or the accept count) must still end before the result is
delivered: the result wakes the caller, which can use the socket again at once, while the
controller's last references to the operation are released later on a callback worker
(`releaseOffIoThread()`), so a claim released only with the operation object makes a call that
follows at once fail with `SOCKET-NON-BLOCK-ERROR`, depending on that worker's timing (CI pipeline
61208).  So, before the result is built:

- a `SocketPollSocketOperationBase` operation is released with `releaseSocketClaim()`, called by
  Phase 3 for an operation ended by the descriptor check.  It cannot release its claim in
  `handleCompletion()`, which is called for every completion: its `abort()` decides whether the
  socket is closed, and an `abort()` dispatched to a callback worker (a %Qore subclass that
  overrides it) runs after `handleCompletion()` (the result is delivered after that `abort()`; see
  "The result of an aborted operation follows its abort()")
- the operations whose `abort()` only releases their claim (the readiness wait of
  `Socket::isWriteFinished()` and its C++ counterpart in `QoreSocketObject.cpp`, and the accept
  operations) release it in `handleCompletion()`
- an operation that ends in its first `continuePoll()` releases its claim there, as the idle-data
  check of `QoreSocketObject::checkIdleData()` does

Debug builds expose `dbg_async_io_hold_releases(bool)` (in `lib/ql_debug.cpp`), which keeps the
references that the I/O threads release off the I/O thread until it is called with `False`, so a
test can make an operation outlive the delivery of its result for certain;
`dbg_socket_check_idle_data(Socket)` calls `QoreSocketObject::checkIdleData()`, which no %Qore
method calls.  The Socket.qtest cases "a receive follows at once a receive that the controller
ended", "a send follows at once a write wait that the controller ended", "a listening socket is
usable at once after an accept that the controller ended" and "a receive follows at once an idle
data check" use them.

### QUIC Keepalive Policy

QUIC keepalive (`ngtcp2_conn_set_keep_alive_timeout`) must be **gated on active stream count** for
client connections, mirroring curl's `cf_ngtcp2_setup_keep_alive` (`lib/vquic/curl_ngtcp2.c`).
The three-state model:

1. Peer announced no `max_idle_timeout`            → keepalive disabled (`UINT64_MAX`)
2. No active streams (`streams_.empty()`)          → keepalive disabled (`UINT64_MAX`)
3. Streams in flight                               → keepalive = `min(effective_idle / 2, 15 s)`

`effective_idle` is the lesser of the two advertised idle timeouts (RFC 9000 §10.1.2), so half of it refreshes
both endpoints' idle timers.  The 15 s cap (`QORE_QUIC_ACTIVE_STREAM_KEEP_ALIVE_NS`,
`qore_quic_active_stream_keep_alive_ns()` in `include/qore/intern/QuicKeepAlive.h`) refreshes the path's UDP flow
state as well: a NAT, or Linux conntrack with its default `nf_conntrack_udp_timeout` of 30 s, forgets a flow after
30 s of silence, and drops a response the server sends later until the client sends again.  With Qore's 75 s idle
timeout the first PING came at 37.5 s, so a request a server answered after 30 s waited for it, and one with a
shorter deadline failed (Vertex AI requests answered in 30 to 37.5 s, 2026-10-24: their durations had a hole at 31 to
36 s and a peak at 38 s).  The cap applies only while streams are active; the cooldown after the last stream keeps
`effective_idle / 2`.  `HttpServerQuicKeepAlive.qtest` checks the policy (`qore-quic-keep-alive-test`) and, in debug
builds, the interval an HTTP/3 client sets (its `QORE_ASYNC_IO_TRACE` lines).

State (2) is the critical case: an idle client connection with no streams must let the **peer's**
idle timer close it.  If we keep pinging the peer ourselves we reset the peer's idle timer on every
ping and the connection lives forever — accumulating UDP fds, an entry in the controller cache, and
recurring `ngtcp2_conn_get_expiry()` work on the I/O thread for as long as the process runs.

The transition into state (2) is triggered by removing the last stream from `streams_`.  Every code
path that mutates `QuicSession::streams_` (add, erase, clear) must call `updateKeepAliveLocked()`
under `mtx_`.  Adding a new stream-mutation site without that call silently re-introduces the leak.

Long-lived multiplexed connections (CONNECT tunnels, server-initiated streams, WebSocket-over-H3)
keep at least one entry in `streams_` for their lifetime, so the helper sees `!streams_.empty()`
and keepalive stays at half-idle for those — no regression for active multiplexed use.

`set_keep_alive_timeout(UINT64_MAX)` takes effect on the **next** `ngtcp2_conn_get_expiry()` call
without needing any auxiliary signal — ngtcp2 recomputes the keepalive expiry dynamically each time
from `keep_alive.timeout`, and a value of `UINT64_MAX` returns `UINT64_MAX` from the expiry helper.
No `pending_write_` bump is required.

**Silent close plumbing (critical follow-up to the keepalive gating above):** disabling keepalive
on an idle client session lets the peer's idle timer close the connection, but detecting that close
on the Qore side is **not** automatic.  `ngtcp2_conn_handle_expiry()` in ngtcp2 returns
`NGTCP2_ERR_IDLE_CLOSE` on idle timeout WITHOUT transitioning `conn->state` to
`NGTCP2_CS_CLOSING` or `NGTCP2_CS_DRAINING`, so `ngtcp2_conn_in_closing_period()` and
`ngtcp2_conn_in_draining_period()` both keep returning false.  If `QuicSession::isClosed()` only
consulted those helpers, the Http3 client poll op would never observe the close and the UDP
socket would leak indefinitely.

The fix is `QuicSession::idle_closed_` — an `std::atomic<bool>` set in `handleExpiryLocked()`
when `ngtcp2_conn_handle_expiry()` returns `NGTCP2_ERR_IDLE_CLOSE`, checked by `isClosed()`
lock-free **before** the mutex acquisition and the state-period helpers.  `processTimerAndWrite()`
short-circuits after the flag is set (clears `pending_write_`, returns `next_expiry = UINT64_MAX`),
and `SocketQuicClientPollOperation::continuePoll` has a post-`sendPendingPackets` `isClosed()`
check so the `QCS::CLOSED` transition happens in the same continuePoll cycle rather than a
round later.

The chain end-to-end: ngtcp2 idle timer fires → `handleExpiryLocked` sets `idle_closed_` → next
`isClosed()` returns true → `SocketQuicClientPollOperation::continuePoll` transitions to `QCS::CLOSED`
→ `getStateImpl()` returns `"closed"` → `Http3ClientPollOperationBase::continuePoll` sees
`inner_state == "closed"` → `setError("HTTP3-CONNECTION-CLOSED", ...)` → `h3_state = CLOSED` →
`needsCloseOnComplete()` returns true → AsyncIoController closes the UDP fd → manager removes
the connection from the pool.

Without this flag the session stays in `QCS::READING` forever even though ngtcp2 has acknowledged
the idle timeout internally, leaking the UDP fd and leaving the connection in the controller cache.

### HTTP/1.1 and HTTP/2 Client Idle Close Policy

TCP-based HTTP client connections get peer-initiated close detection for free via kernel FIN
→ `epoll` `POLLIN` → poll op reads 0 → error path.  Unlike the UDP/QUIC case, no
user-space timer is required to notice a peer close — the OS tells us.

The gap is **proactive** close: closing a pooled idle connection before the peer does.  nginx's
upstream `keepalive_timeout` handles this with a per-connection read-event timer (see
`src/http/modules/ngx_http_upstream_keepalive_module.c:384`, default 60s) that fires after
the idle period and does a `recv(MSG_PEEK)` to confirm silence, then closes.  Qore mirrors this:

- **Configuration** — `opts.idle_timeout` is honored by both the Qore-side
  `HttpClientConnectionManager` (`qlib/HttpClientIo/HttpClientConnectionManager.qc`) and the
  C++-side `HttpClientConnectionManagerBase` (`lib/QoreHttpClientConnectionManagerBase.cpp`).
  Default 60s, matching nginx's upstream default.  Both managers propagate the value into the
  H1/H2 poll op via `setIdleTimeout(int idle_timeout_ms)`:
  - **Qore mgr**: `HttpClientConnectionManager::submitConnectionToController()` immediately
    after connection creation
  - **C++ mgr**: `HttpClientConnectionManagerBase::applyConnectionOptions()`, called by
    `createConnection()` and again by `finalizeAsyncConnection()` for the concrete connection that
    replaces an asynchronously negotiated one, via the virtual
    `HttpClientConnectionBase::setIdleTimeoutHook(int64_t timeout_us)`
    overridden by `Http{1,2}ClientConnection` to call the poll-op priv's `setIdleTimeout`
    directly (and a no-op on `Http3ClientConnection` — H3 relies on its ngtcp2 idle timer
    described in the section above)
- **Arming** — `idle_timeout_us` is stored as an I/O-thread-only member on
  `Http{1,2}ClientPollOperationPriv`.  The deadline (`idle_deadline_us`) is armed lazily on
  the first idle entry and reset to 0 whenever the connection leaves idle state.  For H1 that
  happens in `handleIdle` (`armIdleDeadline()` helper) and on every response completion path
  (`dispatchResponse` / `dispatchStreamingEnd`).  For H2 it happens via `applyIdleTimeout()`
  which is called at every return point from `handleReading`.
- **Firing** — the armed `poll_info` carries `poll_timeout_ms = remaining_deadline_us / 1000`
  so the AsyncIoController's timeout heap wakes the poll op when the deadline hits.  On the
  next `continuePoll`, the deadline check fires: H1 transitions to `CLOSED` with
  `HTTP1-IDLE-TIMEOUT`, H2 transitions to `CLOSED` with `HTTP2-IDLE-TIMEOUT`.
  `needsCloseOnComplete()` → controller closes socket → `handleConnectionResult` → pool removal.
- **TOCTOU avoidance** — H2's `applyIdleTimeout` takes `stream_lock` to atomically read
  `active_stream_count` AND set/check the deadline, closing the race with a concurrent
  `submitRequest` on an app thread.  If a new stream was submitted, the deadline is reset
  instead of fired.  H1 is serial by nature so no lock is needed there.
- **Protocol-switch guard** — H1 `Http1ClientPollOperation::onComplete` checks
  `isProtocolSwitched()` and returns without calling `handleCompletion` if the H1 connection
  is in the middle of a WebSocket hijack (HTTP/1.1 → WS via `101 Switching Protocols`).
  Without this guard, `handleConnectionResult` would call `continueReading()` which throws
  `HTTPCLIENT-STATE-ERROR` and closes the socket that the WebSocket layer is now using.
  `isProtocolSwitched()` is sticky: it stays true when the H1 operation is aborted or closed after the 101 was
  delivered (`switched_protocol`), as the completion is delivered on a worker at any time and, for a closed
  operation, `handleConnectionResult` would call `conn.close()` → `cancelAndClose()` on the WebSocket's socket
  (issue #5985).

The end state: H1/H2 idle connections are closed proactively by the poll op, invisibly to
callers, with a deterministic upper bound (`idle_timeout`) on how long a stale pooled connection
can survive.  Misbehaving peers that never close (infinite keepalive) no longer pin pool slots
indefinitely.

### HTTP Client Connection Reuse Safety (curl-aligned model)

The H1/H2 client connection manager applies a layered defense against handing
out a stale or dead pooled connection.  Each layer catches a different failure
mode; together they mirror curl's reuse-safety contract
(`Curl_conn_seems_dead` + `Curl_retry_request` + `TCP_USER_TIMEOUT` +
`CURLOPT_MAXAGE_CONN`) without violating Qore's async-I/O ownership model
(no user-thread `poll`/`recv` on fds owned by the I/O thread).

Layers, in firing order:

1. **I/O-thread proactive close** (peer-initiated FIN/RST during idle).
   The I/O thread's `Http1ClientPollOperationPriv::handleIdle` calls
   `recv(MSG_PEEK)` on a connection that's been idle for a tick; on EOF
   (rc=0), it transitions the op to `CLOSED`.  `op.isClosed()` becomes the
   authoritative liveness signal at conn-mgr checkout.  Documented in the
   "HTTP/1.1 and HTTP/2 Client Idle Close Policy" section above.

2. **Conn-mgr checkout-time stored-state checks** (Qore-side, in
   `qlib/HttpClientIo/HttpClientConnectionManager.qc:isConnectionAlive`,
   gated on `getActiveStreamCount() == 0`):
   - `op.isClosed() / hasError()` — authoritative I/O-thread state
   - `idle_timeout` cutoff (`now - getLastActivity() >= opts.idle_timeout`) —
     race-free against the periodic `maybeCleanupIdle` tick
   - `max_age` cutoff (`now - getCreationTime() >= opts.max_age`) — born-at
     TTL, curl `CURLOPT_MAXAGE_CONN` analog, defaults to 0 (off)

   All three are pure stored-state reads — no syscall, no I/O thread coupling.
   The C++ conn-mgr has the analogous checks via `evictDeadLocked` (which
   collects max-age-expired connections into an out-vector for
   `closeAndDerefAfterLockDrop` after `pool_lock_` releases — `closeConnection`
   is unsafe under `pool_lock_`).

3. **TCP_USER_TIMEOUT** (Linux/Solaris kernel-level safety net).  Set on
   manager-created TCP sockets via `Socket::setUserTimeout(int ms)` and
   re-applied in `qore_socket_private::confirmConnected` so it survives
   disconnect/reconnect cycles.  Bounds how long unacknowledged TCP data
   may sit before the kernel reports the connection dead with `ETIMEDOUT`,
   instead of hanging in the kernel's full TCP retransmit window
   (~15 minutes default on Linux).  Catches peer reboot, NIC failure,
   network partition, NAT rebind.  Default 30s.

   **Not** a half-open HTTP detector: if the peer's TCP stack ack's bytes
   but the application stops generating responses, `TCP_USER_TIMEOUT` never
   fires (nothing is unack'd).  Layer 4 covers that.

4. **Pre-RECV_HEADER `MSG_PEEK`** at the SEND→RECV_HEADER transition in
   `Http1ClientPollOperationPriv::handleSending` (around line 728).  On a
   reused connection (`next_stream_id > 1`), peeks for FIN immediately after
   the request body finishes writing.  Catches the narrow window where FIN
   arrived during the request write itself, surfaces it as
   `HTTP1-CONNECTION-CLOSED` so the conn-mgr retries on a fresh connection
   without waiting for the I/O thread to observe the same event.

5. **Application-level `io_timeout` + retry** (curl `Curl_retry_request`
   analog).  For the genuine half-open case (server's TCP stack alive,
   application silent — not caught by any of the layers above), a request on
   a reused connection that receives no data for `opts.io_timeout` fails with
   `HTTPCLIENT-TIMEOUT`, and the conn-mgr replays it once on a fresh
   connection within the request's remaining time.  The request's timeout
   (`request_timeout` or the caller's) is a hard deadline for the whole
   request (#6429): nothing is replayed once it has run out, so without
   `io_timeout` the half-open case ends the request with `HTTPCLIENT-TIMEOUT`.
   It can't mistake a slow legitimate response that keeps sending data for a
   dead connection.

   **Why no in-band timer.**  A fixed no-response timer in `handleRecvHeader`
   would be an application-layer latency check masquerading as a connection
   liveness check.  A legitimately slow response can exceed an arbitrary
   window and be falsely declared dead.  Curl uses the same model: no
   in-band timer; `Curl_retry_request` covers the race window via "first
   read failed with 0 bytes received on a reused connection" → retry.

Telemetry: layer 2's `idle_timeout` and `max_age` evictions log at WARN
level (`evicting connection N at checkout: ...`) — operationally relevant
signal for "why is the manager opening so many fresh connections?"  Tune
the timeout up if it fires more often than expected.

### HttpClientPollOperation.onComplete MRO Override Requirement

`Http{1,2,3}ClientPollOperation` inherit from both a QPP C++ base
(`Http{1,2,3}ClientPollOperationBase` → `SocketPollOperationBase` → `AbstractPollOperation`)
and a Qore-language base (`HttpClientPollOperation`).  `AbstractPollOperation::onComplete`
at `lib/QC_AbstractPollOperation.qpp:84` is a **no-op** — it exists only to satisfy the
pollop method contract in classes that don't care about completion notifications.

Qore's method resolution walks the first-listed parent before the second, so
`evalMethod("onComplete")` on a concrete `Http1ClientPollOperation` instance resolves to
`AbstractPollOperation::onComplete` (reached via the C++ base chain) instead of the real
`HttpClientPollOperation::onComplete` at `qlib/HttpClientIo/HttpClientPollOperation.qc:104`.
The net effect is that `handleCompletion()` is never called, `handleConnectionResult()` is
never called, and closed/errored/idle-timed-out connections are never removed from the pool.

The fix is two-layered:
1. `HttpClientConnectionManager::submitConnectionToController()` sets
   `"has_on_complete": True` in the submit info hash, which is an explicit escape hatch
   documented at `lib/AsyncIoControllerPriv.cpp:715-727` for cases where
   `findMethod("onComplete")` returns the wrong parent's implementation.  This forces the
   controller to dispatch `onComplete` via the worker pool.
2. `Http1ClientPollOperation`, `Http2ClientPollOperation`, and `Http3ClientPollOperation`
   each declare a concrete `onComplete(hash<SocketPollResultInfo>)` override in
   `qlib/HttpClientIo/Http{1,2,3}ClientPollOperationImpl.qc`.  Declaring the method directly
   on the concrete subclass forces Qore's method resolution to pick this class's version
   first, bypassing the MRO flaw.  H1's override additionally checks `isProtocolSwitched()`
   as described in the idle-close policy section above.

**Rule for future poll op classes:** if a Qore-visible class inherits from both a QPP C++
base and a Qore module base that both define the same method, the concrete subclass must
declare the method itself to force Qore method resolution, and any controller submission
must pass `"has_on_complete": True` (or the equivalent flag for other overridable methods).

### C++-side close notification — `AbstractHttpPollConnectionPriv::onClosedHook`

The `onComplete` MRO override above describes how the **Qore-side**
`HttpClientConnectionManager` learns that a pooled connection has closed: the controller
dispatches `onComplete` via the worker pool, the Qore method walks the manager chain, and
`handleConnectionResult()` evicts the connection from the pool.

The C++ connection manager uses a parallel close-notification path that bypasses Qore method
dispatch entirely:

- `AbstractHttpPollConnectionPriv` exposes a virtual `onClosedHook()` method.
- `setClosed()` fires the hook exactly once on the first CONNECTING/READY → CLOSED
  transition, after releasing its internal lock and after signaling all `ready_notifiers`.
  A `bool on_closed_hook_fired` field guards the one-shot semantics under the existing
  `lock`.
- C++ connection wrappers (e.g., `Http1ClientConnection`) override the hook to forward to
  a registered manager via a back-pointer.
- The C++ manager registers itself via `connection->setManager(this)` after construction
  and calls `connection->setManager(nullptr)` before destruction (the lifetime contract).

There are two supported close-notification mechanisms:

| Layer | Close-notification mechanism |
|-------|------------------------------|
| Qore `HttpClientIo::HttpClientConnectionManager` | `onComplete` MRO override → worker pool dispatch → `handleConnectionResult` |
| C++ `HttpClientConnectionManagerBase` | `onClosedHook` virtual → direct manager call from `setClosed()` |

Both paths rely on the same `setClosed()` invariant: state transitions to CLOSED on the
first call, the broadcast and notifier signaling run, and (with the new addition) the
hook fires exactly once.  The Qore-side `onComplete` dispatch is still triggered by the
controller's own cache cleanup independently of the hook, so there is no duplicate
notification — the Qore manager sees `onComplete`, the C++ manager (when present) sees
`onClosedHook`, and a connection is owned by exactly one of them at a time.

### The result of an aborted operation follows its abort()

A canceled operation, and one that times out, is aborted before its result is delivered, so that the receiver of the
result (the waiter on its result queue, or its `onComplete()`) sees it aborted: an HTTP/2 SSE stream's
`SseStreamCloseNotifier` acts on the end of the connection only when `Http2PollOperation::isStreamPeerClosed()` is
true, which `abort()` makes it.  An `abort()` that runs on a callback worker (one implemented in %Qore, or a C++
operation's that `needsWorkerDispatch()`) was dispatched as a work item of its own, and the result was delivered on
the I/O thread at the same time (pushed to the result queue, or `onComplete()` dispatched as another work item), so
the result could be handled before, or while, `abort()` ran: a removal of a listener then left the SSE stream of an
HTTP/2 connection running, as its notifier saw the connection open.

The result is now delivered by `AsyncIoControllerPriv::AbortThenDeliverTask`, which `doCancelIntern()` and Phase 3
(for a timeout, after the operation's last state event and its removal from the cache) hand to the `DT_ABORT` item:

- the worker runs the task after `abort()` returns, in the same item, after ending a cancellation aimed at `abort()`
  and clearing the thread-local data that it set, as between two items: the task pushes the result to the result
  queue and calls `onComplete()` itself, so a stop of the dispatcher, which waits for the item, waits for it too
- unless the operation's Program or owner has begun to shut down while `abort()` ran: the task is then discarded, as
  an `onComplete()` queued as an item of its own would have been
- a discarded task (the item is discarded at `enqueue()`, drained by `markOwnerShuttingDown()`, skipped by the worker,
  or left at a stop of the dispatcher) pushes the result to the result queue only; at `enqueue()` on the I/O thread
  it is discarded there, so the result does not wait for a worker

So an `abort()` that runs on a worker must not wait for the receiver of its result, and a synchronous `exec()` of a
C++ operation whose abort `needsWorkerDispatch()` gets its timeout result only when a worker has run the abort.  The
ordering is checked by `qore/classes/AsyncIoController/asyncio_abort_before_result.qtest` (with the debug hook
`dbg_async_io_on_complete_dispatched()`), and the discarded deliveries by `asyncio_abort_discard.qtest` there, which
runs the dispatcher with a single worker held by a blocked `abort()` and marks an owner as shutting down with the debug
hook `dbg_async_io_mark_owner_shutting_down()`.  The discard at a program shutdown has no test of its own: it takes the
same path as an owner's, from a check of `shutting_down_programs` beside that of `shutting_down_owners`.

### Two lanes

`QoreCallDispatcher` splits the work over two lanes (`QoreCallDispatchLane`), each with its own queue, worker threads,
lock (`m`) and lock for the Qore-level `continuePoll()` calls (`qore_continue_poll_lock`):

- `governed`: the items whose submitter was governed by a `SandboxManager` (`AsyncIoSandboxContext::manager`);
- `host`: all others, and the items without a context.  A context with a policy manager alone is one of host code that
  runs with the policy of a caller (`SandboxManager::createTrustedBuildCall()`), such as the connections, timers and
  watches of a host's connection manager that a request of a sandbox starts and that all users of the manager share.

A callback or a step of sandboxed code that takes long, or that queues much work, thus takes no worker, queue lock or
step lock that the work of the host needs.  The steps of each lane run one at a time, as before; a step of the host and
one of governed code can run at the same time.  `setMaxCallbackWorkers(n)` sets the limit of each lane.

Two kinds of items are not submitted by any code, and take the context of the code that caused them:

- **Releases** (`DT_RELEASE`): the references that the controller drops for an operation or a timer, whose destructors
  can be those of sandboxed code, keep the context of its submitter (`AsyncIoDeferredRelease::setContext()`).
  `release()` applies it wherever it runs: on a worker, on the thread of other code that cancels the operation, or at
  the stop of the dispatcher.  The caller of a synchronous `exec()` releases them in the context that it runs in.  The
  last reference of an operation that is dropped without the controller (`releaseOpOnWorker()`) takes the context of
  the code that drops it.
- **Native tasks** (`dispatchNativeTask()`): the context that the operation keeps of its submitter, given with the task,
  as a C++ step on the I/O thread does not run in it: the acquisition of the connection for a redirect of the HTTP
  client.

What covers the work of the whole controller covers both lanes:

- **Lock order:** where both lanes are locked, the governed lane's lock is taken first, so that no thread waits for it
  while it holds the host lane's.  Nothing else is locked under them.
- **General flush** (`waitForIdle()`, `waitForAppIdle()`): `waitForLanes()` waits until the governed lane has no work,
  then checks the host lane with both locks held, and begins again if that has work.  Only a callback of the governed
  lane waits for its own lane alone: a callback of the host that flushes waits for it, and each would wait for the
  other.
- **Flush of a server that stops** (`AsyncIoController::flushHostCallbacks(owners)`): waits for the host lane as a
  general flush does, but in the governed lane only for the callbacks of the given owners (`ownersIdleLocked()`): a
  callback of a sandbox that has nothing to do with the server can take any time.  Called by governed code it is a
  general flush.  The callbacks of an owner are counted in its entry of `active_per_owner` (`OwnerCount::callbacks`)
  from the time that they are queued until their references have been released, so one that runs for no application
  (the code of a thread that a module started) is waited for too, and a worker allocates nothing to count it.  A
  release in the governed lane counts there as well (`AsyncWorkItem::release_counted`), as the destructors that it runs
  can use the server: its owner is that of the operation or timer whose references it releases, which the context
  captured at the submission holds (`QoreSandboxContext::async_owner`).  It has no owner of its own: a mark of the
  owner does not drop it, and `flushCallbacksByOwner()` does not wait for it.  One that is parked for a Program that
  ends is not counted: the thread that ends the Program releases it.
  `asyncio_flush_host_callbacks.qtest` checks it.
- **Program marks:** `markProgramShuttingDown()` marks and drains both lanes in one critical section; all memory is
  reserved before the first change, so a failure to allocate leaves both queues and marks as they were.
- **Owner marks and the waits for a Program or an owner** take one lane after the other: the marks are set in both
  before the first wait, and a marked Program or owner starts no callback in either.
- **A step that is dropped** (its Program or its owner ended before a worker ran it) still sends a result to the I/O
  thread, `AsyncIoStepEnd::Discarded`, and the operation ends as canceled.
- **Stop:** both lanes stop taking work, the workers of both end and the queues of both are taken before the first item
  that is left is released, as a destructor that a release runs can flush the callbacks.

`qore/classes/AsyncIoController/asyncio_sandbox_lane.qtest` checks the lanes with one worker each, and
`asyncio_steps_serialized.qtest` that the host's steps run one at a time.

### QoreCallDispatchLane Worker Loop Ordering Contract

`QoreCallDispatchLane::workerLoop` at `lib/AsyncIoControllerPriv.cpp` processes async work items
on a pool of worker threads.  Each item carries a `QoreProgram* pgm` reference (taken by
`enqueue()` to keep the Program alive while the worker processes the task) and is counted in
`active_per_program[pgm]` for the duration of processing.

The **ordering contract** for completing a task is:

```
1. Dispatch the task (evalMethod or similar)
2. Deref captured objects (a `DT_RELEASE` item's release set, then spop_obj, result, callback, args)
3. Under m: decrement active_processing AND active_per_program[pgm]; broadcast pgm_idle_cond
4. Deref async_item.pgm (may trigger Program destruction)
```

Step 3 **must** happen before step 4.  Rationale: if step 4 is the final reference to the
Program, its destructor runs `aio_program_cleanup()` → `cancelByProgram()` →
`waitForProgramIdle()`, which blocks until `active_per_program[pgm]` reaches 0.  With the
reverse ordering, the current worker is still counted as active during its own Program
destructor → the worker waits for itself and deadlocks.

If the worker drops the final Program reference before decrementing its active counters, Program
destruction can run `aio_program_cleanup()` on the same worker and wait for the worker's own
counter decrement.  The result is a self-wait in `waitForProgramIdle()`.

**`async_item.pgm` holds the Program alive during step 3**, so previous object derefs in step
2 cannot access a freed Program — this is why step 3 can safely do the decrement before step 4
without introducing a use-after-free.  Any future changes to `workerLoop` that introduce new
per-program state must maintain this ordering contract.

### Thread Scaling

A controller runs one I/O thread per CPU available to the process by default, at most
`AsyncIoControllerPriv::DEFAULT_MAX_IO_THREADS` (8): `getDefaultIoThreadCount()` counts the CPUs in the process's
CPU affinity mask on Linux (so a `taskset` or cpuset limit counts) and uses `std::thread::hardware_concurrency()`
elsewhere.  On Linux the count is also at most the CPU time the process's cgroups allow
(`getCgroupCpuLimit()`): a container started with a CPU limit (`--cpus=2`) keeps all of the host's CPUs in its
affinity mask but cannot use more CPU time than its quota, so more I/O threads would only add context switches.
The limit is the quota divided by the period, rounded up, of the process's cgroup and each of its parents up to the
mount point, the lowest one counting: `cpu.max` in the cgroup v2 hierarchy and `cpu.cfs_quota_us` /
`cpu.cfs_period_us` in the cgroup v1 `cpu` hierarchy, found through `/proc/self/cgroup` and
`/proc/self/mountinfo`; `max`, `-1` or a file that cannot be read or parsed sets no limit.  I/O threads are CPU-bound (epoll/kqueue + continuePoll), so more threads than CPUs adds context
switching overhead without benefit; beyond a few threads the gain for one process is small, while operations that
involve every I/O thread (`cancelByOwner()`, `cancelByProgram()`, `cancelBySocketHash()`, `cancelByKey()`,
`getInfo()`, the global `waitForProcessing()`, `Quit`) cost more with each thread, and a host often runs several
%Qore processes, each with its own controller.

The `QORE_IO_THREADS` environment variable, read when the controller is created, sets any positive count, and
`AsyncIoController::setMaxIoThreads(n)` does so while the controller is stopped (`n = 0` restores the default).
Sockets are spread over the threads by the hash of their route key (see [I/O Thread Routing](#io-thread-routing)),
so the load of one busy connection stays on one thread.  The callback worker pools are sized separately
(`setMaxCallbackWorkers()`, for each of the [two lanes](#two-lanes)).

Any changes to queue or EventNotifier handling must preserve the acknowledge-and-recheck loop in `processCommands()` and the post-processCommands re-check protocol described
above. Any changes to HTTP/2 frame processing must preserve the flush-after-receive pattern and the extended
CONNECT rejection layers.

### Sending control frames while installing a WebSocket decoder

`ChannelAction::installFrameState()` feeds bytes received with the CONNECT response and drains the old channel
under the action's mutex before publishing the decoder. It runs on the application thread, and a buffered ping,
close or invalid frame can immediately send a pong or close. Meanwhile the I/O thread can be waiting for the same
action mutex to dispatch another response. A synchronous controller send here deadlocks both threads and strands
controller cancellation, including a later `Program` destructor.

The HTTP/2 and HTTP/3 `send*StreamDataForAsyncPoll()` helpers therefore enqueue directly on their locked protocol
sessions from **every** calling thread. They perform no socket I/O. Off the I/O thread they wake the controller,
which alone flushes pending bytes; on the I/O thread the current poll cycle flushes them. The public synchronous
send methods retain their synchronous behavior.

`AsyncIoFrameSendTest` holds the controller lock on another thread and calls each helper on an application thread
with a socket lacking a protocol session. The error must return without submitting a controller command. A bounded
hold releases a broken synchronous implementation, so the regression reports a failure instead of hanging.
