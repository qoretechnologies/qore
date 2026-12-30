/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreHttp1ClientConnection.h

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

#ifndef _QORE_INTERN_QOREHTTP1CLIENTCONNECTION_H

#define _QORE_INTERN_QOREHTTP1CLIENTCONNECTION_H

#include <qore/HttpClientConnection.h>
#include <qore/ReferenceHolder.h>

#include <string>

class QoreSocketObject;
class QoreSSLCertificate;
class QoreSSLTrustStore;
class QoreSSLPrivateKey;
class Http1ClientPollOperationPriv;

//! SSL/TLS configuration for Http1ClientConnection construction
/** Passed to the constructor so SSL settings are applied to the socket
    BEFORE the poll op is submitted to the I/O controller — eliminates the
    race where the I/O thread starts the SSL handshake before configureSsl()
    can run.

    @since %Qore 3.0
*/
struct Http1SslConfig {
    //! SSL_VERIFY_NONE or SSL_VERIFY_PEER etc., or QORE_SSL_VERIFY_MODE_UNSET to follow the process-wide TLS
    //! verification mode (qore#8721)
    int verify_mode = QORE_SSL_VERIFY_MODE_UNSET;
    bool accept_all = false;    //!< accept self-signed certificates
    QoreSSLCertificate* cert = nullptr;  //!< client cert for mutual TLS (NOT ref'd by this struct)
    QoreSSLPrivateKey* key = nullptr;    //!< client key for mutual TLS (NOT ref'd by this struct)
    bool negotiate_alpn = false; //!< if true, configure ALPN {"h2","http/1.1"} on the socket
    std::string ca_file;        //!< PEM file with the CA certificates to verify the server with, if set
    std::string ca_path;        //!< directory with the CA certificates to verify the server with, if set
    QoreSSLTrustStore* trust_store = nullptr; //!< in-memory trust store, if set (NOT ref'd by this struct)
    std::string pinned_cert_der; //!< the DER bytes of the certificate pinned for the server, if set (qore#8723)
};

//! HTTP/1.1 C++ client connection
/** Wraps a @ref Http1ClientPollOperationPriv and the socket it operates on,
    submits the poll op to the global AsyncIoController on construction, and
    exposes @ref submitRequest for sync-over-async request dispatch.

    The connection starts in CONNECTING state; callers must call
    @ref waitForReadyOrError before @ref submitRequest.

    @since %Qore 3.0
*/
class DLLLOCAL Http1ClientConnection : public HttpClientConnectionBase {
public:
    //! Creates a new HTTP/1.1 client connection (direct, no proxy)
    /** Creates a socket, a @ref SocketConnectPollOperation, and a
        @ref Http1ClientPollOperationPriv wrapping the two, submits the
        poll op to the global AsyncIoController, and returns.  The
        connection is in CONNECTING state until @ref waitForReadyOrError
        returns.

        @param target_host target hostname (used for the Host header)
        @param target_port target TCP port
        @param ssl_required if @c true, SSL/TLS is required (HTTPS)
        @param xsink exception sink — set on construction failure
        @param mgr optional owning manager — if non-null, registered via
            @ref setManager before the poll op is submitted to the I/O
            controller, eliminating the race where the I/O thread fires
            @ref onClosedHook before the caller can register a manager
        @param ssl_config SSL configuration applied before submission
    */
    DLLLOCAL Http1ClientConnection(const char* target_host, int target_port,
        bool ssl_required, ExceptionSink* xsink,
        HttpClientConnectionManagerBase* mgr = nullptr,
        const Http1SslConfig& ssl_config = Http1SslConfig{});

