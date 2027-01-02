# HttpServer graceful drain on stop (qore#5899)

Status: implemented (branch feat/5899-stop-drain); David chose option A (see "Decision" below). The sections before
"Refined mechanism" are the original proposal; "Refined mechanism" and "Implementation notes" describe the code.

## Goal

When a server is stopped with drain, it:
- stops accepting;
- tells every client the connection is closing (HTTP/2 and HTTP/3: GOAWAY; HTTP/1.1: `Connection: close`);
- lets accepted requests finish, bounded by `drain_timeout`;
- then runs the current teardown, which aborts anything still running.

The semantics are the same for HTTP/1.1, HTTP/2 and HTTP/3. The wait is event-driven, with no polling or periodic
timeouts. A stop without drain keeps today's immediate teardown (GOAWAY followed by abort; see 82bfa48d4a).

## Why count connections, not requests

The controller does not track requests in flight, and the places where a request ends cannot all be observed from
Qore:
- **HTTP/1.1:** the fused send+idle+read operations, and fast routes answered on the I/O thread, never report that a
  send finished.
- **HTTP/2 and HTTP/3:** send completion is visible only through the opt-in response-send watch.

Adding per-request tracking to every path would touch every hot path, which is not acceptable for a stop-only
feature.

Instead, during a drain each protocol closes a connection as soon as it has no work left. The drain is complete
when every connection that existed at drain start has closed. Connection close is already reported to the controller
on every path (`handleConnectionClosed`, `handleHttp2ConnectionClosed`, lingering close, and the H3 session
lifecycle events). No hot path gains a per-request cost; only code that already runs at a close or state change
checks a drain flag.

## Mechanism

### Controller (HttpAsyncSocketIoController)

`startDrain(timeout drain_timeout)`:
1. Stop accepting: cancel the accept operations and close the listen sockets, using the existing `removeListener`
   logic without cancelling connections.
2. Mark `draining = True`. New requests on existing HTTP/1.1 connections are still served, but answered with close
   (see below).
3. Snapshot the connections and set a `Counter drain_pending` to their number. Each H3 session counts as one.
4. Per protocol:
   - **HTTP/1.1 idle** (KeepAlive state): close now. `addIdleConnection` already closes when `stopping`; this
     extends it to `draining`.
   - **HTTP/1.1 busy:** the response is sent with `Connection: close`, then the connection lingering-closes. Set
     `info.close` in `handleHeaderComplete`/`handleBodyComplete` while draining; that already disables the fused
     path. For a connection already inside a fused operation or a fast route, a C++ per-socket "close after this
     response" flag makes the operation finish with close instead of going idle (new; see C++ below).
   - **HTTP/2:** GOAWAY(NO_ERROR, last processed stream). The 82bfa48d4a path is reused, sent at drain start rather
     than at abort. The operation is put in drain mode, in which it closes the connection when the session's active
     stream count reaches 0. This is checked after each frame is processed or sent, on the I/O thread. A connection
     with no active streams closes at once.
   - **HTTP/3:** `Http3ServerPollOperation::shutdown()` is reworked:
     - Every session gets a GOAWAY notice.
     - Each session closes (CONNECTION_CLOSE) when its last request stream ends, and reports a session
       close event.
     - The listener operation ends when its last session closes.
     - The time-based `drain_start` check in `handleDraining` is removed: the controller's deadline replaces it.
     - A request arriving while draining no longer cancels the drain.
   - **Long-lived streams** (SSE, WebSocket, CONNECT tunnels, persistent queues): these have no end a drain could wait
     for. They are closed at drain start with their protocol's closing handshake, as `closeDedicatedConnections()` /
     `signalStreamingHandlersToStop()` do today, and are not counted.
   - **Delayed responses:** stay in flight. Their connection is counted and closes after the delayed response, which
     today's stop would drop.
5. Each close callback for a counted connection calls `drain_pending.dec()`, once per connection; closes are recorded
   in a set keyed by the connection hash.

`waitDrain(timeout)` returns `drain_pending.waitForZero(timeout)`. The Counter wait is woken by the last close, so
there is no polling.

### C++

1. **Http2PollOperationBase drain mode:** a `startDrain()` method sets a flag under op_lock. `continuePoll` closes the
   connection (state CLOSED, normal close path) once the flag is set, the GOAWAY is flushed, and
   `Http2Session::getActiveStreamCount() == 0`. The check is cheap, and only runs when the flag is set.
2. **Http3ServerPollOperation drain rework:** described above; needs per-session tracking of open request streams,
   which QuicSession already has for stream cleanup.
3. **HTTP/1.1 close after response:** a flag on the fused send/idle operations and the fast-route path. When set,
   the operation completes with close after the response instead of going idle. Set through the socket so that an
   operation already in progress sees it.

### HttpServer

- New option `drain_timeout` (default 5s). `quic_drain_timeout` stays as a deprecated alias, as prof confirmed.
- Drain entry points per the API decision. In every variant, the teardown after the drain is the current `stop()`
  sequence.

## Tests (fail first)

For each of HTTP/1.1 keep-alive, HTTP/2 and HTTP/3:
- A request in flight at stop completes with its full response.
- A new request after the drain starts is refused (HTTP/1.1: connection closed; HTTP/2: stream above last_sid
  refused; HTTP/3: GOAWAY).
- Idle connections close at once.
- A handler that never returns is cut off at `drain_timeout`.
- Stop without drain stays immediate.

All tests synchronize on events (PING/ACK, handler-entered queues), with no sleeps.

Tests whose expectations change:
- `HttpServerH3Streaming` `testH3ShutdownDuringStreaming`: stop() < 5s mid-upload. It now takes the drain timeout, or
  uses stop without drain.
- `HttpServerAsyncIo` `stopWithInFlightHandlersTest`.
- `HttpServerAsyncHttp2Multiplexed` shutdown tests.
- `HttpServerBoundedShutdown`.

## Open questions (David)

