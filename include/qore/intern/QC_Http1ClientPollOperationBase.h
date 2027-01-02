/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QC_Http1ClientPollOperationBase.h

    Qore Programming Language

    Copyright (C) 2026 Qore Technologies, s.r.o.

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

#ifndef _QORE_CLASS_HTTP1CLIENTPOLLOPERATIONBASE_H

#define _QORE_CLASS_HTTP1CLIENTPOLLOPERATIONBASE_H

#include "qore/intern/QC_SocketPollOperationBase.h"
#include "qore/intern/QC_SocketPollOperation.h"
#include "qore/intern/QorePollOperationValues.h"
#include "qore/intern/AsyncCompletionAction.h"
#include "qore/intern/HttpClientIdleCheck.h"
#include "qore/intern/QC_AbstractHttpPollConnection.h"
#include "qore/intern/AbstractHttpPollConnectionLink.h"
#include "qore/intern/QoreSocketObjectPrivate.h"

#include <atomic>
#include <deque>
#include <string>

class HttpClientEventSink;

//! C++ base for Http1ClientPollOperation providing SocketPollOperationBase fast path
/** This class implements the HTTP/1.1 client poll state machine (connecting,
    ssl_upgrade, proxy_connect, reading/sending, closed) entirely in C++,
    enabling the AsyncIoController to use the direct C++ continuePoll() fast
    path instead of evalMethod().

    HTTP/1.1 is a serial protocol — only one request can be in flight at a
    time. The request/response sub-state machine handles: idle, sending,
    recv_header, recv_body_length (Content-Length), recv_chunk_size/data/crlf
    (chunked TE), and recv_body_close (connection-close).

    Thread safety: continuePoll() runs on the I/O thread. submitRequest() runs
    on application threads. Shared state is protected by stream_lock.

    @since %Qore 3.0
*/
class DLLLOCAL Http1ClientPollOperationPriv : public SocketPollOperationBase, public QorePollOperationValues {
    friend class Http1DuplexSendFailureTest;
public:
    //! HTTP/1.1 connection states
    enum class H1State {
        CONNECTING,
        PROXY_SSL_UPGRADE,  //!< TLS handshake with an HTTPS proxy
        SSL_UPGRADE,
        PROXY_CONNECT_SEND,
        PROXY_CONNECT_RECV,
        READING,
        WAIT_READ,
        PROTOCOL_SWITCHED,  //!< 101 Switching Protocols received; raw bidirectional I/O
        CLOSED
    };

    //! Request sub-states within READING
    /** For a streaming-send (chunked request body) request the request send
        side runs concurrently with these response-receive states — see
        @ref SendState — so that the response can be read and delivered while
        the chunked request body is still open (full-duplex). @c req_state
        therefore tracks only the response (receive) direction once the request
        headers have been sent.
    */
    enum class ReqState {
        IDLE,
        SENDING,
        RECV_HEADER,
        RECV_BODY_LENGTH,
        RECV_CHUNK_SIZE,
        RECV_CHUNK_DATA,
        RECV_CHUNK_DATA_END, //!< the CRLF after the data of a chunk of a streaming body
        RECV_CHUNK_CRLF,
        RECV_BODY_CLOSE,
        AWAIT_SEND,         //!< response complete; a buffered request body is still being sent
        PROTOCOL_SWITCHED   //!< raw bidirectional data after 101
    };

    //! Request-send sub-states for full-duplex request-body sends
    /** Tracks the request-body send direction, which runs concurrently with
        the response-receive @ref ReqState machine on the same socket (send and
        receive use independent non-blocking directions).

        Two kinds of request body use it:
        - a streaming (chunked TE) send, whose body the application pushes
          incrementally through @ref pushSendData; the send side is activated
          as soon as the request headers have been written
        - a buffered (@c Content-Length) send whose body did not fit in the
          socket's send buffer; the send side takes over the remainder of the
          request once the header block has reached the wire
          (@ref startBufferedFullDuplex)

        INACTIVE means the whole request went out in one operation, so there is
        no concurrent send to drive.
    */
    enum class SendState {
        INACTIVE,   //!< no concurrent request-body send is in progress
        IDLE,       //!< full-duplex active, no send in flight, awaiting queued data
        SENDING,    //!< a request-body chunk (or the final terminator) is being sent
        DONE,       //!< the request body is fully sent
        //! the send of the request body failed and was given up; the response is still read
        /** Nothing more is sent, and since the request is incomplete, the connection is closed after the response;
            see Http1ClientPollOperationPriv::abandonFailedSend().

            @since %Qore 3.0
        */
        ABANDONED,
    };

    //! The state of the request body of a streamed request after a 101 response to it (qore#7503)
    /** A server can answer a request that asked for a protocol upgrade with 101 before it has read the whole request
        body, which the client must still complete (RFC 9110 section 7.8).  The body data in hand when the 101
        response arrives is sent by the I/O thread, without reading from the connection, whose data belongs to the
        new protocol; the rest is written in the thread that gives it (see pushSendData()), once the I/O thread is no
        longer sending, so that the body is never mixed with the data of the new protocol that the caller of the
        request sends on the socket it takes over after the end of the stream.  Protected by @ref stream_lock.

        @since %Qore 3.0
    */
    enum class SwitchedBody {
        NONE,       //!< no 101 response was received with the request body still being sent
        IO,         //!< the I/O thread sends the request body data queued when the 101 response arrived
        CALLER,     //!< the request body is open: the thread that gives the rest of it writes it to the socket
        DONE,       //!< the request body is complete
        FAILED,     //!< the request body could not be completed
    };

    //! Creates the poll operation with an initial TCP connect operation
    DLLLOCAL Http1ClientPollOperationPriv(QoreObject* self, QoreSocketObject* sock,
            SocketPollOperationBase* connect_op, bool ssl_required, bool proxy_tunnel,
            bool is_proxy_plain, std::string target_host, int target_port,
            AbstractHttpPollConnectionPriv* connection_priv, bool proxy_ssl = false);

    //! Creates the poll operation by adopting an already-connected (and
    //! TLS-handshook, if SSL is in use) socket.
    /** Used by @ref NegotiatingConnectionPollOp after per-connect ALPN
        negotiation selected HTTP/1.1.  The priv starts in
        @ref H1State::CONNECTING with no @c current_op; the connection
        class must call @ref initAdoptedReady to transition to
        @ref H1State::READING and fire the ready callback after
        @ref setSelf.

        @param self the QoreObject wrapping this private data (may be
            nullptr; set later via @ref setSelf)
        @param sock the already-connected socket (ref'd by caller,
            ownership transferred)
        @param ssl_required whether the adopted socket is using TLS —
            informational only; no handshake is attempted
        @param target_host target hostname (for Host header)
        @param target_port target TCP port
        @param connection_priv the owning C++ connection priv; the operation keeps a weak link to it (see
            AbstractHttpPollConnectionPriv::getLink()), not a pointer or a reference of it

        @since %Qore 3.0
    */
    DLLLOCAL Http1ClientPollOperationPriv(QoreObject* self, QoreSocketObject* sock,
            bool ssl_required, std::string target_host, int target_port,
            AbstractHttpPollConnectionPriv* connection_priv);

    //! Transitions an adopt-socket-constructed poll op from CONNECTING to
    //! READING and fires the connection ready callback.
    /** Must be called after @ref setSelf and before the poll op is
        submitted to the I/O controller.  Only valid on instances created
        via the adopt-socket constructor.

        @param xsink exception sink

        @since %Qore 3.0
    */
    DLLLOCAL void initAdoptedReady(ExceptionSink* xsink);

    DLLLOCAL virtual ~Http1ClientPollOperationPriv();

    //! Disarms the link to the connection
    /** @see Http2ClientPollOperationPriv::disarmConnectionPriv for the
        rationale — same cancel-vs-destroy race pattern.
        @since %Qore 3.0
    */
    DLLLOCAL void disarmConnectionPriv() {
        if (connection_link) {
            connection_link->disarm();
        }
    }

    //! Marks the connection closed and cuts the link to it
    /** Marking the connection closed can release its last reference and destroy it, so it is done on a reference
        taken from the link and released without any lock of the operation held.

        @param failed true if the operation failed, false if it ends the connection after a response that closes it;
        in debug builds, a hook can defer marking the connection closed in either case
        @param xsink for exceptions releasing the connection

        @since %Qore 3.0
    */
    DLLLOCAL void closeConnectionPriv(bool failed, ExceptionSink* xsink);

    //! Marks the connection as accepting no further requests, while it stays attached to this operation
    /** Called when a response ends the connection (\c Connection: \c close, or HTTP/1.0 without keep-alive),
        before the response's stream is released: the connection manager then no longer hands the connection out
        for a new request, although the connection is marked closed only after the response has been completed.
        Must be called without holding stream_lock, as closeConnectionPriv().

        @param xsink for exceptions releasing the connection

        @since %Qore 3.0
    */
    DLLLOCAL void drainConnectionPriv(ExceptionSink* xsink);