    //! Creates a new HTTP/1.1 client connection via an HTTP proxy
    /** TCP connects to the proxy.  For HTTPS targets (@a ssl_required is
        true), a CONNECT tunnel is established through the proxy before
        upgrading to SSL.  For plain HTTP targets, requests use absolute
        URIs through the proxy.

        @param target_host target hostname (used for the Host header and
            the CONNECT target)
        @param target_port target TCP port
        @param ssl_required if @c true, SSL/TLS is required (HTTPS) — the
            proxy tunnel will be established via CONNECT before SSL upgrade
        @param proxy_host proxy hostname to connect to
        @param proxy_port proxy TCP port to connect to
        @param xsink exception sink — set on construction failure
        @param mgr optional owning manager
        @param ssl_config SSL configuration applied before submission
        @param proxy_ssl if @c true, the connection to the proxy uses TLS (an HTTPS proxy); the TLS connection to
            an HTTPS target is then carried by the TLS connection to the proxy

        @since %Qore 3.0
    */
    DLLLOCAL Http1ClientConnection(const char* target_host, int target_port,
        bool ssl_required, const char* proxy_host, int proxy_port,
        ExceptionSink* xsink, HttpClientConnectionManagerBase* mgr = nullptr,
        const Http1SslConfig& ssl_config = Http1SslConfig{}, bool proxy_ssl = false);

    //! Creates a new HTTP/1.1 client connection by adopting an
    //! already-connected (and TLS-handshook, if SSL is in use) socket.
    /** Used by @ref NegotiatingConnectionPollOp after per-connect ALPN
        negotiation selected HTTP/1.1.  The constructor skips the connect
        and TLS handshake phases entirely: it takes over @a adopted_sock_obj
        (the existing Qore Socket wrapper), creates an adopt-socket
        @ref Http1ClientPollOperationPriv, puts it in the READING state,
        and submits to the global AsyncIoController.

        The connection transitions to READY before the constructor
        returns — no @ref waitForReadyOrError call is needed on the
        caller's side (though calling it is harmless).

        @note The caller MUST transfer ownership of the existing
        @c QoreObject socket wrapper — do NOT create a new wrapper around
        the priv.  Creating a second wrapper and then dropping the original
        runs @c QoreSocketObject::deref → @c priv->socket->cleanup() →
        @c close_internal() on the adopted fd, killing the SSL session
        and the underlying socket before the new connection can use it.

        @param adopted_sock_obj the existing socket @c QoreObject wrapper
            (caller transfers ownership of one strong ref; the constructor
            takes it and the resulting connection's @c sock_obj member owns
            it).  Must not be nullptr.
        @param adopted_sock_priv the priv pointer inside @a adopted_sock_obj
            (raw — kept alive by the wrapper).  Must match the wrapper's
            priv.  Must have its TLS handshake already completed if
            @a ssl_required is @c true.
        @param target_host target hostname (used for the Host header)
        @param target_port target TCP port
        @param ssl_required informational flag for @ref isSslRequired;
            no handshake is attempted
        @param xsink exception sink — set on construction failure
        @param mgr optional owning manager — registered via
            @ref setManager before controller submission

        @since %Qore 3.0
    */
    DLLLOCAL Http1ClientConnection(QoreObject* adopted_sock_obj,
        QoreSocketObject* adopted_sock_priv,
        std::string target_host, int target_port, bool ssl_required,
        ExceptionSink* xsink,
        HttpClientConnectionManagerBase* mgr = nullptr);

    DLLLOCAL virtual ~Http1ClientConnection();

    //! Transfers the socket and poll operation to their Qore wrapper's internal members during construction.
    DLLLOCAL void moveTransportToMembers(QoreObject* owner, ExceptionSink* xsink);

    //! Sets the controller-submission owner string before submission to
    //! the AsyncIoController.
    /** Must be called BEFORE construction submits the poll op (i.e., the
        manager constructs an "owner-pending" connection, calls @ref setOwner,
        then triggers submission).  In the simple unconstructed-by-manager
        case, the constructor uses a default per-instance owner string.

        For now (Phase P2), the constructor submits immediately and there is
        no opportunity to call setOwner before submission.  Phase P3 will
        introduce a two-phase construction model where the manager creates
        the connection in an unsubmitted state, calls setOwner, then submits.
        Until then this setter just stores the value for the next submission.

        @param owner the owner string to use in the SocketPollOperationInfo
            hash; must outlive this connection (or be copied internally —
            this implementation copies)

        @since %Qore 3.0
    */
    DLLLOCAL void setOwner(const char* owner) {
        if (owner) {
            owner_str = owner;
        }
    }

