# Unified HttpClientIo Module Design

This document describes the `HttpClientIo` module that unifies HTTP/2 and HTTP/3 client I/O into a single API. Since neither protocol-specific module was ever released, the unified module is the only public API.

## Motivation

`Http2ClientIo` and `Http3ClientIo` are unreleased modules with nearly identical APIs: the same constants, the same enums, the same connection manager / connection / stream handle / poll operation class hierarchy, and the same method signatures. Having two separate modules forces users to choose a protocol upfront and duplicates ~80% of the code.

A unified module:
- Gives users a single API regardless of transport
- Enables automatic protocol selection (HTTP/3 with HTTP/2 fallback, like browsers)
- Eliminates duplicated constants, enums, and hashdecls
- Keeps protocol-specific features available via optional capabilities

## Architecture

```
HttpClientIo module
├── HttpClientConnectionManager     # auto-selects HTTP/2 or HTTP/3
│   ├── protocol: "auto" | "h2" | "h3"
│   └── pool of HttpClientConnection (mixed protocols OK)
├── HttpClientConnection            # abstract base
│   ├── Http2ClientConnection       # TCP + TLS + HTTP/2
│   └── Http3ClientConnection       # UDP + QUIC
├── HttpClientStreamHandle          # abstract base
│   ├── Http2ClientStreamHandle
│   └── Http3ClientStreamHandle
└── HttpClientPollOperation         # abstract base
    ├── Http2ClientPollOperation
    └── Http3ClientPollOperation
```

## Shared API Surface

### Constants (identical across both protocols)

```qore
const DefaultMaxConnectionsPerHost   = 6;
const DefaultMaxStreamsPerConnection  = 100;
const DefaultConnectionIdleTimeout   = 60s;
const DefaultConnectTimeout          = 30s;
const DefaultRequestTimeout          = 60s;
```

### Enums

```qore
public enum ConnectionState : string {
    Connecting = "connecting",
    Ready      = "ready",
    Draining   = "draining",
    Closed     = "closed",
}

public enum StreamState : string {
    Pending          = "pending",
    Open             = "open",
    HeadersReceived  = "headers_received",
    ReceivingBody    = "receiving_body",
    Complete         = "complete",
    Cancelled        = "cancelled",
    Error            = "error",
}
```

### Unified Hashdecls

Response and error hashdecls are supersets of both protocol-specific versions.

```qore
#! Unified response info
public hashdecl HttpClientResponseInfo {
    int status_code;
    hash<string, string> headers;
    *data body;
    int stream_id;
    #! Protocol used: "h2" or "h3"
    string protocol;
    #! HTTP/2-only: timing info (NOTHING for HTTP/3)
    *hash<auto> timing;
}

#! Unified error info
public hashdecl HttpClientErrorInfo {
    string err;
    string desc;
    int stream_id;
    #! HTTP/2-only: protocol error code (NOTHING for HTTP/3)
    *int h2_error_code;
}

#! Connection info
public hashdecl HttpClientConnectionInfo {
    string host;
    int port;
    ConnectionState state;
    int active_streams;
    int max_concurrent_streams;
    int connection_id;
    #! Protocol used: "h2" or "h3"
    string protocol;
    #! HTTP/2-only: SSL info (NOTHING for HTTP/3 — QUIC is always encrypted)
    *hash<auto> ssl;
}

#! Request options
public hashdecl HttpClientRequestOptions {
    #! Request timeout
    *timeout timeout;
    #! HTTP/2-only: stream priority weight
    *int priority_weight;
    #! HTTP/2-only: stream dependency
    *int depends_on;
    #! HTTP/2-only: exclusive dependency flag
    *bool exclusive_dependency;
}

#! Connection manager options
public hashdecl HttpClientConnectionManagerOptions {
    int max_connections_per_host = DefaultMaxConnectionsPerHost;
    int max_streams_per_connection = DefaultMaxStreamsPerConnection;
    timeout idle_timeout = DefaultConnectionIdleTimeout;
    timeout connect_timeout = DefaultConnectTimeout;   # bound of each connection's connect phase
    timeout request_timeout = DefaultRequestTimeout;
    *int ssl_verify_mode;
    bool accept_all_certs = False;
    *Logger::Logger logger;
    #! Protocol selection: "auto" (default), "h2", or "h3"
    string protocol = "auto";
    #! HTTP/3-only: client certificate for mTLS
    *Qore::SSLCertificate client_cert;
    #! HTTP/3-only: client private key for mTLS
    *Qore::SSLPrivateKey client_pk;
}
```

## Connection Manager

### Protocol Selection Strategy

The `HttpClientConnectionManager` uses the `protocol` option to select the transport:

| `protocol` | Behavior |
|------------|----------|
| `"auto"` | Use HTTP/3-first happy eyeballs for `https://` URLs; fall back to HTTP/2 when H3 is unavailable. Use HTTP/1.1 for `http://` URLs unless h2c is explicitly requested. |
| `"h1"` | Force HTTP/1.1. |
| `"h2"` | Force HTTP/2 (TLS ALPN for HTTPS, h2c prior knowledge for HTTP). |
| `"h3"` | Force HTTP/3 (QUIC). Fails for `http://` URLs. |

Auto-selection fallback logic:
1. Start HTTP/3 first and give it a short stagger window.
2. Start HTTP/2 in parallel if HTTP/3 has not connected yet.
3. Use the first ready connection and cancel the loser.
4. Cache the successful protocol per pool key (scheme, host and port) for subsequent connections.
5. Periodically re-probe HTTP/3 for hosts that fell back.

### UNIX Domain Socket Targets

