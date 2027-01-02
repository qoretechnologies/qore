# Port HttpClientConnectionManager basics to C++

**Status:** Original proposal. Parts of this design are implemented.
See [the native manager base](../lib/QC_HttpClientConnectionManagerBase.qpp) and
[the native connection base](../lib/QC_HttpClientConnectionBase.qpp). The
[Qore manager](../qlib/HttpClientIo/HttpClientConnectionManager.qc) extends the native base.
The file layout and phases below describe the plan. Check the current sources for implemented behavior.

**Branch target:** `bugfix/socket_fixes` or a dedicated feature branch
**Supersedes:** the "sync HTTPClient dispatch via async C++ poll ops" plan
  in `design/sync-httpclient-as-async-wrapper.md`, which would have
  duplicated connection/pool management code between `QoreHttpClientObject`
  (C++) and `qlib/HttpClientIo/HttpClientConnectionManager.qc` (Qore).

This plan consolidates: port **only the basics** of connection pooling,
connection lifecycle, stream acquisition, and proxy handling to C++.
Retry, OAuth2, cookies, Alt-Svc, and protocol cache stay in Qore,
added via inheritance over the C++ base in `qlib/HttpClientIo/`.

---

## 1. Why this plan

### What the Phase 3 investigation revealed

Attempting to convert `QoreHttpClientObject::sendHttp2StreamData()` to
delegate to `Http2ClientPollOperationPriv` hit a structural wall:

1. `Http2ClientPollOperationPriv` expects to own the socket from
   `CONNECTING` onward and drives the full state machine.
2. The sync HTTPClient's socket is already connected (sync) and has an
   `Http2Session` on it.
3. Adopting the sync-connected socket into a new poll op isn't
   supported and would require synthesising poll-op internal state.
4. The only clean path is to rewrite `connect_unlocked()` to use
   `SocketConnectPollOperation` + `Http2ClientPollOperationPriv` from
   the start — effectively building a mini `HttpClientConnectionManager`
   inside `QoreHttpClientObject`.

Building that mini-manager in `QoreHttpClientObject` would be
~1500–2000 LOC of C++ and produce **zero unification** with the
existing Qore-level `HttpClientConnectionManager`. Both
implementations would be maintained forever, with HTTPClient's
C++ version slowly drifting behind HttpClientIo's Qore version as
new features land in one but not the other.

### Why porting the basics is strictly better

Splitting `HttpClientConnectionManager.qc` (1907 LOC) into "basics
that belong in C++" vs "features that belong in Qore":

| Functionality | LOC | Move to C++? |
|---|---|---|
| Pool management (host:port → list of connections) | ~400 | **Yes** |
| Connection creation (h1/h2/h3 dispatch + socket setup) | ~250 | **Yes** |
| Stream acquisition (`acquireStream()`) | ~200 | **Yes** |
| Proxy handling (parse, wire CONNECT tunnel) | ~150 | **Yes** |
| Protocol cache (host → observed proto) | ~100 | Optional |
| Alt-Svc discovery + h3_probe | ~200 | Stay in Qore |
| Retry orchestration (`MaxRequestRetries` loop) | ~200 | Stay in Qore |
| Cookie jar integration | ~50 | Stay in Qore |
| OAuth2 token refresh (actually in HttpClientStreamHandle) | — | Stay in Qore |

**C++ basics scope: ~1000–1100 LOC of new C++.** Less than the
Phase 3 mini-manager, and it delivers real unification — both
`QoreHttpClientObject` and `qlib/HttpClientIo/HttpClientConnectionManager.qc`
use the same C++ base for pool + lifecycle. Dual maintenance ends
for the basics; the features layered on top stay in Qore for
flexibility.

---

## 2. Target architecture

### C++ layer (new, in `libqore`)

```
// include/qore/intern/QC_HttpClientConnectionManagerBase.h
// + C++ impl in lib/QoreHttpClientConnectionManagerBase.cpp

class HttpClientConnectionBase : public AbstractPrivateData {
    // Abstract base for H1/H2/H3 connection wrappers.
    // Owns a QoreSocketObject and a poll-op priv; exposes a small
    // C++ API for submission + teardown.
public:
    virtual HttpClientProtocol getProtocol() const = 0;
    virtual QoreObject* getPollOperationObject() const = 0;  // for controller submit
    virtual int getActiveStreamCount() const = 0;
    virtual bool isReady() const = 0;
    virtual bool isClosed() const = 0;
    virtual void waitForReady(int timeout_ms, ExceptionSink*) = 0;
    virtual void closeConnection(ExceptionSink*) = 0;

    // Submission: returns {stream_id, future} via the same
    // PromiseAction + q_future_get_blocking pattern Phase 1/2a
    // already proved out.
    virtual QoreHashNode* submitRequest(const char* method, const char* path,
        const QoreHashNode* headers, const void* body, size_t body_len,
        ExceptionSink*) = 0;

    // For H2 streaming (mid-stream writes):
    virtual int sendStreamData(int64_t stream_id, const BinaryNode* data,
        bool end_stream, ExceptionSink*) = 0;

    // Common state (protected):
protected:
    QoreSocketObject* sock_obj;         // ref-held
    QoreObject* poll_op_obj;            // SocketPollOperation wrapper (ref-held)
    std::string target_host;
    int target_port;
    bool ssl_required;
    bool proxy_tunnel;
    std::atomic<int> active_stream_count{0};
};

class Http1ClientConnection : public HttpClientConnectionBase {
    // Wraps Http1ClientPollOperationPriv.
    // Single-stream, serial.
    Http1ClientPollOperationPriv* priv;  // owned by poll_op_obj
};

class Http2ClientConnection : public HttpClientConnectionBase {
    // Wraps Http2ClientPollOperationPriv.
    // Multi-stream via nghttp2.
    Http2ClientPollOperationPriv* priv;  // owned by poll_op_obj
};

class Http3ClientConnection : public HttpClientConnectionBase {
    // Wraps Http3ClientPollOperationPriv (or QUIC session manager).
    Http3ClientPollOperationPriv* priv;
};

class HttpClientConnectionManagerBase : public AbstractPrivateData {
    // C++-level connection pool + lifecycle.  No retry, no OAuth2,
    // no cookies, no Alt-Svc — those are added by the Qore subclass.
public:
    struct Options {
        HttpClientProtocol protocol = HttpClientProtocol::Auto;
        int max_connections_per_host = 0;      // 0 = unlimited
        int max_streams_per_connection = 0;    // 0 = unlimited
        int connect_timeout_ms = 30000;
        int request_timeout_ms = 60000;
        std::string proxy_url;                  // empty = no proxy
        // ... plus TLS cert config, SNI, ALPN, etc.
    };

    DLLEXPORT HttpClientConnectionManagerBase(const Options&, ExceptionSink*);
    DLLEXPORT virtual ~HttpClientConnectionManagerBase();

    // Acquire a connection for the given origin URL.
    // May reuse a pooled connection or create a new one.
    // The returned pointer is a *borrowed* ref — pool still owns it.
    DLLEXPORT HttpClientConnectionBase* acquireConnection(
        const char* scheme, const char* host, int port,
        ExceptionSink*);

    // Release a connection back to the pool (called after all streams
    // on it are closed or if the user no longer needs it).
    DLLEXPORT void releaseConnection(HttpClientConnectionBase*);

    // Force-close a connection (e.g. after a fatal error) and remove
    // it from the pool.
    DLLEXPORT void closeAndEvict(HttpClientConnectionBase*, ExceptionSink*);

    // Convenience: single-request acquire + submit + await + release.
    // This is what QoreHttpClientObject::send_internal() becomes
    // once fully converted — the whole sync dispatch collapses to
    // one call into this method.
    DLLEXPORT QoreHashNode* request(const char* method,
        const char* scheme, const char* host, int port, const char* path,
        const QoreHashNode* headers, const void* body, size_t body_len,
        int timeout_ms, ExceptionSink*);

private:
    Options opts;
    std::mutex pool_lock;
    std::unordered_map<std::string, std::vector<HttpClientConnectionBase*>> pool;
    // Key format: "host:port" for direct, "proxy:host:port:target:port" for tunneled
    // Proxy URL parsed into internal struct
    // ...
};
```