    //! Configures SSL settings on this connection's socket
    /** Must be called before the connection reaches the SSL handshake state.
        Safe to call immediately after construction — TCP connect is async
        and the SSL handshake doesn't start until TCP connect completes.

        @param verify_mode SSL verification mode (SSL_VERIFY_NONE or SSL_VERIFY_PEER)
        @param accept_all if true, accept self-signed certificates
        @param cert client certificate for mutual TLS (will be ref'd; nullptr = none)
        @param key client private key for mutual TLS (will be ref'd; nullptr = none)

        @since %Qore 3.0
    */
    DLLLOCAL void configureSsl(int verify_mode, bool accept_all,
        QoreSSLCertificate* cert, QoreSSLPrivateKey* key);

    // --- HttpClientConnectionBase overrides ---

    //! Returns HttpClientProtocol::NEGOTIATE while proxy-tunnel ALPN negotiation has not been finalized yet
    HttpClientProtocol getProtocol() const override {
        return alpn_pending.load(std::memory_order_acquire)
            ? HttpClientProtocol::NEGOTIATE
            : HttpClientProtocol::H1;
    }

#ifdef DEBUG
    //! Returns the number of streams that a test allows; one otherwise, as for every HTTP/1.x connection
    int getMaxConcurrentStreams() const override {
        return dbg_max_streams.load(std::memory_order_relaxed);
    }

    //! A test can allow more reservations than the connection has streams
    /** Set after the construction: a derived class of a test is not possible, as the constructor gives the connection to
        the I/O thread, which would then use it before the derived object exists
    */
    std::atomic<int> dbg_max_streams{1};
#endif

    DLLEXPORT int getActiveStreamCount() const override;

    DLLEXPORT QoreHashNode* submitRequest(const char* method, const char* path,
        const QoreHashNode* headers, const void* body, size_t body_len,
        ExceptionSink* xsink, HttpClientEventSink* event_sink = nullptr) override;

    DLLEXPORT int64_t submitRequestStreaming(const char* method, const char* path,
        const QoreHashNode* headers, const void* body, size_t body_len,
        QoreChannel*& channel_out, ExceptionSink* xsink,
        HttpClientEventSink* event_sink = nullptr) override;

    //! Submits a request with streaming send (chunked TE); body pushed via pushSendData()
    /** @param method HTTP method
        @param path request path
        @param headers request headers (user-provided)
        @param streaming_recv if true, response is delivered via channel (streaming receive)
        @param channel_out if streaming_recv, receives the response channel
        @param xsink exception sink
        @return result hash with stream_id and future (if not streaming_recv)
    */
    DLLEXPORT QoreHashNode* submitRequestStreamingSend(const char* method, const char* path,
        const QoreHashNode* headers, bool streaming_recv,
        QoreChannel*& channel_out, ExceptionSink* xsink,
        HttpClientEventSink* event_sink = nullptr) override;

    //! Pushes body data for a streaming send request (virtual override: const void*, size_t)
    /** @param data body chunk pointer; nullptr signals end-of-body
        @param len data length (0 when data is nullptr)
        @param xsink exception sink
    */
    DLLEXPORT void pushSendData(const void* data, size_t len, ExceptionSink* xsink) override;

    //! Pushes body data for a streaming send request (H1-specific: QoreStringNode*)
    /** @param data body chunk; nullptr signals end-of-body
        @param xsink exception sink
    */
    DLLEXPORT void pushSendData(const QoreStringNode* data, ExceptionSink* xsink);

    //! Sets the time to wait for a write of the request body after a 101 response
    /** After a 101 response that the server sent before the request body was complete, the rest of the body is
        written in the thread that pushes it (qore#7503); this bounds each of these writes.

        @param timeout_ms the time to wait in milliseconds; <= 0 means no limit

        @since %Qore 3.0
    */
    DLLLOCAL void setSwitchedSendTimeout(int timeout_ms) {
        switched_send_timeout_ms.store(timeout_ms > 0 ? timeout_ms : -1, std::memory_order_relaxed);
    }

    //! Sets HTTP trailers for a streaming send request
    /** Must be called before pushSendData(nullptr).
        @param trailers hash of trailer key-value pairs
        @param xsink exception sink
    */
    DLLEXPORT void setTrailers(const QoreHashNode* trailers, ExceptionSink* xsink) override;