    // --- SocketPollOperationBase overrides ---

    DLLLOCAL bool goalReached() const override {
        // Long-running serial connection — never "done" during normal HTTP.
        // After 101 Switching Protocols, or after proxy ALPN negotiates HTTP/2,
        // the HTTP/1.1 layer IS done — the socket transfers to WebSocket or HTTP/2.
        return protocol_switched;
    }

    DLLLOCAL QoreHashNode* continuePoll(ExceptionSink* xsink) override;
    DLLLOCAL void abort(ExceptionSink* xsink) override;
    DLLLOCAL QoreValue getOutput() const override;
    DLLLOCAL bool handleCompletion(bool canceled, const QoreHashNode* ex_hash, ExceptionSink* xsink) override;

    //! Returns true once proxy ALPN "h2" completion has been finalized in handleCompletion() (qore#9703)
    DLLLOCAL bool isAlpnHandoffComplete() const {
        return alpn_handoff_complete.load(std::memory_order_acquire);
    }

    // --- Stream management (called from Qore app thread) ---

    //! Submits an HTTP/1.1 request with headers and optional body
    /** @param streaming_send if true, the request uses chunked TE and the
        body is pushed incrementally via pushSendData(); body/body_len are
        ignored in this mode
    */
    DLLLOCAL int64_t submitRequest(const char* method, const char* path,
        const QoreHashNode* user_headers, const void* body, size_t body_len,
        bool streaming, AbstractAsyncAction* action, int max_streams,
        bool streaming_send, ExceptionSink* xsink);

    //! Queues body data for incremental chunked TE send (app thread)
    /** After a 101 response, once the I/O thread has sent the body data queued before it, the data is written to
        the socket in the calling thread instead (see @ref SwitchedBody; qore#7503).

        @param data body chunk to send; nullptr signals end-of-body
        @param xsink exception sink
        @param timeout_ms the time to wait for a write in the calling thread after a 101 response; < 0 means no
        limit
        @param stream_id the stream ID of the request that the data belong to; < 0 means the current request.  If the
        connection carries another request, data are refused, and the end of the body is ignored (qore#10092)

        @throw HTTPCLIENT-STATE-ERROR data is given after the end of the request body, after the request was cancelled
        before it was sent, or after a 101 response that ended the request body (it was complete, or could not be
        completed); the connection carries another request than \a stream_id
    */
    DLLLOCAL void pushSendData(const QoreStringNode* data, ExceptionSink* xsink, int timeout_ms = -1,
        int64_t stream_id = -1);

    //! Sets HTTP trailers to be sent with the final chunk (app thread)
    /** Must be called before pushing the end sentinel (nullptr) via pushSendData().
        @param trailers hash of trailer key-value pairs (ref'd internally)
        @param xsink exception sink
        @param stream_id the stream ID of the request that the trailers belong to; < 0 means the current request

        @throw HTTPCLIENT-STATE-ERROR the connection carries another request than \a stream_id
    */
    DLLLOCAL void setTrailers(const QoreHashNode* trailers, ExceptionSink* xsink, int64_t stream_id = -1);

    //! Cancel a stream
    DLLLOCAL bool cancelStream(int64_t stream_id, ExceptionSink* xsink);

    //! Installs an SSE parser on an active ChannelAction stream
    DLLLOCAL void installSseState(int64_t stream_id, Queue* queue,
        QoreEventNotifier* notifier, QoreObject* notifier_obj, QoreValue initial,
        ExceptionSink* xsink, bool aws_event_stream = false, int64 max_event_size = 0);

    //! Returns the monotonic timestamp (microseconds) of the last data received on a stream, or 0 if none
    DLLLOCAL int64_t getStreamLastDataUs(int64_t stream_id);

    //! Checks if a stream had no data to read for an idle period; see HttpClientIdleCheck::check() (qore#10349)
    /** @param stream_id the stream
        @param since_us the monotonic time (microseconds) of the last activity that the caller knows of
        @param idle_us the idle period in microseconds
    */
    DLLLOCAL HttpClientIdleCheck::Result checkStreamIdle(int64_t stream_id, int64_t since_us, int64_t idle_us);

    //! Asks for a read pass, whose end \a waiter is told; the caller wakes the connection's I/O thread
    DLLLOCAL void requestReadPass(const std::shared_ptr<HttpClientReadPassWaiter>& waiter) {
        idle_check.requestPass(waiter);
    }

    // --- Accessors ---

    DLLLOCAL bool isClosed() const {
        return h1_state.load(std::memory_order_acquire) == H1State::CLOSED;
    }

    DLLLOCAL bool isReady() const {
        H1State s = h1_state.load(std::memory_order_acquire);
        return s == H1State::READING || s == H1State::WAIT_READ
            || s == H1State::PROTOCOL_SWITCHED;
    }

    //! Sets the state unless the operation was closed meanwhile; returns false if it was closed
    /** H1State::CLOSED is final.  abort() runs on any thread (the Qore-level abort() method, a connection close or
        cancel from the caller's thread) and stores H1State::CLOSED without the locks of the I/O thread, which checks
        the state and then sets the next one; a close between the check and the store must not be undone, or the
        closed connection would look ready again, take requests and never be closed by the I/O controller.  So every
        state other than H1State::CLOSED is set with a compare-exchange that never replaces it.

        @param s the new state, not H1State::CLOSED
        @param site where the state is set, for the debug hook (see PollStateCloseHook)
    */
    DLLLOCAL bool setStateUnlessClosed(H1State s, const char* site);

    //! Returns true once the protocol was switched, also after the operation was closed or aborted
    /** The socket belongs to the new protocol from then on (issue #5985); see switched_protocol
    */
    DLLLOCAL bool isProtocolSwitched() const {
        return switched_protocol.load(std::memory_order_acquire);
    }

    DLLLOCAL void setProtocolSwitchedListener(QoreObject* listener, ExceptionSink* xsink) {
        if (listener) {
            listener->ref();
        }
        QoreObject* old_listener;
        {
            AutoLocker al(stream_lock);
            old_listener = protocol_switched_listener;
            protocol_switched_listener = listener;
        }
        // released after the lock, as its release can run code that uses this operation again
        if (old_listener) {
            old_listener->deref(xsink);
        }
    }

    //! Can be called from any thread: reads @ref has_error, which is set when the error is stored under the stream lock
    DLLLOCAL bool hasError() const {
        return has_error.load(std::memory_order_acquire);
    }

    //! Returns the recorded error with a new reference, or nullptr if none was recorded; can be called from any thread
    /** Read under @c stream_lock, which the writer (publishError()) holds while it records the error, so the hash is
        returned complete and safely published to the calling thread
    */
    DLLLOCAL QoreHashNode* getErrorInfo() const;

    DLLLOCAL std::string getNegotiatedProtocol() const {
        AutoLocker al(stream_lock);
        return negotiated_protocol;
    }

    //! Returns the number of active streams (0 or 1 for H1)
    /** Read under @c stream_lock: every write happens on the I/O thread under that
        lock, so an unlocked read here is a data race, and on a weakly-ordered host
        (aarch64) it can return a stale count long after the I/O thread finished.
        That is not academic — the connection manager's checkout decides whether a
        pooled connection may be reused from two separate reads of this value:
        isConnectionAlive() skips its idle-age and max-age eviction checks when the
        count is non-zero, and tryReserveStream() then re-reads it under the
        reservation lock of the connection (whose acquire ordering yields the true value).  A stale
        non-zero read followed by a true zero read makes an idle-timeout- or
        max-age-expired connection look busy to the eviction check and free to the
        capacity check, so it is handed back out instead of evicted.

        Matches Http2ClientPollOperationPriv::getActiveStreamCount(); see the lock
        ordering in AbstractHttpPollConnection.h — stream_lock is the inner lock, so
        taking it here is safe from the Qore-side connection methods that already
        hold the connection Mutex.
    */
    DLLLOCAL int getActiveStreamCount() const {
        AutoLocker al(stream_lock);
        return active_stream_count;
    }

    //! Sets the proactive idle timeout for this connection (microseconds).
    /** When a connection has been idle (no pending request, no active stream)
        for this duration, handleIdle() will close it proactively — matching
        nginx's upstream keepalive_timeout behavior.  Provides defense-in-depth
        against peers that never close idle connections.

        @param timeout_us timeout in microseconds; <= 0 disables proactive timeout
    */
    DLLLOCAL void setIdleTimeout(int64_t timeout_us) {
        idle_timeout_us = timeout_us;
    }

    //! Sets the maximum size in bytes of a response body that is received into memory
    /** Applies to responses whose body is returned whole; a body delivered incrementally to a streaming consumer
        is not limited.  A larger body fails the request with \c HTTP-CLIENT-RESPONSE-BODY-TOO-LARGE and closes
        the connection, as the rest of the body cannot be skipped.

        @param max_size the maximum size in bytes; <= 0 means no limit
    */
    DLLLOCAL void setMaxResponseBodySize(int64_t max_size) {
        max_response_body_size = max_size;
    }

