/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    HttpClientConnectionManager.h

    Qore Programming Language

    Copyright (C) 2003 - 2026 Qore Technologies, s.r.o.

    Permission is hereby granted, free of charge, to any person obtaining a
    copy of this software and associated documentation files (the "Software"),
    to deal in the Software without restriction, including without limitation
    the rights to use, copy, modify, merge, publish, distribute, sublicense,
    and/or sell copies of the Software, and to permit persons to whom the
    Software is furnished to do so, subject to the following conditions:

    The above copyright notice and this permission notice shall be included in
    all copies or substantial portions of the Software.

    THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
    IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
    FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
    AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
    LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
    FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
    DEALINGS IN THE SOFTWARE.

    Note that the Qore library is released under a choice of three open-source
    licenses: MIT (as above), LGPL 2+, or GPL 2+; see README-LICENSE for more
    information.
*/

#ifndef _QORE_HTTPCLIENTCONNECTIONMANAGER_H

#define _QORE_HTTPCLIENTCONNECTIONMANAGER_H

#include <qore/AbstractPrivateData.h>
#include <qore/HttpClientConnection.h>

#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <vector>

class ExceptionSink;
class QoreHashNode;
class QoreSSLCertificate;
class QoreSSLPrivateKey;
class QoreSSLTrustStore;
class HttpClientEventSink;

//! C++ HTTP client connection manager — Phase P3 of the porting plan.
/** Implements the connection pool, per-key creation serialization, proxy
    parsing, and lifecycle management for C++-side HTTP client connections.
    H1-only for Phase P3; H2 and H3 protocol branches stub out and raise
    @c PROTOCOL-NOT-IMPLEMENTED until Phases P4/P5.

    See @c design/http-client-manager-cpp-port.md for the full design,
    including the basics-vs-features split (retry, OAuth2, cookies,
    Alt-Svc, and protocol cache stay in the Qore layer; pool/proxy/
    lifecycle live here).

    @par Lifetime contract
    The destructor calls @ref closeAll, which:
    1. Drains the pool into a local vector under @c pool_lock
    2. Releases @c pool_lock
    3. For each drained connection: calls @c setManager(nullptr) on the
       connection (per the per-connection @c onclose_lock), then closes
       and derefs it.

    Step 3 MUST happen before the manager frees its own state (the base
    class destructor running) — otherwise the async I/O thread could fire
    @c onClosedHook on a half-destroyed manager.

    @par Lock ordering
    See section 7.2 of the design doc:
    @code
    pool_lock                            (this class — shared_mutex)
        ↓
    HttpClientConnectionBase::onclose_lock  (per connection: setPoolKey(), setManager())
        ↓
    closed_lock, create_lock             (this class: onConnectionClosed())
    @endcode
    The close notification (onConnectionClosed(), called with @c onclose_lock held) never takes @c pool_lock, and no
    manager lock is held while the controller is entered.

    @par Subclassing
    The class is designed to be subclassed by the Qore-level
    @c HttpClientIo::HttpClientConnectionManager in Phase P6.  Subclasses
    layer retry, Alt-Svc, cookie jar, and protocol cache on top of the
    pool/lifecycle primitives provided here.  Member visibility is
    @c protected to support that.

    @since %Qore 3.0
*/
class HttpClientConnectionManagerBase : public AbstractPrivateData {
    friend class qore_http_manager_ops;
public:
    //! Configuration options for the manager.
    struct Options {
        //! Protocol selection: P3 only honors H1; H2/H3 raise on acquireConnection
        /** The protocol is chosen from the client's configuration, but every request names its own
            target, and a target's transport decides which protocols can serve it; see @ref protocol_required
        */
        HttpClientProtocol protocol = HttpClientProtocol::H1;

        //! True if @ref protocol is a requirement rather than a preference
        /** A manager serves requests to any target, and a redirect or a request-local target URL can name a
            plaintext origin on a manager created for a TLS one.  HTTP/3 runs only over QUIC and ALPN runs only
            over TLS, so a plaintext target cannot use either: with this flag a target that cannot use
            @ref protocol raises an exception, and without it the target falls back to HTTP/1, as an
            opportunistic HTTP/3 upgrade from an @c Alt-Svc advertisement does.
        */
        bool protocol_required = false;

        //! Per-host connection cap; 0 = unlimited.
        /** The pool never holds more connections to a host than this.  A connection that two creators made at
            the same time (one took over the creation of the other after its wait bound) and that finds the pool
            full when it is complete is handed to its caller without being pooled: it is not counted against the
            pool, sends no close notification to the manager, and is closed when the caller releases its last
            reference to it, by the destructor of the connection, which closes it (qore#8364).
        */
        int max_connections_per_host = 0;

