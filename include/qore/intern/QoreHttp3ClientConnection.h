/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreHttp3ClientConnection.h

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

#ifndef _QORE_INTERN_QOREHTTP3CLIENTCONNECTION_H

#define _QORE_INTERN_QOREHTTP3CLIENTCONNECTION_H

#include <qore/HttpClientConnection.h>

#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

class HttpClientReadPassWaiter;

class QoreSocketObject;
class Http3ClientPollOperationPriv;
class QoreSSLCertificate;
class QoreSSLTrustStore;
class QoreSSLPrivateKey;

//! HTTP/3 (QUIC) C++ client connection.
/** Wraps a @ref Http3ClientPollOperationPriv over a UDP socket with a
    @ref SocketQuicClientPollOperation inner op, submits to the global
    AsyncIoController on construction, and exposes @ref submitRequest for
    sync-over-async multiplexed request dispatch.

    Phase P5 of the HttpClientConnectionManager C++ port.  Uses ngtcp2 for
    QUIC transport and nghttp3 for HTTP/3 framing — TLS 1.3 is integrated
    into the QUIC handshake (no separate SSL upgrade phase).

    @par UDP vs TCP
    Unlike H1/H2 (TCP), this class creates an unbound UDP socket; its poll operation resolves the host name, races
    connection attempts to the addresses of the host (RFC 8305), and binds them on the I/O thread (see
    SocketQuicClientPollOperation).  The QUIC session
    drives the handshake and retransmission logic; the AsyncIoController
    polls the UDP fd for readability and calls continuePoll on the H3
    poll op when data arrives.

    @since %Qore 3.0
*/
class DLLLOCAL Http3ClientConnection : public HttpClientConnectionBase {
public:
    //! Creates a new HTTP/3 (QUIC) client connection.
    /** @param target_host target hostname
        @param target_port target UDP port
        @param max_concurrent_streams advisory stream cap (0 = unlimited)
        @param xsink exception sink
        @param mgr optional owning manager — registered before I/O submission
        @param ssl_verify_mode OpenSSL verify mode bitmask; default
            QORE_SSL_VERIFY_MODE_UNSET: the connection follows the process-wide TLS verification mode (qore#8721);
            applied to the fresh H3 UDP socket before the
            QUIC handshake so `QuicSession::createClient` picks it up.
        @param ssl_accept_all_certs pass through to the socket (matches H1/H2)
        @param client_cert optional mTLS client certificate (ref'd by ctor)
        @param client_key optional mTLS client private key (ref'd by ctor)
        @param ssl_ca_file a PEM file with the CA certificates to verify the server with instead of the default CAs
        @param ssl_ca_path a directory with the CA certificates to verify the server with instead of the default CAs
        @param ssl_trust_store an in-memory trust store to verify the server with, if any (ref'd by ctor)
        @param ssl_pinned_cert_der the DER bytes of the certificate pinned for the server, if any (qore#8723)
    */
    DLLLOCAL Http3ClientConnection(const char* target_host, int target_port,
        int max_concurrent_streams, ExceptionSink* xsink,
        HttpClientConnectionManagerBase* mgr = nullptr,
        int ssl_verify_mode = QORE_SSL_VERIFY_MODE_UNSET,
        bool ssl_accept_all_certs = false,
        QoreSSLCertificate* client_cert = nullptr,
        QoreSSLPrivateKey* client_key = nullptr,
        const std::string& ssl_ca_file = std::string(),
        const std::string& ssl_ca_path = std::string(),
        QoreSSLTrustStore* ssl_trust_store = nullptr,
        const std::string& ssl_pinned_cert_der = std::string());

    DLLLOCAL virtual ~Http3ClientConnection();

    DLLLOCAL void setOwner(const char* owner) {
        if (owner) {
            owner_str = owner;
        }
    }

    // --- HttpClientConnectionBase overrides ---

    HttpClientProtocol getProtocol() const override {
        return HttpClientProtocol::H3;
    }

    int getMaxConcurrentStreams() const override {
        return max_concurrent_streams_;
    }

    //! Returns true if the poll operation is closed, which it is before the connection is marked as closed (qore#9677)
    DLLLOCAL bool isOperationClosed() const;

    DLLEXPORT int getActiveStreamCount() const override;

    //! Asks the I/O thread for a read pass, whose end \a waiter is told; false if the connection has closed
    DLLLOCAL bool requestReadPass(const std::shared_ptr<HttpClientReadPassWaiter>& waiter);