A server listening on a UNIX domain socket is addressed like `HTTPClient` does it: the URL-encoded
absolute socket path is the host of a `socket=` URL, e.g. `http://socket=%2Ftmp%2Fapp.sock`.

- **Identification:** `parse_url()` decodes the `socket=` host to the socket path and reports no port.
  `HttpClientConnectionManager::isUnixSocketTarget()` (port unset/0 and host starting with `/`) is the
  single predicate; every URL entry point parses through `parseRequestUrl()`, which keeps port `0` and
  defaults the scheme to `http` instead of applying the TCP default ports.
- **Pooling:** the pool key is `getPoolKey()` = `<path>:0`, so all pool, protocol-cache,
  race and eviction lookups use the same key for a socket.
- **Transport:** plain HTTP/1.1 only.  `https` URLs and a proxy are rejected in `parseRequestUrl()`
  (`HTTPCLIENT-URL-ERROR` / `HTTPCLIENT-PROXY-ERROR`), a forced `h2`/`h3` protocol in `resolveProtocol()`
  (`HTTPCLIENT-URL-ERROR`); `auto` resolves to `h1`.  Diagnostics name only the socket path, never the URL,
  which can carry credentials.
- **Connect:** the connect target is the socket path, and the HTTP/1.1 poll operation constructs an explicit
  UNIX-socket `SocketConnectPollOperation`: the automatic target form treats anything containing `:` as
  `host:port`.  The UNIX connect state applies the same sandbox checks as the automatic path.
- **Host header:** the encoded socket path, as `HTTPClient` sends.
- **Redirects:** an absolute `Location` naming a socket is rebuilt as a `socket=` URL with the path
  re-encoded, since `parse_url()` returned it decoded.

### Event-Driven Connection Acquisition

Poll operations that must not block (the `RestClientIo` async request and SSE observable startup
operations, and the connection-monitor ping) acquire connections with `acquireConnectionAsync(url, \conn)`,
re-entering it each time the returned readiness notifier fires.  The contract:

- **Track the connection handed back.**  A notifier also fires when the connection closes instead of becoming
  ready.  A pending connection that is closed, or whose poll operation has an error (recorded before the
  closed state), is a failed attempt; acquiring again without noticing would open another connection to the
  same endpoint, turning a refused connection into a reconnect loop that never reports the error.
- **Bound failed attempts** by `max_request_retries`, like synchronous requests, and raise the last failure as
  `HTTPCLIENT-CONNECT-ERROR` (`connection closed: <err>: <desc>`, with the poll operation error as the
  argument).  The ping operation uses its own single-attempt limit because the monitor schedules the next ping.