    //! Returns the time in microseconds since data was last received on the connection, or -1 if none was received
    /** Can be called from any thread
    */
    DLLLOCAL int64_t getDataIdleUs() const {
        return sock_obj ? qore_socket_object_private(sock_obj).getDataIdleUs() : -1;
    }

    //! Sets the encoding assumed for text response bodies whose encoding is not determined otherwise
    /** @param enc the assumed encoding; nullptr means ISO-8859-1; see qore_get_http_body_charset()
    */
    DLLLOCAL void setAssumedEncoding(const QoreEncoding* enc) {
        assumed_encoding.store(enc, std::memory_order_relaxed);
    }

    //! Sets whether a whole response body is decoded to a string when it is text
    /** @param decode if false, the body is returned as received (after chunked transfer decoding), so the caller
        can decode it or keep its octets
    */
    DLLLOCAL void setDecodeBody(bool decode) {
        decode_body.store(decode, std::memory_order_relaxed);
    }

    //! Returns true while the response header has arrived and the client is reading a close-delimited body until EOF
    /** Can be called from any thread (for example, to enrich a timeout diagnostic when a server omits Content-Length
        and Transfer-Encoding: chunked and leaves the connection open; qore#10081).
    */
    DLLLOCAL bool isWaitingCloseDelimitedBody() const {
        return waiting_close_delimited_body.load(std::memory_order_acquire);
    }

    //! Sets the connect-phase timeout for this connection (microseconds)
    /** Bounds the time the connection may spend establishing itself — TCP connect,
        TLS handshake and proxy \c CONNECT tunnel — independently of the caller's
        request budget.  Without it a stalled connect (a black-holed route gives no
        OS-level feedback until the kernel's own SYN retry budget runs out, which is
        minutes) is bounded only by the request timeout and surfaces as an opaque
        \c HTTPCLIENT-TIMEOUT instead of a diagnosable connect-phase error.

        Enforced by the I/O thread inside continuePoll(), never by a user-thread
        readiness gate: a user-thread wait armed at the same timeout expires before
        the I/O thread can generate the transport error, which masks the real cause
        and defeats the connection manager's retry/fallback logic.

        @param timeout_us timeout in microseconds; <= 0 disables the connect deadline

        @since %Qore 3.0
    */
    DLLLOCAL void setConnectTimeout(int64_t timeout_us) {
        connect_timeout_us = timeout_us;
    }

    //! Sets the value of the Proxy-Authorization header sent to the HTTP proxy
    /** The header is sent with the CONNECT request of a tunnel through the proxy, and with each request of a plain
        HTTP connection through the proxy; it is never sent through a tunnel to the target server

        @since %Qore 3.0
    */
    DLLLOCAL void setProxyAuthorization(std::string value) {
        proxy_authorization = std::move(value);
    }

    //! Returns the event sink of the request in flight with a new reference, or nullptr if it has none
    /** The sink reports the protocol events of the request to the event queue of the client that
        issued it; it is attached to the request's completion action, because the connection is shared
        between requests.  I/O thread only.
    */
    DLLLOCAL HttpClientEventSink* getReferencedEventSink() const;

    DLLLOCAL QoreObject* getReferencedSocket() const {
        if (self) {
            ExceptionSink xsink;
            return getReferencedSocketObject(&xsink);
        }
        return nullptr;
    }

    DLLLOCAL void cleanup(ExceptionSink* xsink);

    //! Gives the values that the operation holds to the registration checks (qore#9868)
    /** Can be called from any thread; it never waits for the I/O thread, which holds the locks taken here only to change
        what they protect
    */
    DLLLOCAL int getValuesForCheck(QoreListNode& values) const override;

    //! Releases the operation's state (cleanup()) with its last reference
    /** An async I/O controller that holds the operation can still continue it after the destructor of its object
        (issue #6464)
    */
    DLLLOCAL void deref(ExceptionSink* xsink) override {
        if (ROdereference()) {
            cleanup(xsink);
            delete this;
        }
    }

    //! Releases the operation's state (cleanup()) with its last reference, without a caller's exception sink
    DLLLOCAL void deref() override {
        if (ROdereference()) {
            ExceptionSink xsink;
            cleanup(&xsink);
            delete this;
        }
    }

protected:
    DLLLOCAL const char* getStateImpl() const override;

private:
    //! Current inner poll operation (ref'd)
    /** In full-duplex streaming this is the response-receive operation; the
        concurrent request-body send operation is @ref send_op.
    */
    SocketPollOperationBase* current_op;

    //! Concurrent request-body send operation for full-duplex streaming (ref'd or nullptr)
    /** Non-null only while a chunked request-body chunk (or the final
        terminator) is being sent concurrently with reading the response.
        Uses the socket's independent send direction (NB_SEND) so it can run
        alongside @ref current_op's receive (NB_RECV) on the I/O thread.
        @since %Qore 3.0
    */
    SocketPollOperationBase* send_op = nullptr;

    //! Protects the @ref current_op and @ref send_op pointers
    /** Only the I/O thread replaces and releases the operations, and it reads them without the lock; abort() and
        getOutput() run on other threads too, and take a reference under the lock (refCurrentOp(), refSendOp()).  So
        the I/O thread writes the pointers with the lock held (setCurrentOp(), setSendOp()) and nulls them before it
        releases its reference (releaseCurrentOp(), releaseSendOp()), never releasing an operation that another
        thread is about to reference.
        @since %Qore 3.0
    */
    mutable QoreThreadLock op_lock;

    //! The socket object (ref'd)
    QoreSocketObject* sock_obj;

    //! tells idle streams from those whose data was not read yet
    HttpClientIdleCheck idle_check;

    //! the record of the data of the active request, if any; guarded by stream_lock
    std::shared_ptr<HttpClientProgress> http_progress;

    //! Records that data of the active request was sent or received; called with stream_lock held
    DLLLOCAL void noteRequestDataLocked() {
        if (stream_action && http_progress) {
            http_progress->note();
        }
    }
    // Credentials for the target TLS handshake belong to this operation, not to its publicly accessible socket.
    SimpleRefHolder<QoreSSLCertificate> client_cert;
    SimpleRefHolder<QoreSSLPrivateKey> client_pk;
    int64 credential_connection_id = -1;

    //! Connection state (atomic for lock-free reads from app threads)
    std::atomic<H1State> h1_state{H1State::CONNECTING};
    //! Set once the protocol was switched and never cleared: when a 101 response was delivered to the stream, or
    //! when the connection became ready in H1State::PROTOCOL_SWITCHED (HTTP/2 negotiated with ALPN in a proxy tunnel)
    /** The socket is taken over by the new protocol (a WebSocket, or an HTTP/2 connection negotiated with ALPN) from
        then on; h1_state is set to H1State::CLOSED when the operation is aborted or closed afterwards, and the
        completion of the operation, delivered on a worker at any time after the switch, must still leave the socket
        alone (issue #5985)
    */
    std::atomic<bool> switched_protocol{false};

    //! Whether SSL/TLS is required
    bool ssl_required;

    //! True when HTTPS target through proxy (requires CONNECT tunnel)
    bool proxy_tunnel;

    //! True when using plain HTTP through a proxy (absolute URI in request line)
    bool is_proxy_plain;

    //! True when the connection to the proxy uses TLS (an HTTPS proxy)
    bool proxy_ssl = false;

    //! Target host for Host header and proxy CONNECT
    std::string target_host;

    //! The value of the Proxy-Authorization header sent to the HTTP proxy, if any
    std::string proxy_authorization;

    //! Target port
    int target_port;

    //! Consecutive empty reads counter
    int empty_read_count = 0;

    //! Set when a response was dispatched during the current continuePoll
    bool response_dispatched = false;

    //! The weak link to the connection C++ priv (qore#9092): the connection clears it when it is destroyed, and a use
    //! takes a reference of the connection from it; released in cleanup()
    AbstractHttpPollConnectionLink* connection_link = nullptr;

    // --- Request sub-state (I/O thread only, no lock needed) ---

    std::atomic<ReqState> req_state {ReqState::IDLE};

    //! Set by a RECV_* sub-state handler when the next chunk/piece is already buffered and it has advanced
    //! @ref req_state to the next sub-state instead of calling that handler directly
    /** dispatchReqState()'s driver loop re-dispatches on it, so that the handlers do not call each
        other and the use of the stack does not depend on the number of buffered chunks.
        I/O thread only; only read inside dispatchReqState(), right after it is cleared at the top of each loop
        turn. */
    bool recv_dispatch_advance = false;

    //! The size in bytes of the part of the trailer section of the response that was read, which counts against the
    //! maximum header size of the socket (I/O thread only; qore#6867)
    size_t trailer_bytes = 0;

    //! Request-body send sub-state for full-duplex streaming (I/O thread only)
    SendState send_state = SendState::INACTIVE;

    //! True when @ref send_op is sending the final "0\r\n" terminator
    /** Set when the end-of-body sentinel is dequeued and the final chunk send
        op is created; when that send completes, @ref send_state transitions to
        @ref SendState::DONE.  I/O thread only.
    */
    bool send_final_pending = false;

