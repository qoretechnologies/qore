/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreHttp2ClientConnection.h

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

#ifndef _QORE_INTERN_QOREHTTP2CLIENTCONNECTION_H

#define _QORE_INTERN_QOREHTTP2CLIENTCONNECTION_H

#include <qore/HttpClientConnection.h>
#include <qore/ReferenceHolder.h>
#include "qore/intern/QoreHttp1ClientConnection.h"

#include <atomic>
#include <memory>
#include <string>

class HttpClientReadPassWaiter;

class QoreSocketObject;
class Http2ClientPollOperationPriv;

//! HTTP/2 C++ client connection.
/** Wraps a @ref Http2ClientPollOperationPriv and the socket it operates on,
    submits the poll op to the global AsyncIoController on construction, and
    exposes @ref submitRequest for sync-over-async multiplexed request
    dispatch.

    Phase P4 of the HttpClientConnectionManager C++ port (see
    @c design/http-client-manager-cpp-port.md).  Inherits the close-hook
    plumbing (manager_, setManager, onClosedHook) from
    @ref HttpClientConnectionBase — no per-protocol overrides needed.

    @par Multiplexing
    HTTP/2 supports multiple concurrent streams per connection.  The
    @ref getMaxConcurrentStreams override returns the configured cap (or
    the negotiated server SETTINGS value once h2_confirmed is set).

    @par H2c probe
    For plain-HTTP h2c (HTTP/2 prior knowledge), the server must respond
    with a valid SETTINGS frame within the connect timeout to confirm h2
    support.  If the server doesn't speak h2, the connection transitions
    to CLOSED with an error and the manager evicts.  Phase P3 manager
    does NOT yet implement the h2-to-h1 fallback that the existing Qore
    @c HttpClientConnectionManager has — that lives in Phase P6 / the
    Qore subclass.

    @since %Qore 3.0
*/
class DLLLOCAL Http2ClientConnection : public HttpClientConnectionBase {
public:
    //! Creates a new HTTP/2 client connection.
    /** Creates a socket (with ALPN @c "h2" set if SSL), a
        @ref SocketConnectPollOperation, and a
        @ref Http2ClientPollOperationPriv wrapping the two, submits the
        poll op to the global AsyncIoController, and returns.  The
        connection is in CONNECTING state until @ref waitForReadyOrError
        returns.

        @param target_host target hostname (used for the <tt>:authority</tt>
            pseudo-header and connect)
        @param target_port target TCP port
        @param ssl_required if @c true, SSL/TLS is required (HTTPS) and
            ALPN @c "h2" is configured on the socket BEFORE connecting
        @param max_concurrent_streams advisory cap on concurrent streams
            per connection (0 = unlimited; the actual cap is also bounded
            by the server's @c MAX_CONCURRENT_STREAMS setting)
        @param ssl_config the TLS configuration of the connection: certificate verification and any client
            certificate; applied to the socket before connecting (the ALPN setting is not used, as ALPN \c "h2" is
            always configured for a TLS connection)
        @param xsink exception sink — set on construction failure
        @param mgr optional owning manager — registered before I/O submission
    */
    DLLLOCAL Http2ClientConnection(const char* target_host, int target_port,
        bool ssl_required, int max_concurrent_streams, const Http1SslConfig& ssl_config, ExceptionSink* xsink,
        HttpClientConnectionManagerBase* mgr = nullptr);