### Qore layer (`qlib/HttpClientIo/`, rewritten to inherit)

```qore
# qlib/HttpClientIo/HttpClientConnectionManager.qc
public class HttpClientConnectionManager
        inherits Qore::HttpClientConnectionManagerBase {  # <-- new C++ base
    private {
        # Qore-only state: retry orchestration, Alt-Svc cache,
        # protocol cache, cookie jar
    }

    # The base constructor handles pool/proxy/options; Qore layer
    # adds its own features.
    constructor(*hash<HttpClientConnectionManagerOptions> opts) :
            HttpClientConnectionManagerBase(translateOptions(opts)) {
        # ... Qore-level init
    }

    # acquireStream() stays in Qore — wraps acquireConnection() in
    # retry + protocol cache + Alt-Svc lookup.
    HttpClientStreamHandle acquireStream(string url, *timeout rto) {
        # 1. Check protocol_cache, retries etc.
        # 2. Delegate to the C++ base:
        HttpClientConnectionBase conn = self.acquireConnection(scheme, host, port);
        # 3. Wrap in a Qore HttpClientStreamHandle
        return new HttpClientStreamHandle(conn, rto ?? request_timeout, logger);
    }
}
```

### `QoreHttpClientObject` (C++, minimal change)

```cpp
struct qore_httpclient_priv {
    // Existing fields stay for now — during the transition, both
    // paths coexist.
    my_socket_priv* msock;          // legacy sync socket
    Http2SessionPtr h2_session;     // legacy sync H2 session

    // New: the C++ connection manager, lazily created on first use.
    // When present, sync HTTPClient delegates H2/H3 work through it.
    std::unique_ptr<HttpClientConnectionManagerBase> conn_mgr;

    HttpClientConnectionManagerBase& getConnMgr(ExceptionSink*);
};

// Converted sendHttp2StreamData — no more priv->m across
// sendPendingDataBlocking:
int QoreHttpClientObject::sendHttp2StreamData(int32_t stream_id,
        const BinaryNode* data, bool end_stream, int timeout_ms,
        ExceptionSink* xsink) {
    HttpClientConnectionBase* conn = http_priv->getActiveConnection();
    if (!conn || conn->getProtocol() != HttpClientProtocol::H2) {
        xsink->raiseException("HTTP2-ERROR", "HTTP/2 is not active");
        return -1;
    }
    return conn->sendStreamData(stream_id, data, end_stream, xsink);
}
```

---

## 3. File layout

| New file | Contents |
|---|---|
| `include/qore/HttpClientConnection.h` | Public `HttpClientConnectionBase` declaration (DLLEXPORT) |
| `include/qore/HttpClientConnectionManager.h` | Public `HttpClientConnectionManagerBase` declaration (DLLEXPORT) |
| `include/qore/intern/QC_HttpClientConnection.h` | QPP binding header |
| `include/qore/intern/QC_HttpClientConnectionManager.h` | QPP binding header |
| `include/qore/intern/QoreHttpClientConnectionBase.h` | Internal impl helpers |
| `lib/QC_HttpClientConnection.qpp` | Qore bindings for the connection classes |
| `lib/QC_HttpClientConnectionManager.qpp` | Qore bindings for the manager |
| `lib/QoreHttpClientConnectionBase.cpp` | Base class implementation |
| `lib/QoreHttp1ClientConnection.cpp` | H1-specific implementation |
| `lib/QoreHttp2ClientConnection.cpp` | H2-specific implementation |
| `lib/QoreHttp3ClientConnection.cpp` | H3-specific implementation |
| `lib/QoreHttpClientConnectionManagerBase.cpp` | Manager implementation |

| Changed file | Change |
|---|---|
| `qlib/HttpClientIo/HttpClientConnection.qc` | Inherit from C++ base, delete migrated code |
| `qlib/HttpClientIo/HttpClientConnectionManager.qc` | Inherit from C++ base, delete migrated code |
| `qlib/HttpClientIo/Http{1,2,3}ClientConnectionImpl.qc` | Inherit from C++ base impl |
| `lib/QoreHttpClientObject.cpp` | Add `conn_mgr` field; converted methods delegate |
| `CMakeLists.txt` | Add new QPP + CPP sources |
| `lib/QoreNamespace.cpp` | Register new classes |

---

## 4. Phased migration order

Each phase is an independently-reviewable commit. Phases land in
order because each depends on the previous.

### Phase P1 — Prerequisite primitives (DONE)