    //! Submits a request with a caller-provided action (for poll-based APIs)
    /** Like submitRequest() but uses the caller's action instead of creating
        a PromiseAction internally.  Used by poll-based wrappers that need
        a PromiseNotifierAction to signal an EventNotifier on completion.

        @param method HTTP method
        @param path request path
        @param headers request headers
        @param body request body (may be nullptr)
        @param body_len body length
        @param action the action to use (ownership transferred to poll op)
        @param xsink exception sink
        @return stream_id on success, -1 on error

        @since %Qore 3.0
    */
    DLLEXPORT int64_t submitRequestWithAction(const char* method, const char* path,
        const QoreHashNode* headers, const void* body, size_t body_len,
        AbstractAsyncAction* action, ExceptionSink* xsink) override;

    DLLEXPORT bool cancelRequest(int64_t stream_id, ExceptionSink* xsink) override;

    DLLEXPORT void closeConnection(ExceptionSink* xsink) override;

    //! Extracts the socket from this connection for protocol escalation.
    /** Disarms the poll op, cancels it from the controller, and transfers
        ownership of the socket QoreObject wrapper to the caller.  Leaves
        the connection in a defunct state (isClosed returns true).

        A tunneled connection that negotiated @c "h2" is handed over with
        @ref takeSocketForAlpnEscalation instead.

        @param sock_obj_out receives the QoreObject socket wrapper
            (one strong ref transferred to caller)
        @param sock_priv_out receives the raw priv pointer
        @param xsink exception sink
        @return 0 on success, -1 on failure (exception raised)

        @since %Qore 3.0
    */
    DLLLOCAL int takeSocket(QoreObject*& sock_obj_out,
        QoreSocketObject*& sock_priv_out, ExceptionSink* xsink);

    //! Extracts the connected socket for async proxy ALPN escalation into Http2ClientConnection (qore#9703)
    /** Serializes with closeConnection() under MethodGuard and transfers socket ownership without calling
        setClosed(), matching NegotiatingHttpClientConnection::takeOver() so swapNegotiatedConnection() swaps the
        transitional entry out of the pool without queuing a spurious close notification.
        @return 0 on success, -1 on failure (exception raised)
    */
    DLLLOCAL int takeSocketForAlpnEscalation(QoreObject*& sock_obj_out,
        QoreSocketObject*& sock_priv_out, ExceptionSink* xsink);

    //! Returns true while this proxy-tunnel connection is waiting for finalizeAsyncConnection()
    DLLLOCAL bool isAlpnPending() const {
        return alpn_pending.load(std::memory_order_acquire);
    }

    //! Records the connect-phase timeout and deadline for proxy H2 escalation in finalizeAsyncConnection()
    DLLLOCAL void setProxyAlpnDeadline(int64_t timeout_us, int64_t deadline_us) {
        proxy_alpn_timeout_us = timeout_us;
        proxy_alpn_deadline_us = deadline_us;
    }

    //! Returns the connect-phase timeout recorded by setProxyAlpnDeadline()
    DLLLOCAL int64_t getProxyAlpnTimeoutUs() const {
        return proxy_alpn_timeout_us;
    }

    //! Returns the connect-phase deadline recorded by setProxyAlpnDeadline()
    DLLLOCAL int64_t getProxyAlpnDeadlineUs() const {
        return proxy_alpn_deadline_us;
    }

    //! Finalizes a proxy-tunnel ALPN connection that negotiated HTTP/1.1 (or no ALPN)
    /** Checks under MethodGuard that the connection is still open, not invalidated, and ready before clearing
        @ref alpn_pending so @ref getProtocol() reports HttpClientProtocol::H1.
        @return 0 on success, -1 on failure (exception raised)
    */
    DLLLOCAL int finalizeAlpnAsH1(ExceptionSink* xsink);

    //! Clears @ref alpn_pending on the synchronous creation path (before the connection is pooled)
    DLLLOCAL void clearAlpnPending() {
        alpn_pending.store(false, std::memory_order_release);
    }

    //! Returns the ALPN protocol captured from the async SSL upgrade output.
    DLLLOCAL std::string getNegotiatedProtocol() const;

    //! Returns true if the poll operation is closed, which it is before the connection is marked as closed (qore#9677)
    DLLLOCAL bool isOperationClosed() const;

