# Async happy-eyeballs races in HttpClientIo

`HttpClientConnectionManager::acquireConnectionAsync()` (and `ensureConnectionAsync()`, the request poll
operation `HttpClientRequestPollOperation` and RestClientIo's asynchronous connector and connection-monitor ping,
which use it) connects to a new `https` origin with protocol `"auto"` by racing HTTP/3 against HTTP/2 (and
HTTP/1.1 once the server refused HTTP/2 via ALPN), as the synchronous `getConnection()` does.  This document
describes who drives such a race and what its callers see (qore#8913, qore#8922).  The synchronous race and the
background race that a synchronous caller's deadline leaves behind are described in
[HttpClientIo.md](HttpClientIo.md).

## The manager owns the race

There is at most one async race per pool key (`async_races{key}`, guarded by `async_race_lock`).  The race is
driven by the manager, never by its callers:

- **Start.**  The first call for a new key creates and submits the HTTP/3 candidate, registers the race (before
  it claims the creation of the key, see the qore#8891 section of [HttpClientIo.md](HttpClientIo.md)), arms the
  100 ms stagger timer and takes the race's first step at once (`startAsyncHE()`), so an HTTP/3 connection that
  settled already costs no extra wake.  If the first step does not end the race, the race is counted in
  `in_flight` (`driven`), the caller becomes its first waiter, and, after `async_race_lock` is released,
  `heWatchAsyncRace()` arms the race's watch.
- **Waiters.**  A call while the race exists does not step it (`joinAsyncRaceLocked()`): it gets a fresh
  `EventNotifier`, which is added to `race.waiters`, and the race's HTTP/3 candidate as the connection it
  tracks.  Every waiter is notified once, when the race ends, and the list is cleared then.  A waiter that is not
  polled any more (its request was cancelled, aborted, timed out or dropped, or its notifier was
  dropped) costs only its notifier until the race ends; leaving needs no action.  A call adds a waiter each time,
  so the callers that poll their notifier with a timeout (the request operation, RestClientIo's connector and its
  connection-monitor ping, with a 1 s tick) do not call again on a tick while the candidate that they track is a leg
  of the race in flight (`isUnresolvedRaceLeg()`): they wait again on the same notifier.
- **The race's notifier.**  `race.race_notifier` is registered on every candidate (`registerReadyNotifier()`),
  and the stagger and recheck timers signal it (only while the race is still the key's current one).
- **Steps.**  `heWatchAsyncRace()` submits an `HttpClientRaceWatchOperation` on the race's notifier, owned by
  the manager's `owner_id`, with a timeout of the race's remaining bound, and adds a safety timer (bound plus
  `AsyncQueueSafetyGraceMs`), as the synchronous background race does.  Each watch has a sequence number
  (`watch_seq`); the completion of the watch or the safety timer, whichever comes first, takes one step
  (`heStepAsyncRace()`, `stepped_seq`) on a callback worker of the I/O controller.  The watch is armed without
  `async_race_lock`: `submit()` can complete an operation synchronously (a stopped I/O thread), and its completion
  takes the lock.
- **A step** (`heStepAsyncRaceLocked()`) acknowledges the race's notifier, then reads the candidates' states
  (`heAdvanceAsyncRace()`): it starts HTTP/2 when the stagger ends or HTTP/3 settles without connecting, starts
  HTTP/1.1 when HTTP/2 is refused via ALPN (which extends the race's bound by a connect timeout), commits the
  winner in the order of preference HTTP/3, HTTP/2, HTTP/1.1, or fails the race when no candidate connects any
  more or its bound (`race_deadline`, the connect timeout plus the grace) passed (`heAsyncTerminal()`).  A race
  that goes on is watched again.
- **A failure of a step** (any exception, also a cancellation or interruption of the callback worker) ends the
  race (`abandonAsyncRaceLocked()`, with the cancellation of the thread deferred): its candidates are closed and
  the error is the race's.  A cancellation or interruption of a worker is not the waiters' own, so they see it as
  `HTTPCLIENT-CONNECT-ERROR` with the original error as the argument (`heAsyncRaceError()`).  A race that cannot be
  watched (the submit or the timer fails) ends the same way (`heFailAsyncRace()`).

## The end of a race

Every end of a race goes through `removeAsyncRaceLocked()` with `async_race_lock` held, and `endAsyncRace()`
(run with the cancellation of the thread deferred) cancels the race's timers and its safety timer, then releases
the creation claim, drops the race's `in_flight` count (signalling the race's notifier, so that a pending watch
completes at once and its step finds the race ended), and notifies the waiters, in this order, so that a waiter
that wakes finds the race's work done.

Each watch holds a count of its own in `in_flight`, taken under `async_race_lock` while the race is still current
(`heWatchAsyncRaceIntern()`) and released by the one step of the watch (by its completion or its safety timer,
whichever comes first) when that step is done, after it armed the next watch; a watch that cannot be submitted
releases it at once.  The race's own count therefore can be dropped when the race is removed: a watch that a thread
submits after the race ended, also after the `cancelByOwner()` and callback barrier of `closeAll()`, keeps the
manager's drain waiting until its step has run, so no step runs against a deleted manager (as the synchronous
background race keeps its count across each watch it submits again).

- **Won.**  `heWinAsyncRace()` records the outcome of the losers, commits the winner (`heCommitWinner()` closes
  the losers and caches the protocol) and pools it (`finishAsyncRace()`), whether or not any caller still waits:
  a link slower than every request's timeout still gets a connection, as with the synchronous background race.
  The winner is pooled like a connection of the synchronous path: it is submitted to the controller, which applies
  the `idle_timeout` option, and if the pool of the origin already holds `max_connections_per_host` open connections
  that can take requests (`countOpenPooledLocked()`: neither closed nor draining), the winner is closed instead, with
  the close reason "the pool of ... was full when it won its protocol race (happy eyeballs)", and its outcome is
  "lost".  The check and the close (`poolRaceWinnerLocked()`, `closeUnpooledRaceWinner()`) are those of the winner
  of a synchronous race that went on in the background (qore#8956).  A waiter that tracked it then acquires again
  and gets a pooled connection.
- **Failed.**  The race's error (`heThrowConnectError()`: a refused certificate is `SOCKET-SSL-ERROR`, a sandbox
  denial `NETWORK-ACCESS-DENIED`, a refused TCP connection `SOCKET-CONNECT-ERROR`, otherwise
  `HTTPCLIENT-CONNECT-ERROR`) is recorded as the outcome of each candidate, and the candidates are closed.  When the
  first step (in the caller's call) fails, the error is also raised to that caller.  A caller that calls
  `acquireConnectionAsync()` (or `acquireConnectionStatusAsync()`) again with a candidate of a failed race as the
  connection it tracks gets the race's error, and the connection is cleared, so that a caller that re-enters on each
  wake sees the error once and does not start a new race by accident.
- **Abandoned.**  `abandonAsyncHEForUrl()`/`abandonAsyncHEByKey()` are an optional early teardown: they end the
  race with `HTTPCLIENT-CONNECT-ERROR` ("abandoned before a protocol connected") for every waiter.  No caller has to
  call them, and the callers in HttpClientIo and RestClientIo (the request operation, the connector and the ping)
  do not: an operation that stops waiting leaves the race to the manager.  Like the other public entry points, each
  call is counted in `in_flight`, so `closeAll()` and the destructor wait for it.
- **Closed.**  `closeAll()` ends every race with `HTTPCLIENT-SHUTDOWN` under `async_race_lock`, and then waits for
  `in_flight`; the race's pending watch is cancelled with the manager's owner id.
  A step that has not begun is not waited for, and its watch is dropped (`dropRaceWatches()`), where the step may
  never run: on a callback worker and in a task of the I/O controller, and when
  `AsyncIoController::callbacksDiscarded()` is true.  That is so while the module's Program is deleted, and already
  from the time that the module cleanup has closed the Programs of all modules to other threads: a watch that
  completes by itself then has no step, as its callback worker cannot enter the module's Program, and the manager is
  deleted with the data of the module that holds it, before the HttpClientIo module's own Program is.  Every other
  thread waits for the step.  This includes a thread of a user's ThreadPool that is already in `closeAll()` when the
  Programs of the modules are closed: its step can be refused then, and it waits until the time limit, the connect
  timeout plus 5 seconds.

## The outcome of a candidate

`HttpClientConnection` holds the outcome of the race of which it was a candidate (`race_outcome`), set by the
manager only (`HttpClientIoSocketAccess::setRaceOutcome()`) under `async_race_lock`, before the race is removed:
`lostRace()` is True for a candidate that lost a race that was won (qore#8922), and `getRaceError()` returns
the error of a race that failed.  The winner has no outcome.

A caller that tracks a candidate (`HttpClientRequestPollOperation::connectionPending()` and
`checkConnectionFailure()`, `RestClientIoAsyncConnector`, `RestClientIoPingPollOperation`):

1. treats a candidate of a race in flight (`isUnresolvedRaceLeg()`, which takes `async_race_lock`) as pending,
   whether or not it settled itself: the manager signals the caller's notifier when the race ends, so poll ticks
   do not re-enter the acquisition;
2. after the race, raises the race's error as it is (`getRaceError()`), so a refused certificate stays terminal,
   and does not count a candidate that lost the race as a failed connection attempt (`lostRace()`): it acquires
   again and gets the pooled winner.

As the outcome is recorded before the race leaves `async_races`, a caller that saw the candidate is no longer an
unresolved leg reads its outcome.

## Locks and cancellation

The lock order is unchanged: an operation's own lock, then `async_race_lock`, then `pool_lock` or
`create_mutex`.  The step takes `async_race_lock` with the cancellation of the thread deferred
(`heBeginAsyncRaceStep()`), so the step's bookkeeping (its sequence number, its safety timer) always runs; a
pending cancellation of the worker is raised by the next cancellation point of the step, which ends the race as a
failed step.  The callback workers clear the cancellation of the thread after each callback.  Every release of
the claim and every end of a race run with the cancellation deferred (qore#8891).

The pooled fast path of `acquireConnectionAsync()` returns before `async_race_lock`; the dead connections that it
finds are evicted, as in the first scan of `getConnection()`, except a connection leased for a persistent session,
which is neither used nor evicted (#6194, qore#8964); the session's pinned connection is used before any other.  A
single connection for a protocol that is set is checked against the pool and `max_connections_per_host` under
`async_race_lock` before it is created and when it is pooled (see [HttpClientIo.md](HttpClientIo.md)).

## Tests

`examples/test/qlib/HttpClientIo/HttpClientAsyncRaceOwner.qtest` holds the race with a TLS server that answers
only after the test opens its gate and that selects only HTTP/1.1 with ALPN, with a UDP socket on the same port
that never reads (HTTP/3 stays connecting) or that refuses the datagrams.  It covers each way in which a caller
stops waiting (a cancelled Future, `abort()`, `cancelByOwner()`, a request timeout, a cancellation in the wait for
`async_race_lock`, a dropped synchronous operation or notifier), a waiter whose fellow waiter
left (qore#8913 F7), a candidate that lost the race with `max_connect_retries` 0 (qore#8922), the error of a failed
race for every waiter, a full pool, the idle timeout of an unwaited winner, `closeAll()` and a cancelled step of the
manager.  The cancellations of the steps at the `commit`, `finish` and `pooled` points of the step hook
(`dbgSetAsyncRaceStepHook()`) are in `HttpClientCreationClaimCancel.qtest`, and RestClientIo's connector and ping in
`examples/test/qlib/RestClientIo/RestClientIoAsyncRaceShare.qtest`.