        //! Per-connection concurrent stream cap; 0 = unlimited (advisory for H1)
        int max_streams_per_connection = 0;

        //! Connection establishment timeout in milliseconds
        /** 0 is an immediate timeout: a caller that has to wait for a new connection to be established gives up
            at once; a negative value waits without a limit
        */
        int connect_timeout_ms = 30000;

        //! Per-request timeout in milliseconds (used by @ref request).
        int request_timeout_ms = 60000;

        //! Idle timeout in milliseconds — passed through to the connection's
        //! proactive idle-close path.  Default 60000 matches nginx's
        //! upstream @c keepalive_timeout default.
        int idle_timeout_ms = 60000;

        //! Born-at TTL for pooled connections in milliseconds.
        /** Curl analog: @c CURLOPT_MAXAGE_CONN.  Bounds the age of a pooled
            connection, measured on the monotonic clock, which a step of the
            system clock does not change.  When set, a connection whose age (now −
            @ref HttpClientConnectionBase::getCreatedUs) reaches this value
            is evicted at the next pool checkout — closed and dropped from
            the pool via the close-after-lock-drop machinery in
            @c evictDeadLocked.

            Skipped for connections with active streams (an in-flight
            request is not a candidate for max-age eviction; the next
            checkout after the stream completes will catch it).  Pure
            stored-state check — no syscall, no I/O thread coupling.

            Default 0 = disabled.
        */
        int max_age_ms = 0;

        //! TCP_USER_TIMEOUT in milliseconds — kernel-level safety net for
        //! TCP-layer death (peer reboot, NIC failure, network partition,
        //! NAT rebind), applied via setsockopt on TCP sockets created by
        //! this manager.  Bounds how long unacknowledged TCP data may sit
        //! before the kernel reports the connection dead with ETIMEDOUT,
        //! instead of hanging in the kernel's full TCP retransmit window
        //! (~15 minutes default on Linux).
        //!
        //! NOT a half-open HTTP detector — if the peer's TCP stack ack's
        //! bytes but the HTTP server stops generating responses, this
        //! never fires.  @ref request_timeout_ms is the application-level
        //! backstop for that case.
        //!
        //! Default 30000 = 30s.  0 disables (kernel default).  No effect
        //! on platforms without TCP_USER_TIMEOUT (BSD/macOS/Windows) or
        //! on UDP/UNIX sockets.
        int tcp_user_timeout_ms = 30000;

        //! Optional proxy URL (e.g., "http://proxy.example.com:8080");
        //! empty string means no proxy.  Parsed in the constructor.
        //!
        //! The form is [scheme://]host[:port][/path][?query][#fragment]: the scheme is http or https (case
        //! insensitive); without one, the proxy is reached with plain HTTP.  An IPv6 address literal is given in
        //! brackets ("http://[::1]:3128"), optionally with a zone, which is kept in the host after a single '%'
        //! ("fe80::1%eth0"), as parse_url() reads it: after the RFC 6874 delimiter "%25" the zone is percent-decoded
        //! ("http://[fe80::1%25eth0]"), and any other zone is taken verbatim ("http://[fe80::1%eth0]"), so a raw zone
        //! that starts with "25" is read with the RFC 6874 delimiter; either way a zone must be one or more unreserved
        //! characters (letters, digits, '-', '.', '_' and '~') (qore#8789).  The port defaults to 80 for http and 443
        //! for https, and the path, query and fragment are ignored.  User information ("user:pass@") is not accepted;
        //! the proxy credentials are given in proxy_authorization.  The constructor raises HTTPCLIENT-OPTION-ERROR for
        //! a URL with a NUL character, a scheme other than http or https, an '@' in the authority, an ambiguous
        //! authority (a raw '/', '?' or '#' that ends the authority before an '@' that release 2.2.1 or parse_url()
        //! take for the end of user information, with the message of parse_url(); qore#8827), an empty host, brackets
        //! that do not hold an IPv6 address (checked with inet_pton()) or that hold a zone that is not one or more
        //! unreserved characters, a host with more than one colon outside brackets (an IPv6 address without brackets,
        //! or a scheme without "//"), and a port that is not a decimal number from 1 to 65535; the characters of a host
        //! name are not checked here.  The error messages give no text of the URL, which can contain the password for
        //! the proxy, with one exception: an invalid scheme of at most 16 characters is quoted (qore#8674).
        std::string proxy_url;

        //! SSL certificate verification mode (SSL_VERIFY_NONE or SSL_VERIFY_PEER), or
        //! @ref QORE_SSL_VERIFY_MODE_UNSET (default): the connections follow the process-wide TLS verification mode
        //! (set_global_tls_verify_mode(), qore#8721); an explicit SSL_VERIFY_NONE turns verification off.
        int ssl_verify_mode = QORE_SSL_VERIFY_MODE_UNSET;

