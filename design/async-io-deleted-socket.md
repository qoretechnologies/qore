# Async I/O controller: a deleted socket object must evict its operation

Copyright (C) 2026 Qore Technologies, s.r.o.

## Status

Implemented.  When the socket object backing a registered async I/O operation is deleted while the operation is
still in the controller's wait set, the operation is ended with a `SOCKET-CLOSED` error and removed, instead of
being re-queried on every I/O loop iteration forever.

Relevant code:

- `lib/AsyncIoControllerPriv.cpp` — `makeSocketWaitGenerationException()` (Phase 2) ends the operation when its
  socket object is deleted; `refreshSocketWaitGeneration()` and `hasSocketWaitGenerationChanged()` (Phase 3 and
  the sync-wait helper) no longer query a deleted object.
- `include/qore/intern/qore_socket_private.h`, `lib/QoreSocketObject.cpp`, `lib/ql_debug.cpp` — the DEBUG-only
  `dbg_force_async_io_deleted()` test hook.

## The defect (a client-triggerable denial of service)

The async I/O controller holds, per operation, the operation's `poll_info`, whose `socket` key references the
`Socket` QoreObject it is waiting on.  An explicit `delete` of that object — or deleting an object that owns it —
runs its destructor and sets its status to `OS_DELETED` while the wrapper lives on (a deleted-but-referenced
object), because the controller still holds a reference.

Three controller functions resolve the socket's private data with
`QoreObject::getReferencedPrivateData(CID_SOCKET, &xsink)`.  For an `OS_DELETED` object this **raises**
`OBJECT-ALREADY-DELETED`, and constructing that exception collects the thread's call stack.  The functions then
clear the sink and return, so the exception is dropped — but the operation is never ended.  A deleted socket also
never establishes a wait generation, so the existing stale-fd guard (`makeSocketWaitGenerationException()`, gated
on `socket_wait_generation_valid`) never fired for it.

The result: the operation stays in the wait set, its (still-registered, still-firing) fd keeps the controller
re-queuing it, and every iteration pays the cost of raising and dropping a backtrace exception in
`refreshSocketWaitGeneration()`.  The I/O thread spins at 100% CPU, HTTP serving stops, and the process will not
shut down.  A profiler sample shows ~85% of the I/O thread in `refreshSocketWaitGeneration` →
`getReferencedPrivateData` → `ExceptionSink::raiseException`.

It is reachable by an ordinary client.  A client that opens a log WebSocket with a large history
(`Qorus-Log-History: 10000`) and disconnects immediately — while the server is still draining the history frames
that `WebSocketHandler` queued and flushed through `enableDirectSend()` — leaves an operation registered on a
connection whose backing object is then torn down.  The next log activity starts the spin.  A small history, or
letting the drain finish before disconnecting, does not trigger it: the trigger is the disconnect during the
queued-frame drain.

## Two teardowns reach this

The backing socket object can be gone in two different ways, and the fix must handle both:

- **Clean close**: the connection object is derefed and the socket object is *deleted* (status `OS_DELETED`).
  `getReferencedPrivateData()` raises `OBJECT-ALREADY-DELETED`.
- **Abrupt drop** (the real-world case: a client that crashed, was killed, or closed its tab — the OS closes TCP
  with no WebSocket close frame): the socket is torn down and its `CID_SOCKET` private data is *released*, but the
  object itself stays live (`OS_OK`) and registered while its fd stays open and keeps firing.
  `getReferencedPrivateData()` then raises an *incompatible-class* error instead — so a fix that only checks
  `isValid()` (deleted) does not catch it, and the spin continues.  This is why a first fix that handled only the
  clean close left the DoS open.

## The fix

A socket object that no longer provides socket private data — deleted **or** released — is a terminal condition,
detected without raising, with one non-raising fetch that covers both:

- New `QoreObject::getReferencedPrivateDataIfExists(cid)` returns the referenced private data if the object is
  valid and still holds it, otherwise `nullptr`, and never raises (a deleted object, an object with no private
  data, and one that no longer holds private data for the class ID all return `nullptr`).