- `q_future_get_blocking` C++ helper — committed `0f2889dad`
- PromiseAction round-trip unit test — committed `9548f67d1`

### Phase P2 — `HttpClientConnectionBase` abstract + H1 concrete (DONE)

- Add the abstract base class + DLLEXPORT API
- Implement `Http1ClientConnection` wrapping `Http1ClientPollOperationPriv`
- QPP binding: `qclass Http1Connection [ns=Qore]` (renamed from
  `Http1ClientConnection` to avoid colliding with the existing
  `HttpClientIo::Http1ClientConnection` module class)
- Unit test: create an H1 connection manually, submit via poll op,
  await Future, verify response — end-to-end without a manager

Committed `8916617f1` (initial P2) + `c00efa356` (rename fix for the
namespace collision discovered via the scenario 4 loop).

Test count: 119 → 141 (+22 assertions).

### Phase P3 prep — close-hook contract + setOwner API (DONE)

Foundation for P3 manager-driven pool eviction.  Adds the close-hook
infrastructure (see section 7.1) and the owner-string setter (see
section 7.4) so P3's manager can plug in cleanly.

- `AbstractHttpPollConnectionPriv::onClosedHook` virtual + one-shot
  `on_closed_hook_fired` guard in `setClosed()`
- `Http1ClientConnection::setOwner` / `setManager` / `onClosedHook`
  override
- Forward-declared abstract `HttpClientConnectionManagerBase` in
  `include/qore/HttpClientConnectionManager.h`
- Two new unit tests covering the one-shot hook semantics from both the
  I/O thread (connect refused) and the app thread (closeConnection)
  paths

Test count: 141 → 150 (+9 assertions).

### Phase P3 — `HttpClientConnectionManagerBase` with H1-only pool

- Add the concrete manager class with pool + proxy parsing
- Per-key creation serialization (mirroring the Qore manager's
  `creating` hash + condition variable)
- `tryReserveStream` / `releaseStreamReservation` API (see section 7.6)
- H2/H3 protocol branches stub out (raise `PROTOCOL-NOT-IMPLEMENTED`)
- Manager calls `connection->setManager(this)` after creation and
  `setManager(nullptr)` before destruction (per section 7.3)
- Manager calls `connection->setOwner("http-mgr-%p")` before submission
  so `cancelByOwner` can clean up on shutdown (per section 7.4)
- Unit tests: acquireConnection → submitRequest → release → acquire
  again (verify pooling); max_connections_per_host enforcement;
  closeAll lifecycle

Deliverable: ~700-800 LOC + ~150 LOC unit tests.  Still nothing uses
it yet.

### Phase P4 — `Http2ClientConnection`

- H2 concrete class wrapping `Http2ClientPollOperationPriv`
- Manager wires up H2 branch
- Unit test: H2 request via manager

Deliverable: ~300 LOC + unit test.

### Phase P5 — `Http3ClientConnection`

- H3 concrete class wrapping `Http3ClientPollOperationPriv`
- Manager wires up H3 branch

Deliverable: ~300 LOC + unit test.

### Phase P6 — `qlib/HttpClientIo/HttpClientConnectionManager.qc` inherits C++ base

- Rewrite the Qore class to inherit from the C++ base
- Delete pool, connection creation, acquireConnection from the Qore
  code (moved to C++)
- Keep retry, Alt-Svc, protocol cache, cookie jar in Qore
- All existing HttpClientIo tests must still pass

Deliverable: ~200 LOC added + ~1000 LOC deleted from the .qc file.

### Phase P7 — `QoreHttpClientObject` adds `conn_mgr` field

- Add the field and lazy initialization
- No functional change yet; sync path still used

Deliverable: ~50 LOC.

### Phase P8 — Convert `sendHttp2Connect` to use `conn_mgr`

- The first HTTPClient method that delegates
- Gated initially on opt-in flag for safety
- Test: existing `HTTPClient.qtest` H2 CONNECT tests must pass

Deliverable: ~200 LOC.

### Phase P9 — Convert `sendHttp2StreamData` + `readHttp2StreamData`

- Remaining H2 methods on sync HTTPClient
- At this point all H2 on sync HTTPClient goes through `conn_mgr`

Deliverable: ~150 LOC.

### Phase P10 — Convert `send_internal` H1 path

- The big one. Change the main sync dispatch to use `conn_mgr`.
- Legacy sync code stays as fallback during the transition.

Deliverable: ~400 LOC.

### Phase P11 — Convert `send_internal` H2/H3 paths

- Complete the migration of `send_internal`.

Deliverable: ~200 LOC.

### Phase P12 — Delete the legacy sync dispatch

- Remove `msock`/`h2_session` from `qore_httpclient_priv` once all
  paths delegate to `conn_mgr`.
- Clean up `brecv()`/`isDataAvailable()` `h2_cond` policy branches
  (already raise `SOCKET-H2-SYNC-ERROR` in `78a047e41` — they
  become unreachable).

Deliverable: ~800 LOC deleted.

---

## 5. Migration order rationale

- **Bottom-up**: start with the leaf class (`HttpClientConnection`)
  and build the manager on top. Each phase is independently testable.
- **H1 first**: simpler state machine than H2, easier to validate the
  C++-to-poll-op wiring end-to-end. Once H1 works, H2/H3 are variations
  on the same pattern.
- **HttpClientIo converts before HTTPClient**: P6 re-points the
  existing Qore `HttpClientConnectionManager` at the C++ base.
  Because HttpClientIo already uses the same C++ poll ops under the
  hood, this should be mostly a refactor, not a behaviour change —
  and we get a regression-test canary for the C++ base before
  touching HTTPClient.
- **HTTPClient converts last**: by the time P7–P12 run, the C++ base
  has already been exercised by the full HttpClientIo test suite, so
  the risk of introducing HTTPClient regressions is minimised.

---

## 6. Non-goals

- **Not migrating retry, OAuth2, cookies, or Alt-Svc to C++.** These
  stay in Qore because (a) they're feature-rich and Qore's looser
  typing is a good fit, (b) they change more frequently than the
  basics and benefit from the faster iteration cycle, (c) they're
  not on the hot path.
- **Not breaking the public Qore API of `HTTPClient` or
  `HttpClientConnectionManager`.** Both classes keep their existing
  method signatures and exception contracts. Downstream code that
  catches specific exception codes continues to work.