    //! Pushes the maximum size of a response body received into memory down to the socket of the QUIC session
    /** The socket's limit applies to the connection whatever attempt of its address family race wins.
    */
    DLLEXPORT void setMaxResponseBodySizeHook(int64_t max_size) override;

    DLLEXPORT QoreHashNode* submitRequest(const char* method, const char* path,
        const QoreHashNode* headers, const void* body, size_t body_len,
        ExceptionSink* xsink, HttpClientEventSink* event_sink = nullptr) override;

    //! Submits a request with a caller-provided completion action.
    /** @since %Qore 3.0
    */
    DLLEXPORT int64_t submitRequestWithAction(const char* method, const char* path,
        const QoreHashNode* headers, const void* body, size_t body_len,
        AbstractAsyncAction* action, ExceptionSink* xsink) override;

    //! Submits a streaming request: response delivered incrementally via Channel.
    /** @since %Qore 3.0
    */
    DLLEXPORT int64_t submitRequestStreaming(const char* method, const char* path,
        const QoreHashNode* headers, const void* body, size_t body_len,
        QoreChannel*& channel_out, ExceptionSink* xsink,
        HttpClientEventSink* event_sink = nullptr) override;

    //! Submits a request with streaming send (H3 DATA frames pushed incrementally)
    /** @since %Qore 3.0
    */
    DLLEXPORT QoreHashNode* submitRequestStreamingSend(const char* method, const char* path,
        const QoreHashNode* headers, bool streaming_recv,
        QoreChannel*& channel_out, ExceptionSink* xsink,
        HttpClientEventSink* event_sink = nullptr) override;

    //! Push body data for a streaming send request (H3 DATA frame via QUIC)
    /** A send that finds the stream's send buffer full waits for the peer's flow-control windows to let the data
        go out and the buffer to drain, and is then made again: no data is dropped however slowly the peer reads (the
        data of a full buffer was dropped without an error; qore#7465).  The wait ends when the stream or the
        connection ends (ex: the peer resets the stream or answers the request without reading its body) and when the
        thread is cancelled or its Program interrupted, and raises \c HTTP3-FLOW-CONTROL only if the peer
        acknowledged none of the stream's data for the request timeout of the connection's manager.

        @since %Qore 3.0
    */
    DLLEXPORT void pushSendData(const void* data, size_t len, ExceptionSink* xsink) override;

    //! Set HTTP trailers for a streaming send request (H3 TRAILERS)
    /** @since %Qore 3.0
    */
    DLLEXPORT void setTrailers(const QoreHashNode* trailers, ExceptionSink* xsink) override;

    DLLEXPORT bool cancelRequest(int64_t stream_id, ExceptionSink* xsink) override;

    DLLEXPORT void closeConnection(ExceptionSink* xsink) override;

    //! Returns the socket of the connection with a new reference, or nullptr if there is none (qore#9702)
    /** The socket is set when the connection is submitted and does not change before the connection is destroyed; the
        caller holds a reference to the connection.
    */
    DLLLOCAL QoreSocketObject* getReferencedSocket() const;

    //! Returns the QUIC session of the connection, or 0 if there is none (qore#9702)
    DLLLOCAL int64_t getQuicSessionId() const;

#ifdef DEBUG
    //! Returns the poll operation object pointer (compared only, never dereferenced) for dbg_http_hold_at()
    DLLLOCAL const void* dbgPollOpKey() const {
        std::lock_guard<std::mutex> lock(op_mu_);
        return poll_op_obj;
    }
#endif

protected:
    DLLLOCAL QoreHashNode* getReferencedErrorInfo() override;

private:
    //! Returns the poll operation with a new reference taken under @c op_mu_, or nullptr if there is none
    DLLLOCAL Http3ClientPollOperationPriv* getReferencedPollOp() const;