    //! Creates a new HTTP/2 client connection by adopting an
    //! already-connected, TLS-handshook socket whose ALPN has selected
    //! @c "h2".
    /** Used by @ref NegotiatingConnectionPollOp after per-connect ALPN
        negotiation selected HTTP/2.  The constructor skips the connect
        and TLS handshake phases entirely: it takes over
        @a adopted_sock_obj (the existing Qore Socket wrapper), creates
        an adopt-socket @ref Http2ClientPollOperationPriv, installs the
        HTTP/2 multiplex inner op (which sends the H2 client preface),
        and submits to the global AsyncIoController.

        The connection transitions to READY before the constructor
        returns.

        @note The caller MUST transfer ownership of the existing
        @c QoreObject socket wrapper — do NOT create a new wrapper around
        the priv.  Creating a second wrapper and then dropping the original
        runs @c QoreSocketObject::deref → @c priv->socket->cleanup() →
        @c close_internal() on the adopted fd, killing the SSL session
        and the underlying socket before the new connection can use it.

        @param adopted_sock_obj the existing socket @c QoreObject wrapper
            (caller transfers ownership of one strong ref; the constructor
            takes it and the resulting connection's @c sock_obj member owns
            it).  Must not be nullptr.  Must wrap an SSL-handshook socket
            whose ALPN has been confirmed as @c "h2".
        @param adopted_sock_priv the priv pointer inside @a adopted_sock_obj
            (raw — kept alive by the wrapper).  Must match the wrapper's
            priv.
        @param target_host target hostname (for <tt>:authority</tt> pseudo-header)
        @param target_port target TCP port
        @param max_concurrent_streams advisory cap on concurrent streams
        @param xsink exception sink — set on construction failure
        @param mgr optional owning manager
        @param connect_timeout_us the connect timeout of the connection whose connect phase this connection
            continues, in microseconds; <= 0 means none
        @param connect_deadline_us the monotonic deadline of that connect phase (see q_get_monotonic_us()); the
            connection is not ready until the peer has answered the client preface, and that exchange is bounded by
            this deadline

        @since %Qore 3.0
    */
    DLLLOCAL Http2ClientConnection(QoreObject* adopted_sock_obj,
        QoreSocketObject* adopted_sock_priv,
        std::string target_host, int target_port, int max_concurrent_streams,
        ExceptionSink* xsink, HttpClientConnectionManagerBase* mgr = nullptr, int64_t connect_timeout_us = 0,
        int64_t connect_deadline_us = 0);

    DLLLOCAL virtual ~Http2ClientConnection();

    //! Sets the controller-submission owner string before submission.
    /** See @ref Http1ClientConnection::setOwner for the convention.
        Phase P4 has the same Phase-P2-style limitation: the constructor
        submits eagerly, so calling @c setOwner after construction has
        no effect on the already-submitted op.  The setter is in place
        for forward compatibility with a two-phase construction model.
    */
    DLLLOCAL void setOwner(const char* owner) {
        if (owner) {
            owner_str = owner;
        }
    }

    // --- HttpClientConnectionBase overrides ---

    HttpClientProtocol getProtocol() const override {
        return HttpClientProtocol::H2;
    }

    int getMaxConcurrentStreams() const override {
        return max_concurrent_streams_;
    }

    DLLEXPORT int getActiveStreamCount() const override;

    DLLEXPORT QoreHashNode* submitRequest(const char* method, const char* path,
        const QoreHashNode* headers, const void* body, size_t body_len,
        ExceptionSink* xsink, HttpClientEventSink* event_sink = nullptr) override;

    //! Submits a request with a caller-provided completion action.
    /** Like @ref submitRequest but uses the caller's @c AbstractAsyncAction
        directly — the conn_mgr poll operation uses this with a
        @c PromiseNotifierAction so the response wakes an EventNotifier
        and resolves a Future.

        @since %Qore 3.0
    */
    DLLEXPORT int64_t submitRequestWithAction(const char* method, const char* path,
        const QoreHashNode* headers, const void* body, size_t body_len,
        AbstractAsyncAction* action, ExceptionSink* xsink) override;

    //! Submits a streaming request: response delivered incrementally via Channel.
    /** Creates an unbounded Channel, submits with streaming=true, and returns
        the Channel to the caller for incremental response reading.
        @since %Qore 3.0
    */
    DLLEXPORT int64_t submitRequestStreaming(const char* method, const char* path,
        const QoreHashNode* headers, const void* body, size_t body_len,
        QoreChannel*& channel_out, ExceptionSink* xsink,
        HttpClientEventSink* event_sink = nullptr) override;