    //! True when @ref send_op carries the remainder of a buffered request body
    /** Set by @ref startBufferedFullDuplex when the in-flight request send
        operation is handed over to the concurrent send side.  Unlike a chunked
        streaming send there is no incremental queue behind it: the operation
        already holds the whole rest of the request, so its completion means the
        request body is fully sent.  Cleared by @ref resetSendState.
        I/O thread only.

        @since %Qore 3.0
    */
    bool send_buffered_body = false;

    //! True when the response waiting in @ref ReqState::AWAIT_SEND is a streaming end-of-stream
    /** Selects which dispatch the deferred response resumes into - dispatchStreamingEnd() for a
        streaming (Channel) response, dispatchResponse() otherwise.  I/O thread only.

        @since %Qore 3.0
    */
    bool deferred_streaming_end = false;

    //! Byte length of the header block of the request currently being sent
    /** Used to recognize, after a partial write of the combined
        header + body buffer, that the request headers have reached the wire and
        the response may therefore be read concurrently with the rest of the
        body.  I/O thread only; taken from @ref pending_request_header_len when
        the request is picked up in handleIdle().

        @since %Qore 3.0
    */
    size_t request_header_len = 0;

    //! True while the response is read after the send of the request failed, until a final response header arrives
    /** The request header block had reached the wire when the write failed, or may have, so the peer may have
        answered it (a fault such as 413, say) before it stopped reading and reset the connection.  The response, if
        there is one, is delivered as it is when the request body is abandoned in the same way; when there is none,
        the error that setError() reports is the send error saved in @ref send_failure_err and
        @ref send_failure_desc, not the receive error that follows it.  Once a final response header has been
        received, the response has started, and a failure after it is a failure of the response: the flag is cleared
        then (handleRecvHeader()), and a truncated response is reported as such.

        I/O thread only: these three members are read and written only by the thread that drives continuePoll().
        cancelStream(), which runs in the caller's thread, publishes its error with publishError(), which does not
        touch them.

        @since %Qore 3.0
    */
    bool send_failure_pending = false;

    //! True if the failed send of @ref send_failure_pending was on a reused keep-alive connection
    /** setError() then reports the connection-closed error (\c HTTP1-CONNECTION-CLOSED), which an idempotent request
        is repeated for on a new connection, and a 408 read after the failed send is taken for the server's close of
        the idle connection rather than an answer to the request.  I/O thread only, like @ref send_failure_pending.

        @since %Qore 3.0
    */
    bool send_failure_reused = false;

    //! The error code of the failed send; see @ref send_failure_pending
    std::string send_failure_err;

    //! The error description of the failed send; see @ref send_failure_pending
    std::string send_failure_desc;

    //! Number of interim (1xx other than 101) responses received for the request in flight
    /** Bounds the work a peer can make the client do - and the recursion depth
        in handleRecvHeader() - by streaming interim responses without ever
        sending a final one.  Reset when a request starts.  I/O thread only.

        @since %Qore 3.0
    */
    int interim_response_count = 0;

    //! Response status code
    int response_status_code = 0;

    //! Response status message (e.g., "OK", "Not Found"); ref'd or nullptr
    QoreStringNode* response_status_message = nullptr;

    //! Response HTTP version string (e.g., "1.1", "1.0"); ref'd or nullptr
    QoreStringNode* response_http_version = nullptr;

    //! Response headers (ref'd or nullptr, lowercase keys)
    QoreHashNode* response_headers = nullptr;

    //! Response headers with original case (ref'd or nullptr)
    QoreHashNode* response_headers_raw = nullptr;

    //! The text of the trailer section of a chunked response, read line by line (qore#6811)
    std::string response_trailer_text;

    //! The trailer fields of a chunked response (ref'd or nullptr, lowercase keys; qore#6811)
    QoreHashNode* response_trailers = nullptr;

    //! Accumulated response body (ref'd or nullptr)
    BinaryNode* response_body = nullptr;

    //! Whether response uses chunked transfer encoding
    bool response_chunked = false;

    //! Content-Length from response headers (-1 = unknown)
    int64_t response_content_length = -1;

    //! Whether the server sent Connection: close
    /** It also makes the response body delimited by the end of the connection when it has no other framing; the
        request's \c close option (@ref request_close_io) does not
    */
    bool connection_close = false;

    //! Whether the current request is in streaming mode (copied from shared state)
    bool streaming_active_io = false;

    //! Receive backpressure state for the active streaming request (I/O thread copy)
    std::shared_ptr<Http1RecvBackpressure> recv_backpressure_io;

    //! Returns true for body-receive sub-states that pause when streaming receive backpressure is active
    DLLLOCAL static bool isStreamingBodyRecvState(ReqState s) {
        return s == ReqState::RECV_BODY_LENGTH
            || s == ReqState::RECV_CHUNK_SIZE
            || s == ReqState::RECV_CHUNK_DATA
            || s == ReqState::RECV_CHUNK_DATA_END
            || s == ReqState::RECV_BODY_CLOSE;
    }

    //! Whether the current request uses streaming send (I/O thread copy)
    bool streaming_send_io = false;

    //! True after a 101 Switching Protocols response has been received or proxy ALPN negotiated HTTP/2
    bool protocol_switched = false;

    //! True on the I/O thread between startReady(true) for proxy ALPN "h2" and handleCompletion() (qore#9703)
    bool alpn_handoff_pending = false;

    //! True once handleCompletion() finished the proxy ALPN "h2" handoff and removed this op from the controller
    std::atomic<bool> alpn_handoff_complete{false};

    //! True while the I/O thread sends the request body data queued when a 101 response arrived (qore#7503)
    /** @ref protocol_switched, which completes the operation, is set when it is done (see handleSwitchedSend()).  I/O
        thread only.
    */
    bool switched_sending_io = false;

    //! Remaining bytes for streaming body with Content-Length
    int64_t streaming_body_remaining = 0;

    //! True if the data of the chunks of a streaming chunked body is delivered as it is received
    /** Set for a channel that delivers a byte stream (ChannelAction::isByteStream()); any other action gets each
        chunk whole, as HTTPClient delivers each chunk of a chunked body whole (ex: to a receive callback, which is
        documented to be called once for each chunk, and from HTTPClient::readHTTPChunk())
    */
    bool streaming_chunk_pieces = false;

    //! The size of the chunk of a streaming chunked body being received
    int64_t streaming_chunk_size = 0;

    //! Remaining data bytes of the chunk of a streaming chunked body being received
    int64_t streaming_chunk_remaining = 0;

    //! The data of the chunk of a streaming chunked body being received
    /** Only kept for the data event of an event queue, which reports the data of a whole chunk; the data itself is
        delivered as it is received
    */
    std::string streaming_chunk_data;

    //! Proactive idle timeout (microseconds); -1 = no proactive timeout
    /** Set by setIdleTimeout() after construction from the connection manager.
        When the connection is in ReqState::IDLE with no pending request and
        this many microseconds pass without activity, handleIdle() closes the
        connection proactively with HTTP1-IDLE-TIMEOUT.  Mirrors nginx's
        upstream keepalive_timeout; I/O thread only.
    */
    // atomic: setIdleTimeout() is called from the thread configuring the connection while
    // the I/O thread reads it to arm the idle deadline
    std::atomic<int64_t> idle_timeout_us{-1};

    //! Maximum size in bytes of a response body received into memory; <= 0 = no limit
    // atomic: setMaxResponseBodySize() is called from the thread configuring the connection while the I/O thread
    // reads it for each response
    std::atomic<int64_t> max_response_body_size{0};

    //! The encoding assumed for text response bodies whose encoding is not determined otherwise; nullptr = ISO-8859-1
    // atomic: setAssumedEncoding() is called from the thread configuring the connection while the I/O thread reads it
    // for each response; encodings are never freed
    std::atomic<const QoreEncoding*> assumed_encoding{nullptr};

    //! If a whole text response body is decoded to a string; see setDecodeBody()
    // atomic: set from the thread configuring the connection while the I/O thread reads it for each response
    std::atomic<bool> decode_body{true};

    //! True while the response header has arrived and the client is reading a close-delimited body until EOF (qore#10081)
    std::atomic<bool> waiting_close_delimited_body{false};

    //! Deadline for the current idle period (epoch us); 0 = not yet in idle wait
    /** Set on first handleIdle entry with no pending request; cleared when a
        pending request is picked up or the connection leaves the idle state.
        I/O thread only.
    */
    int64_t idle_deadline_us = 0;

    //! Connect-phase timeout (microseconds); <= 0 = no connect deadline
    /** Set by setConnectTimeout() after construction from the connection manager's
        \c connect_timeout option.  I/O thread only after submission.
    */
    int64_t connect_timeout_us = -1;