        //! If true, accept all SSL certificates including self-signed.
        bool accept_all_certs = false;

        //! Client certificate for mutual TLS (ref'd; nullptr = no client cert).
        //! The manager holds a reference while it's alive and passes it to new
        //! connections.
        QoreSSLCertificate* client_cert = nullptr;

        //! Client private key for mutual TLS (ref'd; nullptr = no key).
        QoreSSLPrivateKey* client_key = nullptr;

        //! The value of the Proxy-Authorization header sent to the proxy, if any
        /** Sent with the CONNECT request of a tunnel through the proxy and with each request of a plain HTTP
            connection through the proxy, never through a tunnel to the target server

            @since %Qore 3.0
        */
        std::string proxy_authorization;

        //! A PEM file with the CA certificates that server certificates are verified against instead of the
        //! default CAs; empty = not set
        /** @since %Qore 3.0
        */
        std::string ssl_ca_file;

        //! A directory with the CA certificates that server certificates are verified against instead of the
        //! default CAs; empty = not set
        /** @since %Qore 3.0
        */
        std::string ssl_ca_path;

        //! An in-memory trust store that server certificates are verified against; takes precedence over
        //! ssl_ca_file and ssl_ca_path; the manager holds a reference while it exists
        /** @since %Qore 3.0 (qoretechnologies/qore#7248)
        */
        QoreSSLTrustStore* ssl_trust_store = nullptr;

        //! Maximum size in bytes of a response body received into memory; 0 = no limit
        /** A response body that is returned whole and exceeds it fails the request with
            \c HTTP-CLIENT-RESPONSE-BODY-TOO-LARGE; a body delivered incrementally to a streaming consumer is not
            limited.

            @since %Qore 3.0
        */
        int64_t max_response_body_size = 0;

        //! The encoding assumed for text response bodies whose encoding is not determined otherwise
        /** nullptr means ISO-8859-1; see qore_get_http_body_charset()

            @since %Qore 3.0
        */
        const QoreEncoding* assumed_encoding = nullptr;

        //! The DER bytes of the certificate pinned for the TLS connections to the servers; empty = no pin
        /** A connection accepts the server if and only if the server's leaf certificate has these bytes: no
            certificate chain and no host name is verified, and the pin takes precedence over ssl_verify_mode,
            accept_all_certs, the trust settings and the process-wide TLS verification mode; it applies to the
            HTTP/1.1, HTTP/2 and HTTP/3 connections, and not to the TLS connection to an HTTPS proxy

            @since %Qore 3.0 (qore#8723)
        */
        std::string ssl_pinned_cert_der;
    };

    //! Creates a new manager with the given options.
    /** @param opts configuration options
        @param xsink set on construction failure (e.g., invalid proxy URL,
            invalid options)
    */
    DLLEXPORT HttpClientConnectionManagerBase(const Options& opts, ExceptionSink* xsink);

    DLLEXPORT virtual ~HttpClientConnectionManagerBase();

    //! Acquires a connection for the given URL and returns a reference of the caller
    /** May reuse a pooled connection or create a new one.  Reservation of a stream slot is atomic (no TOCTOU race with
        concurrent acquires).  The reference is taken while the pool holds the connection, so the connection stays
        valid for the caller even if a close of the connections by another thread releases the pool's reference right
        after.  The caller gives back the reserved stream slot with @ref releaseConnection() and releases the
        reference with @c deref().  A connection is returned only when no exception was raised.

        The caller owns the reservation and releases it exactly once: after the submit of its request returns,
        whether the submit succeeded or failed (a submitted request is counted as an active stream before the submit
        returns), or when it abandons the request without submitting it.  No submit function of the connection
        releases it (qore#7309).

        A pooled connection is reused only if the network sandbox of the calling code allows where it leads (see
        HttpClientConnectionBase::checkSandboxUse()); otherwise a new connection is made, which the sandbox decides
        on.

        The library acquires every connection of a request through this virtual method (and its streaming-send and
        asynchronous variants), so a subclass can override it to supply the connections; an override returns a
        connection with a reference of the caller.

        @param scheme URL scheme ("http" or "https"); used to determine SSL requirement
        @param host target hostname (used for the Host header and pool key)
        @param port target TCP port (used for the pool key)
        @param xsink exception sink

        @return a referenced connection, or @c nullptr on error (@a xsink set)

        @throw HTTPCLIENT-CAPACITY-ERROR if all connections to @a host:@a port are at the per-connection stream limit
        @throw HTTPCLIENT-CONNECT-ERROR if a new connection cannot be established
        @throw HTTPCLIENT-SHUTDOWN if the manager is shutting down
        @throw NETWORK-ACCESS-DENIED if the network sandbox of the calling code denies a new connection, or denies
            the pooled connections and no further connection can be opened (@c max_connections_per_host)
        @throw PROTOCOL-NOT-IMPLEMENTED if @c opts.protocol is H2 or H3 (P3 limitation)

        @since %Qore 3.0
    */
    DLLEXPORT virtual HttpClientConnectionBase* acquireConnectionRef(const char* scheme, const char* host, int port,
        ExceptionSink* xsink);