- **A happy-eyeballs leg is not a failure while its race runs** (`isUnresolvedRaceLeg()`): the manager drives
  the race to its end and then signals the notifier.  Once the race has ended, a leg that lost it
  (`lostRace()`) is not a failure either (qore#8922), and the error of a race that failed (`getRaceError()`) is
  raised as it is, so a refused certificate stays terminal (qore#8913; see
  [http-client-async-happy-eyeballs.md](http-client-async-happy-eyeballs.md)).
- **One acquisition step per readiness notification** — not per wake.  A controller-driven operation is also
  entered when no notification arrived: the controller drives a first `continuePoll()` as soon as the
  operation is submitted, and again on every `poll_timeout_ms` tick.  A step taken then asks for a connection
  while the tracked one is still connecting, and the manager hands back a new connection the moment it sees
  the old one die — an attempt no notifier ever reported and that the failed-attempt bound therefore never
  counted.  Before advancing, check that the tracked connection has settled (`connectionPending()`): the
  notifier is signaled only after the connection is marked ready or closed, so a connection still in the
  connecting state means the entry was not a readiness notification.  Return the same poll info in that case
  and leave the notifier unacknowledged, so a notification racing the check is not lost.  A leg of an unresolved
  happy-eyeballs race is "pending" too, whether or not it has settled itself: the manager drives the race and
  signals the notifier when the race ends, so poll ticks do not re-enter the acquisition.  The check
  is skipped for a notifier the operation signaled itself (the `HTTPCLIENT-NOT-READY` retry): the connection
  reported itself ready and refused the request anyway, so waiting on it would never end.
- **Report failures asynchronously.**  A connection that fails synchronously (a refused or missing local
  endpoint) is reported through a self-signaled notifier, so the error reaches the Future or the observers the
  same way as a failure detected later, never as an exception from the call that started the operation.
- **Release the attempt once a request is submitted**: a used connection that closes later (e.g. after a
  `Connection: close` response before a Negotiate retry) is not a failed connection attempt.
- **No wait in a `continuePoll()`.**  An async I/O controller (the global singleton or any other instance) runs
  the `continuePoll()` methods of its Qore poll operations one at a time (`qore_continue_poll_lock`), so a wait
  there for another operation of that controller (the synchronous happy-eyeballs race's `waitForNotifier()`)
  completes only at its safety bound, and a `create_cond` wait for a connection that another request creates
  holds every poll operation of the controller.  When the
  connection that `acquireConnectionAsync()` gave closes before the stream is acquired (an HTTP/3 connection
  that the server closes after the handshake when it refuses the client certificate), `acquireStream()` raises
  `HTTPCLIENT-NOT-READY` instead of making either wait (`AsyncIoController::onIoExecutionPath()`), and the
  operation acquires again with `acquireConnectionAsync()`, counting the closed connection as a failed attempt
  (qore#8896).  A poll operation therefore does not wait for a connection that a synchronous request is creating:
  it starts its own, which can mean one more handshake.  `getConnection()` and `acquireConnectionAsync()` choose
  a pooled connection with one picker (`pickPooledConnectionLocked()`, which reserves a stream for the former and
  only tests for a free one for the latter), so an async caller is never given a connection that `acquireStream()`
  refuses, which a poll operation would otherwise be given again on every step until its deadline; and
  `acquireConnectionAsync()` checks `max_connections_per_host` before it creates a connection, also before a race
  (`findAsyncReusableLocked() ?? takeAtLimitForAsyncLocked()`), as `getConnection()` does.  A `request()` with its
  own `max_response_body_size`, which is made with a poll operation, is made in a `continuePoll()` with
  `HttpClientStreamHandle::requestWithBodyLimit()`, which receives the response as a stream, as the poll operation
  does: the request's limit replaces the manager's (the connection's limit applies only to a body received
  whole), the octets received are counted as they arrive, the decoded body is limited too, and the body of a
  redirect that is followed is discarded unlimited.

`RestClientIoAsyncConnector` in `RestClientIo.qm` implements this for the request and SSE startup
operations.

### Public Methods

```qore
public class HttpClientConnectionManager {
    #! Creates a new connection manager
    constructor(*hash<HttpClientConnectionManagerOptions> opts);

    #! Returns the global async I/O controller
    AsyncSocketIo::AsyncSocketIoController getController();

    #! Acquires a stream from the pool, creating a connection if necessary
    HttpClientStreamHandle acquireStream(string url);

    #! Submits an async request with a callback
    HttpClientStreamHandle submitRequestAsync(string url, string method, string path,
        *hash<auto> headers, *data body, code callback);

    #! Synchronous request (blocks until response)
    hash<HttpClientResponseInfo> request(string url, string method, string path,
        *hash<auto> headers, *data body, *timeout request_timeout);

    #! Returns pool statistics
    hash<auto> getStats();

    #! Closes all connections
    closeAll();

    #! Removes idle connections past their timeout
    cleanupIdleConnections();

    #! Initiates connection migration on all HTTP/3 connections (no-op for HTTP/2)
    /** @return the number of connections that were migrated
        @note Only meaningful for HTTP/3 (QUIC RFC 9000 §9). Returns 0 if no HTTP/3 connections exist.
    */
    int migrateAll();
}
```

## Connection (Abstract Base)

```qore
public abstract class HttpClientConnection {
    #! Returns the protocol identifier: "h2" or "h3"
    abstract string getProtocol();

    #! Returns the poll operation for async I/O integration
    abstract AbstractPollOperation getPollOperation();

    #! Returns connection info
    abstract hash<HttpClientConnectionInfo> getConnectionInfo();

    #! Returns True if the connection is ready to accept requests
    abstract bool isReady();

    #! Returns True if the connection is closed
    abstract bool isClosed();

    #! Returns True if the connection is draining (GOAWAY received)
    abstract bool isDraining();

    #! Returns True if the connection can accept another stream
    abstract bool canAcceptStream();

    #! Returns the number of active streams
    abstract int getActiveStreamCount();

    #! Returns the connection identifier
    abstract int getConnectionId();

    #! Returns the timestamp of the last I/O activity
    abstract date getLastActivity();

    #! Submits a request on this connection
    abstract int submitRequest(string method, string path, *hash<auto> headers,
        *data body, *code callback, *hash<auto> ctx, bool streaming = False);

    #! Cancels a request
    abstract cancelRequest(int stream_id);

    #! Blocks until the connection is ready
    abstract bool waitForReady(*timeout wait_timeout);

    #! Drives the connection to ready state (sync mode)
    abstract bool driveToReady(*timeout wait_timeout);

    #! Drives one poll iteration (sync mode)
    abstract bool drivePoll(*timeout poll_timeout);

    #! Closes the connection
    abstract close(*timeout close_timeout);

    #! Marks the connection as draining
    abstract setDraining();

    #! Migrates the connection to a new network path (HTTP/3 only; no-op for HTTP/2)
    /** @return True once the connection was migrated; False for a protocol without migration
    */
    bool migrate(*timeout migration_timeout) {
        # Default no-op for HTTP/2
        return False;
    }
}
```

## Stream Handle (Abstract Base)

```qore
public abstract class HttpClientStreamHandle {
    #! Returns the stream ID, or NOTHING if not yet assigned
    abstract *int getStreamId();

    #! Returns the current stream state
    abstract StreamState getState();

    #! Returns True if the stream is complete (success or error)
    abstract bool isDone();

    #! Returns True if the stream encountered an error
    abstract bool hasError();

    #! Returns error info, or NOTHING if no error
    abstract *hash<HttpClientErrorInfo> getError();

    #! Returns the underlying connection
    abstract HttpClientConnection getConnection();

    #! Sends a synchronous request and returns the response
    abstract hash<HttpClientResponseInfo> request(string method, string path,
        *hash<auto> headers, *data body, *timeout request_timeout);

    #! Submits an async request with a callback
    abstract int submitAsync(string method, string path,
        *hash<auto> headers, *data body, *code callback);

    #! Cancels the request
    abstract cancel();
}
```

## Protocol-Specific Features

### Connection Migration (HTTP/3 Only)

Connection migration is exposed at the connection manager and connection levels. For HTTP/2 connections, `migrate()` is a no-op returning `False`. No protocol check is needed at the call site:

```qore
# Migrate all HTTP/3 connections (HTTP/2 connections silently skip)
int migrated = mgr.migrateAll();

# Or migrate a specific connection
HttpClientConnection conn = stream.getConnection();
bool ok = conn.migrate(10s);
```

`Http3ClientConnection::migrate()` is synchronous with respect to the I/O thread that drives the connection:

- the application thread posts a migration request to the HTTP/3 poll operation
  (`Http3ClientPollOperationBase::requestMigration()`), wakes the connection's socket on its controller, and waits for
  the result (`waitForMigration()`);
- the I/O thread runs the pending requests in order at the start of its next read cycle (`handleReading()` ->
  `runMigrations()`): `SocketQuicClientPollOperation::migrateConnection()` creates the new UDP socket, has the QUIC
  layer start an immediate migration (`ngtcp2_conn_initiate_immediate_migration()`), and swaps the descriptor;
- the error of a failed migration (`QUIC-MIGRATION-ERROR`, `SOCKET-CLOSED`) is kept as its code, description and
  argument and raised again on the waiting thread, as for the error of a Future: an exception counts as active on the
  thread that raised it until it is handled there;
- the timeout applies only while the migration has not started (the I/O thread has not run it, or it waits for a
  spare connection ID, see below): the request is then withdrawn
  (`HTTP3-MIGRATION-TIMEOUT`, the connection is not migrated); a started migration is always waited for, as it makes no
  blocking calls; a connection that closes fails its pending requests (`HTTP3-CONNECTION-CLOSED`).

ngtcp2 does not refuse a migration while the validation of a previous path runs: it abandons that validation.  A
migration also waits until the server holds a spare connection ID of the client to answer on the new path (RFC 9000
section 5.1.1, qore#7847; see below).  The refusal of ngtcp2 that clears with time is "no spare connection IDs"
(`NGTCP2_ERR_CONN_ID_BLOCKED`): each migration uses one of
the spare connection IDs that the server provided and retires the ID of the path it leaves (RFC 9000 section 9.5), and
the server replaces a retired ID with a `NEW_CONNECTION_ID` frame.  An ngtcp2 server keeps at most
`NGTCP2_MAX_SCID_POOL_SIZE` (8) connection IDs including the retired ones (`conn_required_num_new_connection_id()`), and
it drops a retired ID only one PTO after the `RETIRE_CONNECTION_ID` frame arrived, on its expiry timer
(`conn_remove_retired_connection_id()`), so a client can make at most 7 migrations per PTO, and the replacement comes
on a timer, not in answer to a request.  ngtcp2 offers the client no callback for an arriving connection ID, and
`ngtcp2_conn_initiate_immediate_migration()` refuses with `NGTCP2_ERR_CONN_ID_BLOCKED` before it changes anything, so a
migration that is refused for that reason stays pending (`migration_blocked`) and is tried again at the end of each
pass of `handleReading()` (reads, timers and writes); the requests made after it wait for it.  Its requester's timeout
applies, and expires with `HTTP3-MIGRATION-TIMEOUT` ("no spare connection ID became available").
The client never uses an ID it was not given or one it retired: ngtcp2 takes the new path's ID from the unused IDs the
server provided, within the client's `active_connection_id_limit` (RFC 9000 section 5.1.1).

The server needs a connection ID of the client's for the new path as well (RFC 9000 section 9.5): without one, an
ngtcp2 1.25.0 server took the migration on the connection ID of the path that the client left and later closed the
connection with `CONNECTION_ID_LIMIT_ERROR`, and an ngtcp2 1.26.0 server stays on the path that the client left, so
the connection stalls.  ngtcp2 does not tell the client which of its connection IDs the server holds, so
`QuicSession::serverSpareClientCidsLocked()` counts them: the client's IDs (its first one and those that
`get_new_connection_id` issues, until `remove_connection_id` removes them) that the server has neither used (the
destination of a received 1-RTT packet) nor taken for the path of a migration that the client received nothing on,
less one for each migration since the client received a packet with an ID that the server had not used before.  A
migration whose path validation fails without the client receiving anything on the path takes none.
`SocketQuicClientPollOperation::migrateConnection()` and `QuicSession::initiateMigration()` treat no spare ID as
`NGTCP2_ERR_CONN_ID_BLOCKED` (the migration waits; `SocketPollOperation::migrateQuicConnection()` raises
`QUIC-MIGRATION-ERROR`), and the client replaces the IDs that the server retires, so the wait clears.  The count takes
an issued ID as held once its `NEW_CONNECTION_ID` frame is sent, and the order of issue for the order in which the
server received the IDs (see `QuicSession::noteReceivedDcidLocked()`).
`migrateAll()` drains a connection that cannot be migrated, so new requests get a new connection; errors of the
caller (`SOCKET-SYNC-ON-IO-THREAD-ERROR`, `THREAD-CANCELLED`, `PROGRAM-INTERRUPTED`) end it instead.

### Connection State Changes and GOAWAY

Every state transition of a connection (`AbstractHttpPollConnectionPriv`: `onConnectionReady()`, `setDraining()`,
`setClosed()`) stores the state and broadcasts `ready_cond` under the connection's lock, so
`AbstractHttpPollConnection::waitForStateChange(from_state, timeout)` waits on that condition (interruptibly) until the
state differs from `from_state`; it never misses a transition.  `AbstractHttpPollConnection::waitForReady(timeout)`,
which a request that joins a connection still connecting reaches through `HttpClientConnection::waitForReady()`, waits
the same way for the connection to leave the connecting state, so it is a cancellation point as well: a cancellation
of the thread (`cancel_thread()` or a `CancellationScope`) or an interrupt of its program ends it with
`THREAD-CANCELLED` or `PROGRAM-INTERRUPTED` and leaves the connection connecting for its other users (qore#8883); the
stream handle's submission is ended with the cancellation deferred, so the stream can be used again.  A connection
drains when the I/O thread processes the server's GOAWAY (HTTP/2: `Http2ClientPollOperationPriv`; HTTP/3: the read
cycle of `Http3ClientPollOperationPriv`).

A draining connection takes no new request, but its streams in progress are completed (RFC 9113 section 6.8, RFC 9114
section 5.2): `sendStreamData()` and `sendTrailers()` of the connections and `sendData()` of the stream handles accept a
ready or a draining connection (`HttpClientConnection::canSendOnStreams()`).  A QUIC server sends its final GOAWAY once
(`QuicSession::submitShutdown()`): a later one would carry a larger identifier once a request arrived after the first
one, which the client must treat as a connection error.

A server recycles its connections in the ordinary course of its work (nginx sends GOAWAY after `keepalive_requests`
requests), so a request can take a pooled connection that drains or ends before the request is sent.  Such a request
is sent again on a new connection of the same protocol, whatever its method (qore#9143):
- `HttpClientConnection::waitForReady()` raises `HTTPCLIENT-STATE-ERROR` with `request_sent` `False` for a connection
  that is draining; the end of a QUIC session found at the submit (`Http3ClientConnection::raiseIfEndedOnSubmit()`)
  raises `HTTPCLIENT-CONNECT-ERROR` with `request_sent` `False`;
- the manager's `handleProtocolFallback()` keeps the protocol of the host when the connection had been ready (the
  stream handle records it: `HttpClientStreamHandle::wasConnectionReady()`) or when the request was not sent: only a
  connection that never worked is a failure of the protocol that makes an `"auto"` pool fall back from HTTP/3 to
  HTTP/2, or an h2c pool to HTTP/1.1;
- pool selection gives out no draining connection (`pickPooledConnectionLocked()`, `reserveAtLimitLocked()`,
  `tryReserveStreamIntern()`), so the window is only the time between the lease and the request's readiness check
  or submit.
- a submit on a connection that is no longer ready raises `HTTPCLIENT-STATE-ERROR` with `request_sent` `False`
  (`HttpClientConnection::throwNotReadyForSubmit()`, the streaming submits of `Http2ClientConnection`);
- an attempt that failed only because the server ended a pooled connection that was ready when the attempt took it
  (`HttpClientConnectionManager::isRecycledConnectionFailure()`: a connection error, a refused or unsent request, or
  the end of an HTTP/3 connection, not a timeout or a capacity limit, on a connection that no longer takes requests:
  draining, closed, or with failed I/O) is sent again without using up `max_request_retries` or the single resend
  after the end of an HTTP/3 connection (`HttpClientResendInfo::recycled` counts them), up to `MaxRecycledResends`
  (8) times per request (`isUncountedResend()`; past it they count as any other, so the attempts of a request are
  bounded by 1 + `MaxRecycledResends` + `max_request_retries`, and one more for the end of an HTTP/3 connection,
  whatever the server does); the method rule still applies (`canRetryRequest()`: a request that may have been sent
  is sent again only for an idempotent method), and nothing is sent again with `max_request_retries` 0.  A request
  that the server refuses on a connection that still takes requests (REFUSED_STREAM, H3_REQUEST_REJECTED) is not
  such a failure and counts.  Under load, many requests share connections that the server recycles every few
  requests, and such failures would otherwise use up the retries of a request that the server never refused.
  The argument of an `HTTPCLIENT-NOT-READY` error of a stream says whether the connection was ready when the stream
  took it and ended since (`connection_ended`), and whether it was taken from the pool (`connection_reused`;
  `HttpClientStreamHandle::getNotReadyArg()`).  The request operation of `requestAsync()`
  (`HttpClientRequestPollOperation`) decides such a refusal by a connection that ended with `resendRequest()`; the
  asynchronous request and SSE start operations of RestClientIo with `RestClientIoAsyncConnector::refused()`, which
  applies the same counts and bound, and its ping operation counts it as a failed connection attempt past
  `MaxRecycledResends`.  They took a connection again without counting before; a busy or connecting connection is
  still taken again without counting (qore#8955).

A request counts as sent from the moment its protocol took it, whatever fails after that in its submission (the end of
an HTTP/3 connection before the stream of the request is registered, a wake of the I/O thread that raises an error):
the submit methods of a connection set their `sent` argument, a reference that the stream handle passes on to its
`request_sent` member, right after the protocol took the request, and `HttpClientStreamHandle::isSubmitted()` is
`True` for such a request although it has no stream ID.  `canRetryRequest()` then sends it again only for an
idempotent method, and `checkSubmissionRefused()` leaves its error as it is instead of raising
`HTTPCLIENT-NOT-READY`, for which a caller submits the request on another connection.  The operations of RestClientIo
get the stream of a failed submission from `RestClientIoSubmitScope`, as the submit methods of the client return it
only when they succeed (qore#10254).  A request that its protocol did not take is still sent again for any method.

A readiness wait that expires without an error raises `HTTPCLIENT-TIMEOUT` with the time actually waited
(`waited_ms`) besides the limit of the wait (`timeout_ms`).

### Address Family Race (HTTP/3)

An HTTP/3 connection's poll operation (`SocketQuicClientPollOperation`, given an unbound UDP socket) resolves the host
name in all families and, when it has more than one address, races connection attempts as RFC 8305 describes: the
addresses are ordered with the families interleaved (the family of the first address first; the families the
manager passes in `avoid_families` — those of its `h3_failed_families` hints — come last); the next attempt starts
250 ms (`QUIC_HE_CONNECTION_ATTEMPT_DELAY_NS`) after the previous one, or at once when an attempt fails, including on
an ICMP refusal while another attempt can still connect (the refusal grace period applies only to the last attempt
standing).  Each attempt has an owned UDP descriptor, polled as an extra fd, a `QuicSession`, and the sandbox checks
of its remote address and bind; `connect_timeout` bounds the whole race.  The first attempt whose handshake completes
wins: the operation's `Socket` adopts its descriptor and session, so the socket object callers hold
(`getSocket()`) stays the same, and the others are closed.  If every attempt fails, the error of the attempt that got
furthest (`quic_is_unreached_error()`) is raised and `getAddressFamily()` reports that attempt's family.  The attempts
make full handshakes, without 0-RTT, as they would all present the same session ticket (a host with a single address
keeps 0-RTT), and a socket closed while the attempts race is never given a descriptor.  The C++ `Http3ClientConnection`
(HTTPClient) uses the same operation, so both clients race the same way.

### mTLS (HTTP/3 Only)

Client certificates are specified in the connection manager options. For HTTP/2 connections, the standard SSL verify mode and certificate chain apply through the TLS layer. For HTTP/3, `client_cert` and `client_pk` are passed to the QUIC handshake:

```qore
auto mgr = new HttpClientConnectionManager({
    "client_cert": cert,   # used by HTTP/3 connections
    "client_pk": pk,       # used by HTTP/3 connections
    "ssl_verify_mode": SSL_VERIFY_PEER,  # used by both
});
```

### Stream Priorities (HTTP/2 Only)

Stream priority parameters in `HttpClientRequestOptions` are silently ignored by HTTP/3 connections (HTTP/3 does not support stream priorities).

### Streaming Mode (HTTP/2 Only)

HTTP/2 supports bidirectional streaming (WebSocket, SSE) through `startStreaming()`, `sendData()`, and `readData()` on the stream handle. These methods are not available on the abstract base and must be accessed through the protocol-specific `Http2ClientStreamHandle` subclass:

```qore
HttpClientStreamHandle handle = mgr.acquireStream(url);
if (handle instanceof Http2ClientStreamHandle) {
    Http2ClientStreamHandle h2 = cast<Http2ClientStreamHandle>(handle);
    h2.startStreaming("GET", "/events", headers);
    while (auto data = h2.readData(30s)) {
        # process streaming data
    }
}
```

## Error Handling

Unified error codes use a protocol-neutral prefix:

| Error | Description |
|-------|-------------|
| `HTTPCLIENT-STATE-ERROR` | Connection in wrong state for operation |
| `HTTPCLIENT-CAPACITY-ERROR` | Max streams reached |
| `HTTPCLIENT-TIMEOUT` | Connect/request timeout |
| `HTTPCLIENT-CONNECT-ERROR` | Connection failed |
| `HTTPCLIENT-ABORT` | Connection aborted |

Protocol-specific error codes (`HTTP2-*`, `HTTP3-*`, `QUIC-*`) are preserved in the `err` field of `HttpClientErrorInfo` when they originate from the transport layer.

### Stale Connection Detection

Dead connections are detected at two levels:

1. **Instant detection (FIN/RST):** Idle pooled connections are registered for POLLIN on the I/O
   thread's epoll/kqueue.  When the server sends FIN or RST, epoll fires immediately, the I/O thread
   calls `handleIdle()` → `recv(MSG_PEEK)` → detects EOF → marks the connection as closed/errored.
   The next `isConnectionAlive()` check in the pool scan sees the error and evicts the connection.
   This is the same approach as curl's `cf_socket_conn_is_alive()` but driven by the async event
   loop instead of a zero-timeout `poll()` call (which would conflict with epoll fd ownership).

2. **Inactivity detection (half-open):** If the server goes completely silent (no FIN, no RST — e.g.
   process crash, network partition), there is no kernel-level signal.  A request on a reused pooled
   connection that fails on its `io_timeout` (no data received) was submitted on a connection that
   was ready: the manager closes it, evicts dead connections, and sends the request again once on a
   fresh connection, within the request's remaining time.  `tcp_user_timeout` and TCP keepalive
   catch the TCP-level cases.

The request's timeout is a hard deadline for the whole request (#6429): the acquisition of its
connection, the wait for the connection to become ready, the wait for the response and every resend
share it, and no attempt starts once it has run out.  Without `io_timeout`, a half-open connection
therefore ends the request with `HTTPCLIENT-TIMEOUT`.  A timeout on a fresh connection, or on a
connection that never became ready (a pending connection that other requests may also wait for), is
never retried.

The deadline belongs to the request, not to the connection: a request whose time runs out while its
connection is still connecting releases only its own stream reservation, and the connection keeps
connecting, bounded by `connect_timeout`, for other waiters and later requests.  A synchronous
happy-eyeballs race that the caller's deadline cuts off goes on in a background thread (counted in
`in_flight`, its candidates closed by `closeAll()`), with the creation of the key still claimed, and its
winner is pooled; so a link slower than the request timeout still gets a connection.  As no caller waits for
that winner, it is pooled only while the pool of the origin holds fewer than `max_connections_per_host` open
connections that can take requests (neither closed nor draining), and closed otherwise (`poolRaceWinnerLocked()`
and `closeUnpooledRaceWinner()`, which the unwaited winner of an async race shares; qore#8956).  The close is
recorded and made with the cancellation of the thread deferred (`closeOutsidePool()`), so a pending cancellation
cannot leave the winner open (qore#8960).

The manager closes a connection before it logs anything about it, as a logger can raise an error, and an interrupt or
a cancellation can arrive in it.  `closeRecorded()` is the one way to close connections with a reason: it records and
closes all of them with the cancellation of the thread deferred, and logs then, so that an error of the logger ends the
caller's work with every connection closed.  `recordClose()` does not log.  Where a message has to come before the
close, the close is in an `on_exit` before the message.  `examples/test/runner/test_http_client_close_log.py` reads the
sources and reports a place that does neither.  `HttpClientConnection::close()` logs a message of its own while the
cancellation is deferred, so a cancelled `closeAll()` waits for a logger that blocks once for each connection.

Every check of `max_connections_per_host` counts the same connections, the open connections of the pool that can take
requests (`countOpenPooledLocked()`, `atConnectionLimitLocked()`), and `getConnection()` checks the limit twice:
before it creates a connection and again, under the pool's lock, when it adds the new connection to the pool, as the
lock is not held while the connection is created (qore#8960).  The second check matters whenever another connection
can be pooled meanwhile, for example when a waiter's wait for the creation claim times out while a background race
still runs (the waiter takes the claim over and creates its own connection, and the background race can pool its
winner meanwhile), when the winner of an async race is pooled, or when an async caller pools its connection.  A new
connection that finds the pool full is closed before it carries a request, and the request starts again from the pool,
where it takes the pooled connection (or gets `HTTPCLIENT-CAPACITY-ERROR` when no pooled connection can take it, as a
request that finds the pool full before it creates a connection does).  The new connection is never handed to the
request outside the pool: nothing would close it then (neither `closeAll()` nor the pool's eviction and idle cleanup),
`getStats()` would not count it, and a lease (`leaseConnection()`) could not be released back to the pool.  A new
connection that a failure, also a cancellation in the wait for the pool's lock, leaves outside the pool is closed, as
in the asynchronous path.

The asynchronous path for a protocol that is set (`startSingleConnectionAsync()`, called by `acquireConnectionAsync()`
when its pooled fast path finds no connection that the caller can use) checks the pool and the limit like
`getConnection()`: before it creates its connection and again, under the pool's lock, when it pools it (qore#8964).
The first check runs with `async_race_lock` held, which serializes the async callers: a second async caller that
waited for the lock while the first created its connection finds that connection in the pool and uses it, and a full
pool gives its pooled connection or its error, so no connection is created then.  It claims the creation when no other
request claims it, so a synchronous request that starts meanwhile and creates a connection that takes more than one
request waits for its connection and takes it from the pool (a synchronous request for an HTTP/1.1 connection takes no
claim, see below), and releases the claim when the call ends.  It never blocks, so it does not wait for a claim that
another request holds (a synchronous request that creates a connection, or a background race); whichever connection is
pooled second is checked against the limit.  When the async connection is second and the pool is full, it is closed
before it carries a request (`closeOutsidePool()`), and the async caller is given the pooled connection that can take
a request, chosen as a synchronous request at the limit chooses it (`reserveAtLimitLocked()`, without keeping the
stream reserved, as the async caller holds no stream), or gets `HTTPCLIENT-CAPACITY-ERROR` when none can; the error
handling refers to the new connection only, so a failure after the handoff never closes the pooled connection.  When the
synchronous request's connection is second, its own second check closes it.  The pooled fast path of
`acquireConnectionAsync()` evicts the dead connections that it finds, as the first scan of `getConnection()` does, so
they do not count against the limit.  Both scans of the async path use the pinned connection of a persistent session
before any other connection, as `getConnection()` does (the pin is read once, before any lock is taken), and skip the
other connections leased for a session and never evict them, as the synchronous scan and the idle cleanup do (#6194).
The scan before creation does not evict the dead connections that it finds (they count against the limit until the
next scan evicts them), as in `getConnection()`.

Deadlines are on
the monotonic clock (`clock_get_monotonic_us()`), and waits are rounded up to milliseconds; whether a
request may be sent again is decided by the stream's `requestDeadlineExpired()` flag, not by comparing
clocks after a wait.

The creation of a connection to a key is claimed (`creating`, under `create_mutex`) by one request at a time;
the others wait on `create_cond` for its result.  Every release of a claim (`releaseCreation()`, the end of a
background race, the teardown and removal of an asynchronous race), the handover of a race to the background and
the closing of a race's candidates (`heCloseLegs()`) run with the cancellation of the thread deferred
(`defer_thread_cancel()`): the lock of the release is a cancellation point,
which raises a pending cancellation again, so a creation that a cancellation ended would otherwise keep its claim,
and later requests would wait for a creation that nobody makes (qore#8891).  `getConnection()` sets up the release
before it takes the claim, so no cancellation point lies between them.  An asynchronous race
(`acquireConnectionAsync()`) holds its claim until it ends: the manager drives it to its end on callback workers of
its I/O controller, whether or not a caller still waits for it, and a step that fails, also with a cancellation of
its thread, tears the race down (its candidates are closed, except a winner that the step already pooled, which
other callers can use); a caller that stops waiting leaves nothing behind (qore#8913, see
[http-client-async-happy-eyeballs.md](http-client-async-happy-eyeballs.md)).  The race
is registered as soon as its HTTP/3 candidate is submitted, before it claims the creation, and a single connection
(a protocol that is set) that a failure leaves outside the pool is closed, so no candidate is left without an owner.

Only the creation of a connection that can take more than one request (HTTP/2, HTTP/3, a happy-eyeballs race) is claimed
by a synchronous request: the requests that wait for it take streams of its connection.  A request that creates an
HTTP/1.1 connection takes no claim, as its connection takes only its own request: the requests that need HTTP/1.1
connections create them at the same time (qore#8933).  It still waits for a claim that is held (a race or an HTTP/2 or
HTTP/3 creation, whose connection it can share, or an async caller's claim), as other requests do, and takes it over
when its wait times out; when the claim ends, it scans the pool again and claims nothing (a request that was given a
place of the limit while it waited for one creates its connection without a wait).  It finds that it creates an HTTP/1.1
connection in its scan of the pool (`createsSingleStreamConnectionLocked()`, the protocol resolved without its log), and
goes back for the claim if the protocol resolved again at the checkout differs.  A waiter woken while the claim that it
waits for is still held (the release of another key's claim, as every key shares `create_cond`) waits again without a
scan of the pool.

With a `max_connections_per_host` limit, each HTTP/1.1 creation holds a place of the limit (`single_creations`, under
`pool_lock`) from the check of the limit at the checkout until its connection is pooled, when the connection takes the
place, or until the creation ends otherwise, so that concurrent creations start no more connections than the pool has
room for: the check of a request that would start such a creation, and the grant of a place, count these places
(`atSingleCreationLimitLocked()`), while the pool is checked as before (`atConnectionLimitLocked()`) when a connection
is added to it, so a race or an async caller that pools a connection meanwhile makes a creation's connection close
before it carries a request, as before.  A request that finds every place held, with creations in progress, waits for
one in `single_waiters` (an `HttpClientSlotWaiter` each, in the order of arrival).  A checkout first gives the places
that pooled connections freed when they closed to the requests that wait, so requests are left waiting only at the
limit, and a request that finds requests waiting queues behind them.  A creation that ends gives the places that are
free then to the first requests that wait (`grantSingleSlotsLocked()`), counting each place for its request at once, so
a request that arrives meanwhile cannot take it; the request is woken and creates its connection.  When no creation is
left, the requests that still wait are woken, and each takes a pooled connection or gets `HTTPCLIENT-CAPACITY-ERROR`, as
at the limit; these requests keep no place in the order: one that finds the places held again by creations that started
meanwhile queues again, behind the requests that wait then.  A request is woken only for these events and the shutdown
of the manager, and scans the pool only after them.  Its wait is bounded like the wait for a claim (the connect timeout
with its grace, and the request's time, which raises `HTTPCLIENT-TIMEOUT`); the bound of the connect timeout applies to
each wait, so a request that queues again waits again for up to that time, and only the request's time bounds its waits
together.  When the connect timeout ends a wait, the request leaves the queue under `pool_lock`, and takes a place that
it was given before it left (`removeSlotWaiterLocked()` returns its state); otherwise it takes a pooled connection or
gets the error of a full pool.  `HttpClientSlotWaiter::wait()` checks the state of the request under its own mutex
before each wait, so a place given before the request waits is not missed.  A request that leaves the queue with an
error, also a cancellation, gives back a place that it was given meanwhile, and a creation that ends with an error, also
a cancellation, gives back its place, both with the cancellation of the thread deferred, as for the release of a claim.
A request that was given a place and finds at its checkout that the origin no longer takes HTTP/1.1 gives the place back
before it goes for the claim.

## Module Registration

### CMakeLists.txt

Add to the Qore module list alongside existing modules:

```cmake
set(QORE_MODULES
    ...
    HttpClientIo
    ...
)
```

The module directory structure follows the separated module pattern:

```
qlib/HttpClientIo/
├── HttpClientIo.qm                      # Main module file with parse directives
├── HttpClientConnectionManager.qc       # Unified connection manager
├── HttpClientConnection.qc              # Abstract base + factory
├── HttpClientStreamHandle.qc            # Abstract base
├── HttpClientPollOperation.qc           # Abstract base
├── Http2ClientConnectionImpl.qc         # HTTP/2 concrete implementation
├── Http2ClientStreamHandleImpl.qc       # HTTP/2 stream handle
├── Http2ClientPollOperationImpl.qc      # HTTP/2 poll operation
├── Http3ClientConnectionImpl.qc         # HTTP/3 concrete implementation
├── Http3ClientStreamHandleImpl.qc       # HTTP/3 stream handle
└── Http3ClientPollOperationImpl.qc      # HTTP/3 poll operation
```

### Dependencies

```qore
%requires qore >= 2.2
%requires AsyncSocketIo
%requires Util
%requires(reexport) Logger
```

## Usage Examples

### Basic Synchronous Request

```qore
%modern
%requires HttpClientIo

auto mgr = new HttpClientConnectionManager();
hash<HttpClientResponseInfo> resp = mgr.request(
    "https://api.example.com", "GET", "/data");
printf("Status: %d, Protocol: %s\n", resp.status_code, resp.protocol);
mgr.closeAll();
```

### Async with Global Controller

```qore
%modern
%requires HttpClientIo

# Manager uses the global AsyncSocketIoController singleton (autostop=True)
auto mgr = new HttpClientConnectionManager({"protocol": "auto"});

mgr.submitRequestAsync("https://api.example.com", "GET", "/data", NOTHING, NOTHING,
    sub (hash<HttpClientResponseInfo> resp) {
        printf("Got %d response via %s\n", resp.status_code, resp.protocol);
    });

# Global controller drives I/O in background
```

### Forced HTTP/3 with mTLS

```qore
%modern
%requires HttpClientIo

auto mgr = new HttpClientConnectionManager({
    "protocol": "h3",
    "client_cert": new SSLCertificate(cert_pem),
    "client_pk": new SSLPrivateKey(key_pem),
});

hash<HttpClientResponseInfo> resp = mgr.request(
    "https://secure.example.com", "POST", "/api", headers, body);
```

## Implementation Phases

1. **Create abstract base classes** — Define `HttpClientConnection`, `HttpClientStreamHandle`, `HttpClientPollOperation` with the unified interfaces above.
2. **Refactor existing implementations** — Make `Http2ClientConnection` and `Http3ClientConnection` inherit the abstract bases. This is primarily renaming and moving code.
3. **Implement `HttpClientConnectionManager`** — Unified pool with protocol auto-selection and fallback logic.
4. **Testing** — Port existing tests to use the unified API; add protocol-fallback tests.