    //! Absolute deadline for the connect phase (monotonic us); 0 = not armed
    /** Armed on the first continuePoll() that runs in a connect-phase state, so the
        budget starts when the connect starts rather than when the object was created
        (the TCP connect itself can be deferred to the I/O thread).  Cleared once the
        connection is ready.  Monotonic, so a realtime clock adjustment cannot collapse
        or extend it.  I/O thread only.
    */
    int64_t connect_deadline_us = 0;

    // --- Shared data (under stream_lock) ---

    mutable QoreThreadLock stream_lock;

    //! Single completion action (H1 is serial — at most one)
    AbstractAsyncAction* stream_action = nullptr;

    //! Stream ID of the active action
    int active_sid = 0;

    //! Completed raw streaming action kept briefly for post-header parser install
    ChannelAction* completed_channel_action = nullptr;

    //! Stream ID of the completed raw streaming action
    int completed_sid = 0;

    //! True while the I/O thread delivers a part of the active request's response that does not end it outside
    //! stream_lock (qore#8552)
    bool io_dispatching = false;

    //! The end of the active request (a cancel or a failure of the connection) handed to the I/O thread while it
    //! delivers a part of the request's response, which it delivers after the part (see endIoDispatch(); qore#8552)
    QoreHandedOffEnd io_handed_off_end;

    //! Active request method (for HEAD / 1xx / 204 / 304 handling)
    std::string active_method;

    //! True if the active request has an \c Upgrade header, which alone allows a 101 response to it
    /** RFC 9110 section 15.2.2: a server sends a 101 response only to a request that asks for a protocol upgrade;
        a 101 response to any other request is an error of the response.  Written with @ref active_method.

        @since %Qore 3.0
    */
    bool active_upgrade = false;

    //! True if the active request has the \c close connection option, so the connection ends with its response
    /** The caller of the request asked for the connection not to be kept (RFC 9112 section 9.6): a \c Connection
        header with the \c close option, or a \c Proxy-Connection header with it on a connection through a proxy.
        Written with @ref active_method (qore#9228).

        @since %Qore 3.0
    */
    bool active_request_close = false;

    //! I/O thread copy of @ref active_request_close for the response being read
    bool request_close_io = false;

    //! Next stream ID counter
    int next_stream_id = 0;

    //! Number of active streams (0 or 1 for H1)
    int active_stream_count = 0;

    //! Pending request binary data (ref'd or nullptr)
    BinaryNode* pending_request_data = nullptr;

    //! Byte length of the header block at the start of @ref pending_request_data
    /** @see request_header_len
        @since %Qore 3.0
    */
    size_t pending_request_header_len = 0;

    //! Whether the current request uses streaming mode
    bool streaming_active = false;

    //! Receive backpressure state for the current/pending streaming request (protected by stream_lock)
    std::shared_ptr<Http1RecvBackpressure> active_recv_backpressure;

    //! Whether the current request uses streaming send (chunked TE, app pushes body)
    bool streaming_send = false;

    //! Queue of body chunks for streaming send (nullptr = end sentinel)
    std::deque<QoreStringNode*> send_body_queue;

    //! Returns true if \a stream_id is the ID of another request than the last one submitted (qore#10092)
    /** Called with stream_lock held; a negative ID means the current request
    */
    DLLLOCAL bool isOtherRequestLocked(int64_t stream_id) const;

    //! True once the end of the streamed request body was given with pushSendData() (qore#7503), or the request was
    //! cancelled before it was sent (qore#10092)
    bool send_body_ended = false;

    //! The state of the request body after a 101 response (qore#7503)
    SwitchedBody switched_body = SwitchedBody::NONE;

    //! Serializes the writes of the request body after a 101 response in the threads that give it (qore#7503)
    QoreThreadLock switched_send_lock;

    //! Trailers to send with the final chunk (ref'd or nullptr)
    QoreHashNode* send_trailers = nullptr;

    //! Error info (ref'd or nullptr)
    QoreHashNode* error_info = nullptr;
    //! Set (release) when @ref error_info is stored, under the lock that protects it; read (acquire) without a lock
    //! by hasError()
    std::atomic<bool> has_error{false};
    //! true after an error of the I/O controller itself: the controller decides whether the socket is closed
    /** The descriptor that the operation waited for may have been replaced; the new one is not the operation's
    */
    std::atomic<bool> controller_error{false};

    //! ALPN protocol captured from the async SSL upgrade output.
    std::string negotiated_protocol;

    //! Protocol-switched notifier object (ref'd or nullptr)
    /** Called from the I/O thread after raw data is dispatched in
        PROTOCOL_SWITCHED state.  Used by WebSocketClientHcioPollOp to
        trigger drainAndParseFrames() when data arrives.
    */
    QoreObject* protocol_switched_listener = nullptr;

    static constexpr int MAX_EMPTY_READS = 100;
    static constexpr size_t STREAMING_CHUNK_SIZE = 16384;
    //! Maximum number of interim (1xx other than 101) responses accepted before the final response
    /** Each one is read with the size limit of a response header, so the bytes a server can send before the final
        response are bounded too.
    */
    static constexpr int MAX_INTERIM_RESPONSES = QORE_HTTP_MAX_INTERIM_RESPONSES;

    //! Returns true if the status is that of an interim response: 1xx other than 101 (RFC 9110 section 15.2)
    DLLLOCAL static constexpr bool isInterimStatus(int code) {
        return qore_http_is_interim_status(code);
    }

    // --- Internal methods (I/O thread only) ---

    DLLLOCAL QoreHashNode* handleConnecting(ExceptionSink* xsink);
    DLLLOCAL QoreHashNode* handleSslUpgrade(ExceptionSink* xsink);
    DLLLOCAL QoreHashNode* handleProxySslUpgrade(ExceptionSink* xsink);
    DLLLOCAL QoreHashNode* handleProxyConnectSend(ExceptionSink* xsink);
    DLLLOCAL QoreHashNode* handleProxyConnectRecv(ExceptionSink* xsink);
    DLLLOCAL QoreHashNode* handleReading(ExceptionSink* xsink);
    DLLLOCAL QoreHashNode* dispatchReqState(ExceptionSink* xsink);
    DLLLOCAL QoreHashNode* handleFullDuplex(ExceptionSink* xsink);

    //! Hands an incompletely-written buffered request over to the concurrent send side
    /** Called from handleSending() as soon as a partial write of the combined
        header + body buffer has put the whole request header block on the wire.
        The in-flight send operation moves from @ref current_op to @ref send_op
        and @ref current_op becomes the response header read, so the rest of the
        request body and the response travel at the same time.

        Without this, a peer that writes a response larger than the socket
        buffers before draining the upload deadlocks against a client that will
        not read until the upload is finished; SOAP 1.2 Part 2 §§6.2.3 and 7.5.1
        require the requesting node to accept response information while it is
        still transmitting, precisely to avoid that.

        @param xsink exception sink

        @return the poll info for the merged send/receive interest, or
        @ref nullptr if the response completed or an error was raised

        @since %Qore 3.0
    */
    DLLLOCAL QoreHashNode* startBufferedFullDuplex(ExceptionSink* xsink);

    //! Drives the rest of a buffered request body while a complete response waits to be delivered
    /** Entered through @ref ReqState::AWAIT_SEND when the response completed before the request
        did.  The request declared a @c Content-Length, so stopping short of it would leave the peer
        with a request it cannot process; and unlike a chunked streaming send - whose remaining body
        only the application can supply - the whole body is already in hand, so finishing it costs
        nothing but the writes it already promised.

        @param xsink exception sink

        @return the poll info for the remaining send, or the result of the resumed dispatch once the
        request body is complete (or once the peer refused the rest of it)

        @since %Qore 3.0
    */
    DLLLOCAL QoreHashNode* awaitBufferedSend(ExceptionSink* xsink);

    //! Reads the response after the first send of the request failed
    /** Called from handleSending() when sendFailureReadsResponse() says the peer may have answered the request.
        The peer may have answered the request before it read the rest and then closed or reset the connection,
        which is what made the write fail; the answer is delivered instead of the write error.  When there is no
        answer, the error reported is the send error (see @ref send_failure_pending).  The request is abandoned (see
        abandonFailedSend()), so the connection is closed afterwards.

        If the response read cannot be started, the send error is reported with setError().

        @param err the error code of the failed send
        @param desc the error description of the failed send
        @param xsink exception sink

        @since %Qore 3.0
    */
    DLLLOCAL QoreHashNode* recoverResponseAfterSendFailure(const std::string& err, const std::string& desc,
        ExceptionSink* xsink);

    //! Creates the operation that reads a response header block on the socket; the caller took a socket reference
    /** If the operation cannot be created (e.g. the socket was closed), the error is reported with setError(), which
        notifies the pending stream and marks the connection closed, and nullptr is returned.

        @since %Qore 3.0
    */
    /** @param site where the operation is created, reported by the dbg_fail_http1_header_read_op() hook
    */
    DLLLOCAL SocketPollOperationBase* newHeaderReadOp(ExceptionSink* xsink, const char* site);