    //! Returns the raw poll-op priv pointer (for setIdleTimeout from the
    //! connection manager, etc.).  Null until @ref buildAndSubmit completes.
    DLLLOCAL Http1ClientPollOperationPriv* getPollOpPriv() const {
        return poll_op_priv;
    }

    //! Pushes the configured idle timeout down to the H1 poll op priv,
    //! enabling its nginx-style proactive idle-close path.  No-op if
    //! @ref buildAndSubmit hasn't completed yet.
    DLLEXPORT void setIdleTimeoutHook(int64_t timeout_us) override;

    //! Pushes the maximum size of a response body received into memory down to the H1 poll op priv
    DLLEXPORT void setMaxResponseBodySizeHook(int64_t max_size) override;

    //! Pushes the encoding assumed for text response bodies down to the H1 poll op priv
    DLLEXPORT void setAssumedEncodingHook(const QoreEncoding* enc) override;

    //! Returns true while the response header has arrived and the connection is waiting for EOF on a close-delimited body
    DLLLOCAL bool isWaitingCloseDelimitedBody();

    //! Returns the socket of the connection with a new reference, or nullptr if there is none (qore#9702)
    /** Only for a connection that a client is bound to, to which the caller holds a reference: its socket does not
        change before it is destroyed.  Another connection can give its socket away: takeSocket() for an upgrade, and
        takeSocketForAlpnEscalation() while its protocol is still negotiated, when no client is bound to it.
    */
    DLLLOCAL QoreSocketObject* getReferencedSocket() const;

    //! Returns true if the socket of the connection uses TLS, to the server or to an HTTPS proxy (qore#9702)
    DLLLOCAL bool usesTls() const {
        return isSslRequired() || (!proxy_host.empty() && proxy_ssl);
    }

protected:
    DLLLOCAL QoreHashNode* getReferencedErrorInfo() override;

private:
    //! The time to wait for a write of the request body after a 101 response; -1 means no limit (qore#7503)
    std::atomic<int> switched_send_timeout_ms{-1};

    //! The stream ID of the last request submitted with a streamed body; -1 if there was none (qore#10092)
    /** The next request with a streamed body is submitted only after the body of this one has ended or was given up
        (see beginStreamingSend()), so the data and trailers given in between belong to this one
    */
    std::atomic<int64_t> streaming_send_stream_id{-1};

    //! @name Transport ownership
    /** A manager-created connection owns the two wrapper objects. A Qore-created connection transfers
        them to the Http1Connection internal members and retains references only to their private data.
        The private data must survive even if a cycle is collected starting at a transport object.
        @{
    */
    QoreObject* sock_obj = nullptr;
    QoreSocketObject* sock_priv = nullptr;
    QoreObject* poll_op_obj = nullptr;
    Http1ClientPollOperationPriv* poll_op_priv = nullptr;
    //! @}

    //! True once the poll op has been submitted to the controller
    bool submitted_to_controller = false;

    //! If true, configure ALPN {"h2","http/1.1"} on the socket for the
    //! NEGOTIATE+proxy path (protocol escalation after CONNECT tunnel).
    bool negotiate_alpn = false;

    //! True while a proxy-tunnel ALPN connection has not yet been finalized into H1 or escalated into H2 (qore#9703)
    std::atomic<bool> alpn_pending{false};

    //! True once takeSocketForAlpnEscalation() has transferred socket ownership to an adopted Http2ClientConnection
    bool taken_over = false;

    //! Connect-phase timeout and deadline preserved for proxy H2 escalation in finalizeAsyncConnection()
    int64_t proxy_alpn_timeout_us = 0;
    int64_t proxy_alpn_deadline_us = 0;

    //! Owner string used for the controller submit info hash.
    /** Defaults to a per-instance string built from @c this in
        @ref buildAndSubmit.  Phase P3+ managers can override via
        @ref setOwner before construction-time submission to use their own
        owner string and benefit from @c cancelByOwner cleanup.

        @note @c manager_ and @c onclose_lock live on
        @ref HttpClientConnectionBase (the base class) so all H1/H2/H3
        connection wrappers automatically participate in the close-hook
        protocol without per-protocol overrides.
    */
    std::string owner_str;

    //! Proxy hostname (empty = direct connection, no proxy)
    std::string proxy_host;