    //! Acquires a connection for incremental request-body streaming and returns a reference of the caller
    /** Like @ref acquireConnectionRef, but reserves the connection's per-connection streaming-send slot in addition to
        a stream slot.  This prevents concurrent H2/H3 streaming-send callers from overwriting the single active
        body-push stream id stored on the connection object.

        HttpClientConnectionBase::submitRequestStreamingSend() takes the streaming-send slot whether it succeeds or
        fails; the caller then releases the stream slot once with @ref releaseConnection() after the submit returns.
        A caller that abandons the request before the submit releases both slots with
        HttpClientConnectionBase::releaseStreamReservation(true) (qore#7309).

        @param scheme URL scheme ("http" or "https")
        @param host target hostname
        @param port target TCP port
        @param xsink exception sink

        @return a referenced connection, or @c nullptr on error (@a xsink set)

        @since %Qore 3.0
    */
    DLLEXPORT virtual HttpClientConnectionBase* acquireConnectionForStreamingSendRef(const char* scheme,
        const char* host, int port, ExceptionSink* xsink);

    //! Acquires a connection without blocking for it to become READY and returns a reference of the caller
    /** Like @ref acquireConnectionRef but, on a pool miss, returns the newly created connection while it is still in
        CONNECTING state.  The caller must wait asynchronously for the connection to become READY (typically via
        @ref AbstractHttpPollConnectionPriv::registerReadyNotifier) before submitting a request.

        On a pool hit, behaves identically to @ref acquireConnectionRef — the returned connection is already READY.

        @param scheme URL scheme ("http" or "https")
        @param host target hostname
        @param port target TCP port
        @param xsink exception sink

        @return a referenced connection, which may be in CONNECTING or READY state, or @c nullptr on error (@a xsink
        set)

        @since %Qore 3.0
    */
    DLLEXPORT virtual HttpClientConnectionBase* acquireConnectionAsyncRef(const char* scheme, const char* host,
        int port, ExceptionSink* xsink);

    //! Completes an asynchronous acquisition once the connection reports ready.
    /** For an ALPN-negotiating manager, @ref acquireConnectionAsyncRef returns a
        transitional connection that is still deciding between HTTP/1.1 and
        HTTP/2.  That connection cannot carry a request: once it reports ready,
        the caller must morph it into its concrete H1/H2 form with this method,
        which hands the negotiated socket to an adopt-socket connection and
        replaces the transitional entry in the pool.

        Safe to call unconditionally — for a connection that needs no morphing
        (every fixed-protocol manager, and a reused pool connection) this simply
        returns @a conn with an added reference.

        May be called from an I/O thread: the concrete connection's submission to
        the I/O controller takes the controller's direct-insertion path there.

        @param conn the connection returned by @ref acquireConnectionAsyncRef, which
            must have reached ready state
        @param reserve_stream reserve a stream slot on the concrete connection for
            the caller, as @ref acquireConnectionRef would; pass @c false when the
            caller only needed to establish the connection

        The stream reservation of the caller on @a conn is handed over: when a transitional connection is replaced,
        this call releases its reservation, and the caller owns the reservation of the concrete connection instead
        (with @a reserve_stream) or none; a connection that needs no morphing keeps the caller's reservation, as does
        a transitional connection that fails (@c nullptr returned), whose reservation the caller releases.  With
        @a reserve_stream, the hand-over fails if the concrete connection accepts no request (it is closed or
        draining), so that a connection is returned with a reservation only (qore#7309): with the error of the
        connection when it closed with one (ex: a TLS error), otherwise with @c HTTPCLIENT-STATE-ERROR.
        @param xsink for exception handling

        @return the connection to use from now on, with one reference owned by the
            caller — @c deref it when done, and note that it may not be @a conn.
            @c nullptr on error (@a xsink set), in which case @a conn has been
            closed.

        @since %Qore 3.0
    */
    DLLEXPORT virtual HttpClientConnectionBase* finalizeAsyncConnection(
        HttpClientConnectionBase* conn, bool reserve_stream, ExceptionSink* xsink);

    //! Releases a stream slot back to the pool.
    /** Decrements the connection's pending stream count.  Does NOT close
        the connection — the connection stays in the pool for reuse.

        Called exactly once for each reservation of an acquire, by its caller, after the submit of the request
        returns (on success or failure) or when the request is abandoned; the submit functions release no reservation
        (qore#7309).

        @param conn the connection previously returned by @ref acquireConnectionRef
    */
    DLLEXPORT virtual void releaseConnection(HttpClientConnectionBase* conn);