1. API: stop() drains and stopNoWait() is immediate, plus a non-blocking startDrain() (prof's recommendation); or
   option A (stopNoWait() starts the drain in the background, and immediate close is stop(False)).
2. The HTTP/1.1 fast-route and fused-operation flag is the largest C++ piece. Alternative: during a drain, route all
   HTTP/1.1 requests through the non-fused path, which the drain flag already does for new requests, and accept
   that a request already inside a fused operation goes idle and is then closed by the idle close. This is simpler
   and probably enough: that request's response is already being sent when the drain starts.

## Review requirements (prof, 2026-11-12)

1. The HTTP/1.1 close-after-response flag must cost nothing measurable on the hot path. It is read only where the
   response is finalized, or from connection state the path already loads. Measure with callgrind on the HttpServer
   request benchmarks (design/benchmarks/5587, as in #5759) before and after; no regression is allowed.
2. Long-lived streams at drain start:
   - WebSocket: a close frame with status 1001 (going away), and the peer gets the close handshake within the drain
     timeout, not an abrupt socket close.
   - SSE: the stream ends cleanly.
   - CONNECT tunnels: closed.
3. The PR notes list each changed stop-test expectation, with the reason.

## Decision (David, 2026-11-12): option A

- `stop()` drains: it stops accepting, sends GOAWAY on HTTP/2 and HTTP/3, sends `Connection: close` on HTTP/1.1 and
  closes idle connections, waits event-driven for at most `drain_timeout` (default 5s), then tears down.
- `stopNoWait()` starts the same drain in the background. `waitStop(t)` bounds the caller's wait: it returns -1 if
  listeners are still running when the timeout expires, and the shutdown goes on. The two-step shutdown (`stopNoWait()`
  + `waitStop(t)`) keeps working unchanged, verified with a shutdown test using this sequence.
- `stopImmediate()` is today's immediate stop (HTTP/2: GOAWAY; then abort). A separate method is used rather than a
  boolean argument, to match the existing stop()/stopNoWait()/waitStop() naming.
- `drain_timeout` replaces `quic_drain_timeout`; the old name stays as a deprecated alias.
- Docs and a release note describe the behaviour change.

## Refined mechanism (implementation)

Removing a connection from `connections` does not mean it has finished:
- an HTTP/1.1 connection is removed while its handler runs and re-added for the send;
- some state transitions remove an entry and re-add it.

So the drain counts with deterministic objects instead:

- **Connection tokens.** At drain start, every entry in `connections` gets a `drain_token`: an object whose
  constructor increments `drain_conns` (a Counter) and whose destructor decrements it. The token is carried in
  `HttpActiveConnectionInfo`. Every transition copies the entry, so the token lives exactly as long as some copy of
  the connection's entry, and it is released when the connection is gone. This is refcount-deterministic, and no
  removal site needs editing; only the few places that build a fresh entry for a connection (h2c upgrade) carry the
  token over.
- **Dispatch counter.** `dispatch_count` (a Counter) is incremented where an HTTP/1.1 request is dispatched (its
  entry is removed from `connections`, under the same lock) and decremented when the dispatch ends: after
  `handleRequestResult()` has re-added or closed the connection, or on a dispatch error. When the decrement happens
  while draining, the re-added entry gets a token first. This covers requests whose handler is running at drain
  start, which are in no entry. Its per-request cost is one Counter inc/dec pair; measure it.
- **Wait.** `dispatch_count.waitForZero(t)` first, then `drain_conns.waitForZero(remaining)`. Both are woken by the
  last decrement. After the first wait no untracked dispatch can exist, because every later dispatch belongs to a
  connection that has a token.
- **Long-lived connections need no exclusion.** WebSocket, SSE and CONNECT connections are closed at drain start
  with their protocol's close (WebSocket 1001), and their tokens are released when they close.
- **Event streams** are ended by the controller (qore#9937): `startDrain()` and `startListenerDrain()` call `close()`
  on each stream outside the lock, so that the data queued before is still sent, for which the drain waits at most its
  timeout. An HTTP/1.x stream is the operation of its connection's entry (or the pending one, while its header is
  sent). The streams of HTTP/2 and HTTP/3 connections are in `sse_streams` by connection (weak references), from
  `register_sse_close_notify` until their end is reported. A stream that was accepted before the drain started and is
  registered after it is closed when it is registered.  An event stream that a handler sends as the chunks of a
  response (`send_callback`) is not among them: it is a request in progress, which the drain waits for.
  A stream takes no events after its `close()` (`SSE-CLOSED`): an event source that is still sending is cut off.
- **WebSocket connections** are closed with their closing handshake before the drain waits. The stop of a listener does
  it for its paired QUIC listener too (`closeDrainedHandlers()`), as the drains of both run together: all handshakes
  start before the first wait.
- **HTTP/1.1 close:**
  - while draining, `handleHeaderComplete`/`handleBodyComplete` set `info.close`, giving `Connection: close`;
  - `handleRequestResult` forces `result.close` for requests already past the header;
  - idle connections in `KeepAlive` are closed at drain start;
  - fused send+idle operations and fast routes check a per-socket drain flag (C++) when they reach the idle wait, and
    end with close instead; operations already waiting idle are woken so that they see it.
- **HTTP/2:** `Http2PollOperationBase::startDrain()` (implemented): a GOAWAY, then the operation closes the
  connection when the session has no open stream and nothing left to write. The check reads an atomic flag on each
  read cycle and touches the session only during a drain.
- **HTTP/3:** one entry per listener, so its token is released when the listener operation ends, after its last
  session drains (the shutdown rework).

## Implementation notes (after the reviews)

- A drain counts the entry of a connection until it is removed. `addIdleConnection()` (where the entry of a response
  that an operation of its own sent is still there) and `closeUnsentConnection()` (the response cannot be sent, or its
  target was deleted during its delay) therefore remove the entry with the close of the socket.
- Every write of a connection's entry is `connections{uh} @= (draining ? withDrainToken(uh, ci) : ci)`:
  withDrainToken() keeps the token of the entry it replaces, or creates one, and sets the socket's drain flag on a
  connection that carries requests. A server that does not drain pays only the test of the flag.
- HTTP/1.1 close: while draining, the header of a request is marked close (`info.close`), so a handler's own
  response says `Connection: close` too; handleRequestResult() makes every result that would return the connection
  to idle close it, and sets the header of a response that it sends. Fast routes do not answer a draining connection,
  so its requests are answered on this path.
- Idle connections: the socket's drain flag has two levels (Socket::drainHttpConnection(bool idle)):
  - 1, set on every connection written while draining and on one with a request in progress: a keep-alive
    operation closes the connection after its response unless a request has arrived;
  - 2, set by startDrain() on connections that wait for a request when the drain starts, and on an HTTP/1.x
    connection registered after the drain took its snapshot (accepted just before the listening socket closed, or
    whose TLS handshake ended during the drain; drainNewH1Connection(), qore#7438): in addition, an operation that
    waits for a request ends at once if none has arrived (a read-header operation that has received no byte ends,
    and the controller closes the connection); a request whose bytes have arrived is read and served.
  A new connection is drained whether it was in the snapshot or not: one that never sends a request does not hold the
  drain until its read times out.
- The end of a dispatch is called on each exit of the dispatch functions (an on_exit block cost every request
  ~146k instructions in the AOT module, qore#5927).
- HttpServer refuses, with 503 and `Connection: close`, a protocol upgrade, a CONNECT (tunnel or extended CONNECT)
  or an event stream that a handler starts while the server stops.
- Measured cost (design/benchmarks/5587, release): +0.8% per keep-alive request, +0.7% per new connection; accepted
  by David.
- Measured cost of the per-listener drain (qore#7692; design/benchmarks/5587 server, callgrind Ir per request, release
  build, equal-length trees, N=1001, min over environment paddings 1/37/211/997/2003; accepted by David, 2026-11-26):

  | Benchmark | Base | qore#7692 | Delta |
  |---|---|---|---|
  | keep-alive | 5,047,400 | 5,050,237 | +2.8k (+0.06%) |
  | new connection | 6,449,720 | 6,474,192 | +24.5k (+0.38%) |
  | keep-alive, inline handler | 1,801,403 | 1,813,596 | +12.2k (+0.68%) |

  The remainder is the choice of the listener's dispatch Counter on each request (the read of
  `HttpListenerInterface::getDispatchCounter()` from the request's parameter, which takes the object's lock, and the
  reference-cycle scan of the Counter's reference that a request holds), the tests of `draining` and
  `have_removed_listeners` and their frame slots in `handleHeaderComplete()`, `handleBodyComplete()` and
  `handleRequestResult()`, and, for a new connection, the registration guards and drain checks in
  `handleAcceptComplete()`; the inline path is short, so the same fixed cost weighs more there. Removing it needs a
  restructured hot path (no per-listener count of the dispatches, or a Counter that costs nothing per request).
- qore#7509 (B', a request holds its server until its response has been handed to the I/O; HttpServer.qm,
  HttpServerAsyncIo): callgrind, Release build, instructions per request, (Ir(300) - Ir(100)) / 200 of one process
  that starts an HttpServer with a plain 200 handler and sends 100 or 300 sequential GET requests over one keep-alive
  HTTPClient connection; base: HttpServer.qm, HttpServerAsyncIo.qm and HttpAsyncSocketIoController.qc of
  1ffd8e79fc (before B') in the same build:
  - server side only (collected in HttpServerNativeAsyncTarget::onHttpRequest() / tryInlineRequest() and
    HttpAsyncSocketIoController::handleRequestResult(), --toggle-collect): base 4,877,667, head 4,926,247
    (+48.6K, +1.0%); two head runs differ by 1.5K;
  - whole process (client included): base 6,891,580 / 6,897,170, head +48.8K (+0.7%);
  - the controller and the new HttpRequestResultInfo::request_hold field alone cost 1K to 7K; the rest is in the
    HttpServer.qm request path, spread over many small runtime calls (local variable handling, member lookups by
    name), not attributed; accepted by David, the per-request cost is followed up in qoretechnologies/qore#7765.
- Measured cost of the HTTP/1.1 dispatch runner (qore#7769; same method, 2026-11-27): about +2.3k Ir per request
  (+0.04%), from `runDispatchBody()` (+211 exclusive over `runHandlerBody()`) and its frame (type resolution, cleanup);
  the submission is unchanged. That is below the spread between two trees of the same build (an A/A pair: 2-4k), and
  with the trees swapped the keep-alive minimum was 1.9k lower with qore#7769. Single minima differ by up to 25k with
  the layout (malloc and reference-cycle scan), and the same build by about 14k between sessions: a comparison is
  valid in one session only, with a swap or an A/A pair as its control. Follow-ups: qore#7791 (`remove` of a local is
  not lowered natively by AOT, which made a transfer of the work item cost about +15k Ir per request) and qore#7792
  (the submitter's references release a pool task's body on the submitting thread when the worker ends first).

## Per-listener drain (qore#7692)

The stop of one listener (`HttpServer::stopListenerID()`, `HttpListener::stop()`) drains the connections of that
listener, and of its paired QUIC listener, with the same mechanism as the server's drain, while the other listeners
keep serving.

### Controller state

- Each registered listener has an `HttpListenerDrainState` (`lds`) in `listener_states` (keyed like `listeners`):
  `listener_obj` (the `listener` member of its connections' entries), `dispatch_count` (the HTTP/1.1 requests of the
  listener in handlers), `drain_conns` (the connections that the listener's drain waits for), `draining`, `closed`,
  `deadline_us`, `exempt` and, for an HTTP/3 listener, `h3_token`.
- Neither the listeners' registrations nor the connections' entries carry anything for it: an entry is copied on every
  request, and each member costs every copy. A connection's state is found on the paths of a drain only, by its
  `listener` member (`stateOfListenerUnlocked()`), or for a WebSocket connection, whose member is the listener's view
  for its handlers, by `conn_states{uh}` (`stateOfEntryUnlocked()`).
- `draining` means "some drain runs" (`server_draining || listener_drains > 0`). Every write of an entry still tests
  only this flag (`draining ? withDrainToken(uh, ci) : ci`); `withDrainToken()` first returns the entry unchanged
  unless the server or the entry's listener drains. The places that decide the HTTP/1.1 close
  (`handleHeaderComplete()`, `handleBodyComplete()`, `handleRequestResult()` through `closesAfterResult()`,
  `addIdleConnection()`, the registrations that drain a new connection) test `draining` first and look the listener up
  only then.
- A drain token (`HttpDrainToken`) holds a list of Counters: that of the server's drain, that of the listener's drain,
  or both. A drain that starts while a connection has a token from the other drain adds its Counter to the token,
  which every copy of the entry shares.
- An HTTP/1.1 dispatch is counted by its listener's Counter, which the listener gives
  (the private member `HttpListenerInterface::dispatch_counter`, which only the listener's class sets, read with the
  final `getDispatchCounter()`, so that the code of the handlers, which share the listener's object, cannot replace it
  (qore#7011); `HttpListener` has its own, its handlers' view has none):
  `(cinfo.listener ? cinfo.listener.getDispatchCounter() : NOTHING) ?? dispatch_count`, read
  from the parameter rather than from the locals that the request's closure captures, whose access costs more. The
  server's
  `waitDrain()` waits for its own Counter and for the `dispatch_count` of every listener, then for `drain_conns`.
  HTTP/2 and HTTP/3 requests are not counted: their connection or session is open while a stream is, which the
  connection drain covers.

### Stop sequence

`HttpServer::stopListenerID()`, `stopListener()` and `stopListenerIDNoWait()` check and reserve the listener under
`lm` (`stop_reserved`: listener ID -> Counter, which the `protect_last_listener` check excludes) and run the stop
without it, as the stop waits for requests whose handlers can call the server; `removeHandlerFromListenerID()`
reserves and stops a listener left without handlers after releasing `lm`. A second blocking call for a reserved
listener waits for the reservation's Counter, which `listenerStopped()` decrements (in an `on_exit` block, also when
it raises an exception), unless it runs in a request of the listener or of its QUIC partner
(`HttpListener::isRequestOfListener()`: the server's request helper, or the controller's
`isCallerRequestOf()`, which checks `running_dispatch` and `running_stream_conn` and so covers inline requests,
request preparation and the code that runs after a handler returned).

Code of the application that a stop calls (a stop notification, the handlers of dedicated connections, an override of
`HttpListener::stop()`), and `listenerStarted()`, which is called with `lm` held, must not wait for a stop, which can
wait for the calling thread. `isInStopCode()` tells: the thread has a mark in `Priv::StopCodeThreads`, one object that
the server shares with its listeners, which `runStopIntern()`, `HttpListener::stop()` and
`HttpListener::stopWithMark()` set, or it holds `lm`. The marks are no thread-local variable: a server that is
released at the end of the program stops after the variables of the modules were destroyed, when those can no longer
be assigned. The calls that stop the server or a listener start the stop there and return; `waitStop()` raises an
exception.

Servers and controllers that are left when the program ends are stopped by the `del` closures of the modules
(`Priv::ServerExitStops`, `Priv::ControllerExitStops`), after the threads of the program have ended and while the
variables of all modules exist: a request that arrives meanwhile is handled or refused as at any other time. That stop
does not drain, but it waits for the handlers that run and for the dedicated connections to close. Without the closures,
such a request could not end, as its thread can no longer set the thread-local variables that tell its stop what it
runs, and the stop would wait for it.
A server that is created later, while the modules are released, is not stopped by the closures but by its destructor.

A request that waits for the stop of the server gives up its counts first (`releaseRequestForListenerStops()`): the
server keeps a call for each of its listeners that does so (`request_releases`), also for a listener that was deleted
while it stops. A request that waits for the stop of another listener keeps its count, and `beginListenerStopWait()`
records the wait (`stop_waits`), as does `beginStopInRequest()` for a stop that runs in the request: a wait that would
close a circle of requests and stops is not made, and the call returns. A stop that runs in the request cannot return:
the request gives up its counts instead, as does a request of a QUIC listener that stops its TLS listener. In that
search a request of a QUIC listener counts as one of its TCP listener too, also when one of the two was deleted
(`quic_listener_map`).

Every stop of a listener is reserved in `stopListenerAccepting()`, however it started, so a later blocking stop waits
for it. The server refuses upgrades on a draining listener while `listeners_draining` is set (`draining_lids`, filled in
`stopListenerAccepting()` and emptied in `listenerStopped()`), so a reply pays one member read when no listener stops.

`HttpListener::stop()` calls the async I/O controller directly (it is given the controller, weakly, and the server's
`drain_timeout` when it is registered: `setDrainController()`; the TCP listener is given its paired QUIC listener:
`setQuicDrainPartner()`); its only calls to the server are `beginStopInRequest()`,
`stopListenerAccepting()`, `removeAsyncListener()` and `listenerStopped()`, through `serverCall()`. Each step is
wrapped: an error is logged and the next step runs.

1. `stopAccepting()` (qore#7690): the accept operations are canceled and the listening socket closed; an HTTP/3
   listener sends its sessions a GOAWAY notice, and gets its `h3_token` before its operation can end.
2. `startListenerDrain(listener, drain_timeout)` for the listener and its QUIC partner (with `drain_timeout > 0`):
   `lds.draining` is set and the deadline taken; `takeDrainSnapshotUnlocked(lds, lds.drain_conns)` gives each
   connection of the listener a token and the same per-state marks as the server's drain (idle connections closed,
   keep-alive operations woken, HTTP/2 GOAWAY); the persistent handler sessions of the connections are told to end.
   The listener is marked as draining (`HttpListener::isDraining()`), so that the server refuses an upgrade, a CONNECT
   or an event stream started on it.
3. The dedicated connections of the listener are closed with their closing handshake, and its streaming handlers are
   told to stop.
4. `waitListenerDrain()` for both listeners: `lds.dispatch_count`, then `lds.drain_conns`, until the deadline. A wait
   in an HTTP/1.1 request of the listener ends that request's own count first (`endOwnDispatch()`, as in qore#6508);
   a wait in an HTTP/2 or HTTP/3 request (its pool task sets the thread-local `running_stream_conn`) exempts the
   request's connection (`HttpDrainToken::exempt()`; for HTTP/3 the listener's `h3_token` is released), which is
   then closed with the others, so its own response is not sent. A listener that is no longer registered (the
   controller stopped) counts as drained.
5. `closeListenerConnections()`: for a TCP listener, `flushCallbacksByOwner(lhash)` first waits for the accept
   completions in progress (and discards those not started), so no accept registers a connection after the close.
   On a callback-dispatcher worker (a stop in an inline request) `flushCallbacksByOwner()` returns at once, as a
   worker never blocks there; the guard is then `acceptRefusedUnlocked()`: `handleAcceptComplete()` refuses (closes
   in its own thread) a connection of a listener whose `lds.closed` is set, which can happen after the stop returned.
   Then `lds.closed` is set, the listener's drain ends (`lds.draining` cleared, `listener_drains` decremented) and the
   listener is recorded in `removed_listeners`, so that a request that returns later closes its connection
   (`handleRequestResult()`) and a connection submitted later is canceled (`submitConnectionOpIntern()`, qore#5991); a
   request whose header completes later is not dispatched or re-registered for its body. The entries of the
   listener are removed, HTTP/2 operations get a GOAWAY and are aborted, the HTTP/3 operation is aborted (its
   sessions get a CONNECTION_CLOSE), the operations are canceled and the sockets closed in this thread.
6. `waitListenerDispatches()`: the HTTP/1.1 requests whose handlers still run end; then `closeListenerConnections()`
   again closes the connections that their results registered.
7. The QUIC partner is stopped (`drain_partner.stop()`), outside the server's `lm`: its own stop finds its drain
   started (`startListenerDrain()` keeps the deadline), closes its sessions and waits for its requests; the server's
   notification (`listenerStopped()`, under `lm`) later finds it stopped.
8. `cThreads.wait()`, then the qore#7690 tail: the listener is removed from the controller, its socket closed, its
   dedicated connections stopped, and the server notified.

An HTTP/1.1 dispatch that is handed to the handler pool always ends its count, with no cost on the success path
(qore#7769):
- every H1 error path ends the dispatch last, after the target's `onError()` or `cancelPreparedHttpRequest()` and
  the close of the connection (`endFailedDispatch()`, `endAbortedDispatch()`, `endUnsubmittedDispatch()`), with the
  dispatch set as the one that the thread runs meanwhile (`running_dispatch`), so that a drain that such a callback
  waits for ends it; their steps do not depend on each other. `endRunningDispatch()` keeps the dispatch set until its
  count has ended, so that when the controller is deleted during it (qore#7784) the static caller that finds the
  dispatch still set ends the count.
- the dispatch is submitted with a runner of its own (`submitDispatchToHandlerPool()`, `dispatchTaskRunner()`,
  `runDispatchPoolTask()`, `runDispatchBody()`), whose success path has the shape of `runHandlerBody()`: the same
  handoff and work item, and a `try` around `saveDispatchContext()` only. When it raises an exception, the body is
  called with the thread-local `aborting_dispatch` set: the body reads it first and ends its dispatch
  (`endAbortedDispatch()`: the target's preparation is canceled and the connection closed, then the count ends, so
  that a stop of the listener returns only after the close; the request is not handled); the
  exception is then raised as before. Nothing is carried in the work item (a member or a key in it was measured at
  +18.5k and +5.5k Ir per pool request).
- a stopped controller keeps no connection for another request (qore#8088). After the first stop of the
  controller, an ordinary HTTP/1.1 result (a request that stopped the controller in its handler, or a task of a pool
  that outlived the stop) may still send its final response, with `Connection: close`: `stop()` clears its `stopping`
  flag when it returns, but `has_been_stopped` (set until `start()`) makes the result close its connection after the
  response, as during a drain (`closesAfterResult()`); `addIdleConnection()` keeps no idle connection, and a delayed
  response is sent at once. A WebSocket or SSE result is refused instead, and a submission that passed its stopping
  check before a stop is waited for by the stop (both qore#8097, below). The operations that send that response and
  lingering-close its connection hold the controller until their completions have run (qore#6967). A repeated stop
  (a stop of the stopped controller, as by its destructor, whose `stop()` finds `pool_stopped` set) cancels the
  connections that it finds and closes them (`cancelLeftConnections()`), and keeps `stopping` set until `start()`,
  even if the first stop returns later (`repeated_stops`), so that nothing is registered after it and no operation
  completes into a deleted controller; a result handled after a repeated stop is not answered: its connection is
  closed. `cancelLeftConnections()` flushes the cancellation callbacks (`AsyncIoController::flushCallbacks()`,
  `QoreCallDispatcher::waitForIdle()`): a caller outside the callback dispatcher waits for all counted callbacks; a
  callback of the dispatcher excludes itself, and the other callbacks that wait in a flush at the same time, from
  its wait (qore#6508, qore#7509). Before, such a result registered its keep-alive connection and its
  fused send+read operation in the stopped controller, which no later stop cancelled: the connection stayed open
  after the stop and the deletion of the controller.
- a stopped controller serves no stream (qore#8097): a WebSocket or SSE request handled after the stop (a task of the
  pool that was queued at the stop, which the pool's `stopWait()` runs after `stop()` returned) is refused, as
  `registerH1WebSocketConnection()` and the streaming path of `handleRequestResult()` check `has_been_stopped` too:
  the connection is closed (a WebSocket connection after its `101` response), the WebSocket operation is completed so
  that its handler does not wait for it, and the SSE stream's close callback runs (`dispatchSseStreamEnd()`), as a
  stop ends the streams that it finds.
- the stopping check of a connection operation and its submission are atomic with respect to a stop (qore#8097):
  `submitConnectionOp()`, and `handleIdleDataReady()` for `submitConnectionOpUnlocked()`, count a submission that
  passes the check in `submitting` under the lock of the check, and `submitCountedConnectionOp()` ends the count when
  the operation is submitted (or the submission fails); every stop, after it set its flag under the lock, waits for
  the count (`waitConnectionSubmissions()`) before it cancels the connections' operations. An operation is thus either
  refused by the check or submitted before the cancellation, which cancels it: none is submitted after a stop
  cancelled the connection's operations and closed its socket, or into a deleted controller (the destructor's stop
  waits too). A stop that a submission runs in its own thread (from code that the submission calls), of any
  controller, releases the counts of the thread's submissions while it runs (the thread-local list
  `submitting_conn_counts`, which `stop()` (in `stopDeferred()`) decrements on entry and increments again when it
  returns, with
  `releaseThreadSubmissions()` and `restoreThreadSubmissions()`; the list is cleared meanwhile, so that a stop or wait
  nested in the stop, such as a destructor that the stop runs, releases nothing twice): the thread makes
  no submission until its stop has returned, so no stop's wait for submissions waits for a thread whose own stop
  waits, whether for a submission (two stops in submissions of each other's controllers) or for the controller's
  handler pool (a stop in a pool task waits for the pool's other active tasks, `peers.waitForZero()`). A submission
  whose count was released while code that it called ran (the thread-local count of releases,
  `submission_releases`, changed) makes the stopping check again under the controller's lock before it submits the
  operation, as the controller may have been stopped meanwhile (by that code or by another thread), and the stop
  dropped the connection's entry and closed its socket: if `stopping` or `has_been_stopped` is set, or the controller
  was started again after such a stop (the stop set `stop_gen` to the run that it stopped, which is not less than the
  `start_gen` that the submission read under the lock of its stopping check, where it was counted, also when a
  `start()` ran while the stop waited for the submission; a `start()` of the running controller claims no stop, and
  the submission is made), the submission is refused as one that finds the controller stopping
  (`refuseReleasedSubmission()`: the entry is removed, the socket closed, a stream operation completed and an SSE
  stream ended). The re-check is static and takes the
  controller (`*HttpAsyncSocketIoController`), as no method of a deleted controller can be called: when the
  controller was deleted meanwhile (by that code, whose `delete` runs the destructor's stop, or by another thread),
  it is no value for the class-typed parameter (a deleted object is no value for a class type, qore#7760), or, if it
  is deleted after the call, its lock and members raise `OBJECT-ALREADY-DELETED`; the submission is then refused with
  the connection closed once without the controller
  (`closeRefusedConnection()`); the destructor's stop dropped the entry and reported the end of an SSE stream, whose
  end is reported once in any case (its close callback is taken). Another error of the re-check's lock (such as a
  cancellation) is raised after the connection is closed as by a refusal, so that a handler that waits for its stream
  operation resumes. No operation is thus registered after a stop, after a restart that followed it, or into a deleted
  controller. The count of the submission is ended exactly once on every path (after the refusal or the submission,
  or in the handler of an exception, which then raises it again). The re-check is defensive: in a build of the
  library without debugging, no code that can stop a controller runs between the count's push and the operation's
  `controller.submit()` in `submitConnectionOpIntern()` but a logger's appenders, on paths that return without a
  submission (an unknown state, a missing stream operation), or for the trace of `QORE_HTTP_ACCEPT_TRACE` (debugging
  code only); the test hook (`dbgSetConnectionSubmitHook()`) runs there only in a debug build of the library. A stop
  in the code that runs after `controller.submit()` (a logger's appenders) finds the operation registered and cancels
  it with the connection's other operations (by owner), as it cancels every operation submitted before it. The
  release removes only the wait for submissions from a cycle of waits; concurrent stops of a
  controller, such as one in a callback of the async I/O controller and one in a pool task, do not wait for each
  other because the second joins the first (`joinStop()`, qore#8109: a stop in a callback returns at once, and a
  stop in a pool task no longer counts as an active task of the pool). A wait that is interrupted (the stopping
  thread is cancelled) is logged, and the stop goes on with its other steps, each of which handles its own error (in
  a cancelled thread these are interrupted too, as before). Other submissions of the controller (accepts, TLS
  handshakes) are covered by the stop's cancellation by listener and its second pass, as before.
- the wait for submissions and the joined stops (qore#8097 with qore#8109, qore#8182 and qore#8206). A stop that
  starts while another thread stops the running controller joins that stop (`joinStop()`: it returns when the stop
  in progress has ended, at once in a callback of the async I/O controller, and the destructor, also in a callback,
  waits outside the flushes of the stop's thread with `AsyncIoController::waitOutsideCallback()`); a stop of the
  stopped controller joins it too. The combined rule:
  - every stop waits for the counted submissions after it took the controller's lock (the stop of the running
    controller after it set `stopping`, a stop of the stopped controller after it set it again, a joining stop before
    it waits for the stop in progress), so a destructor that joins a stop in progress returns only when no
    submission that passed its check before is pending, except one of its own thread;
  - a stop releases the thread's submission counts for its whole run, including its wait in `joinStop()`, and the
    controller's `waitForStopInProgress()`, with which an `HttpServer` destructor (or a stop with `wait_in_progress`)
    waits for the server's stop in progress, releases them while it waits too: that stop stops the controller and
    waits for its submissions, so a destructor of the server in a submission (in code that the submission calls)
    would otherwise wait for the stop while the stop waited for the destructor's thread;
  - a stop of an `HttpServer` made in a submission (`stop()`, `stopImmediate()`, or a destructor that runs the stop)
    releases them for its whole run (`HttpServer::stopIntern()` calls `runStop()` through the controller's nodoc
    static `callWithThreadSubmissionsReleased()`): the stop flushes the callbacks and waits for its listeners before
    it stops its controller, and a flush would otherwise wait for a callback whose stop of the submission's controller
    waits for the submission;
  - the wait for submissions forms no cycle with the flushes of the callbacks made by the thread of a stop in progress
    (`waitOutsideCallback()` exempts a callback only from that thread's flushes): the submission itself waits for no
    callback, stop or task of the handler pool (it takes the controller's lock and submits the operation), and code
    that it calls (a destructor, a log appender, the test hook) holds no count while it stops a controller or a
    server or waits for a server's stop in progress (above); a stop in a callback that joins a stop in progress thus
    still returns without waiting for that stop, after the bounded wait for the submissions.  Other waits of code
    that a submission calls are that code's own: a wait for a callback that waits for the submission's controller
    to stop waits for itself;
  - the stop of the running controller still ends with its last access to the controller (`stop_running` cleared and
    broadcast; `HttpServer::runStop()` clears `stopping` in its first-declared `on_exit` block, qore#8206); the release
    of the submission counts is restored after it, in the stopping thread, on the thread's own references to the
    Counters, which do not access the controller, so a destructor that the end of the stop wakes can free it.
- a task that is still queued when the controller stops is run: the controller stops its pool with `stopWait()`,
  whose manager gives every queued task to a worker and, when no worker can be started (a thread limit), waits and
  retries instead of cancelling (`ThreadPool::worker()` leaves its loop on a failed start only with `stopflag`, which
  `stopWait()` does not set). After `stopWait()` no task of the pool is left; the controller neither ends nor checks
  the counts that are left (see below).
- a pool cancels its queued tasks only when it is stopped with `ThreadPool::stop()` (from outside: the controller
  never calls it) or deleted with tasks queued (the destructor, or `stopFromOwnWorker()` in a task of its own): it
  marks itself stopped and cancels the queued tasks in its own manager thread. The handler pool has a task cancel
  callback, so `stop()`, `stopWait()` and the destructor return when it has done so and released the callback,
  except in a task of the pool (`stopFromOwnWorker()`, whose cancellations `thread_counter` counts instead) and in
  the pool's own thread; the cancellations can run after the controller was deleted. The handler pool's callback
  ends the dispatch of a canceled task (qore#7784): `Priv::HttpHandlerPool` sets `ThreadPool::setTaskCancelCallback()`
  once, in its constructor, to the static `HttpHandlerPool::cancelTask()` (which refers to neither the pool nor the
  controller), which the pool calls exactly once for each task that it cancels, with the task's callable and its
  cancel data. `submitDispatchToHandlerPool()` submits the task of a dispatch with its handoff as its cancel data
  (`ThreadPool::submit()`'s third argument, which the pool keeps in C++ with the task): the callback calls
  `HttpHandlerHandoff::abortDispatch()`, which takes the work item and calls the body with `aborting_dispatch` set,
  in that thread only, so a body that a task runs never takes it for an abort: the body ends the dispatch as for a
  failed `saveDispatchContext()` (the request is not handled and its connection is closed). `submitToHandlerPool()`
  gives its handoff as the cancel data too (qore#7011), with the kind of its work: ordinary (`submitToHandlerPool()`
  called by the server or a handler), terminal (`submitToHandlerPoolOrGiveBack()`: the result of a response's
  transmission, the end of a stream, the end of a WebSocket connection) or work that ends itself (the internal body
  of an HTTP/2 or HTTP/3 request, and the drainer of a WebSocket connection, submitted with
  `HttpHandlerHandoff::submitOfKind()`, which passes the kind in the thread-local `submitting_task_kind` to the first
  handoff made in the thread: an override of `submitToHandlerPool()` calls the base method once for its code, before
  anything else it submits). The callback runs its work item with `HttpHandlerHandoff::runAborted()`, without the pool
  (whose object can have been deleted, so without its active count), as for a task whose controller was deleted
  (below): ordinary work is dropped (qore#8088), terminal work runs once, and work that ends itself runs with
  `aborting_task` set and only ends its work: a request cancels its preparation and releases its stream without
  running its handler, and a WebSocket drainer releases its claim, drops the received frames and finishes the
  operation with a result handed over to it, so the connection's end (the done counter and callback) is signaled
  once; without a result, the operation has not ended, and as its frames were lost, the drainer fails the connection
  with close code 1011 and wakes it to send the close frame (a connection of another protocol whose request cannot
  be dispatched is closed too). The callback calls no task: a task that a subclass of the controller submitted
  itself, with no handoff, is released with nothing done. The controller's own stops never cancel: they stop the
  pool with `stopWait()`, which runs the queued tasks.
  The runner of a dispatch whose run raises an exception calls `abortDispatch()` too:
  when the run took the work item, it ended the dispatch, the abort finds nothing and the exception is raised again;
  when it did not, its runner could not call the controller, which was deleted: the abort ends the dispatch, and the
  `OBJECT-ALREADY-DELETED` exception of the call, the expected end of such a task, is not raised as an unhandled
  exception of the pool's thread (any other exception is). The runner of a task of `submitToHandlerPool()`
  (`handlerTaskRunner()`) does the same with `HttpHandlerHandoff::runAborted()` (qore#7011): a work item that the run
  did not take is taken and run in a frame of its own (`runAbortedItem()`), so its body, its target and any value
  they hold are released there, while the worker is still counted as active by the pool. Ordinary work is dropped;
  terminal work and work that ends itself run without the controller, with the target's dispatch context, which is
  restored afterwards only if the target still exists (a body can delete it); work that ends itself runs with the
  thread-local `aborting_task` set in that thread only. If the target cannot save its dispatch context, the work runs
  without it (`runWithoutContext()`) before the exception is raised again, as the normal runner does: a request whose
  save fails still cancels its preparation and releases its stream, a WebSocket drainer still ends its work, and
  terminal work still runs once. The body of an HTTP/2 or
  HTTP/3 request reads `aborting_task` after its cleanup block is armed and calls the static
  `abortMultiplexedRequest()`: the request's handler does not run, the target's preparation of the request is canceled
  (`cancelPreparedHttpRequest()`, which every successful preparation is paired with), the connection of an HTTP/2
  request is closed (no controller serves it any more), the stream of an HTTP/3 request, whose connection stays open,
  is reset with `H3_REQUEST_REJECTED` (`refuseHttp3Stream()`), and the cleanup block releases the stream. Code that
  must run once (the end of a stream, the result of a response's transmission, the done callback of a WebSocket
  connection) is submitted as terminal and runs as it is; dropped, it left its stream's end unreported. The user
  callbacks of a connection's end (`onWebSocketClose()`, `onSseDisconnect()`) are ordinary work, dropped without the
  controller, as #8088 decided.
  The abort takes no lock of
  the controller, so a stop of the listener that waits for the count never blocks it. A task costs nothing more for
  this than the cancel data given to `ThreadPool::submit()` and the dispatch runner's `try` (+3.2k Ir per call,
  debug build, ir mode): no destructor (a work item class whose destructor ended the dispatch of a task that never
  took it was measured at +13-40k Ir per pooled request, release AOT build), no per-task cancel callback (+25k Ir per
  request, debug build, ir mode), and no parameter of the runners (an optional parameter that marked them, and that
  the callback called them with, cost +9-12k Ir per call, debug build, ir mode).
- the pool calls its cancel callback with the context of the task's submission, as for a task's own cancel callback
  (`ThreadTask::cancel()`: sandbox scope, run-time parse options, caller Program; qore#6208, qore#6852, qore#7494),
  so the abort of a canceled dispatch runs under the thread-level policy and isolation of the submission (the
  sandbox context that the async I/O operation captured from its submitter), as the run of the task and
  `endUnsubmittedDispatch()` do. The abort runs only the controller's code, the controller's logger and the
  request's target's `cancelPreparedHttpRequest()`, each in its own Program, and no code of the request's handlers.
  The abort of a task whose runner cannot call a deleted controller runs in the worker, in the task's context.
- a count that ends this way can end in another thread than the controller's stop (a `ThreadPool::stop()` from
  outside, or a pool that a task of its own deletes), so the controller's `stop()` no longer ends the counts that
  are left (`endStaleDispatches()` was removed: it would race the pending cancellations), nor checks them: a count
  left after `stopWait()` need not belong to that pool (a pool that outlived an earlier stop runs its tasks on the
  listeners' Counters, which the listeners keep across a restart) or need not have ended yet (the cancellations of a
  pool that another thread stops or deletes).
- when the controller is stopped in a task of its own pool and `background stop_pool()` cannot start its thread (a
  thread limit), the pool is not stopped. Its queued tasks refer to it (the task's runner captures the pool), so it is
  not destroyed when `start()` replaces it or the controller is deleted: it runs its tasks when a worker can be
  started, and cancels them only if it is deleted. A task that runs while, or after, the controller is deleted cannot
  call the controller's methods: the dispatch closure's error path and its abort path end the dispatch through static
  methods (`endFailedDispatchOf()`, `endAbortedDispatchOf()`), which call the controller's end of the dispatch in a
  `try` and, if the dispatch is still the one that the thread runs (`running_dispatch`), end it with the static
  `endOrphanedDispatch()` (the request's preparation is canceled, the connection closed, then the count ends); the
  closure has the same shape as before. Its success exit (`if (draining) ... else dispatch_counter.dec()`, which
  reads the controller) runs in a `try` whose handler ends the count with `endOrphanedDispatch()`, for a controller
  deleted after the request's result was handled (`endDispatch()` ends the count last, so it has not ended when it
  raises).  A test deletes
  the controller at that point with `dbgSetDispatchResultHook()` (debug builds of the library only), which the
  dispatch of a request on its header calls after the result was handled.
- the HTTP/2, HTTP/3, SSE and WebSocket bodies (the tasks of `submitToHandlerPool()`) of a task whose target was
  deleted after the task read it from its handoff and before its `saveDispatchContext()` call (by another thread),
  which then raises an exception, run without the target's dispatch context, as for a task that finds its target
  deleted (`runIncompleteHandlerTask()`), so that a request is refused (503, qore#8116). These tasks have a handoff
  class of their own, `Priv::HttpTaskHandoff`, with the same hash-backed work item as `HttpHandlerHandoff` (not a
  subclass, so that its creation costs the same; a handoff with members, or an HTTP/1.1 handoff subclass, was
  measured at +7-26k Ir per request), which is the task's cancel data. `runHandlerBody()` reads the target from the
  work item and takes it only after the save, so a save that raises leaves it there, and the handler pool's task
  error callback (`ThreadPool::setTaskErrorCallback()`, set once in `Priv::HttpHandlerPool`'s constructor to the
  static `HttpHandlerPool::taskError()`), which the pool calls in the worker only for a task that raises an exception,
  with the task's cancel data, runs its body (`HttpTaskHandoff::runForTaskError()`, which takes the pool's active
  count before it takes the work item out of the handoff, so that it is released within it, as in a task, qore#7792)
  and handles the exception. A task whose runner raised before `runHandlerPoolTask()` (a deleted controller) has no
  pool identity installed then: its runner ended its work item as its kind says (`HttpTaskHandoff::runAborted()`). A
  task whose runner the worker never called still has its work item: the callback ends it in the same way, and an
  HTTP/1.1 dispatch without its request (`HttpHandlerHandoff::abortRefusedDispatch()`), with the pool's identity and
  active count installed, as the work can stop the controller; the exception is reported. A run
  whose save failed hands its count over with the work item (`kept_count`, qore#8600), so that the task counts as
  active until the work has ended. A task whose runner was never called had no count: the callback takes it, so a stop
  in another task of the pool that waits for the count (`peers.waitForZero()`) can return just before. The work item is
  released in the worker, within the count. A task that runs costs nothing for this but the cancel data: no `try` and
  no `on_exit` before the save (moving `runHandlerBody()`'s `on_exit` before the save cost +247 Ir per HTTP/2 and
  HTTP/3 request). If a save raises for a target that exists, the work item is ended as its kind says, without the
  dispatch context (`HttpTaskHandoff::runWithoutContext()`, qore#7011). The task error callback never runs the request
  of an HTTP/1.1 dispatch: if the runner was called, it ends the dispatch itself (qore#7769).

The HTTP/2 and HTTP/3 tasks set `running_stream_conn` and clear it in their existing cleanup.

`removeListener()` also ends the drain of the listener (`listener_drains` is decremented and `draining` recomputed) and
releases its `h3_token` and the token that the server's drain has for it (`h3_drain_tokens`, qore#10149); `stop()` of
the controller releases every `h3_token` and resets the drain flags. An HTTP/3
listener's `h3_token` is released by `endH3Drain()` when its operation ends, which runs while some drain runs or an
HTTP/3 listener stopped accepting (`h3_stop_tokens`).

### Stops for sandboxed code (qore#10329)

An object, a closure or a thread belongs to the sandbox of the code that makes it. When that code is interrupted
(`SandboxManager::requestInterrupt()`), the methods of the object raise `PROGRAM-INTERRUPTED` in every thread. A host
can make a stop for sandboxed code that it completes also after the interruption (the stop runs under
`defer_thread_cancel()`), so what the stop hands over to other threads must not depend on that sandbox:

- the drain tokens (`HttpDrainToken`) are made with `HttpDrainToken::make()`, in a trusted build
  (`SandboxManager::createTrustedBuildCall()`): the thread that stops the server makes the token of a connection whose
  response is being sent, and the I/O callbacks use it when the response has been sent. An error there left the
  connection's entry with its token, and the drain waited for its whole time limit. Only the empty token is made in the
  build: the drain's `Counter` is added after it, as it can belong to the code of another isolation domain (a listener
  that this code opened), which a build that a sandboxed caller entered must not call
- the threads of `HttpServer::stopNoWait()`, `HttpServer::stopListenerIDNoWait()` and `HttpListener::stopNoWait()` are
  started with `SandboxManager::createSystemThreadCall()` (`Priv::StopThreads`) if the caller is sandboxed and the
  server or the listener is not, nor its class. No sandbox governs them, and they do not count for the caller's thread
  limit, so their number is bounded otherwise: the server's stop is claimed and the listener's is reserved by its ID
  before the thread is started, and the calls of `HttpListener::stopNoWait()`, which claim nothing, have one running
  thread for each listener: a stop that is asked for while it runs is made by the next thread, when it has ended. They
  stop the server as if the host had called `stop()`: the handlers, the stop notifications and the `after_send`
  callbacks that they call run in the sandbox of the code that made them, if any. A thread that is started in a
  trusted build cannot be used here: it stays in the isolation domain of the caller and raises
  `SANDBOX-ISOLATION-ERROR` when it calls code of another one. The threads of a server that sandboxed code made stay
  in the sandbox of that code and count for its limits
- the `Counter` of a listener's stop (`HttpServer::stop_reserved`), which other stops of the listener wait for, is made
  in a trusted build (`Priv::StopReservation::make()`)
- `stopNoWait()` and `stopListenerIDNoWait()` claim the stop and start its thread under `defer_thread_cancel()`: an
  interruption between the two, whether the host defers it or not, would leave a claimed stop that nobody makes, and
  the host could neither stop nor delete the server. `stopListenerIDNoWait()` enters the server's gate before that, as
  a stop in progress can hold it while it calls the code of others, and a caller that waits for it must stay
  interruptible
- the thread that stops the handler pool stays in the sandbox of the caller and counts for its thread limit, but
  signals its end under `defer_thread_cancel()`, as `waitPoolStop()` waits for the signal without a time limit

A listener that sandboxed code opens itself belongs to that code. A host that opens one for sandboxed code, and must be
able to stop it later, opens it in a trusted build.

If the module was initialized by code that cannot create these calls, the tokens and the threads belong to the caller.

`HttpServerStopFromSandbox.qtest` tests each stop with and without an interruption, the drains with HTTP/1.1, HTTP/2 and
HTTP/3, a listener and a stop notification of another isolation domain, an interruption after the claim, and a host that
waits for a stop in progress. `HttpServerLateRelease.qtest` calls `stopNoWait()` and `stopListenerIDNoWait()` when the
static variables of the module have been released, for a server that was started while the modules were released.

### Test hooks

`HttpListener::dbgSetStopPhaseHook()` (debug builds of the library) reports `drain-started`, `drain-ended` or
`drain-timeout`, `closing-connections`, `connections-closed` and `stopped`;
`HttpAsyncSocketIoController::dbgSetAcceptHook()` holds an accept completion before its registration;
`HttpAsyncSocketIoController::dbgSetDispatchResultHook()` runs in the handler-pool task of an HTTP/1.1 request
dispatched on its header after its result was handled, before its dispatch ends (qore#7784);
`HttpAsyncSocketIoController::dbgSetRunningDispatchEndHook()` runs in `endRunningDispatch()` before the count of a
dispatch ends on one of its error paths (qore#7784);
`HttpAsyncSocketIoController::getListenerConnectionCount()` counts the entries of a listener.
`HttpAsyncSocketIoController::dbgSetConnectionUpdateHook()` reports `response-sent` when a response that an operation
of its own sent is complete: a drain that starts there closes the connection.
`examples/test/qlib/HttpServer/HttpServerListenerStopDrain.qtest` holds a request's result after its handler returned (a
wrapped async target) to show the response is delivered whole over HTTP/1.1, HTTP/2 and HTTP/3.
`examples/test/qlib/HttpServer/HttpServerHandlerPoolOutlivesController.qtest` stops the controller in a task of its own
pool while no thread can be created (`set_default_thread_stack_size(1 << 50)`), with a request queued in the held pool
(`qore_test_thread_pool_hold_dispatch()`), and deletes the pool in its own task, in a task of another pool and in
another thread, restarts the controller, or deletes it (qore#7784). It deletes the controller only when no other
thread uses it: the task of the request that stopped the controller handles that request's result after its handler
returned, with the controller's lock, and a deletion while another thread holds the lock (the deleting destructor's
own `stop()` releases it to a waiting thread just before the lock is destroyed) raises `LOCK-ERROR` in the deleting
thread (qore#8079). The test makes two distinct observations, not a general guarantee that a stop of the controller
joins every outstanding pool task: it records request B's dispatch count immediately after `ctl.stop()` returns,
before any subsequent pool action; and, before it deletes the controller, it waits for request A's dispatch count to
reach zero and checks that no request result is being handled at the deletion.
`examples/test/qlib/HttpServer/HttpServerStoppedControllerRegister.qtest` stops the controller in a request's handler
and checks that the request is answered with `Connection: close`, that a later stop of the stopped controller, or its
deletion, leaves no connection and no I/O operation (`getListenerConnectionCount()`,
`AsyncIoController::getCacheSize()`), and that a restarted controller keeps connections again (qore#8088).
`examples/test/qlib/HttpServer/HttpServerStoppedControllerStreamSubmit.qtest` runs a WebSocket and an SSE request that
were queued in the held pool after a request stopped the controller, and holds the submission of a request's result
after its stopping check (`HttpAsyncSocketIoController::dbgSetConnectionSubmitHook()`) while the controller is
deleted, whose stop waits for it (`HttpAsyncSocketIoController::dbgSetStopSubmitWaitHook()`, qore#8097); it also
checks that a first stop waits for a pending submission, that stops in submissions of each other's controllers and a
stop in a pool task with a stop in the submission that it waits for all return, and that an `HttpServer` deleted or
stopped in a submission while the submission's controller is stopped by another thread or a callback returns
(qore#8097 with qore#8109); after each of those stops the submission is refused, its connection closed and no
operation left. Two tests call code in the submission (in a pool task) that deletes its controller (`delete`, so the
submission resumes on the deleted controller) and that stops and starts the controller again: the submission is
refused, as the test hook of the refusal reports (`HttpAsyncSocketIoController::dbgSetSubmissionRefusedHook()`, with
whether the controller was deleted), its connection closed, no operation is submitted after the stop (none completes
without the connection's entry, which the debug log reports) and, on the restarted controller, the request's result is
handled without an error (the result hook is not called with a deleted controller). A third stops another controller in
the submission (which releases its count) and starts its own running controller: the submission is made and the
request answered. The tests check that no operation is left only after the refusal hook (or the request's result hook)
has run for the held submission, when no operation can be submitted for its connection any more.