- `makeSocketWaitGenerationException()` fetches the socket with it.  On `nullptr` it ends the operation with a
  `SOCKET-CLOSED` exception hash — which routes it through the controller's normal Phase 3 completion-and-eviction
  path (unregister from the event loop, deliver the error its callers already handle, erase the cache entry) —
  **when** the object is deleted or is still a Socket-class object (`validInstanceOf(CID_SOCKET)`), so the
  operation is gone after one iteration instead of spinning.  A pollable that is not a Socket at all (for example
  an `EventNotifier` used as a poll target) also fetches as `nullptr`; that is normal and is **not** terminal — it
  has no wait generation and returns `nullptr` as before.
- `refreshSocketWaitGeneration()`, `snapshotSocketWaitGeneration()` and `hasSocketWaitGenerationChanged()` use the
  same non-raising fetch and skip (do not establish/change a generation) when it is `nullptr`, so no backtrace is
  built even in the window before Phase 2 ends the operation.

`return` from the controller's own frame was never the issue; these four functions are the only ones that queried
the socket object's private data on the hot path.

## A socket deleted before its wait is registered (qore#8092, qore#8043)

The eviction above needs the operation to run again: Phase 2 checks only the operations that it steps.  An operation
whose socket is registered runs again when the socket is deleted, as the deletion closes the descriptor that the
registration holds, and the close wakes the operation (see `addSocketFd()`).  An operation whose step asked to wait
for a socket that another thread then deleted, before the I/O thread registered the wait (in Phase 3 for a step on
the I/O thread, or when it processes the `ContinuePollResult` command of a step on a callback worker), has no
registration yet, and no close wakes it.

An operation whose step asks to wait for no event of its open socket (it waits for a wake or a timer only) does not
register the descriptor either.  The socket itself then has the close wake of the operation: see
`holdOpenSocketWake()`, which makes it again with each registration, as a wake runs once.  Coverage:
`examples/test/qore/classes/AsyncIoController/asyncio_direct_close_wake.qtest`.

The registration resolved the socket with the raising `getReferencedPrivateData()`: the `OBJECT-ALREADY-DELETED`
exception was left pending, to be logged as "discarding an exception left pending by a Phase 3 cache update or result
delivery", and the operation was neither registered nor run again, so it never completed (the listening socket of an
HTTP listener deleted right after `addListener()`: its accept operations ended only with the controller's stop).

The registration path now resolves the object without raising:

- `getSocketFromPollInfo()` leaves the socket hash empty, with no exception, for a deleted object or a Socket whose
  socket was torn down (a live object that is not pollable still raises, as the operation's error); both of its
  callers then queue the operation as a new entry (`new_entry_ids`), so that Phase 2 ends it with `SOCKET-CLOSED`;
- an object deleted after that lookup, before its descriptor was registered, is seen by
  `updateEventLoopRegistration()`, `updateEventLoopRegistrationIntern()` and `applyEventUnion()` with
  `getReferencedPrivateDataIfExists()`, and its socket hash is woken (`wake_socket_hashes`), with the same result.

Coverage: `examples/test/qlib/AsyncSocketIo/DeletedSocketWaitRegistration.qtest` (an operation implemented in Qore,
whose step runs on a callback worker, and whose wait the I/O thread registers when it processes the
`ContinuePollResult` command; the test deletes the socket while the I/O thread waits before the registration) and
`examples/test/qore/classes/AsyncIoController/asyncio_deleted_socket_wait_registration.qtest` (the C++ accept and
receive operations of a plain `Socket`, whose steps run on the I/O thread, which registers their wait in Phase 3),
and the case "the listening socket is deleted after an accept asked to wait for it" of
`examples/test/qlib/HttpServer/HttpServerDeletedListenerObjects.qtest` (the C++ accept operation, whose step runs on
the I/O thread).
The pause is the DEBUG-only `dbg_async_io_pause_wait_registration()` test hook
(`AsyncIoControllerPriv::dbgPauseWaitRegistration()`).

## A pollable object that is not a Socket, being deleted (qore#8116)

The private data of a builtin class is freed by the class's destructor, and the object is marked deleted
(`OS_DELETED`) only after all of its destructors have run: while the destructor of a class inherited ahead of the
builtin class runs, the object has no pollable private data, but `isValid()` is still true.  `getSocketFromPollInfo()`
told a gone object from one that is not pollable with `isValid()` and `validInstanceOf(CID_SOCKET)`, which covers a
Socket, but an `EventNotifier` or a `File` in that state was taken for a live object that is not pollable and looked
up with the raising lookup: `OBJECT-ALREADY-DELETED` was left pending, and the operation was neither registered nor
run again.

`is_pollable_object_gone()` now tells them apart with `isCurrent()`, which is false for a deleted object and for one
whose destructor is running: an object without pollable private data is gone if it is not current, or is a Socket.
`makeSocketWaitGenerationException()` likewise ends the operation of a non-Socket object that is not current and has
no pollable private data, so that the operation, run again, ends with `SOCKET-CLOSED` while the destructor still runs,
instead of stepping until the object is deleted; `isCurrent()` is one atomic load for a live object, so a healthy
operation makes no extra lookup.

Coverage: `examples/test/qlib/AsyncSocketIo/DeletedPollableWaitRegistration.qtest` (an `EventNotifier` and a `File`
whose class inherits a class with a destructor that holds, ahead of the builtin class; a plain `EventNotifier` deleted
during the pause, which the #8092 change already ended, guards the deleted case).

## The result of a step on a callback worker (qore#8116)

When the I/O thread processes the `ContinuePollResult` command of an operation that still waits, it polls the
operation again at once if its object has data buffered above the kernel (`hasPendingData()`: TLS, HTTP/2).  It used
to find that out with a lookup of its own ahead of the registration: a probe for an `EventNotifier` with the raising
`getReferencedPrivateData(CID_EVENTNOTIFIER)`, which raised `OBJECT-INCOMPATIBLE`, with a call stack, for every step
on a Socket, then a raising lookup of the pollable private data, and both raised `OBJECT-ALREADY-DELETED` for a
deleted object.  `getSocketFromPollInfo()` now returns `hasPendingData()` with the lookup that registers the wait,
which does not raise for a pollable object; the `EventNotifier` probe is gone, as an `EventNotifier` never has pending
data (`QoreEventNotifier` does not override `hasPendingData()`).  The io_uring setup after a Phase 3 registration
looks the Socket up with `getReferencedPrivateDataIfExists()` too.

Coverage: `examples/test/qore/classes/AsyncIoController/asyncio_step_result_pollable_lookup.qtest` counts the private
data lookups that raised (the DEBUG-only `dbg_object_raised_private_data_lookups()`) while an operation steps on a
readable Socket, and while the I/O thread processes a step result whose `EventNotifier` was deleted after the step.

## Relation to the DatasourcePool delete-in-use fix (ba2611c2)

This is the same lifecycle class as `ba2611c2` ("deleting a DatasourcePool in use released its configuration
twice"): a Qorus portable group tears down a runtime object — a pool, a connection, a socket — while another
subsystem still holds and uses it.  `ba2611c2` fixed a double free on the DatasourcePool side; this fixes a spin
on the AsyncIoController side when the object still in use is a socket with a registered operation.  They are
distinct defects (double free vs. busy spin) with a common root cause (delete-while-in-use), fixed independently.

## Version exposure

The async I/O controller and its socket-wait machinery are **not in any released Qore**.  The controller was
added in `4279a740` (2026-03-02, QUIC/HTTP/3 support); socket I/O became controller-backed, introducing
`makeSocketWaitGenerationException()` and the `getReferencedPrivateData`-on-a-deleted-object pattern, in
`130795f2` (2026-05-03); and the `WebSocketHandler` `enableDirectSend()` queued-frame-drain path that triggers it
was added in `272625c4` (2026-06-02).  All are on `develop` only, heading to the unreleased Qore 3.0.0; the latest
released Qore is 2.2.1.  Only an instance running a Qore 3.0 development build is exposed.

## Coverage

`examples/test/qlib/AsyncSocketIo/AbruptDropEviction.qtest` registers an operation on a readable socket (so the
controller keeps it queued), simulates the backing object being deleted with the one-shot `dbg_force_async_io_deleted()`
hook, and asserts the operation is evicted promptly with `SOCKET-CLOSED` rather than spinning.  Deleting the object
for real would close its fd, so the event-driven controller would stop re-queuing the operation and never reach the
deleted-socket path; the hook reproduces the production state — object gone, fd still firing — deterministically and
without a race, exactly as `dbg_force_fd_swap_next_wait()` does for the sibling stale-fd case.  With the fix reverted
the operation never completes and the test's bounded `Queue::get()` times out.