    //! Makes a response body read operation the current operation; the caller took a socket reference for it
    /** If the operation could not be created (e.g. the socket was closed after the response header was read), the
        error is reported with setError(), which notifies the pending stream and marks the connection closed, as for a
        header read (newHeaderReadOp()); the request would otherwise wait for its response forever (qore#8516)

        @param op the operation, created with @a read_xsink
        @param read_xsink the exception sink that @a op was created with
        @param xsink for Qore-language exceptions

        @return 0 if @a op is the current operation, -1 if the request failed or @a xsink already holds an exception
        (@a op is then released)

        @since %Qore 3.0
    */
    DLLLOCAL int setBodyReadOp(SocketPollOperationBase* op, ExceptionSink& read_xsink, ExceptionSink* xsink);

    //! Reports a response read operation that could not be created with setError(); clears @a read_xsink
    DLLLOCAL void setReadStartError(ExceptionSink& read_xsink, ExceptionSink* xsink);

    //! Debug-only hook before a response body read operation is created at @a site; does nothing in a release build
    DLLLOCAL void dbgFailBodyReadOp(const char* site) {
#ifdef DEBUG
        dbgFailHeaderReadOp(site);
#else
        (void)site;
#endif
    }

#ifdef DEBUG
    //! Debug-only: closes the socket if the dbg_fail_http1_header_read_op() hook is armed for @a site (one-shot), so
    //! the response header or body read operation, or the request send operation (\c "request-send"), that follows
    //! cannot be created
    DLLLOCAL void dbgFailHeaderReadOp(const char* site);
#endif

    //! Gives up the send of a request body that failed, so that the response can still be read
    /** Releases the send operation, enters @ref SendState::ABANDONED and saves the send error, which setError()
        reports if no response arrives (see @ref send_failure_pending).  The response read is left as it is.  For a
        streaming send, data that the application pushes afterwards is discarded with the queue when the exchange
        ends (see dispatchResponse() and dispatchStreamingEnd()).

        @param err the error code of the failed send
        @param desc the error description of the failed send
        @param xsink exception sink

        @since %Qore 3.0
    */
    DLLLOCAL void abandonFailedSend(const std::string& err, const std::string& desc, ExceptionSink* xsink);

    //! Returns true if the response is read after a failed send of the request instead of reporting the send error
    /** The response is read if the send failed after the request header block had reached the wire, or if it may
        have: the peer may have answered the request.  It is not read:
        - if the operation was closed or failed locally (closedLocally()): a cancel or a close shuts the socket down,
          which also makes a write fail with \c EPIPE, and the error that the cancel or close published is the one
          reported;
        - if the header block was not verifiably written and the send did not fail because the peer closed or reset
          the connection (sendFailedOnPeerClose()): the peer cannot have answered.

        A BSD-derived stack (macOS) does not report the bytes of a write that a reset interrupted, so a failure on a
        peer close is read for whatever the count shows.  On a connection that served a request before (see
        @ref send_failure_reused), a response that arrives is delivered (e.g. an early \c 413 or \c 431), except a
        \c 408, which is the server's close of the idle connection; that and no response at all are reported as the
        connection-closed error (\c HTTP1-CONNECTION-CLOSED), which an idempotent request is repeated for on a new
        connection (RFC 9110 section 9.2.2) and a request that is not idempotent is not.

        @param send_xsink the exception raised by the failed send
        @param header_written true if the request header block is known to have been written in full

        @since %Qore 3.0
    */
    DLLLOCAL bool sendFailureReadsResponse(ExceptionSink& send_xsink, bool header_written) const;

#ifdef DEBUG
    //! Debug-only: the descriptor of the connection when its last request was started; see dbgHookFd()
    std::atomic<int> dbg_hook_fd{-1};

    //! Debug-only: the descriptor that the test hooks of ql_debug.h identify the connection by
    /** The descriptor of the connection when its request was started, so an event reported after another thread
        closed the socket still names the connection; the socket's descriptor before the first request.
    */
    DLLLOCAL int dbgHookFd() const {
        int fd = dbg_hook_fd.load(std::memory_order_acquire);
        return fd >= 0 ? fd : (sock_obj ? sock_obj->getPollableDescriptor() : -1);
    }
#endif

    //! Returns true if the operation was closed or published an error, as a cancel or an abort does
    /** A cancel publishes its error and an abort closes the operation before the socket is shut down, so a send that
        then fails was interrupted locally and not by the peer.

        @since %Qore 3.0
    */
    DLLLOCAL bool closedLocally() const;

    //! Returns true if a failed write means that the peer closed or reset the connection
    /** The connection is gone, so a read after the failure returns at once with whatever the peer sent before it
        closed, and then EOF or an error; it cannot wait for data that never comes.

        A write that a reset interrupts may also fail without reporting the bytes it had already transmitted:
        BSD-derived stacks (macOS) report the failure and discard the partial count.  The request header block may
        therefore have reached the peer, which may have answered it, even when the send operation counted no
        progress.

        @param send_xsink the exception raised by the failed send

        @return true if the exception carries the errno of a connection closed or reset by the peer (@c ECONNRESET,
        @c EPIPE or @c ECONNABORTED); a TLS write that fails this way raises \c SOCKET-SSL-ERROR with the errno as
        its argument, like a plain write's \c SOCKET-SEND-ERROR

        @since %Qore 3.0
    */
    DLLLOCAL static bool sendFailedOnPeerClose(ExceptionSink& send_xsink);

    //! Resumes the dispatch of the response that @ref ReqState::AWAIT_SEND deferred
    DLLLOCAL QoreHashNode* completeDeferredResponse(ExceptionSink* xsink);

    //! Gives up on the unfinished buffered request body and delivers the response that was waiting
    /** Used when the peer answered and then stopped reading: the response in hand is complete and
        authoritative, so it is what the caller gets.  @ref send_state is deliberately left at
        @ref SendState::SENDING so the dispatch forces the connection closed - it can never be reused
        with a half-written request on it.  @ref SendState::ABANDONED does the same for a send given up while the
        response was still being read.

        @since %Qore 3.0
    */
    DLLLOCAL QoreHashNode* abandonBufferedSendAndDeliver(ExceptionSink* xsink);

    DLLLOCAL void startSslUpgrade(ExceptionSink* xsink);
    DLLLOCAL void startProxySslUpgrade(ExceptionSink* xsink);
    DLLLOCAL void startProxyConnect(ExceptionSink* xsink);
    //! Ends the connect phase and signals that the connection is ready
    /** @param protocol_switched if true, the operation enters PROTOCOL_SWITCHED (HTTP/2 negotiated with ALPN, the
        socket is taken by an HTTP/2 connection), otherwise READING with no request in progress

        The state is set before readiness is signaled, so a waiter woken by the ready callback never sees the
        connect-phase or HTTP/1.1 states.
    */
    DLLLOCAL void startReady(bool protocol_switched, ExceptionSink* xsink);

    // Request sub-state handlers
    DLLLOCAL QoreHashNode* handleIdle(ExceptionSink* xsink);
    DLLLOCAL QoreHashNode* handleSending(ExceptionSink* xsink);
    DLLLOCAL QoreHashNode* handleRecvHeader(ExceptionSink* xsink);
    DLLLOCAL QoreHashNode* handleRecvBodyLength(ExceptionSink* xsink);
    DLLLOCAL QoreHashNode* handleRecvChunkSize(ExceptionSink* xsink);
    DLLLOCAL QoreHashNode* handleRecvChunkData(ExceptionSink* xsink);
    DLLLOCAL QoreHashNode* handleRecvChunkDataEnd(ExceptionSink* xsink);
    DLLLOCAL QoreHashNode* handleRecvChunkCrlf(ExceptionSink* xsink);

    //! Starts receiving the next piece of a streaming body
    /** A piece is delivered as soon as any of it is received, so a body that arrives slowly is delivered as it
        arrives, and a piece is never larger than STREAMING_CHUNK_SIZE, whatever the size declared for the body or
        its chunks

        @param remaining the number of bytes left in the body or in its chunk
        @param xsink exception sink

        @return 0 for OK, -1 for error (exception raised)
    */
    DLLLOCAL int startStreamingBodyRecv(int64_t remaining, ExceptionSink* xsink);

    //! Returns true if the action of the stream takes the data of a chunked body as it is received
    DLLLOCAL bool streamingActionTakesPieces() const;

    //! Starts receiving the size line of the next chunk of a chunked body
    DLLLOCAL QoreHashNode* readNextChunkSize(ExceptionSink* xsink);

    //! Fails the request with the error of a read of the response body; clears \a poll_xsink
    /** A failure of the transport is \c SOCKET-RECV-ERROR for a plain and for a TLS connection (qore#9962).
    */
    DLLLOCAL void setBodyReadError(ExceptionSink& poll_xsink, const char* default_desc, ExceptionSink* xsink);