    //! Submits a request with streaming send (H2 DATA frames pushed incrementally)
    /** @since %Qore 3.0
    */
    DLLEXPORT QoreHashNode* submitRequestStreamingSend(const char* method, const char* path,
        const QoreHashNode* headers, bool streaming_recv,
        QoreChannel*& channel_out, ExceptionSink* xsink,
        HttpClientEventSink* event_sink = nullptr) override;

    //! Push body data for a streaming send request (H2 DATA frame)
    /** A send that finds the stream's send buffer full waits for the peer's flow-control windows to let the data
        go out and the buffer to drain (RFC 9113 section 5.2), and is then made again: no data is dropped however
        slowly the peer reads (qore#7465).  The wait ends when the stream or the connection ends (ex: the peer resets
        the stream or answers the request without reading its body) and when the thread is cancelled or its Program
        interrupted, and raises \c HTTP2-FLOW-CONTROL only if the connection took none of the stream's data for the
        request timeout of the connection's manager.

        @since %Qore 3.0
    */
    DLLEXPORT void pushSendData(const void* data, size_t len, ExceptionSink* xsink) override;

    //! Set HTTP trailers for a streaming send request (H2 TRAILERS frame)
    /** @since %Qore 3.0
    */
    DLLEXPORT void setTrailers(const QoreHashNode* trailers, ExceptionSink* xsink) override;

    DLLEXPORT bool cancelRequest(int64_t stream_id, ExceptionSink* xsink) override;

    DLLEXPORT void closeConnection(ExceptionSink* xsink) override;

    //! Returns true if the poll operation is closed, which it is before the connection is marked as closed (qore#9677)
    DLLLOCAL bool isOperationClosed() const;

    //! Returns the raw poll-op priv pointer (for setIdleTimeout from the
    //! connection manager, etc.).  Null until @ref buildAndSubmit completes.
    DLLLOCAL Http2ClientPollOperationPriv* getPollOpPriv() const {
        return poll_op_priv;
    }

    //! Returns a description of the state of a stream of the connection, for the error of a request whose wait
    //! timed out (qore#7826); empty before the connection's poll operation exists
    DLLLOCAL std::string describeStream(int64_t stream_id) const;

    //! Asks the I/O thread for a read pass, whose end \a waiter is told; false if the connection has closed
    DLLLOCAL bool requestReadPass(const std::shared_ptr<HttpClientReadPassWaiter>& waiter);

    //! Pushes the configured idle timeout down to the H2 poll op priv,
    //! enabling its applyIdleTimeout proactive close path when no streams
    //! are active.  No-op if @ref buildAndSubmit hasn't completed yet.
    DLLEXPORT void setIdleTimeoutHook(int64_t timeout_us) override;

    //! Pushes the maximum size of a response body received into memory down to the socket of the H2 session
    DLLEXPORT void setMaxResponseBodySizeHook(int64_t max_size) override;

    //! Pushes the encoding assumed for text response bodies down to the socket of the H2 session
    DLLEXPORT void setAssumedEncodingHook(const QoreEncoding* enc) override;

    //! Returns the socket of the connection with a new reference, or nullptr if there is none (qore#9702)
    /** The socket is set when the connection is submitted and does not change before the connection is destroyed; the
        caller holds a reference to the connection.
    */
    DLLLOCAL QoreSocketObject* getReferencedSocket() const;

#ifdef DEBUG
    //! Returns the poll operation object pointer (compared only, never dereferenced) for dbg_http_hold_at()
    DLLLOCAL const void* dbgPollOpKey() const {
        return poll_op_obj;
    }
#endif

protected:
    DLLLOCAL QoreHashNode* getReferencedErrorInfo() override;

private:
    //! @name QoreObject refs — standalone C++ lifecycle, NOT DGC-visible
    /** @c sock_obj and @c poll_op_obj hold strong refs on the socket /
        poll-op QoreObjects.  They are raw, not stored in any qclass's
        @c internal_members slot — because @c Http2ClientConnection is
        itself a pure C++ class (not wrapped in a QoreObject) and so is
        not a participant in DGC cycle collection.

        Lifetime is managed by the @ref Http2ClientConnection destructor,
        which derefs both when the connection is released.  See
        @c design/dgc.md — Pattern A (internal_members) does not apply
        here because there is no enclosing QoreObject whose data/cdmap
        the scanner could walk.  If a future refactor wraps this class
        in a @c qclass, both refs should move into @c internal_members
        at that point.

        @{
    */
    //! The socket QoreObject (ref'd).
    QoreObject* sock_obj = nullptr;