    //! Force-close a connection and remove it from the pool.
    /** Used when a connection is known to be unusable (e.g., the caller
        observed a fatal error).  Closes the underlying poll op and the
        controller submission, then removes from the pool and derefs.

        A cancellation of the calling thread is deferred until the connection is closed (see
        @ref QoreCancelDeferralHelper).

        @param conn the connection to close and evict
        @param xsink exception sink
    */
    DLLEXPORT virtual void closeAndEvict(HttpClientConnectionBase* conn,
        ExceptionSink* xsink);

    //! Abandons a submitted request whose caller stopped waiting for it.
    /** Call this when a synchronous submit-and-await wait ended without a
        result — thread cancellation, a request timeout, or any other
        interruption.  Returning from such a wait without abandoning the
        request leaves it live on the I/O controller: the completion action
        still holds the caller's %Promise, the protocol still counts the
        stream as active, and the peer is still serving an exchange nobody
        will read.  For HTTP/1.1 the connection would stay in the pool with
        a response half-delivered on it and the peer would never see EOF.

        Cancellation runs under a cancellation deferral (see
        @ref QoreCancelDeferralHelper) so it completes even though the
        calling thread already has a cancellation pending, and it uses its
        own exception sink so the exception that ended the wait reaches the
        caller unchanged.

        The connection is closed and evicted only if abandoning the request
        actually left it unusable: HTTP/1.1 cannot resynchronize in the
        middle of a response, so an exchange already on the wire closes the
        connection, while multiplexed protocols reset just the one stream
        and keep serving their other streams.  A multiplexed connection is
        closed only if the stream could not be reset, as the peer would go on
        sending the response.  A request that completed
        while the caller was leaving its wait cancels nothing and the
        connection is left in the pool.

        @param conn the connection the request was submitted on; the caller
            must hold a strong reference for the duration of this call
        @param stream_id the stream ID returned in the @c stream_id key of
            @c HttpClientConnectionBase::submitRequest's result hash

        @since %Qore 3.0
    */
    DLLEXPORT virtual void abandonRequest(HttpClientConnectionBase* conn, int64_t stream_id);

    //! Closes all pooled connections and clears the pool.
    /** Called by the destructor; can be called explicitly to drain the
        manager without destroying it.  After this call, @ref acquireConnectionRef
        creates fresh connections (the pool is empty, not poisoned).

        Implements the lifetime contract from section 7.3 of the design
        doc: drains the pool into a local vector under the pool lock,
        releases the lock, then walks each connection, nulls its manager
        back-pointer (via @c setManager(nullptr)), closes it, and derefs.
    */
    DLLEXPORT virtual void closeAll(ExceptionSink* xsink);

    //! Returns the options used to create this manager.
    DLLLOCAL const Options& getOptions() const {
        return opts_;
    }

    //! Returns true if any pooled connection uses the given protocol.
    /** Used by @c isHttp2Active() to detect whether a NEGOTIATE manager
        has established at least one H2 connection.
        @param proto the protocol to check for
        @return true if at least one pooled connection reports @a proto
        @since %Qore 3.0
    */
    DLLEXPORT bool hasProtocolInPool(HttpClientProtocol proto) const;

    //! Returns true if a connection of @a proto was ever added to the pool.
    /** Sticky across pool eviction.  <tt>hasProtocolInPool()</tt> reports only
        live pool contents, so a short-lived H2 response where the server
        closes the connection after sending the body (e.g. the
        @c Http2.qtest poll test's server does @c client.close() right
        after @c h2op.startSendResponse) would briefly see H2 in the pool
        and then — after the close arrives on the I/O thread and
        @c onConnectionClosed evicts the connection — not see it.  This
        method returns true for the entire lifetime of the manager if an
        H2 (or H3) connection was ever pooled, matching what
        @c isHttp2Active() / @c isHttp3Active() semantically want: "did
        this HTTPClient ever speak HTTP/2 over this manager?"
        @param proto the protocol to check for
        @return true if @a proto has been observed at least once
        @since %Qore 3.0
    */
    DLLEXPORT bool hasEverObservedProtocol(HttpClientProtocol proto) const;

    //! Returns the total number of pooled connections across all keys.
    DLLEXPORT int getPoolSize() const;

    //! Returns the number of pooled connections across all keys whose
    //! @c isClosed() returns false.
    /** Unlike @ref getPoolSize, this excludes connections that have already
        been closed (typically by the remote peer) but have not yet been
        evicted by the asynchronous @c onConnectionClosed hook or the next
        @c acquireConnectionRef-time @c evictDeadLocked sweep.

        @since %Qore 3.0
    */
    DLLEXPORT int getOpenPoolSize() const;