    //! Raises the error for a connection closed before the end of the body
    DLLLOCAL void setBodyClosedError(int64_t received, int64_t size, const char* what, ExceptionSink* xsink);
    DLLLOCAL QoreHashNode* handleRecvBodyClose(ExceptionSink* xsink);
    DLLLOCAL QoreHashNode* handleProtocolSwitched(ExceptionSink* xsink);
    //! Sends the request body data queued when a 101 response arrived to a streamed request (qore#7503)
    /** Drives the send side alone, writing only, as the data of the connection belongs to the new protocol; once
        nothing is in flight or queued, the rest of an open request body is left to the threads that give it
        (@ref SwitchedBody::CALLER), and the end of the response stream is delivered.  I/O thread only.

        @return the poll info for the rest of a partial write, or nullptr once the operation is done

        @since %Qore 3.0
    */
    DLLLOCAL QoreHashNode* handleSwitchedSend(ExceptionSink* xsink);
    //! Writes request body data after a 101 response in the calling thread (qore#7503)
    /** @param data the body chunk, or nullptr for the end of the body (the final chunk with any trailers)
        @param xsink exception sink
        @param timeout_ms the time to wait for the write; < 0 means no limit

        @since %Qore 3.0
    */
    DLLLOCAL void writeSwitchedBody(const QoreStringNode* data, ExceptionSink* xsink, int timeout_ms);
    //! Returns a new chunk of a chunked request body with \a data
    DLLLOCAL static BinaryNode* makeBodyChunk(const QoreStringNode* data);
    //! Returns the final chunk of a chunked request body with the trailers given, which it releases
    DLLLOCAL static BinaryNode* makeFinalBodyChunk(QoreHashNode* trailers, ExceptionSink* xsink);

    // Response dispatch
    DLLLOCAL QoreHashNode* dispatchResponse(ExceptionSink* xsink);
    //! Returns true if the connection is not used again after the complete response
    /** It is not when data follows the response on it: bytes that the socket has already read past the end of the
        response, or bytes that can be read now (RFC 9112 section 9.3: a connection is reused only if its data ends
        where the response ends); a response with no body (to HEAD, 204, 304) is checked as any other.  Nor is it
        after a 101 response, which ends HTTP/1.x on the connection, or when it failed or was closed locally.  Never
        blocks.  I/O thread only.
    */
    DLLLOCAL bool connectionEndsWithResponse();
    //! Delivers the response headers to the stream; returns true if they were delivered (a stream is active, and no
    //! exception was raised)
    DLLLOCAL bool dispatchStreamingHeaders(ExceptionSink* xsink);
    //! Takes the active request's action for a delivery of the I/O thread that does not end its response
    /** The caller holds stream_lock.  While the delivery is made, a cancel or a failure of the connection that ends the
        request hands its end to the I/O thread, which delivers it after the delivery with endIoDispatch() (qore#8552).

        @return the action with a reference for the delivery, or nullptr if no request is active
    */
    DLLLOCAL AbstractAsyncAction* takeIoDispatchActionLocked();
    //! Ends a delivery of the I/O thread made with takeIoDispatchActionLocked(), and delivers the end of the request
    //! that was handed to it during the delivery, if any (qore#8552)
    /** @return true if an end of the request was handed to the delivery (and delivered now)
    */
    DLLLOCAL bool endIoDispatch(ExceptionSink* xsink);
    DLLLOCAL void dispatchStreamingData(const BinaryNode* data, ExceptionSink* xsink);
    //! Delivers the end of the stream after the 101 response to a streamed request that asked for an upgrade
    /** A 101 response has no content (RFC 9110 section 15.2), and what follows it on the connection is the data of
        the new protocol, which the caller reads from the socket that it takes over: the stream ends with the 101
        header, so that its reader is not left waiting for a body that never comes (qore#7487).  The stream is not
        released, unlike in dispatchStreamingEnd(): the connection, in H1State::PROTOCOL_SWITCHED, belongs to the
        caller of the request, keeps its active stream, and is never given to another request.  I/O thread only.

        @since %Qore 3.0
    */
    DLLLOCAL void dispatchStreamingSwitchEnd(ExceptionSink* xsink);
    //! The last part of a response that is delivered with its end
    enum class LastPart : unsigned char {
        //! the last part was delivered before, or it was not known to be the last
        None,
        //! the header of a response that has no body (to HEAD, 204, 304)
        HeaderNoBody,
        //! the header of a response with a \c Content-Length of 0
        HeaderEmptyBody,
        //! the data that completes the \c Content-Length of the response
        Body,
    };

    //! Delivers the last part of the response, if any, and the end of the stream
    /** A connection that can carry another request is released before the last part is delivered, as the caller of the
        request then has the whole response and can send its next request (qore#9677).  I/O thread only.

        @param last the last part of the response, if it was not delivered yet
        @param data the data for LastPart::Body, and nullptr otherwise
    */
    DLLLOCAL QoreHashNode* dispatchStreamingEnd(ExceptionSink* xsink, LastPart last = LastPart::None,
            const BinaryNode* data = nullptr);
    //! Delivers the last part of the response while the stream still has the connection
    /** @return false if the delivery of the header raised an exception
    */
    DLLLOCAL bool dispatchLastPart(LastPart last, const BinaryNode* data, ExceptionSink* xsink);
    //! Returns the response header as it is delivered to a stream
    DLLLOCAL QoreHashNode* makeStreamingHeaders(int stream_id, ExceptionSink* xsink) const;
    DLLLOCAL void resetResponseState(ExceptionSink* xsink);

    DLLLOCAL void setError(const char* err, const char* desc, ExceptionSink* xsink, QoreValue arg = QoreValue());
    //! Records the exception that a step of the connect sequence raised in \a xsink as the error of the operation
    /** The steps that start the next operation of the connection (the TLS upgrade, which loads the CA certificates
        and the client certificate and key; the proxy CONNECT; the multiplexing) raise their failure in \a xsink,
        which the caller of the poll step does not record: the operation then closed without an error (qore#9329).
        The exception is cleared and recorded as the operation's error, as the failure of a step that is polled is.

        @param dflt_err the error code, if the exception has none
        @param dflt_desc the description, if the exception has none
        @param xsink the sink the step raised the failure in

        @return true if the step failed and the error was recorded, false if it did not fail
    */
    DLLLOCAL bool recordStartError(const char* dflt_err, const char* dflt_desc, ExceptionSink* xsink);

    //! Sets the error of the operation with additional keys for the error information hash; I/O thread only
    /** While the response is read after a failed send (@ref send_failure_pending), the send error is reported
        instead of the given one; see publishError() for the error itself.

        @param err the error code
        @param desc the error description
        @param extra additional keys for the error information hash; the keys are copied
        @param xsink for Qore-language exceptions
        @param arg the underlying exception argument, referenced into the error information hash when present
    */
    //! returns the extra error information of a request that was not written: \c request_sent is @ref False (qore#7278)
    DLLLOCAL static QoreHashNode* getUnsentRequestErrorInfo(ExceptionSink* xsink);

    DLLLOCAL void setError(const char* err, const char* desc, const QoreHashNode* extra, ExceptionSink* xsink,
        QoreValue arg = QoreValue());

    //! Publishes the error of the operation, closes it and notifies the pending stream; any thread
    /** The first error published is the one the operation keeps.  Unlike setError(), it never substitutes the error
        of a failed send, so cancelStream() can call it from the caller's thread.

        @param err the error code
        @param desc the error description
        @param extra additional keys for the error information hash; the keys are copied
        @param xsink for Qore-language exceptions
        @param arg the underlying exception argument, referenced into the error information hash when present

        @since %Qore 3.0
    */
    DLLLOCAL void publishError(const char* err, const char* desc, const QoreHashNode* extra, ExceptionSink* xsink,
        QoreValue arg = QoreValue());

    //! Fails the response if a response body of the given size exceeds the maximum response body size
    /** @param size the size of the response body in bytes
        @param desc what the size refers to, for the error message
        @param xsink exception sink

        @return 0 for OK, -1 if the body is too large (the error has been set)
    */
    DLLLOCAL int checkResponseBodySize(int64_t size, const char* desc, ExceptionSink* xsink);
    DLLLOCAL bool getStoredError(std::string& err, std::string& desc, ValueHolder& arg) const;
    //! fails the pending request with the given error; a non-NOTHING \a arg (borrowed) is the exception argument
    DLLLOCAL void notifyPendingStreams(const char* err, const char* desc, ExceptionSink* xsink,
        QoreValue arg = QoreValue());
    DLLLOCAL void fireReadyCallback(ExceptionSink* xsink);

    //! Arms the idle deadline (if not already armed) and annotates \a poll_info
    //! with a poll_timeout_ms hint so the I/O controller wakes continuePoll()
    //! when the deadline expires.  I/O thread only.  No-op if idle_timeout_us
    //! is <= 0 or \a poll_info is nullptr.
    DLLLOCAL QoreHashNode* armIdleDeadline(QoreHashNode* poll_info, ExceptionSink* xsink);

    //! Returns True if \a state is part of the connect phase (not yet ready for requests)
    DLLLOCAL static bool isConnectPhase(H1State state) {
        return state == H1State::CONNECTING || state == H1State::PROXY_SSL_UPGRADE
            || state == H1State::SSL_UPGRADE || state == H1State::PROXY_CONNECT_SEND
            || state == H1State::PROXY_CONNECT_RECV;
    }