    //! The socket priv (raw pointer — ownership via @ref sock_obj).
    QoreSocketObject* sock_priv = nullptr;

    //! The poll op QoreObject (ref'd).
    QoreObject* poll_op_obj = nullptr;

    //! The poll op priv (raw pointer — ownership via @ref poll_op_obj).
    Http2ClientPollOperationPriv* poll_op_priv = nullptr;
    //! @}

    //! True once the poll op has been submitted to the controller.
    bool submitted_to_controller = false;

    //! Configured max concurrent streams (0 = unlimited).
    int max_concurrent_streams_ = 0;

    //! the TLS configuration applied to the socket of a connection that connects itself
    /** the client certificate and key are not referenced; they are owned by the manager's options
    */
    Http1SslConfig ssl_config_;

    //! Owner string for controller submit info hash; default per-instance.
    std::string owner_str;

    //! Stream ID for the active streaming send request (-1 = none)
    /** Set and used by the thread that has the streaming-send slot; cancelRequest(), which any thread can call, clears it
        if it is the ID of the cancelled request, and leaves that of a request submitted since (qore#9734)
    */
    std::atomic<int64_t> streaming_send_stream_id{-1};

    //! Sends data on the stream, waiting for the stream's send buffer to drain while it is full (see pushSendData())
    DLLLOCAL void sendStreamDataWaitingForDrain(int64_t stream_id, const BinaryNode* data, bool end_stream,
        ExceptionSink* xsink);

    //! Builds the C++ pieces and submits to the controller.
    DLLLOCAL int buildAndSubmit(ExceptionSink* xsink);

    //! Builds the C++ pieces around an already-connected, SSL+ALPN
    //! confirmed socket and submits to the controller.  Called from the
    //! adopt-socket constructor.
    /** @param adopted_sock_obj the existing socket QoreObject wrapper
            (caller transfers one strong ref; on success it ends up in
            @ref sock_obj)
        @param adopted_sock_priv the priv pointer inside @a adopted_sock_obj
            (raw — kept alive by the wrapper)
        @param xsink exception sink
        @return 0 on success, -1 on failure
    */
    DLLLOCAL int buildAndSubmitAdopted(QoreObject* adopted_sock_obj,
        QoreSocketObject* adopted_sock_priv, int64_t connect_timeout_us, int64_t connect_deadline_us,
        ExceptionSink* xsink);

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
        @param priv_raw raw pointer to the Http2 poll op priv inside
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
        Http2ClientPollOperationPriv* priv_raw,
        QoreSocketObject* sock_priv_raw,
        const char* owner_prefix,
        ExceptionSink* xsink);

    //! Wake the async I/O controller so pending HTTP/2 writes are driven on the I/O thread.
    DLLLOCAL void wakeController() const;
};

//! Returns a description of the state of the HTTP/2 stream of a request whose wait timed out (qore#7826)
/** Empty for a connection that is not an HTTP/2 connection
*/
DLLLOCAL std::string qore_http2_describe_request_stream(HttpClientConnectionBase* conn, int64_t stream_id);

//! Appends the state of the HTTP/2 stream of a request to the error in \a xsink if its wait timed out (qore#7826)
/** Called with the FUTURE-TIMEOUT of the request's wait, before it is renamed; does nothing for another error or
    for a connection that is not an HTTP/2 connection, and costs nothing on the success path
*/
DLLLOCAL void qore_http2_append_request_stream_state(ExceptionSink* xsink, HttpClientConnectionBase* conn,
        int64_t stream_id) noexcept;

#endif // _QORE_INTERN_QOREHTTP2CLIENTCONNECTION_H
