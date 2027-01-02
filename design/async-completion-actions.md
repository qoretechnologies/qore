# Async Completion Actions — Declarative I/O Building Blocks

## Implementation status

The action hierarchy and HTTP client examples below describe the implementation.
The channel patterns, protocol matrix, migration plan and testing goals record
the original proposal. Some proposed interfaces were superseded during implementation.

## Original problem

The async I/O framework dispatched stream callbacks via `cb->execValue()` on the I/O
thread, running user-provided Qore closures in the performance-critical I/O path:

```
I/O thread: handleReading() → cb->execValue() → user closure → handleResponse() → user callback
```

This created:
1. **Safety risk**: user code can block/crash the I/O thread
2. **Trust leak**: user closures flow through module code into the I/O path
3. **Protocol coupling**: each protocol implements its own callback dispatch
4. **Performance hazard**: Qore interpreter overhead on every response

Since the async I/O framework has not been released, we can redesign without
backward compatibility constraints.

## Solution: Completion Actions

Replace closures with **C++ completion actions** — objects that describe what to do
with results. Executed entirely in C++ on the I/O thread with zero Qore interpreter
involvement.

```
I/O thread: handleReading() → action->execute(output) → Promise::set() [pure C++]
User thread: future.get() → user code [user's thread, not I/O thread]
```

## Completion Action Class Hierarchy

`include/qore/AsyncCompletionAction.h` defines `AbstractAsyncAction`. Implementations
provide `execute()`, `executeError()` and `cleanup()`. The base also provides hooks
for `complete()`, `isStreaming()` and errors with an argument (`executeErrorArg()`).

| Action | Purpose |
|--------|---------|
| `PromiseAction` | Resolve or reject a promise for the waiting consumer |
| `CounterAction` | Decrement a counter on success or error |
| `CompositeAction` | Dispatch to its child actions |

The internal header `include/qore/intern/AsyncCompletionAction.h` defines
`ChannelAction`. It uses `trySend()` for values and `trySendAndClose()` for a
terminal error hash containing `err`, `desc` and an optional `arg`. A full
channel can discard a value or error. Consumers cannot assume lossless delivery
under backpressure.

## HTTP client request APIs

With a fresh `HttpClientStreamHandle`, `requestAsync()` returns a future.
Use `submitAsync()` when the caller also needs the stream ID.

```qore
auto pending = stream.submitAsync("GET", "/data", NOTHING, NOTHING);
auto response = pending.future.get();
```

`submitAsyncNonBlocking()` returns the same `stream_id` and `future` fields,
but raises `HTTPCLIENT-STATE-ERROR` if the connection is not ready.
At the manager level `requestAsync()` returns an `HttpCancellableFuture`.

For streaming, use `startStreaming()`, `sendData()`, `writesDone()` and
`readData()`. See [HttpClientIo](HttpClientIo.md#streaming-mode) for timeout
and end-of-stream handling.

## Channel Class

Use the existing `QoreChannel` (`include/qore/intern/QoreChannel.h`), which already
provides everything needed:

- `send()` / `recv()` with timeout, backpressure, and interrupt support
- `trySend()` / `tryRecv()` — **non-blocking** variants for the I/O thread
- `close()` with proper EOF signaling (recv returns NOTHING when closed + drained)
- `channel_select` integration via `SelectWaiter` / `registerExternalWaiter()`
- Buffered (configurable capacity) and unbuffered (synchronous handoff) modes
- Full thread safety with `QoreThreadLock` + `QoreCondition`

### I/O thread usage

The I/O thread uses only non-blocking methods:
- `trySend(output)` — push response data to user; returns false if full (the action must handle this case)
- `tryRecv(has_value)` — take send data from user; returns NOTHING if empty
- `close()` — signal EOF / stream end

The I/O thread **never blocks**. User threads call the blocking `send()` / `recv()`
with timeout on their own threads.

### Proposed streaming patterns

For **server-push streams** (SSE, server-streaming gRPC): one Channel, I/O thread
calls `trySend()`, user calls `recv()`.

For **bidirectional streams** (WebSocket, bidi gRPC, A2A, CONNECT): two Channels —
one for each direction. Or a single Channel with a directional protocol envelope.

For **client-upload streams** (client-streaming gRPC, chunked POST): one Channel,
user calls `send()`, I/O thread calls `tryRecv()` in `continuePoll`.

## HTTP/3 stream dispatch

In `lib/QC_Http3ClientPollOperationBase.qpp`, `stream_actions` maps string
stream IDs to `AbstractAsyncAction*`. A stream has a single dispatch owner.

```cpp
AbstractAsyncAction* Http3ClientPollOperationPriv::registerStream(int64_t stream_id,
        AbstractAsyncAction* action, bool& need_cancel, ExceptionSink* xsink)
```

Successful registration takes the caller's reference. For responses buffered
before registration, the method returns a separate strong reference acquired
under `stream_lock`. The caller passes it to `dispatchBufferedResponses()`,
which consumes that reference.

## Original migration targets

The proposed replacements below are historical. The stream handle now exposes
the future-based methods above. `callWhenReady()` remains in use.

| Original API | Proposed replacement |
|-------------|-------------|
| `HttpResponseCallback` typedef | N/A — no callbacks |
| `submitAsync(method, path, headers, body, callback)` | `submitRequest()` → Future |
| `submitAsyncNonBlocking(method, path, headers, body, callback)` | `submitRequestToQueue()` |
| `restDoRequestWithCallback(...)` | `restDoRequestAsync()` → Future |
| `callWhenReady(code cb)` | `waitForReadyAsync()` → Future |
| `setCompletionHandler(code handler)` | Action-based completion |

## Proposed protocol support

| Protocol | Unary Request | Server Stream | Client Stream | Bidi Stream |
|----------|:---:|:---:|:---:|:---:|
| HTTP/1.1 | Future | Queue (chunked) | — | — |
| HTTP/2 | Future | Channel | Channel | Channel |
| HTTP/3 | Future | Channel | Channel | Channel |
| WebSocket | — | — | — | Channel |
| SSE | — | Channel | — | — |
| gRPC | Future | Channel | Channel | Channel |
| A2A | Future | Channel | Channel | Channel |
| CONNECT | — | — | — | Channel |

## Original implementation plan

### Phase 1: Foundation
- `AsyncCompletionAction.h` — action class hierarchy
- `include/qore/intern/QoreChannel.h` — EXISTING: used by ChannelAction (trySend/tryRecv for I/O thread)
- Port `Http3ClientPollOperationBase` to use actions
- New `submitRequest()` / `submitRequestToQueue()` APIs on HttpClientStreamHandle
- Rewrite HttpClientIo tests for Future/Queue APIs

### Phase 2: HTTP/2 + HTTP/1.1
- Port `Http2ClientPollOperationImpl` to actions
- Port `Http1ClientPollOperationImpl` to actions
- Streaming Channel support for H2

### Phase 3: Streaming protocols
- WebSocket Channel integration
- SSE Channel integration
- gRPC/A2A Channel support

### Phase 4: Cleanup
- Remove `HttpResponseCallback`, callback-based APIs, `callWhenReady`
- Update RestClientIo to use Future APIs
- Update design/async-socket-io.md

## Test goals

- All HttpClientIo tests rewritten for Future/Queue APIs
- New Channel streaming tests (send/receive/close/EOF/backpressure/error)
- Grep for `execValue` in I/O thread paths — must be zero
- QUIC multiplexed throughput benchmark (must match or exceed current)
- Valgrind clean — no Qore objects leaked from actions