    //! Returns the number of connections currently pooled for @a host : @a port, with and without TLS.
    DLLEXPORT int getConnectionCount(const char* host, int port) const;

    //! Returns the number of connections currently pooled for @a host : @a port with the given TLS setting.
    /** @since %Qore 3.0
    */
    DLLEXPORT int getConnectionCount(const char* host, int port, bool ssl) const;

    //! Convenience: acquires a connection, submits a request, awaits the
    //! Future synchronously, releases the connection, and returns the
    //! response hash.
    /** This is the API that Phase P10 uses to convert
        @c QoreHttpClientObject::send_internal to delegate to the C++
        manager.  For now, it is exercised by Phase P3's unit tests.

        @param method HTTP method
        @param scheme URL scheme ("http" or "https")
        @param host target hostname
        @param port target port
        @param path request path
        @param headers optional request headers (may be nullptr)
        @param body optional request body
        @param body_len request body length in bytes
        @param timeout_ms per-request timeout in milliseconds; 0 or negative
            uses the default from @c Options::request_timeout_ms
        @param xsink exception sink
        @param event_sink optional event sink reporting the protocol events of this request to the
            event queue of the client that issued it; the connection that serves the request is shared,
            so the sink belongs to the request and not to the connection

        @return the response hash (caller owns), or @c nullptr on error

        @throw HTTPCLIENT-CONNECT-ERROR / HTTPCLIENT-REQUEST-ERROR /
            FUTURE-TIMEOUT — see @ref acquireConnectionRef /
            @ref HttpClientConnectionBase::submitRequest
    */
    DLLEXPORT virtual QoreHashNode* request(const char* method,
        const char* scheme, const char* host, int port, const char* path,
        const QoreHashNode* headers, const void* body, size_t body_len,
        int timeout_ms, ExceptionSink* xsink, HttpClientEventSink* event_sink = nullptr);

    //! Like @ref request(), but reports whether the request reached a connection stream
    /** @param submitted if non-null, set to @c true when the request was submitted to a stream (so the peer may
        have processed it) or @c false when it was never submitted; a caller that must not replay a non-idempotent
        request after a failed opportunistic upgrade uses this to tell the two apart (qore#7247)
    */
    DLLEXPORT QoreHashNode* request(const char* method,
        const char* scheme, const char* host, int port, const char* path,
        const QoreHashNode* headers, const void* body, size_t body_len,
        int timeout_ms, ExceptionSink* xsink, HttpClientEventSink* event_sink, bool* submitted);

    //! Submits a streaming request and returns a Channel for reading
    /** Like @ref request but uses Channel-based incremental delivery
        for the response.  The caller reads headers, body chunks, and
        end_stream sentinels from the returned channel.

        As with @ref request, an idempotent request (RFC 9110 section 9.2.2) that cannot be submitted because the
        connection it was given is closed, when that connection had served a request before, is repeated once on a
        new connection: the peer, or an idle timeout, can close a connection while it waits in the pool, and the
        close can be noticed only after the connection was handed out for the request.

        @param method HTTP method
        @param scheme URL scheme
        @param host target hostname
        @param port target port
        @param path request path
        @param headers optional request headers
        @param body optional complete request body
        @param body_len body length in bytes
        @param xsink exception sink
        @param event_sink optional event sink for the protocol events of this request; see
            @ref request

        @return hash with "stream_id" and "channel" (QoreChannel*, ref'd);
            nullptr on error.  Caller must deref channel when done.

        @since %Qore 3.0
    */
    //! @param channel_out receives a ref'd QoreChannel* for reading
    //!     streaming response data.  Caller must deref when done.
    //! @return stream ID on success, -1 on error
    DLLEXPORT int64_t requestStreaming(const char* method,
        const char* scheme, const char* host, int port, const char* path,
        const QoreHashNode* headers, const void* body, size_t body_len,
        QoreChannel*& channel_out, ExceptionSink* xsink,
        HttpClientEventSink* event_sink = nullptr);

    //! Streaming request with connection reuse information
    /** @overload
        @param method HTTP method
        @param scheme URL scheme
        @param host target hostname
        @param port target port
        @param path request path
        @param headers optional request headers
        @param body optional complete request body
        @param body_len body length in bytes
        @param channel_out receives a referenced channel for reading response data; the caller must dereference it
        @param xsink exception sink
        @param event_sink optional event sink for the protocol events of this request
        @param reused if not nullptr, set to true if the request was submitted on a connection that had been used
            before and was not repeated because the connection was found closed, so a request that fails because
            the peer closed the connection before responding can be repeated on a new connection
        @return stream ID on success, -1 on error
        @note The overload without this argument retains its existing C++ linker symbol.
    */
    DLLEXPORT int64_t requestStreaming(const char* method,
        const char* scheme, const char* host, int port, const char* path,
        const QoreHashNode* headers, const void* body, size_t body_len,
        QoreChannel*& channel_out, ExceptionSink* xsink,
        HttpClientEventSink* event_sink, bool* reused);