- **Not consolidating connection pools across `HTTPClient` and
  `HttpClientIo` users at runtime.** Each instance still gets its
  own `HttpClientConnectionManagerBase`. A future phase could add a
  process-global shared pool if needed.

---

## 7. Resolved design questions and contracts

The questions originally listed in this section have been resolved as
the work progressed.  This section now records the contracts that the
P3+ phases must honor.

### 7.1 Connection close notification — `onClosedHook`

**Decision (Phase P2 prep, committed alongside P3 prep work):** the
manager learns that a pooled connection has closed via a virtual hook
on `AbstractHttpPollConnectionPriv` — *not* via lazy polling, *not* via
the controller's `onComplete` dispatch path, and *not* via an extra
worker thread.

```cpp
// include/qore/AbstractHttpPollConnection.h
class AbstractHttpPollConnectionPriv : public AbstractPrivateData {
    // Fired exactly once on the first CONNECTING/READY → CLOSED transition.
    DLLEXPORT virtual void onClosedHook() {}

private:
    bool on_closed_hook_fired = false;  // protected by `lock`, gates the hook
};
```

`setClosed()` is modified to fire the hook exactly once after releasing
its internal lock and after signaling all `ready_notifiers`.  Subsequent
`setClosed()` calls (e.g., I/O thread idle timeout racing with app
thread `closeConnection`) skip the hook to keep manager-side eviction
idempotent.

`Http1ClientConnection` overrides the hook to forward to a registered
manager via a back-pointer:

```cpp
// include/qore/intern/QoreHttp1ClientConnection.h
class Http1ClientConnection : public HttpClientConnectionBase {
    QoreThreadLock onclose_lock;                     // below pool_lock (section 7.2)
    HttpClientConnectionManagerBase* manager_ = nullptr;  // back-pointer

    void setManager(HttpClientConnectionManagerBase* mgr);
    void onClosedHook() override;  // forwards to manager_
};
```

H2 and H3 connections (Phase P4 / P5) follow the same pattern: override
`onClosedHook` and forward to their registered manager.  No additional
infrastructure required — the C++ inheritance from
`AbstractHttpPollConnectionPriv` is already in place for both.

The Phase P6 rewire of `HttpClientIo::HttpClientConnection` to inherit
from the C++ base can switch from its current Qore-side `onComplete`
eviction path to `onClosedHook` and drop the
`handleConnectionResult`/`onComplete` MRO override machinery.

### 7.2 Lock isolation and ordering

The global async I/O thread must never wait for the connection-pool lock.
Pool checkout holds `pool_lock` while it asks a connection to reserve
capacity; a close callback can run while that connection operation is still
active.  Taking `pool_lock` from the callback creates an ABBA edge that can
stall the global controller and every HTTP listener using it.

Close notification therefore uses an isolated queue:

1. `onClosedHook` holds the connection's `onclose_lock` and invokes
   `manager_->onConnectionClosed(this)`.
2. `onConnectionClosed` may take only the manager's short-lived
   `closed_lock` and `create_lock`.  It copies the stable `{connection pointer, pool key}` into
   `closed_connections`, releases that lock, signals creation waiters, and
   returns.  It must not take `pool_lock`, enter another connection method,
   dereference the connection, or enter the controller.
3. An application thread swaps the notification queue under `closed_lock`
   and releases it before taking `pool_lock`.  It removes matching entries
   under `pool_lock`, releases that lock, and only then dereferences the
   transferred pool references.
4. Shutdown likewise drains the pool under `pool_lock`, releases it, and only
   then clears each connection's manager pointer, closes, and dereferences it.

No path holds `closed_lock` while acquiring `pool_lock` or `onclose_lock`, and
no path closes or destroys a connection while holding `pool_lock`.  Controller
operations therefore remain outside all manager locks.

The pool key that the notification copies is set with `onclose_lock` held,
under `pool_lock` (`setPoolKey()`), so the order is `pool_lock` →
`onclose_lock` → `closed_lock`/`create_lock`; as the notification never takes
`pool_lock`, the global async I/O thread waits for `onclose_lock` only while a
creator sets a key.  A connection whose notification has run gets no key and
is not pooled: a connection that is still connecting when it is pooled can
fail on the I/O thread meanwhile, and a notification without the key would
leave it in the pool.

### 7.3 Manager / connection lifetime contract

To prevent UAF when the I/O thread fires `onClosedHook` concurrently
with manager destruction:

1. `onClosedHook` holds `onclose_lock` while it reads the raw manager
   pointer and throughout the nonblocking manager callback.
2. The pool owns a reference to every queued connection.  A notification
   copies the pool key as well as the non-owning pointer, so a later drain can
   look up the entry without dereferencing a pointer already removed by a
   competing path.
3. Manager shutdown MUST call `connection->setManager(nullptr)` on every
   drained connection before freeing manager state.  The setter takes
   `onclose_lock`, so it cannot return while a callback that observed the
   manager is still executing.
4. After every back-pointer handshake has completed and the drained pool
   references have been released, shutdown clears the remaining non-owning
   notifications.  The manager may then safely free its state.
5. Shutdown reaches only pooled connections, so every other path that
   releases a manager reference to a connection without keeping it in the
   pool clears the back-pointer first (`detachAndDeref()`): a new connection
   found closed before its first reservation, a closed connection evicted at
   checkout or removed on its close notification, a new connection made while
   the manager was shut down, and a concrete connection of an ALPN handover
   that is handed to the caller without entering the pool or fails.  The
   connection being closed does not make this optional: `setClosed()` stores
   the closed state and wakes the waiters before it calls `onClosedHook`
   outside its lock, so a thread can find the connection closed, the manager
   can release it and be destroyed, and the I/O thread, which still holds a
   reference, then sends the notification.  This crashed
   `asyncio_unit_tests.qtest` in CI (pipeline 62104) after
   `ut_manager_new_connection_closed_before_reservation()`.
6. `HttpClientConnectionManagerBase::getAttachedConnectionCount()` counts
   the live connections whose back-pointer is set to the manager;
   `setManager()` and the connection destructor maintain it under
   `onclose_lock`.  The manager destructor asserts that it is 0 after
   `closeAll()`, so a debug build reports a path that releases a connection
   without clearing its back-pointer even when no notification comes late.