    //! Proxy TCP port (only used when @ref proxy_host is non-empty)
    int proxy_port = 0;

    //! True if the connection to the proxy uses TLS (only used when @ref proxy_host is non-empty)
    bool proxy_ssl = false;

    //! SSL certificate verification mode for connections created by this object
    /** QORE_SSL_VERIFY_MODE_UNSET: the connections follow the process-wide TLS verification mode (qore#8721)
    */
    int ssl_verify_mode = QORE_SSL_VERIFY_MODE_UNSET;

    //! Accept all SSL certificates including self-signed
    bool accept_all_certs = false;

    //! Client certificate for mutual TLS (ref'd; nullptr = no cert)
    QoreSSLCertificate* client_cert = nullptr;

    //! Client private key for mutual TLS (ref'd; nullptr = no key)
    QoreSSLPrivateKey* client_key = nullptr;

    //! CA certificates to verify the server with instead of the default CAs, if set
    std::string ssl_ca_file;
    std::string ssl_ca_path;
    //! An in-memory trust store, if set; the connection holds a reference
    QoreSSLTrustStore* ssl_trust_store = nullptr;

    //! The DER bytes of the certificate pinned for the server; empty = no pin (qore#8723)
    std::string ssl_pinned_cert_der;

    //! Builds the C++ pieces and submits to the controller.  Called from
    //! the constructor.
    DLLLOCAL int buildAndSubmit(ExceptionSink* xsink);

    //! Builds the C++ pieces around an already-connected socket and
    //! submits to the controller.  Called from the adopt-socket
    //! constructor.
    /** @param adopted_sock_obj the existing socket QoreObject wrapper
            (caller transfers one strong ref; on success it ends up in
            @ref sock_obj, on failure the holder unwinds)
        @param adopted_sock_priv the priv pointer inside
            @a adopted_sock_obj (raw — kept alive by the wrapper)
        @param xsink exception sink
        @return 0 on success, -1 on failure
    */
    DLLLOCAL int buildAndSubmitAdopted(QoreObject* adopted_sock_obj,
        QoreSocketObject* adopted_sock_priv, ExceptionSink* xsink);

    //! Submission tail shared between @ref buildAndSubmit and
    //! @ref buildAndSubmitAdopted.
    /** Sets @c "sock" and @c "goal" on the poll op QoreObject, fetches
        the AsyncIoController singleton, builds the SocketPollOperationInfo
        hash, submits, and on success commits the holders into the member
        pointers and sets @ref submitted_to_controller to true.

        Extracted to eliminate the drift risk between the two constructor
        paths (see design/conn-mgr-alpn-negotiation.md §9).

        @param sock_obj_holder holder for the socket QoreObject — on
            success ownership transfers to @ref sock_obj
        @param poll_obj_holder holder for the poll op QoreObject — on
            success ownership transfers to @ref poll_op_obj
        @param priv_raw raw pointer to the Http1 poll op priv inside
            @a poll_obj_holder
        @param sock_priv_raw raw pointer to the socket priv inside
            @a sock_obj_holder
        @param owner_prefix prefix for the auto-generated controller
            submission owner string (the full owner is
            @c "<owner_prefix><pointer>")
        @param xsink exception sink

        @return 0 on success, -1 on failure (holders unwind on scope exit)
    */
    DLLLOCAL int finalizePollOpSubmission(
        ReferenceHolder<QoreObject>& sock_obj_holder,
        ReferenceHolder<QoreObject>& poll_obj_holder,
        Http1ClientPollOperationPriv* priv_raw,
        QoreSocketObject* sock_priv_raw,
        const char* owner_prefix,
        ExceptionSink* xsink);
};

//! Appends a diagnostic note to a FUTURE-TIMEOUT exception when an HTTP/1.x response header arrived with no body length
/** Called with the FUTURE-TIMEOUT of the request's wait, before it is renamed; does nothing for another error or for a
    connection that is not waiting for a close-delimited HTTP/1.x response body (qore#10081).
*/
DLLLOCAL void qore_http1_append_request_timeout_state(ExceptionSink* xsink, HttpClientConnectionBase* conn) noexcept;

#endif // _QORE_INTERN_QOREHTTP1CLIENTCONNECTION_H