    //! Streaming request that also returns the connection that serves it
    /** @overload
        @param method HTTP method
        @param scheme URL scheme
        @param host target hostname
        @param port target port
        @param path request path
        @param headers optional request headers
        @param body optional complete request body
        @param body_len body length in bytes
        @param channel_out receives a referenced channel for reading response data; the caller must dereference it
        @param xsink exception sink
        @param event_sink optional event sink for the protocol events of this request
        @param reused if not nullptr, set as by the overload above
        @param conn_out if not nullptr, receives the connection that the request was submitted on, with a reference
            that the caller must release, or nullptr if the request was not submitted; a caller that stops reading
            the response before it ends abandons the request with @ref abandonRequest, so that the rest of the
            response is not received with no reader
        @return stream ID on success, -1 on error

        @since %Qore 3.0
    */
    DLLEXPORT int64_t requestStreaming(const char* method,
        const char* scheme, const char* host, int port, const char* path,
        const QoreHashNode* headers, const void* body, size_t body_len,
        QoreChannel*& channel_out, ExceptionSink* xsink,
        HttpClientEventSink* event_sink, bool* reused, HttpClientConnectionBase** conn_out);




    // --- Hook from connection close (called by Http1ClientConnection::onClosedHook) ---

    //! Called by a connection's @ref AbstractHttpPollConnectionPriv::onClosedHook
    //! when its state first transitions to CLOSED.
    /** Queues a closed-connection notification for an application thread
        to remove from the pool and deref.  The callback deliberately never
        takes @c pool_lock_: protocol close paths can still be unwinding a
        connection method while a concurrent pool checkout holds the pool
        lock and waits for that method to finish.

        Overrides must preserve this nonblocking contract: they must not take
        @c pool_lock_, enter a connection method, or perform destruction.
        A connection holds its callback-lifetime lock until this method
        returns.

        Called from any thread (typically the async I/O thread when an
        idle timeout fires or the peer closes).  Bounded latency: copies the
        connection's already-stable pool key under @ref closed_lock_, signals
        @c create_cond_, and returns.

        @param conn the connection that has been closed
    */
    DLLEXPORT virtual void onConnectionClosed(HttpClientConnectionBase* conn);

    //! Returns the number of live connections that send their close notification to this manager
    /** A connection is counted from the time its manager back-pointer is set to this manager until it is cleared
        with HttpClientConnectionBase::setManager(nullptr) or the connection is destroyed.  The manager clears the
        back-pointer of every connection that it releases without keeping it in its pool, so the count is the number
        of pooled connections plus those that a caller is still creating; after @ref closeAll it is 0.  A connection
        released with its back-pointer still set can outlive the manager in the async I/O thread, which closes it and
        calls @ref onConnectionClosed on the destroyed manager.

        @since %Qore 3.0
    */
    DLLLOCAL int getAttachedConnectionCount() const {
        return attached_connections_.load(std::memory_order_acquire);
    }

protected:

    struct ProxyInfo {
        std::string host;
        int port;
        bool ssl;
    };

    Options opts_;
    std::unique_ptr<ProxyInfo> proxy_info_;

    //! Pool: pool-key → list of connections.
    /** Key format is @c "host:port" for direct connections, or
        @c "proxy_scheme://proxy_host:proxy_port|scheme://target_host:target_port" for proxied
        connections (so the same target reached through different proxies
        gets distinct pool entries).

        Protected by @c pool_lock_.
    */
    std::unordered_map<std::string, std::vector<HttpClientConnectionBase*>> pool_;

    //! RWLock-equivalent for the pool.  Reads (acquire scan
    //! path) take a shared lock; writes (createConnection success path,
    //! eviction, closeAll) take a unique lock.
    mutable std::shared_mutex pool_lock_;

    //! Set when @ref closeAll has been called; subsequent
    //! @ref acquireConnectionRef raises @c HTTPCLIENT-SHUTDOWN.
    bool shutdown_ = false;