This is the "back-pointer-nulling-under-lock" pattern.  Connection
back-pointers are raw (no ref counting) — refs would be circular and
require breaking via the same nulling pattern anyway.

### 7.4 Owner string for controller submission

**Decision:** the manager calls a setter on the connection BEFORE
construction submits the poll op to the controller.

```cpp
// include/qore/intern/QoreHttp1ClientConnection.h
class Http1ClientConnection {
    void setOwner(const char* owner);  // call before submission
    std::string owner_str;              // used by buildAndSubmit
};
```

When called before `buildAndSubmit`, the owner string is used in the
controller's `SocketPollOperationInfo` hash.  When not called, a
per-instance default `"http1-cpp-conn-%p"` (using `this`) is used.
The manager uses an owner string like `"http-mgr-%p"` so that
`AsyncIoController::cancelByOwner` can clean up all manager-owned
connections in one call (e.g., on manager shutdown).

**Phase P2 limitation:** P2's `Http1ClientConnection` constructor
submits eagerly, so calling `setOwner` after construction has no
effect on the already-submitted op.  Phase P3 introduces a two-phase
construction model where the manager creates the connection unsubmitted,
calls `setOwner`, then triggers submission.  The setter is in place now
so the API surface is stable for P3.

### 7.5 Pool key format

**Decision:** for direct connections, the pool key has the host, the
port and whether the connection has TLS: `"host:port"` for `http` and
`"host:port|tls"` for `https` in the Qore manager.  For proxied connections, the
key includes the proxy and the scheme of both, for example
`"http://proxy_host:proxy_port|https://target_host:target_port"`
— this allows the same target to be cached separately when reached
through different proxies (or directly).

### 7.6 `tryReserveStream` / `pending_stream_count` in C++

**Decision:** Yes, the C++ base replicates the existing Qore
`tryReserveStream` / `releaseStreamReservation` API.  H1 connections
use it trivially (max 1 stream); H2 needs it for real in P4 to atomically
check capacity and reserve a slot.  Defining the API in the C++ base
in P3 keeps the abstraction clean across H1/H2/H3 from day one.

### 7.7 Cookie jar / Alt-Svc / retry orchestration

**Decision (per the basics-vs-features split in section 1):** these
stay in the Qore layer.  The C++ manager does NOT touch cookies, Alt-Svc,
or retry — those features are layered on top by the Qore subclass in
Phase P6 onward.

### 7.8 Curl-aligned reuse safety (TCP_USER_TIMEOUT, idle/max_age, no in-band timer)

The C++ manager's reuse-safety contract mirrors curl's (`Curl_conn_seems_dead`
+ `Curl_retry_request` + `TCP_USER_TIMEOUT` + `CURLOPT_MAXAGE_CONN`)
without violating Qore's async-I/O ownership model — no user-thread
`poll`/`recv` on fds owned by the I/O thread.  The full layered model
is documented in `design/async-socket-io.md` § "HTTP Client Connection
Reuse Safety (curl-aligned model)".  Pieces specific to the C++ manager:

- **`Options::tcp_user_timeout_ms`** (default 30000, opt-out via 0).
  Applied to TCP sockets created by the manager via `Socket::setUserTimeout`
  (Linux/Solaris kernel option; no-op elsewhere).  Re-applied at every
  successful TCP connect by `qore_socket_private::confirmConnected` so
  the value survives disconnect/reconnect.  Bounds how long unacknowledged
  TCP data may sit before the kernel reports the connection dead with
  `ETIMEDOUT`.  **Not** a half-open HTTP detector; `request_timeout` covers
  that case.

- **`Options::idle_timeout_ms`** (default 60000).  Wired through to
  `Http{1,2}ClientPollOperationPriv::setIdleTimeout` by
  `applyConnectionOptions()` via the virtual
  `HttpClientConnectionBase::setIdleTimeoutHook(int64_t timeout_us)`.  Each
  protocol overrides; `Http3ClientConnection` keeps the base no-op (ngtcp2
  has its own keepalive).  Activates the nginx-style proactive idle-close
  path on the I/O thread.

- **`Options::max_response_body_size`** (default 0 = no limit).  The
  maximum size of a response body received into memory, set from the
  `HTTPClient` option of the same name; pushed by `applyConnectionOptions()`
  via `HttpClientConnectionBase::setMaxResponseBodySizeHook(int64_t)`.
  H1 stores it on the poll op priv and checks the declared Content-Length
  before the body is allocated, the running total before each chunk, and
  each read of a close-delimited body; a larger body fails the request with
  `HTTP-CLIENT-RESPONSE-BODY-TOO-LARGE` and closes the connection.  H2 and
  H3 store it on the socket (`qore_socket_private::max_response_body_size`,
  atomic): the H2 session reads it through its socket pointer when DATA
  arrives, and the QUIC client poll operation copies it into its session on
  every poll, as the QUIC session drops its socket pointer after creation.
  Only the stream is canceled (`RST_STREAM(CANCEL)` /
  `H3_REQUEST_CANCELLED`) and reported with the same error.  Bodies
  delivered incrementally to a streaming consumer and CONNECT tunnels are
  not limited.  `HTTPClient` applies the limit to the decoded body too.

- **`applyConnectionOptions()`** pushes the per-connection options above.
  It runs in `createConnection()` and again on the concrete connection in
  `finalizeAsyncConnection()`: a `NegotiatingHttpClientConnection` (ALPN
  over TLS) acquired asynchronously ignores the hooks, and the concrete H1
  or H2 connection that `takeOver()` builds does not inherit them.

- **`Options::max_age_ms`** (default 0 = off).  Born-at TTL.  Stored on
  `HttpClientConnectionBase::created_us_` (set in the protected ctor via
  `q_epoch_us`).  Enforced at pool checkout in `evictDeadLocked`: when
  `out_to_close` is non-null AND `max_age_ms > 0` AND
  `getActiveStreamCount() == 0`, expired connections are pushed into
  the out-vector instead of being kept in the pool.

- **`closeAndDerefAfterLockDrop` + RAII eviction drain guard**.
  `closeConnection` reaches into the I/O thread and is unsafe under
  `pool_lock_` (same constraint as the existing shutdown branch in
  `acquireConnectionImpl` line ~360).  The drain guard captures the
  `max_age_evicted` vector and runs `setManager(nullptr) + closeConnection
  + deref` for each entry on every exit path of step 3 (shutdown,
  live-found, capacity-error, fall-through); on the live-found path it is
  drained explicitly, with the creation of the key released, before the
  readiness wait below.  Already-closed connections are transferred to a
  separate vector and dereferenced after the same lock drop.