    //! Arms the connect deadline on first use and fails the operation once it expires
    /** I/O thread only.  No-op unless the connection is in a connect-phase state and
        setConnectTimeout() supplied a positive timeout.

        @param xsink exception sink

        @return 0 to continue polling, -1 when the deadline has expired; in that case
        setError() has already recorded \c HTTP1-CONNECT-TIMEOUT, closed the socket and
        notified the pending stream
    */
    DLLLOCAL int checkConnectDeadline(ExceptionSink* xsink);

    //! Clamps \a poll_info's \c poll_timeout_ms so the I/O thread wakes at the connect deadline
    /** Clamps rather than overwrites: the connect operation publishes its own timers —
        the Happy Eyeballs stagger, the async resolver — that must keep firing on time.

        @param poll_info the poll info hash to annotate; may be @ref nullptr
        @param xsink exception sink

        @return \a poll_info, for use as a return-value wrapper
    */
    DLLLOCAL QoreHashNode* clampConnectDeadline(QoreHashNode* poll_info, ExceptionSink* xsink);

    //! Release the current inner operation
    DLLLOCAL void releaseCurrentOp(ExceptionSink* xsink);

    //! Sets @ref current_op with @ref op_lock held; the previous operation was released or moved by the caller
    DLLLOCAL void setCurrentOp(SocketPollOperationBase* op) {
        {
            AutoLocker al(op_lock);
            current_op = op;
        }
        current_op_recv_accounted = 0;
        if (!send_op) {
            current_send_op_accounted = 0;
        }
    }

    //! Sets @ref send_op with @ref op_lock held; the previous operation was released or moved by the caller
    DLLLOCAL void setSendOp(SocketPollOperationBase* op) {
        {
            AutoLocker al(op_lock);
            send_op = op;
        }
        current_send_op_accounted = 0;
    }

    //! Returns a new reference to @ref current_op, or nullptr; any thread
    DLLLOCAL SocketPollOperationBase* refCurrentOp() const;

    //! Returns a new reference to @ref send_op, or nullptr; any thread
    DLLLOCAL SocketPollOperationBase* refSendOp() const;

    //! Drives the concurrent buffered or chunked request-body send side (full-duplex).
    /** Sends as many queued request-body chunks as the socket will accept
        without blocking, creating/polling @ref send_op as needed.  Runs on the
        I/O thread alongside the response-receive machine.

        @param xsink exception sink
        @return the socket poll events the send side still wants
            (0 = nothing pending / idle / done, @ref SOCK_POLLOUT = a partial
            send needs the socket to become writable), or -1 on error (the
            error has already been surfaced via setError() or \a xsink)
    */
    DLLLOCAL int driveSendSide(ExceptionSink* xsink);

    //! Releases the concurrent request-body send operation
    DLLLOCAL void releaseSendOp(ExceptionSink* xsink);

    //! Tears down the full-duplex send state of the I/O thread (send op, sub-state)
    /** The queue and the trailers are taken when the request's stream is released, as they are those of the next request
        from then on (qore#9729)
    */
    DLLLOCAL void resetSendState(ExceptionSink* xsink);

    //! Convert binary body to string based on Content-Type charset
    DLLLOCAL QoreValue convertBodyEncoding(ExceptionSink* xsink);

    //! Resets per-request warning/usage timing fields (protected by stream_lock)
    DLLLOCAL void resetRequestTiming() {
        current_op_recv_accounted = 0;
        current_send_op_accounted = 0;
        AutoLocker al(stream_lock);
        req_send_start_us = 0;
        req_send_actual_bytes = 0;
        req_send_accounted_bytes = 0;
        req_send_recorded = false;
        req_send_completed = false;
        req_recv_start_us = 0;
        req_recv_bytes = 0;
        req_recv_accounted_bytes = 0;
        req_recv_accounted_us = 0;
        req_recv_last_us = 0;
        req_recv_recorded = false;
    }

    //! Initializes per-request timing when a request begins sending (protected by stream_lock)
    DLLLOCAL void startRequestTiming() {
        current_op_recv_accounted = 0;
        current_send_op_accounted = 0;
        AutoLocker al(stream_lock);
        req_send_start_us = q_get_monotonic_us();
        req_send_actual_bytes = 0;
        req_send_accounted_bytes = 0;
        req_send_recorded = false;
        req_send_completed = false;
        req_recv_start_us = 0;
        req_recv_bytes = 0;
        req_recv_accounted_bytes = 0;
        req_recv_accounted_us = 0;
        req_recv_last_us = 0;
        req_recv_recorded = false;
    }

    //! Marks the start of response reception under stream_lock
    DLLLOCAL void markRecvStart(bool reset_if_empty = false) {
        AutoLocker al(stream_lock);
        if (reset_if_empty) {
            if (req_recv_bytes == 0 && !req_recv_recorded) {
                req_recv_start_us = q_get_monotonic_us();
            }
        } else if (!req_recv_start_us) {
            req_recv_start_us = q_get_monotonic_us();
        }
    }

    //! Continues the current receive op under io_dispatching ownership, publishing incremental received bytes under
    //! stream_lock and settling any handed-off cancel/failure exactly once (I/O thread only)
    DLLLOCAL QoreHashNode* continueCurrentRecvOp(ExceptionSink* xsink, bool& ended_by_handoff);

    //! Continues a send op under io_dispatching ownership, publishing incremental wire bytes written under
    //! stream_lock and settling any handed-off cancel/failure exactly once (I/O thread only)
    DLLLOCAL QoreHashNode* continueCurrentSendOp(SocketPollOperationBase* op, ExceptionSink* xsink,
            bool& ended_by_handoff);

    //! Reserves and snapshots terminal send transfer stats under stream_lock (caller holds stream_lock)
    DLLLOCAL void snapshotTerminalSendLocked(bool mark_send_done, bool& should_record, int64_t& total_bytes,
            int64_t& acc_bytes, int64_t& dt, AbstractAsyncAction* act_for_phase);

    //! Reserves and snapshots terminal recv transfer stats under stream_lock (caller holds stream_lock)
    /** Suppresses spurious recv duration/warning when an in-flight upload failed/aborted before finishing
        (@ref req_send_completed is false) and zero response bytes were received.
    */
    DLLLOCAL void snapshotTerminalRecvLocked(bool& should_record, int64_t& total_bytes, int64_t& acc_bytes,
            int64_t& acc_us, int64_t& dt);

    //! Reserves both directions and snapshots uncredited actual send/recv deltas on cancellation (caller holds stream_lock)
    DLLLOCAL void takeCancelledUsageLocked(int64_t& send_bytes, int64_t& send_us,
            int64_t& recv_bytes, int64_t& recv_us);

    //! Flushes stats for a handed-off end and delivers it outside stream_lock; see QoreHandedOffEnd::deliver()
    DLLLOCAL void settleHandedOffEnd(QoreHandedOffEnd& end, bool send_ok, int64_t send_total, int64_t send_acc,
            int64_t send_dt, bool recv_ok, int64_t recv_total, int64_t recv_acc, int64_t recv_acc_us,
            int64_t recv_dt, int64_t cancel_send_b, int64_t cancel_send_us, int64_t cancel_recv_b,
            int64_t cancel_recv_us, ExceptionSink* xsink, QorePollStepReleaseErrors errors);

    //! Flushes request send timing/usage stats once to the client's event sink
    DLLLOCAL void flushRequestSendStats(HttpClientEventSink* sink, AbstractAsyncAction* action = nullptr,
            bool mark_send_done = true);

    //! Credits newly received streaming bytes incrementally to usage stats without emitting warnings
    DLLLOCAL void flushStreamingRecvChunkStats(HttpClientEventSink* sink);

    //! Flushes request receive timing/usage stats once to the client's event sink
    DLLLOCAL void flushRequestRecvStats(HttpClientEventSink* sink, std::atomic<bool>* recv_warn_flag = nullptr);

    //! I/O-thread cumulative wire bytes already published for current recv/send inner op
    int64_t current_op_recv_accounted = 0;
    int64_t current_send_op_accounted = 0;

    int64_t req_send_start_us = 0;
    int64_t req_send_actual_bytes = 0;
    int64_t req_send_accounted_bytes = 0;
    bool req_send_recorded = false;
    bool req_send_completed = false;
    int64_t req_recv_start_us = 0;
    int64_t req_recv_bytes = 0;
    int64_t req_recv_accounted_bytes = 0;
    int64_t req_recv_accounted_us = 0;
    int64_t req_recv_last_us = 0;
    bool req_recv_recorded = false;

    //! Check if Content-Type indicates a text-based body
};

DLLLOCAL QoreClass* initHttp1ClientPollOperationBaseClass(QoreNamespace& qorens);

#endif // _QORE_CLASS_HTTP1CLIENTPOLLOPERATIONBASE_H