    //! @name QoreObject refs — standalone C++ lifecycle, NOT DGC-visible
    /** @c sock_obj and @c poll_op_obj hold strong refs on the socket /
        poll-op QoreObjects.  They are raw, not stored in any qclass's
        @c internal_members slot — because @c Http3ClientConnection is
        itself a pure C++ class (not wrapped in a QoreObject) and so is
        not a participant in DGC cycle collection.

        Lifetime is managed by the @ref Http3ClientConnection destructor,
        which derefs both when the connection is released.  See
        @c design/dgc.md — Pattern A (internal_members) does not apply
        here because there is no enclosing QoreObject whose data/cdmap
        the scanner could walk.  If a future refactor wraps this class
        in a @c qclass, both refs should move into @c internal_members
        at that point.

        @par Concurrency contract

        The members are published under @c op_mu_ by @ref buildAndSubmit before the poll operation is submitted, and
        released under it by the destructor.  Every reader of @c poll_op_priv that is not gated by the connection's
        state (getReferencedErrorInfo(), and the methods that run while closeConnection() can run) takes the poll
        operation with a reference of its own under @c op_mu_ (getReferencedPollOp()) and uses it after the lock is
        released.

        @{
    */
    QoreObject* sock_obj = nullptr;
    QoreSocketObject* sock_priv = nullptr;
    QoreObject* poll_op_obj = nullptr;
    Http3ClientPollOperationPriv* poll_op_priv = nullptr;
    //! @}
    bool submitted_to_controller = false;
    int max_concurrent_streams_ = 0;
    std::string owner_str;

    //! SSL configuration applied to the H3 UDP socket in buildAndSubmit
    /** Propagated from HttpClientConnectionManagerBase::ssl_config so the
        QUIC handshake (which reads the socket's ssl_verify_mode /
        accept-all-certs / cert / pk) honors the user's HTTPClient settings.
        H3 creates a brand-new UDP socket rather than reusing the HTTPClient
        msock; without this plumbing the handshake always ran with
        SSL_VERIFY_NONE.
    */
    int ssl_verify_mode_ = QORE_SSL_VERIFY_MODE_UNSET;
    bool ssl_accept_all_certs_ = false;
    std::string ssl_ca_file_;
    std::string ssl_ca_path_;
    //! An in-memory trust store, if set; the connection holds a reference
    QoreSSLTrustStore* ssl_trust_store_ = nullptr;
    //! The DER bytes of the certificate pinned for the server; empty = no pin (qore#8723)
    std::string ssl_pinned_cert_der_;
    QoreSSLCertificate* client_cert_ = nullptr;
    QoreSSLPrivateKey* client_key_ = nullptr;

    //! QUIC handshake deadline in nanoseconds, captured at
    //! construction time from the manager's @c connect_timeout_ms option.
    //! Forwarded to the @ref SocketQuicClientPollOperation in @c buildAndSubmit, which applies it to its race
    //! so the QUIC transport bounds the handshake itself instead of relying
    //! solely on the application-layer @c waitForReadyOrError.  Without this,
    //! a closed peer UDP port (e.g., a fake @c Alt-Svc target) burns the full
    //! @c connect_timeout retransmitting Initials before the outer wait
    //! eventually unblocks and surfaces a generic @c HTTPCLIENT-CONNECT-ERROR.
    //! 0 means no deadline (matches the H3 manual-construction path).
    int64_t handshake_timeout_ns_ = 0;

    //! Stream ID for the active streaming send request (-1 = none)
    /** Set and used by the thread that has the streaming-send slot; cancelRequest(), which any thread can call, clears it
        if it is the ID of the cancelled request, and leaves that of a request submitted since (qore#9734)
    */
    std::atomic<int64_t> streaming_send_stream_id{-1};

    //! Wake the async I/O controller so pending QUIC writes are driven on the I/O thread.
    DLLLOCAL void wakeController() const;

    //! Sends data on the stream, waiting for the stream's send buffer to drain while it is full (see pushSendData())
    DLLLOCAL void sendStreamDataWaitingForDrain(int64_t stream_id, const void* data, size_t len, bool end_stream,
        ExceptionSink* xsink);

    //! Guards the members of the poll operation and socket (see above)
    mutable std::mutex op_mu_;

    //! The maximum size of a response body received into memory; <= 0 = no limit; written under @c op_mu_
    int64_t max_response_body_size_ = 0;

    //! Creates the socket and poll operation of the connection and submits the operation to the I/O controller
    /** The socket is unbound: the poll operation resolves the host name and races connection attempts to its
        addresses (RFC 8305), so nothing that can block runs here.

        @return 0 for success, -1 if an exception was raised
    */
    DLLLOCAL int buildAndSubmit(ExceptionSink* xsink);
};

#endif // _QORE_INTERN_QOREHTTP3CLIENTCONNECTION_H