- **Readiness of a pool hit** (qore#8278).  An asynchronous acquisition
  (`acquireConnectionAsyncRef()`) pools its new connection while it is
  still connecting, and another caller can reserve a stream of it.  A
  synchronous acquisition (`acquireConnectionRef()`,
  `acquireConnectionForStreamingSendRef()`) that takes a connection that
  has never been ready from the pool, in the first scan or in the recheck
  of step 3, waits for it under the contract of a new connection in
  `createConnection()`: `waitForReadyOrError(getConnectWaitTimeoutMs())`,
  with the connection's own connect error or the backstop timeout error.
  The wait runs with no pool lock and without the creation of the key.  On
  failure the caller's reservation (with its streaming-send slot) and
  reference are released once, and the connection is not closed: other
  callers can hold reservations of it, and one that failed is closed
  already and leaves the pool with its close notification.  Asynchronous
  acquisitions get the pooled connection as it is, without waiting.  The
  wait for a pooled or a new connection is a cancellation point: it ends
  at once with `THREAD-CANCELLED` or `PROGRAM-INTERRUPTED` (qore#8301),
  and the caller's reservation and reference are released as on the other
  failures.  So is the wait of an acquisition for another thread's creation
  of the connection to the same origin (`create_cond_`), which reserves
  nothing (qore#8307); it waits for up to `getConnectWaitTimeoutMs()` (the
  connect timeout plus the creator's grace, without a limit for a negative
  one; qore#8335) and then takes the creation over.

- **The creation of a key has one owner** (qore#8364).  `creating_` maps a
  pool key to the owner token of the thread creating its connection: the
  address of the acquisition's `CreatingGuard`, which is unique among the
  guards alive at the same time, and every token in the map belongs to a
  live guard.  A waiter whose bound has passed takes the creation over
  explicitly by replacing the token with its own, and wakes the other
  waiters: a waiter that finds a new owner starts the bound again for it,
  so each owner has the whole bound and the waiters behind one creator do
  not take over from each other in turn.  A guard ends the
  creation (erases the key and notifies `create_cond_`) only while the
  token is still its own, so a creator that was taken over ends nothing
  when it completes (success, error, cancellation or exception): the
  waiters keep waiting for the current owner, and a creation of the key
  begun after the owner ended its own is not ended by a late creator.
  `closeAll()` and `retire()` clear every slot.  A late creator's
  connection is pooled like any other new connection, unless the pool
  has reached `max_connections_per_host` by then: step 5 evicts the
  connections that have closed or reached `max_age` since step 3 and
  checks the limit again under the pool's write lock (step 3 does not
  count connections being created), and a surplus connection is handed to
  its caller, who
  holds its stream reservation, with no pool key and no manager
  back-pointer: it is not counted against the pool, sends no close
  notification, and is closed when the caller releases its last
  reference (the destructors of the H1, H2 and H3 connections call
  `closeConnection()`), as the concrete
  connection of a hand-over that could not be pooled is; its protocol is
  recorded in `observed_protocols_` as a pooled one's is.  The type of `creating_` changed from
  `std::unordered_set<std::string>` within module API 2.4 (no binary
  module uses the class, whose only subclass is in the library, and the
  member's size and alignment are unchanged, which a `static_assert`
  checks).

- **No in-band stale-detect timer** in `Http1ClientPollOperationPriv`.
  An earlier design had a 500ms (later 5s) `STALE_DETECT_TIMEOUT_MS` in
  `handleRecvHeader` that fired when no response data arrived within the
  window.  Removed because it was an application-layer latency check
  masquerading as a connection liveness check — a legitimately slow
  response could exceed the window and be falsely declared dead.  Curl
  made the same call: no in-band timer, `Curl_retry_request` covers the
  race window.

  The pre-RECV_HEADER `MSG_PEEK` in `handleSending` (around line 728)
  stays — narrow-window safety net for "FIN arrived during the request
  write itself".

- **Retry transparency**.  `HttpClientConnectionManager.qc:isConnectionErrorStatic`
  recognises `HTTPCLIENT-TIMEOUT`, `HTTP1-IDLE-TIMEOUT`, and
  `HTTP2-IDLE-TIMEOUT` as retryable connection errors so user-thread
  requests racing the proactive idle close get transparently replayed on
  a fresh connection.  This is the curl `Curl_retry_request` analog.

### 7.9 Abandoning a request whose caller stopped waiting

`HttpClientConnectionManagerBase::request()` is sync-over-async: it submits a
request to the I/O controller and blocks in `q_future_get_blocking()`, or for
`HTTPClient` in `q_future_get_http_response()`, whose limit starts again with
all data of the request (section 4b of `sync-httpclient-as-async-wrapper.md`).
That wait can end without a response — the calling thread is cancelled
(`THREAD-CANCELLED`), the request timeout expires (`FUTURE-TIMEOUT`, renamed
`SOCKET-TIMEOUT` at the `QoreHttpClientObject` boundary), or the wait is
otherwise interrupted.

**Leaving the wait does not stop the request.**  Cancelling a *wait* says
nothing about the operation backing the Future.  After the caller returns, the
request is still live on the I/O controller:

- the protocol's completion action still holds the caller's `QorePromise`;
- the poll op still counts the stream as active, so the connection is at
  capacity for its whole idle lifetime;
- the connection is still in the pool, since only the pending *reservation*
  was released at submit time;
- the peer is still serving an exchange nobody will read, and never sees EOF.

**Contract:** every path that leaves such a wait without a delivered response
calls `HttpClientConnectionManagerBase::abandonRequest(conn, stream_id)` before
dropping its connection reference.

```cpp
void HttpClientConnectionManagerBase::abandonRequest(HttpClientConnectionBase* conn,
        int64_t stream_id);
```

It dispatches to `HttpClientConnectionBase::cancelRequest()`, whose H1 / H2 / H3
overrides mirror the Qore-level `cancelRequest()` on the poll-operation classes
in `qlib/HttpClientIo/`: settle the completion action via the poll op's
`cancelStream()`, then stop the exchange on the wire.

Three rules make this safe:

- **The cleanup runs under a cancellation deferral.**  The caller arrives with
  a cancellation still pending and sticky, so every lock the cleanup takes is
  itself a cancellation point.  Without `QoreCancelDeferralHelper` the cleanup
  aborts part-way and strands exactly the request it exists to abandon.  The
  deferral leaves the pending request and its reason intact, so the caller's
  next cancellation point still raises it.

- **The cleanup uses its own `ExceptionSink`.**  The exception that ended the
  wait reaches the caller unchanged — `THREAD-CANCELLED` is never converted
  into a transport or protocol error.

- **Eviction is decided by what the cancellation actually did, not by the
  protocol alone.**  `cancelRequest()` returns `false` when the request had
  already completed (the completion/cancellation race), and nothing is torn
  down.  When it returns `true`, the connection is closed and evicted only if
  the cancellation left it closed:

  | Case | On the wire | Connection |
  |---|---|---|
  | H1, exchange already started | socket closed, peer sees EOF | closed → evicted |
  | H1, request still queued | nothing sent | stays pooled, reusable |
  | H2 | `RST_STREAM(CANCEL)` for this stream | stays pooled; other streams unaffected |
  | H3 | QUIC stream cancelled | stays pooled; other streams unaffected |

  HTTP/1.1 is serial and cannot resynchronize in the middle of a response, so
  an exchange already on the wire costs the connection.  Multiplexed protocols
  reset only the one stream, which is why unrelated concurrent streams survive
  their sibling's cancellation.

**Related invariant (`Http1ClientPollOperationPriv::handleIdle`).**
`cancelStream()` reads `req_state` to decide whether the exchange reached the
wire.  `handleIdle()` therefore claims the send direction
(`req_state = ReqState::SENDING`) under the same `stream_lock` acquisition that
takes `pending_request_data`.  Setting it after the send starts would leave a
window in which a concurrent cancel sees a false `IDLE`, takes its
"nothing sent yet" branch and drops the stream action, while the I/O thread goes
on to put the request on the wire anyway — the peer then sees a request the
caller has already abandoned, with no EOF and no reader for the response.

The same contract applies to the streaming-send path in
`QoreHttpClientObject::send_internal_conn_mgr()`, which owns its request between
`submitRequestStreamingSend()` and either the Future resolving or the response
channel being handed to the caller.  Because that span has many failure exits
(body-push errors, trailer callbacks, channel recv errors and timeouts), the
cleanup is a scope guard disarmed at the two delivery points rather than a call
repeated at each exit.

### 7.10 A connection leaves the pool before its waiter wakes

Resolving a caller's `QorePromise` is a **thread wakeup**, so every statement
after it races with a caller that is already running again.  A teardown path
that notifies first and closes second therefore publishes a dead connection to
a thread that is free to check it straight back out.

**Contract:** in every path that both ends a connection and settles the requests
riding on it, the connection reaches `CLOSED` **before** any completion action
is executed.

| Path | Notifier |
|---|---|
| `Http1/2/3ClientPollOperationPriv::setError()` | `notifyPendingStreams()` |
| `Http1/2/3ClientPollOperationPriv::abort()` | `notifyPendingStreams()` |
| `Http1ClientPollOperationPriv::cancelStream()`, in-flight exchange | `action->executeError()` |
| `Http1ClientPollOperationPriv::dispatchResponse()` / `dispatchStreamingEnd()`, `Connection: close` | `action->execute()` |

The rule binds only the paths that *close* the connection; every branch of
`Http3ClientPollOperationPriv::setError()` closes it.  The address family race of
an HTTP/3 connection (RFC 8305) runs inside its single poll operation
(`SocketQuicClientPollOperation`), so a failed connection attempt never reaches
`setError()`: only the failure of the whole race does.

The last row was always correct; the rest were not, and the resulting defect is
worth recording because nothing about it looks like a race from the outside.
`findReusableLocked()` screens a pool candidate on exactly two things —
`isClosed() || isDraining()`, and a free stream slot — and a connection between
"notified" and "closed" passes both, because `notifyPendingStreams()` zeroes the
stream count before it executes the action.  The woken caller's next checkout
gets the dead connection, and `submitRequest()` fails on it by **re-raising the
error stored by the exchange that killed it** (`getStoredError()` in the poll
op, or `HttpClientConnectionBase::raiseClosedSubmitError()`).  So the caller
sees a well-formed transport error for a request that never reached the wire,
carrying the previous request's error code *and* its description, and the
connection stays pooled for the next request to hit as well.

Ordering is the fix, not timing.  The window is a handful of instructions, but
it is entered from a wakeup — the point at which the kernel is most likely to
preempt the waking thread in favour of the woken one — so under load the
application thread wins it routinely rather than rarely.

Two properties make closing first safe:

- **The error is already stored.**  `setError()` fills `error_info` in its first
  statement, so a thread woken by `setClosed()`'s `ready_cond` broadcast (in
  `waitForReadyOrError()`) still reports the real failure.
- **The close does not reach into the pool.**  `onClosedHook()` only appends to
  the close-notification queue (see 7.1), so no pool lock is taken on the I/O
  thread and the ordering change introduces no new lock interaction.

For H1 and H2 `connection_priv` is a raw back-pointer nulled under `stream_lock`
by `disarmConnectionPriv()`.  `closeConnectionPriv()` takes the pointer and a
reference of its own under that lock (`AbstractHttpPollConnectionPriv::takeBackPointer()`,
which refuses a connection whose last reference is already gone and is being
destroyed), and calls `setClosed()` and releases the reference **after releasing
the lock**.  `setClosed()` can release the last reference held by anyone else:
the manager evicts a connection it sees closed, and `setClosed()`'s own
reference then becomes the last one.  The destructor of the connection runs
`closeConnection()`, which takes `stream_lock` in `disarmConnectionPriv()`; with
the lock still held, the I/O thread deadlocked on itself, and every later socket
operation of the process waited for it forever.  The negotiating connection's
`notifyOwnerClosed()` follows the same rule for `owner_lock` and `clearOwner()`.
H3 holds a counted reference for the lifetime of the poll operation and releases
it after the notification, so the connection cannot be freed while `setError()`
is still running.

**Rule:** never call `setClosed()` on a connection, or release a reference to
it, while holding a lock that the connection's destructor takes.

**Defence in depth.**  `HttpClientConnectionManagerBase::request()` evicts a
pooled connection whose `submitRequest()` failed *and* which reports
`isClosed()`.  A connection that merely refused the request — at its stream
limit, for instance — is still healthy and stays pooled.  This does not replace
the ordering rule: it bounds the damage of any future violation to one request
instead of every subsequent one.

### 7.11 A connection that a response ends stops taking requests before its stream is released

7.10 orders the close before the completion, which protects the caller that the
completion wakes.  It does not protect a thread that is **not** waiting for that
response: another thread using the same client, or the caller itself after it
stopped reading the response early (`HTTP-CLIENT-RESPONSE-BODY-TOO-LARGE`, an
exception in a receive callback) while the I/O thread still reads the rest.
`dispatchResponse()` and `dispatchStreamingEnd()` release the response's stream
slot (`--active_stream_count`) before `closeConnectionPriv()` marks the
connection closed, and between the two a connection that the response ends with
`Connection: close` passes both of `findReusableLocked()`'s screens: it is not
closed or draining, and its slot is free.  The thread that checks it out finds it
closed when it submits, without a stored error, since the close is clean:
`raiseClosedSubmitError()` raises `HTTPCLIENT-STATE-ERROR` ("connection is
closed"), or, if the close has not been marked yet, the poll operation refuses
the request with `HTTP1-STATE-ERROR`.  A request that cannot be repeated fails;
HttpClientResponseLimit.qtest "streaming delivery" failed this way on Alpine
arm64.

**Contract:** a connection that a response ends is marked `DRAINING`
(`drainConnectionPriv()`) before the response's stream slot is released, and
`tryReserveStream()` checks `isDraining() || isClosed()` after it reads the
stream count.  The I/O thread drains the connection before it takes
`stream_lock` to release the slot, and `getActiveStreamCount()` reads the count
under `stream_lock`, so a reserver that sees the released slot also sees the
draining state, even if its pool scan saw the connection accept requests
before.  Draining is a plain state change: it fires no hook and releases no
reference, so it is safe on the I/O thread at that point.

**Repeat on a closed reused connection.**  A pooled connection can still be
closed between its checkout and the submit by an idle timeout or the peer.
`request()` repeats an idempotent request once on a new connection when the
reused connection it was given refuses the request because it is closed, with
or without a stored error (`isClosed()`); `requestStreaming()` does the same
(`requestStreamingOnce()`), and reports a repeated request as not submitted on a
reused connection, so that `HTTPClient`'s own repeat of a request whose
connection closes before the response headers arrive does not send it a third
time.

Tests: `ut_manager_streaming_repeats_on_closed_reused_connection()` and
`ut_manager_streaming_does_not_repeat_unsafe_requests()` (asyncio_unit_tests),
and HttpClientStaleConnection.qtest "a connection that a response ends is not
used again", which holds the window open with
`dbg_defer_http1_connection_close(deferred, True)`.

---

## 8. Risks

### Scope creep
The plan is ~12 phases, each committable. If every phase is
executed back-to-back, total effort is realistically **4-6 weeks**
of focused work. Partial execution leaves the tree with two
coexisting implementations (the C++ base plus the legacy sync
HTTPClient dispatch), which is fine but must not drag on indefinitely.

### Regression risk in HttpClientIo
Phase P6 rewires `HttpClientConnectionManager.qc` to inherit from
the C++ base. HttpClientIo is used by `RestClientIo`, `WebSocketClient`,
`DataProvider`, and downstream products. A bug in the C++ base is a bug for
every downstream user. Mitigation: P2–P5 land with aggressive
unit tests exercising each protocol's lifecycle before P6 touches
production code.

### Concurrency between pool operations and poll-op continuePoll
The pool manipulates connection state from worker threads;
`continuePoll` runs on the I/O thread.  Section 7.2 isolates I/O-thread close
notification from the pool: `onclose_lock` may nest only the independent
`closed_lock` and `create_lock` (and is itself taken under `pool_lock` only to set
a pool key), while pool and controller work occurs later with neither lock
held.  The test matrix must include concurrent acquire/release and prove that
a close callback completes while another thread owns `pool_lock`.

### Ownership lifetime
`HttpClientConnectionBase` holds a `QoreObject* poll_op_obj` ref
*plus* a raw pointer to the poll op priv. If the `QoreObject` is
freed (e.g. the HTTPClient is destroyed while the controller still
has the poll op queued), the raw pointer dangles.  Mitigated by P2's
exception-safe `buildAndSubmit`: member pointers are committed
atomically only after submission succeeds, and `closeConnection` aborts
+ cancels in the controller before deref.  Manager destruction
follows the contract in section 7.3.

### Testing cost
Each phase needs its own unit tests. Eight new C++ test files
(one per class or concept). Probably ~2500 LOC of test code on
top of the ~1100 LOC of implementation. Budget accordingly.

---

## 9. Concrete next step (for the next session)

P1, P2, and the P3 prep work are all done.  The next step is the P3
manager class itself.  See section 4 (Phase P3) for the deliverable
list and section 7 for the contracts (close hook, lock ordering,
lifetime, owner string, pool key, stream reservation).

Read:
- `include/qore/intern/QC_Http1ClientPollOperationBase.h` — the
  poll op this class wraps
- `include/qore/AsyncCompletionAction.h` — PromiseAction API
- `include/qore/QoreFuture.h` — Promise/Future API
- `include/qore/intern/QC_Future.h` — `q_future_get_blocking`
- `qlib/HttpClientIo/HttpClientConnection.qc` — the Qore class
  being ported (for API parity reference)
- `design/sync-httpclient-as-async-wrapper.md` — the investigation
  that led to this plan

Estimated effort for P2: one focused session (4-6 hours).

---

## 10. References

- `design/sync-httpclient-as-async-wrapper.md` — the original plan
  this one supersedes; retains historical context
- `design/async-socket-io.md` — lock-yielding sync-wait infrastructure
  that the C++ connection base will build on
- `include/qore/AsyncCompletionAction.h` — the async-completion
  primitives that glue C++ poll ops to Qore Futures
- `include/qore/intern/QC_Future.h` — `q_future_get_blocking`
  helper (committed `0f2889dad`)
- `qlib/HttpClientIo/*.qc` — the Qore implementation being
  partially ported
- `lib/QoreHttpClientObject.cpp` — the sync HTTPClient that will
  eventually delegate to the new C++ manager