    //! Per-key creation serialization (mirrors @c create_mutex /
    //! @c create_cond / @c creating in the existing Qore manager).
    /** Without this, N threads racing to create a connection on a cold
        pool key would each create a connection — N handshakes when 1
        suffices.  The first thread takes the key's creation slot in
        @c creating_ with an owner token of its own (the address of its
        creation guard), others wait on @c create_cond_.  Wait is bounded by
        @ref getConnectWaitTimeoutMs() (@c connect_timeout_ms +
        @c ConnectWaitGraceMs when @c connect_timeout_ms is positive;
        covers the creator's connect wait, not DNS); a negative
        @c connect_timeout_ms waits without a limit; a timeout of 0 takes over
        at once.  On timeout, the waiter takes over creation explicitly: it
        replaces the slot's owner token with its own and wakes the other
        waiters, whose bound restarts for the new owner, so that each owner
        has the whole bound before it is taken over.  Only the current owner
        of a slot ends it (erases it and wakes its waiters); a creator whose
        slot was taken over ends nothing when it completes, and its
        connection is pooled like any other new connection, or handed to its
        caller without being pooled if the pool has reached
        @c max_connections_per_host (qore#8364).  @ref closeAll and the
        retirement of the manager clear every slot.  The wait is a
        cancellation point: a thread cancel or program interrupt ends it with
        @c THREAD-CANCELLED / @c PROGRAM-INTERRUPTED without reserving a
        connection or taking over creation.
    */
    std::mutex create_lock_;
    std::condition_variable create_cond_;
    //! pool key → owner token of the thread creating its connection; see above
    std::unordered_map<std::string, const void*> creating_;

    //! A close notification copied by the I/O-thread callback.
    struct ClosedConnectionNotification {
        HttpClientConnectionBase* conn;
        std::string key;
    };

    //! Closed connections awaiting application-thread pool eviction.
    /** The queue contains non-owning pointers.  A queued connection remains
        alive through the pool's reference until @ref processClosedConnections
        removes it.  The copied key lets the drain path find the pool entry
        without dereferencing a stale pointer if another path already removed
        and destroyed the connection.

        This queue has a lock independent of @c pool_lock_ so the global
        async I/O thread never waits behind connection checkout while
        dispatching @ref onConnectionClosed.
    */
    std::mutex closed_lock_;
    std::vector<ClosedConnectionNotification> closed_connections_;

    //! Sticky bitmask of protocols ever added to the pool.
    /** Bit N corresponds to the underlying_type value N of
        @c HttpClientProtocol.  Set when a connection is added to the
        pool, or handed to its caller without being pooled as the pool has
        reached @c max_connections_per_host; never cleared.  Used by @ref hasEverObservedProtocol().
        Atomic so the isHttp2Active() / isHttp3Active() read paths can
        check it without taking @c pool_lock_. */
    std::atomic<unsigned> observed_protocols_{0};

    //! The number of live connections whose manager back-pointer is this manager; see @ref getAttachedConnectionCount
    /** Changed only by HttpClientConnectionBase::setManager() and the destructor of a connection, under the
        connection's @c onclose_lock.
    */
    std::atomic<int> attached_connections_{0};

    //! The time added to @c connect_timeout_ms for a caller waiting for a new connection, in milliseconds
    static constexpr int ConnectWaitGraceMs = 30000;

    //! Returns how long a caller waits for a new connection to become ready, in milliseconds
    /** A connection enforces @c connect_timeout_ms on the I/O thread and reports its own error, so the wait of a
        caller is only a backstop: with the same timeout, the wait would expire before the connection has raised
        its error, and a generic timeout would replace the diagnosable error of the connection.  A timeout that is
        not positive is returned unchanged.
    */
    DLLLOCAL int64_t getConnectWaitTimeoutMs() const {
        return opts_.connect_timeout_ms > 0
            ? (int64_t)opts_.connect_timeout_ms + ConnectWaitGraceMs
            : (int64_t)opts_.connect_timeout_ms;
    }


    //! Creates a new connection (must be called outside @c pool_lock_
    //! since the connection constructor blocks on the controller submit).
    /** @param key the pool key for the connection
        @param host target host
        @param port target port
        @param ssl_required True for HTTPS
        @param wait_for_ready if @c true (default), block until the new
            connection transitions out of CONNECTING (the historical
            behavior).  If @c false, return as soon as the connection is
            constructed and submitted to the I/O controller — the caller
            must wait asynchronously for the READY transition.
        @param xsink exception sink

        @return a new connection (caller owns one ref); @c nullptr on error

        @since %Qore 3.0 @c wait_for_ready parameter
    */
    DLLLOCAL virtual HttpClientConnectionBase* createConnection(
        const std::string& key, const char* host, int port,
        bool ssl_required, ExceptionSink* xsink, bool wait_for_ready = true);

private:
    friend class HttpClientConnectionBase;

    HttpClientConnectionManagerBase(const HttpClientConnectionManagerBase&) = delete;

        HttpClientConnectionManagerBase& operator=(const HttpClientConnectionManagerBase&) = delete;

    //! Internal: the network sandbox of the calling code and its decisions on the connections of a pool scan
    struct SandboxScan;




    };

#endif // _QORE_HTTPCLIENTCONNECTIONMANAGER_H
