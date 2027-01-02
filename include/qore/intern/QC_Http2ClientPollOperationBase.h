/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QC_Http2ClientPollOperationBase.h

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

#ifndef _QORE_CLASS_HTTP2CLIENTPOLLOPERATIONBASE_H

#define _QORE_CLASS_HTTP2CLIENTPOLLOPERATIONBASE_H

#include "qore/intern/QC_SocketPollOperationBase.h"
#include "qore/intern/QC_SocketPollOperation.h"
#include "qore/intern/QorePollOperationValues.h"
#include "qore/intern/AsyncCompletionAction.h"
#include "qore/intern/HttpClientIdleCheck.h"
#include "qore/intern/QC_AbstractHttpPollConnection.h"
#include "qore/intern/AbstractHttpPollConnectionLink.h"
#include "qore/intern/RSet.h"
#include "qore/intern/QoreConsumeHook.h"
#include "qore/intern/QoreSocketObjectPrivate.h"

#include <algorithm>
#include <atomic>
#include <string>
#include <unordered_map>
#include <vector>
#include <algorithm>

class HttpClientEventSink;

//! C++ base for Http2ClientPollOperation providing SocketPollOperationBase fast path
/** This class implements the HTTP/2 client poll state machine (connecting,
    ssl_upgrade, proxy_connect_send, proxy_connect_recv, reading, wait_read,
    closed) entirely in C++, enabling the AsyncIoController to use the direct
    C++ continuePoll() fast path instead of evalMethod().

    The inner operations handle TCP connect, SSL upgrade, proxy CONNECT tunnel,
    and HTTP/2 multiplexed frame I/O (via nghttp2). This class manages the
    application-level state: state transitions, stream actions, response
    dispatch, connection readiness, and error handling.

    Thread safety: continuePoll() runs on the I/O thread. submitRequest() runs
    on application threads. Shared state is protected by stream_lock, but the
    lock is never held while submitRequest() waits for controller-backed socket
    work to finish.

    @since %Qore 3.0
*/
class DLLLOCAL Http2ClientPollOperationPriv : public SocketPollOperationBase, public QorePollOperationValues {
public:
    //! HTTP/2 client connection states
    enum class H2State {
        CONNECTING,
        PROXY_SSL_UPGRADE,  //!< TLS handshake with an HTTPS proxy
        SSL_UPGRADE,
        PROXY_CONNECT_SEND,
        PROXY_CONNECT_RECV,
        READING,
        WAIT_READ,
        CLOSED
    };

    //! Creates the poll operation with an initial TCP connect operation
    /** @param self the QoreObject wrapping this private data
        @param sock the TCP socket (referenced by caller, ownership transferred)
        @param connect_op the initial connect operation (referenced by caller, ownership transferred)
        @param ssl_required whether SSL/TLS is required for this connection
        @param proxy_tunnel whether a proxy CONNECT tunnel is needed (HTTPS through proxy)
        @param target_host the target hostname (for :authority pseudo-header and CONNECT)
        @param target_port the target port number
    */
    DLLLOCAL Http2ClientPollOperationPriv(QoreObject* self, QoreSocketObject* sock,
            SocketPollOperationBase* connect_op, bool ssl_required, bool proxy_tunnel,
            std::string target_host, int target_port,
            AbstractHttpPollConnectionPriv* connection_priv, bool proxy_ssl = false);

    //! Creates the poll operation by adopting an already-connected and
    //! TLS-handshook socket (ALPN has already confirmed "h2").
    /** Used by @ref NegotiatingConnectionPollOp after per-connect ALPN
        negotiation selected HTTP/2.  The priv starts in
        @ref H2State::CONNECTING with no @c current_op; the connection
        class must call @ref initAdoptedMultiplex after @ref setSelf to
        install the multiplex inner op, transition to
        @ref H2State::READING, and fire the ready callback.

        Always implies @c ssl_required=true and no proxy tunnel — per
        the design doc §5.1, @ref HttpClientProtocol::NEGOTIATE only
        applies to TLS connections.

        @param self the QoreObject wrapping this private data (may be
            nullptr; set later via @ref setSelf)
        @param sock the already-connected (and SSL-handshook) socket
            (ref'd by caller, ownership transferred)
        @param target_host target hostname (for <tt>:authority</tt> pseudo-header)
        @param target_port target TCP port
        @param connection_priv the owning C++ connection priv

        @since %Qore 3.0
    */
    DLLLOCAL Http2ClientPollOperationPriv(QoreObject* self, QoreSocketObject* sock,
            std::string target_host, int target_port,
            AbstractHttpPollConnectionPriv* connection_priv);

    //! Installs the HTTP/2 multiplex inner op on an adopt-socket-constructed
    //! poll op and transitions to READING + ready.
    /** Must be called after @ref setSelf and before the poll op is
        submitted to the I/O controller.  Only valid on instances created
        via the adopt-socket constructor.

        @param xsink exception sink

        @since %Qore 3.0
    */
    DLLLOCAL void initAdoptedMultiplex(ExceptionSink* xsink);

    DLLLOCAL virtual ~Http2ClientPollOperationPriv();

    //! Cuts the link to the connection.
    /** Called by @ref Http2ClientConnection::closeConnection BEFORE the
        synchronous cancel() call.  After this returns, any concurrent or
        subsequent abort() on the I/O thread finds no connection through the
        link and skips the setClosed() call, so the connection that is being
        closed is not marked closed again by the operation.

        The link belongs to the connection, so cutting it cuts it for every operation that shares the connection
        (internal connections have one operation each; only a Qore-level AbstractHttpPollConnection can be given to
        several).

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

        @param xsink for exceptions releasing the connection

        @since %Qore 3.0
    */
    DLLLOCAL void closeConnectionPriv(ExceptionSink* xsink);

    // --- SocketPollOperationBase overrides ---

    DLLLOCAL bool goalReached() const override {
        return false;  // long-running multiplexed operation
    }

    DLLLOCAL QoreHashNode* continuePoll(ExceptionSink* xsink) override;
    DLLLOCAL void abort(ExceptionSink* xsink) override;
    //! Fails the requests in progress if the controller ended the operation with an error of its own (qore#9096)
    DLLLOCAL bool handleCompletion(bool canceled, const QoreHashNode* ex_hash, ExceptionSink* xsink) override;
    DLLLOCAL QoreValue getOutput() const override;

    // --- Stream management (called from Qore app thread) ---

    //! Submits an HTTP/2 request with headers and optional body
    /** Builds pseudo-headers, reserves capacity under stream_lock, submits via
        the controller-backed socket path, registers the completion action, and
        then wakes the I/O thread.

        @param method HTTP method (GET, POST, etc.)
        @param path request path (empty defaults to "/")
        @param user_headers optional user-provided headers (may include pseudo-headers)
        @param body request body pointer (or nullptr)
        @param body_len request body length
        @param streaming if true, submit without END_STREAM for bidirectional streaming
        @param action completion action — ownership transferred on success, deref'd on failure
        @param max_streams maximum concurrent streams (0 = unlimited)
        @param xsink exception sink
        @return stream ID on success, -1 on failure
    */
    DLLLOCAL int64_t submitRequest(const char* method, const char* path,
        const QoreHashNode* user_headers, const void* body, size_t body_len,
        bool streaming, AbstractAsyncAction* action, int max_streams,
        ExceptionSink* xsink);

    //! Cancel a stream: removes and notifies the action
    /** @param stream_id the HTTP/2 stream ID
        @param xsink for exception handling
        @return true if the stream was found and cancelled, or if its response had completed while this side of the
        stream is still open (it must then still be reset with RST_STREAM; qore#7443)
    */
    DLLLOCAL bool cancelStream(int64_t stream_id, ExceptionSink* xsink);

    //! Send data on an existing stream
    /** @param stream_id the HTTP/2 stream ID
        @param data the data to send
        @param end_stream if true, signals end of stream
        @param xsink for exception handling
    */
    DLLLOCAL void sendStreamData(int64_t stream_id, const BinaryNode* data,
        bool end_stream, ExceptionSink* xsink);

    //! Records on the stream's frame state that the application sends its close frame itself; see
    //! ChannelAction::markFrameStateCloseSent()
    DLLLOCAL int markFrameStateCloseSent(int32_t stream_id, ExceptionSink* xsink);

    //! Installs a WebSocket frame-state decoder on a CONNECT stream's action
    /** Attaches a WebSocketStreamFrameState to the ChannelAction already
        registered for @a stream_id.  After this call, body bytes from H2
        DATA chunks dispatched by the I/O thread are fed into the decoder
        (in pure C++) and the resulting typed frame hashes are pushed to
        @a msg_queue; raw response hashes no longer flow through the
        handle's Channel.

        The install is race-free: the ChannelAction's per-action mutex
        serialises the install against all execute()/complete()/executeError()
        calls, and the install itself drains any items already buffered in
        the channel into the decoder BEFORE publishing the frame state.  No
        caller-side residual drain is required.

        @param stream_id    the H2 stream ID to upgrade
        @param msg_queue    Queue for typed frame hash delivery (ref transferred)
        @param initial      optional already-consumed response item whose body
                            bytes are fed to the decoder before the drain
        @param xsink        exception sink (raises HTTPCLIENT-STREAM-CLOSED if
                            the stream is not found or already complete)

        @since %Qore 3.0
    */
    DLLLOCAL void installFrameState(int32_t stream_id, Queue* msg_queue,
        QoreValue initial, int64_t max_message_size, ExceptionSink* xsink);

    //! Installs an SSE parser on an active ChannelAction stream
    DLLLOCAL void installSseState(int32_t stream_id, Queue* queue,
        QoreEventNotifier* notifier, QoreObject* notifier_obj, QoreValue initial,
        ExceptionSink* xsink, bool aws_event_stream = false, int64 max_event_size = 0);

    //! Returns the monotonic timestamp (microseconds) of the last data received on a stream, or 0 if none
    DLLLOCAL int64_t getStreamLastDataUs(int32_t stream_id);

    //! Checks if a stream had no data to read for an idle period; see HttpClientIdleCheck::check() (qore#10349)
    /** @param stream_id the stream
        @param since_us the monotonic time (microseconds) of the last activity that the caller knows of
        @param idle_us the idle period in microseconds
    */
    DLLLOCAL HttpClientIdleCheck::Result checkStreamIdle(int32_t stream_id, int64_t since_us, int64_t idle_us);

    //! Asks for a read pass, whose end \a waiter is told; the caller wakes the connection's I/O thread
    DLLLOCAL void requestReadPass(const std::shared_ptr<HttpClientReadPassWaiter>& waiter) {
        idle_check.requestPass(waiter);
    }

    // --- Accessors ---

    DLLLOCAL bool isClosed() const {
        return h2_state.load(std::memory_order_acquire) == H2State::CLOSED;
    }

    DLLLOCAL bool isReady() const {
        H2State s = h2_state.load(std::memory_order_acquire);
        return (s == H2State::READING || s == H2State::WAIT_READ)
            && h2_confirmed.load(std::memory_order_acquire);
    }

    //! Sets the state unless the operation was closed meanwhile; returns false if it was closed
    /** H2State::CLOSED is final.  abort() runs on any thread (the Qore-level abort() method, a connection close or
        cancel from the caller's thread) and stores H2State::CLOSED without the locks of the I/O thread, which checks
        the state and then sets the next one; a close between the check and the store must not be undone, or the
        closed connection would look ready again, take requests and never be closed by the I/O controller.  So every
        state other than H2State::CLOSED is set with a compare-exchange that never replaces it.

        @param s the new state, not H2State::CLOSED
        @param site where the state is set, for the debug hook (see PollStateCloseHook), or nullptr for a site where
        the hook cannot close the operation (e.g. with a lock held that abort() takes)
    */
    DLLLOCAL bool setStateUnlessClosed(H2State s, const char* site);

    //! Can be called from any thread: the error is set by the I/O thread under the stream lock
    DLLLOCAL bool hasError() const {
        AutoLocker al(stream_lock);
        return error_info != nullptr;
    }

    DLLLOCAL QoreHashNode* getErrorInfo() const {
        AutoLocker al(stream_lock);
        if (error_info) {
            error_info->ref();
        }
        return error_info;
    }

    DLLLOCAL int getActiveStreamCount() const {
        AutoLocker al(stream_lock);
        return active_stream_count;
    }

    //! Sets the proactive idle timeout for this connection (microseconds).
    /** When the connection has no active streams for this duration,
        handleReading() will close it proactively — matching nginx's upstream
        keepalive_timeout behavior.  Defense-in-depth against peers that never
        close idle connections.

        @param timeout_us timeout in microseconds; <= 0 disables proactive timeout
    */
    //! Sets the maximum size in bytes of a response body received into memory; <= 0 means no limit
    /** The session reads the value from the socket when response data arrives; see
        qore_socket_private::max_response_body_size
    */
    //! Sets the value of the Proxy-Authorization header sent to the HTTP proxy
    /** The header is sent with the CONNECT request of a tunnel through the proxy, and with each request of a plain
        HTTP connection through the proxy; it is never sent through a tunnel to the target server

        @since %Qore 3.0
    */
    DLLLOCAL void setProxyAuthorization(std::string value) {
        proxy_authorization = std::move(value);
    }

    DLLLOCAL void setMaxResponseBodySize(int64_t max_size) {
        if (sock_obj) {
            qore_socket_object_private(sock_obj).setMaxResponseBodySize(max_size);
        }
    }

    //! Releases the records that the session keeps for a stream that the caller is done with
    /** Application threads; see Http2Session::releaseStream()
    */
    DLLLOCAL void releaseStream(int32_t stream_id) {
        if (sock_obj) {
            qore_socket_object_private(sock_obj).releaseHttp2Stream(stream_id);
        }
    }

    //! Returns a description of the state of a stream, for the error of a request whose wait timed out (qore#7826)
    /** Application threads; see Http2Session::describeStream(); empty without a socket or an HTTP/2 session
    */
    DLLLOCAL std::string describeStream(int32_t stream_id) const {
        return sock_obj ? qore_socket_object_private(sock_obj).describeHttp2Stream(stream_id) : std::string();
    }

    //! Returns the time in microseconds since data was last received on the connection, or -1 if none was received
    /** Can be called from any thread
    */
    DLLLOCAL int64_t getDataIdleUs() const {
        return sock_obj ? qore_socket_object_private(sock_obj).getDataIdleUs() : -1;
    }

    //! Sets the encoding assumed for text response bodies whose encoding is not determined otherwise
    /** The session reads the value from the socket when a response is complete; see
        qore_socket_private::http_assumed_encoding

        @param enc the assumed encoding; nullptr means ISO-8859-1
    */
    DLLLOCAL void setAssumedEncoding(const QoreEncoding* enc) {
        if (sock_obj) {
            qore_socket_object_private(sock_obj).setHttpAssumedEncoding(enc);
        }
    }

    //! Sets whether a whole text response body is decoded to a string
    /** The session reads the value from the socket when a response is complete; see
        qore_socket_private::http_decode_body

        @param decode if false, bodies are returned as received
    */
    DLLLOCAL void setDecodeBody(bool decode) {
        if (sock_obj) {
            qore_socket_object_private(sock_obj).setHttpDecodeBody(decode);
        }
    }

    //! Sets the idle timeout; one that is shorter also applies to an idle period that has started
    /** The connections of a retired manager get a timeout of a microsecond: a connection that is idle, except that a
        request body is still sent on it, has its deadline already, and would stay open for the earlier timeout
        otherwise (qore#9919)
    */
    DLLLOCAL void setIdleTimeout(int64_t timeout_us);

    //! Sets the connect-phase timeout for this connection (microseconds)
    /** Bounds the time the connection may spend establishing itself — TCP connect,
        TLS handshake (including ALPN) and proxy \c CONNECT tunnel — independently of
        the caller's request budget.  Without it a stalled connect (a black-holed route
        gives no OS-level feedback until the kernel's own SYN retry budget runs out,
        which is minutes) is bounded only by the request timeout and surfaces as an
        opaque \c HTTPCLIENT-TIMEOUT instead of a diagnosable connect-phase error.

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

    //! Sets the connect timeout and an already armed connect deadline; call before the operation is submitted
    /** Used by a connection that continues the connect phase of another operation, such as ALPN negotiation, and
        keeps its deadline

        @param timeout_us the connect timeout in microseconds, reported when the deadline expires
        @param deadline_us the monotonic deadline (see q_get_monotonic_us())

        @since %Qore 3.0
    */
    DLLLOCAL void setConnectDeadline(int64_t timeout_us, int64_t deadline_us) {
        connect_timeout_us = timeout_us;
        connect_deadline_us = deadline_us;
    }

    //! Sets the keepalive ping interval (microseconds, -1 = disabled)
    /** When positive, an HTTP/2 PING frame is submitted when the connection
        has been idle (no active streams) for this long.  nghttp2 handles the
        PING ACK automatically; if the connection is dead, the next recv()
        fails and existing error handling evicts it.
        @param interval_us ping interval in microseconds (-1 = disabled)
        @since %Qore 3.0
    */
    DLLLOCAL void setPingInterval(int64_t interval_us) {
        ping_interval_us = interval_us;
    }

    //! Returns the raw connection priv pointer (for I/O-thread calls)
    //! Returns the event sink of the request on a stream with a new reference, or nullptr if it has none
    /** The sink reports the protocol events of the request to the event queue of the client that issued
        it; it is attached to the request's completion action, because the connection is shared between
        requests.  I/O thread only.
    */
    DLLLOCAL HttpClientEventSink* getReferencedEventSink(int32_t stream_id) const;

    //! Get the socket object (returns a referenced QoreObject*)
    DLLLOCAL QoreObject* getReferencedSocket() const {
        if (self) {
            ExceptionSink xsink;
            return getReferencedSocketObject(&xsink);
        }
        return nullptr;
    }

    //! Information for a registered CONNECT stream queue
    struct StreamQueueInfo {
        Queue* queue;                       //!< ref'd Queue for data delivery
        QoreObject* queue_obj;              //!< ref'd QoreObject wrapping queue (for DGC)
        QoreEventNotifier* notifier;        //!< ref'd EventNotifier for wake-up, or nullptr
        QoreObject* notifier_obj;           //!< ref'd QoreObject wrapping notifier, or nullptr
        //! True if the stream's data is decoded by a frame state that writes to the queue (see installFrameState())
        /** The frame state gets the stream's data through the stream's action and ends its output itself, so the
            raw data is not read for the queue; the registration only notifies the stream's listener
        */
        bool frame_state = false;
        //! Data taken from the stream that the queue, which is bounded and was full, has not taken yet (owned)
        /** Pushed first when the queue has room (issue #5859); the rest of the stream's data stays in the stream until
            then, without stream credit (this chunk was credited when it was taken)
        */
        BinaryNode* pending = nullptr;
        //! Told when the queue has room again; added to the queue when it is first found full (issue #5859)
        std::shared_ptr<QoreQueueRoomListener> room;
    };

    //! Registers a Queue (and optional EventNotifier) for a CONNECT stream
    /** Called from the Qore wrapper when dispatching an extended CONNECT handler.
        The Queue is used for non-blocking data delivery from the I/O thread.

        @param stream_id the HTTP/2 stream ID
        @param queue the Queue for data delivery (ref transferred)
        @param queue_obj the QoreObject wrapping queue (ref transferred)
        @param notifier optional EventNotifier for wake-up (ref transferred), or nullptr
        @param notifier_obj optional QoreObject wrapping notifier (ref transferred), or nullptr
    */
    DLLLOCAL void registerStreamQueue(int32_t stream_id, Queue* queue, QoreObject* queue_obj,
        QoreEventNotifier* notifier, QoreObject* notifier_obj);

    //! Returns and clears the list of stream IDs that had data drained
    /** Called by the controller after continuePoll() returns, and after an abort() that it calls. For each
        stream ID, the controller dispatches onStreamData() to the worker pool.

        Takes sq_lock: the list is also changed by notifyPendingStreams() on the thread that calls abort(), which can
        be any thread (issue #7699).
    */
    DLLLOCAL std::vector<int32_t> getAndClearDataReadyStreams() {
        std::vector<int32_t> result;
        AutoLocker al(sq_lock);
        result.swap(data_ready_streams);
        return result;
    }

    //! Drains all registered stream queues after a read poll cycle
    /** Reads all available data from each registered stream's per-stream buffer
        and pushes it to the corresponding Queue.  When a stream is closed, a
        NOTHING sentinel is pushed and the registration is removed; when its connection is closed (an abort() on
        another thread), the failure of the connection is pushed instead (pushStreamFailureMarker(), issue #7699).
        The queue of a frame state (installFrameState()) gets the end of a closed stream from the frame state: its
        registration adds none, and is removed once the end has been dispatched to the stream's action (issue
        #8105).

        @param xsink exception sink
    */
    DLLLOCAL void drainStreamQueues(ExceptionSink* xsink);

    //! The part of drainStreamQueues() made with stream_queues_lock held
    /** @param released receives the registrations given up, which the caller releases after the lock
        @param xsink exception sink
    */
    DLLLOCAL void drainStreamQueuesLocked(std::vector<StreamQueueInfo>& released, ExceptionSink* xsink);

    //! Returns true if the stream still has an action, whose end has then not been dispatched yet
    /** Takes stream_lock, after stream_queues_lock when the drain calls it (see stream_queues_lock)
    */
    DLLLOCAL bool hasStreamAction(int32_t stream_id) const;

    //! Releases the references of registrations taken out of stream_queues; called without stream_queues_lock
    DLLLOCAL static void releaseStreamQueueInfos(std::vector<StreamQueueInfo>& infos, ExceptionSink* xsink);

    //! Marks this object for registrations given up with stream_queues_lock held; see RObject::edgesRemoved()
    DLLLOCAL void markStreamQueuesRemoved();

    //! Pushes the failure of the connection to a stream's queue, and notifies its notifier
    /** The marker is a hash with \c error and \c end_stream set; it is pushed even if the queue is full, and a
        queue that refuses it has its error for its consumer already.  Pushed for the registrations that
        clearStreamQueues() takes away, and by the drain for a stream whose connection is closed (issue #7699).
    */
    DLLLOCAL static void pushStreamFailureMarker(StreamQueueInfo& info, ExceptionSink* xsink);

#ifdef DEBUG
    //! Holds the drain at the check of a stream's end when the dbg_h2_client_hold_drain_stream_end() hook is armed
    DLLLOCAL static void dbgHoldDrainStreamEnd();

    //! Lets a drain held by dbgHoldDrainStreamEnd() go on; called by abort() once it has closed the connection
    DLLLOCAL static void dbgReleaseDrainStreamEnd();
#endif

    //! Clears all stream queue registrations (called in abort/cleanup)
    /** Pushes the failure of the connection to all queues (pushStreamFailureMarker()), notifies all EventNotifiers,
        and derefs all queue/notifier objects.

        @param xsink exception sink
    */
    DLLLOCAL void clearStreamQueues(ExceptionSink* xsink);

    //! Cleanup all referenced objects (must be called before destructor)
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

    //! Custom cycle scanner for stream_queues / pending_stream_registrations
    //! QoreObject refs that live in C++ containers invisible to the normal
    //! data/cdmap scan.
    /** Walks @ref stream_queues and @ref pending_stream_registrations
        and reports each ref'd @c queue_obj / @c notifier_obj via
        @c RObject::scanCheck().  Uses @c trylock on both @c stream_queues_lock
        and @c sq_lock and returns false on contention — mirrors the
        non-blocking pattern of @ref qore_queue_private::scanMembers (a
        deadlock or a blocking wait here would freeze cycle detection).

        @param obj the @c RObject wrapping this private data (i.e. the
            Qore @c Http2ClientPollOperation object)
        @param rsh the scanner helper
        @return @c true if a lock error forces the scan transaction to
            be aborted (per the scanCheck contract)

        @since %Qore 3.0
    */
    DLLLOCAL bool scanMembers(RObject& obj, RSetHelper& rsh);

protected:
    DLLLOCAL const char* getStateImpl() const override;

private:
    //! Current inner poll operation (ref'd) — changes during state transitions
    SocketPollOperationBase* current_op;

    //! Protects current_op replacement against concurrent close()/abort()
    mutable QoreThreadLock op_lock;

    //! The socket object (ref'd by us — separate from inner op's ref)
    QoreSocketObject* sock_obj;

    //! tells idle streams from those whose data was not read yet
    HttpClientIdleCheck idle_check;
    // Credentials for the target TLS handshake belong to this operation, not to its publicly accessible socket.
    SimpleRefHolder<QoreSSLCertificate> client_cert;
    SimpleRefHolder<QoreSSLPrivateKey> client_pk;
    int64 credential_connection_id = -1;

    //! Connection state (atomic for lock-free reads from app threads)
    std::atomic<H2State> h2_state{H2State::CONNECTING};
    //! true after an error of the I/O controller itself: the controller decides whether the socket is closed
    /** The descriptor that the operation waited for may have been replaced; the new one is not the operation's
    */
    std::atomic<bool> controller_error{false};

    //! True once the peer's SETTINGS frame has been processed; the connection is ready from then on
    std::atomic<bool> h2_confirmed{false};

    //! True once the peer's GOAWAY frame has been seen and the connection marked draining (I/O thread only)
    bool goaway_seen = false;

    //! Whether SSL/TLS is required
    bool ssl_required;

    //! True when HTTPS target through proxy (requires CONNECT tunnel)
    bool proxy_tunnel;

    //! True when the connection to the proxy uses TLS (an HTTPS proxy)
    bool proxy_ssl = false;

    //! Target host for :authority pseudo-header and proxy CONNECT
    std::string target_host;

    //! The value of the Proxy-Authorization header sent with a proxy CONNECT request, if any
    std::string proxy_authorization;

    //! Target port
    int target_port;

    //! Consecutive empty reads counter
    int empty_read_count = 0;

    //! Set when a stream callback was dispatched during the current continuePoll
    bool response_dispatched = false;

    // --- Shared data (under stream_lock) ---

    mutable QoreThreadLock stream_lock;

    //! Serializes multiplex reads against submitRequest's stream-id registration window
    mutable QoreThreadLock submission_lock;

    //! Set by a read pass that found submission_lock held: submitRequest() wakes the operation once it has released
    //! the lock, so that the pass runs again (issue #5839)
    std::atomic<bool> read_pass_skipped{false};

    //! Stream completion actions: stream_id string -> ref'd action
    /** Actions are pure C++ (no Qore interpreter) — execute/executeError
        are called directly on the I/O thread without execValue().
    */
    std::unordered_map<std::string, AbstractAsyncAction*> stream_actions;

    //! Per-stream transfer timing for socket warning / usage accounting (protected by stream_lock)
    struct StreamTiming {
        int64_t send_start_us = 0;
        int64_t send_done_us = 0;
        int64_t header_bytes = 0;
        int64_t send_bytes = 0;
        bool send_recorded = false;
        bool is_streaming_send = false;
        bool is_connect = false;
        bool connect_headers_done = false;
        int64_t recv_start_us = 0;
        int64_t recv_bytes = 0;
        int64_t recv_accounted_bytes = 0;
        int64_t recv_accounted_us = 0;
        int64_t recv_last_us = 0;
    };
    std::unordered_map<std::string, StreamTiming> stream_timings;

    //! Syncs socket-flushed client request send progress from Http2Session into stream_timings (I/O thread)
    DLLLOCAL void syncClientSendProgress(ExceptionSink* xsink);

    //! Completed raw streaming actions kept briefly for post-header parser install
    std::unordered_map<std::string, ChannelAction*> completed_channel_actions;

    //! The deliveries of the I/O thread that do not end their request's response, by stream ID (qore#8552)
    /** handleReading() delivers a part of a response outside stream_lock; while it does, the request's entry is here,
        and a cancel or a failure of the connection that ends the request hands its end to the entry instead of
        delivering it, for the I/O thread to deliver after the part (see endIoDispatch())
    */
    std::unordered_map<std::string, QoreHandedOffEnd> io_dispatch;

    int active_stream_count = 0;

    //! Error info (ref'd or nullptr)
    QoreHashNode* error_info = nullptr;

    //! The weak link to the connection C++ priv (qore#9092): the connection clears it when it is destroyed, and a use
    //! takes a reference of the connection from it; released in cleanup()
    AbstractHttpPollConnectionLink* connection_link = nullptr;

    //! Lock protecting pending_stream_registrations (app→I/O command queue), notify_streams and data_ready_streams
    /** Separate from stream_lock to avoid lock-ordering inversion with the
        H2 session mutex.  Never held during I/O operations.  Taken after stream_queues_lock, never before it.
    */
    mutable QoreThreadLock sq_lock;

    //! Pending stream queue registrations from app threads (under sq_lock)
    /** App threads push here; I/O thread drains at the start of
        drainStreamQueues().  Follows the nginx pattern: all mutable
        connection state is owned by the event loop thread.
    */
    std::vector<std::pair<int32_t, StreamQueueInfo>> pending_stream_registrations;

    //! The streams whose listeners are notified when the connection fails (under sq_lock; issue #7695)
    /** A stream is added when its queue is registered (registerStreamQueue()), as every listener of a stream
        (WebSocket over HTTP/2) registers its queue, and removed when its registration ends with the end of the
        stream (drainStreamQueuesLocked()) or when the failure of the connection notifies it
        (notifyPendingStreams()).  It is kept when clearStreamQueues() takes the registrations away, as a close of
        the connection does before it fails the connection's streams.  Only these streams are given to the
        controller for an onStreamData() notification when the connection fails: a stream without a listener (an SSE
        or other streaming response that its reader reads from the stream's channel) has none to notify, and the
        operation of a connection whose streams have no listeners (an HTTPClient connection) has no onStreamData()
        method.
    */
    std::vector<int32_t> notify_streams;

    //! Guards stream_queues
    /** The I/O thread changes stream_queues, but other threads read it: the collector's scanner (scanMembers())
        from any thread that scans this object, and clearStreamQueues() from abort() and cleanup().  The I/O thread
        holds the lock while it changes or iterates the map, and the scanner only tries it.  Taken before sq_lock,
        stream_lock (hasStreamAction()) and the locks of the queues the I/O thread pushes to and of the HTTP/2
        session it reads; no code takes it while holding one of those.
    */
    mutable QoreThreadLock stream_queues_lock;

    //! Registered stream queues (under stream_queues_lock)
    // keyed by stream ID (std::hash): bounded by the streams that the session may have open (qore#7750)
    std::unordered_map<int32_t, StreamQueueInfo> stream_queues;

    //! Set when a stream queue that was full has room again, cleared when the queues are drained (issue #5859)
    /** A wake-up of the I/O thread that finds the submission lock taken does not drain the queues; the thread that
        took it wakes the I/O thread again after it if this is still set (see submitRequest())
    */
    std::shared_ptr<std::atomic<bool>> stream_queue_room = std::make_shared<std::atomic<bool>>(false);

    //! Returns the room listener of a stream queue, which wakes the I/O thread (issue #5859)
    DLLLOCAL std::shared_ptr<QoreQueueRoomListener> makeStreamQueueRoomListener();

    //! Pushes data taken from a stream to its queue without waiting (issue #5859)
    /** @param data the data, whose reference is taken in every case: kept in @p info as pending data if the queue
        is full

        @return 0 if pushed, 1 if the queue is full (the data is pending), -1 if the queue refused it (deleted, or in
        an error state; the data is released)
    */
    DLLLOCAL int pushStreamQueueData(int32_t stream_id, StreamQueueInfo& info, BinaryNode* data);

    //! Stream IDs whose listeners the controller notifies with onStreamData() (under sq_lock; issue #7699)
    /** Added to by the I/O thread when it reads data for a stream with a listener (handleReading(),
        drainStreamQueuesLocked()), and by notifyPendingStreams() for the streams that the failure of the connection
        ended, which runs on the thread that calls abort(): any thread, as the Qore-level abort() can be called while
        the I/O thread runs the operation.  Taken by the controller with getAndClearDataReadyStreams().
    */
    std::vector<int32_t> data_ready_streams;

    //! Adds a stream to data_ready_streams unless it is listed already; the caller holds sq_lock
    DLLLOCAL void addDataReadyStreamLocked(int32_t stream_id) {
        if (std::find(data_ready_streams.begin(), data_ready_streams.end(), stream_id) == data_ready_streams.end()) {
            data_ready_streams.push_back(stream_id);
        }
    }

    // --- I/O-thread-only data (no lock needed) ---

    //! Proactive idle timeout (microseconds); -1 = no proactive timeout
    /** Set by setIdleTimeout() after construction from the connection manager.
        When active_stream_count is 0 for this many microseconds, handleReading()
        closes the connection proactively with HTTP2-IDLE-TIMEOUT.  Mirrors
        nginx's upstream keepalive_timeout.  I/O thread only.
    */
    // atomic: setIdleTimeout() is called from the thread configuring the connection while
    // the I/O thread reads it to arm the idle deadline
    std::atomic<int64_t> idle_timeout_us{-1};

    //! Deadline for the current idle period (epoch us); 0 = not yet armed
    /** Armed on the first handleReading() cycle that observes
        active_stream_count == 0; cleared whenever active_stream_count > 0 so
        the next idle period starts fresh.  Guarded by stream_lock, as a shorter
        timeout set by another thread also shortens it.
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
        connection is multiplexing.  Monotonic, so a realtime clock adjustment cannot
        collapse or extend it.  I/O thread only.
    */
    int64_t connect_deadline_us = 0;

    //! Keepalive ping interval (microseconds); -1 = disabled
    /** When positive and active_stream_count == 0, a PING frame is
        submitted every ping_interval_us to probe connection liveness.
        nghttp2 handles PING ACK automatically.  I/O thread only.
    */
    int64_t ping_interval_us = -1;

    //! Timestamp of last PING sent (epoch us); 0 = none sent
    int64_t last_ping_sent_us = 0;

    //! Number of interim (1xx other than 101) responses of the proxy to CONNECT received; I/O thread only
    /** @since %Qore 3.0
    */
    int proxy_interim_response_count = 0;

    static constexpr int MAX_DRAIN_ITERATIONS = 100;
    static constexpr int MAX_EMPTY_READS = 100;
    static constexpr int H2C_PROBE_MAX_EMPTY_READS = 5;
    //! Maximum number of interim responses of the proxy accepted before its final response to CONNECT
    /** The same limit as that of the HTTP/1.x client; each one is read with the size limit of a response header.
    */
    static constexpr int MAX_PROXY_INTERIM_RESPONSES = QORE_HTTP_MAX_INTERIM_RESPONSES;

    // --- Internal methods (I/O thread only) ---

    DLLLOCAL QoreHashNode* handleConnecting(ExceptionSink* xsink);
    DLLLOCAL QoreHashNode* handleSslUpgrade(ExceptionSink* xsink);
    DLLLOCAL QoreHashNode* handleProxySslUpgrade(ExceptionSink* xsink);
    DLLLOCAL QoreHashNode* handleProxyConnectSend(ExceptionSink* xsink);
    DLLLOCAL QoreHashNode* handleProxyConnectRecv(ExceptionSink* xsink);
    DLLLOCAL QoreHashNode* handleReading(ExceptionSink* xsink);

    //! Applies the proactive idle-timeout policy to a handleReading return value.
    /** If no idle timeout is configured or h2c is not yet confirmed, this is a
        no-op and returns \a poll_info unchanged.  Otherwise:
          - If any streams are active, clears the idle deadline and returns
            \a poll_info unchanged.
          - On the first idle cycle, arms the deadline to \c now + idle_timeout_us
            and annotates \a poll_info with a \c poll_timeout_ms so the
            controller wakes continuePoll() when the deadline expires.
          - On subsequent idle cycles, if the deadline has elapsed, calls
            \c setError("HTTP2-IDLE-TIMEOUT", ...), derefs \a poll_info, and
            returns \c nullptr so the caller exits continuePoll cleanly.

        All decision-making runs under \c stream_lock in one critical section to
        avoid a TOCTOU race with an app-thread submit.  Mirrors nginx's
        upstream keepalive_timeout with a per-connection timer.

        @param poll_info the poll_info hash about to be returned from
               handleReading (may be \c nullptr)
        @param xsink exception sink
        @return the (possibly annotated) \a poll_info, or \c nullptr when the
                connection has been closed due to idle timeout
    */
    DLLLOCAL QoreHashNode* applyIdleTimeout(QoreHashNode* poll_info, ExceptionSink* xsink);

    //! Returns True if \a state is part of the connect phase (not yet multiplexing)
    DLLLOCAL static bool isConnectPhase(H2State state) {
        return state == H2State::CONNECTING || state == H2State::PROXY_SSL_UPGRADE
            || state == H2State::SSL_UPGRADE || state == H2State::PROXY_CONNECT_SEND
            || state == H2State::PROXY_CONNECT_RECV;
    }

    //! Returns True if the connection is still being established in \a state
    /** A connection only becomes ready once the peer has answered the client preface with its SETTINGS frame (see
        @ref h2_confirmed), so reading before that is part of the connect phase as well
    */
    DLLLOCAL bool inConnectPhase(H2State state) const {
        return isConnectPhase(state)
            || ((state == H2State::READING || state == H2State::WAIT_READ)
                && !h2_confirmed.load(std::memory_order_acquire));
    }

    //! Arms the connect deadline on first use and fails the operation once it expires
    /** I/O thread only.  No-op unless the connection is in a connect-phase state and
        setConnectTimeout() supplied a positive timeout.

        @param xsink exception sink

        @return 0 to continue polling, -1 when the deadline has expired; in that case
        setError() has already recorded \c HTTP2-CONNECT-TIMEOUT, closed the socket and
        notified pending streams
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

#ifdef DEBUG
    //! Counts a read pass that left responses without an immediate re-poll; see dbg_http_client_stranded_passes()
    DLLLOCAL void dbgCheckReadPass(const QoreHashNode* poll_info);

    //! True if the last read pass was skipped on the submission lock or held by the test hook; I/O thread only
    bool dbg_read_pass_exempt = false;

    //! Records the poll info of this read pass when the dbg_h2_client_hold_drain_read() test hook is armed
    /** The hook takes a reference to \a poll_info, which shows at the end of the pass whether the pass released its
        own (see dbgFinishDrainReadPass()), and holds the pass's stream queue drain at its first read of a stream's
        data (see dbgHoldDrainRead()); I/O thread only

        @param poll_info the poll info that the step of the pass returned; nothing is recorded if @ref nullptr
    */
    DLLLOCAL void dbgRecordDrainReadPass(QoreHashNode* poll_info);

    //! Holds the stream queue drain of the recorded pass until an abort() has closed the connection; I/O thread only
    DLLLOCAL void dbgHoldDrainRead();

    //! Reports the end of the recorded pass to the test hook: whether it released, returned or leaked its poll info
    /** @param rv the poll info that the pass returns
        @param xsink for releasing the hook's reference
    */
    DLLLOCAL void dbgFinishDrainReadPass(const QoreHashNode* rv, ExceptionSink* xsink);

    //! The poll info of the pass recorded by the test hook, referenced; I/O thread only
    QoreHashNode* dbg_drain_read_pass_info = nullptr;

    //! True if the stream queue drain of the recorded pass is held at its first read; I/O thread only
    bool dbg_hold_drain_read = false;

    //! Debug-only: returns the socket object for dbg_h2_client_submit_goaway_all()
    DLLLOCAL QoreSocketObject* dbgGetSock() const { return sock_obj; }
    friend int qore_dbg_h2_client_submit_goaway_all(int64_t error_code, ExceptionSink* xsink);
#endif

    DLLLOCAL void startSslUpgrade(ExceptionSink* xsink);
    DLLLOCAL void startProxySslUpgrade(ExceptionSink* xsink);
    DLLLOCAL void startProxyConnect(ExceptionSink* xsink);
    DLLLOCAL void startMultiplex(ExceptionSink* xsink);

    //! Records the error, retaining the underlying exception argument when present
    DLLLOCAL void setError(const char* err, const char* desc, ExceptionSink* xsink, QoreValue arg = QoreValue());
    //! Records the error of the TLS handshake with the server: \c HTTP2-ALPN-ERROR for the alert no_application_protocol
    /** The server supports none of the protocols offered with ALPN ("h2"), as for a server that completes the
        handshake and selects another protocol or none (qore#10086); any other error is recorded as it is
    */
    DLLLOCAL void setTlsError(const char* err, const char* desc, ExceptionSink* xsink, QoreValue arg);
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
    //! Fails the pending streams and marks the streams with listeners for an onStreamData() notification
    /** Runs on the thread that calls abort() or setError(): any thread for an abort().  The streams fail with the
        error recorded in error_info, which the first failure of the connection set, else with \a err and \a desc
        (issue #7699)
    */
    DLLLOCAL void notifyPendingStreams(const char* err, const char* desc, ExceptionSink* xsink);
    //! Marks the streams with listeners that failed for an onStreamData() notification (issue #6965, issue #7695)
    DLLLOCAL void wakeFailedStreamListeners(const std::vector<int32_t>& failed_streams);
    //! Hands the end of a request to the I/O thread if it is delivering a part of the request's response
    /** The caller holds stream_lock and removes the action from stream_actions after this call when it returns true.

        @return true if the end was handed off: the I/O thread delivers it, and the caller must not
    */
    DLLLOCAL bool handOffEndLocked(const std::string& sid, AbstractAsyncAction* action, const char* err,
            const char* desc);
    //! Ends a delivery of the I/O thread that did not end its request's response, and delivers the end of the request
    //! that was handed to it during the delivery, if any (the I/O thread; qore#8552)
    DLLLOCAL void endIoDispatch(const std::string& sid, int32_t stream_id, ExceptionSink* xsink);
    //! Delivers a response, or a part of it, to the action of its request (the I/O thread; no lock held)
    /** After an exception, nothing more is delivered, and a streaming action does not get the end of the stream: the
        caller ends the request with the exception, so that a response that was cut does not look complete (qore#9779)
    */
    DLLLOCAL void deliverResponse(AbstractAsyncAction* action, const QoreHashNode* output,
        int64_t stream_id_val, bool is_end, ExceptionSink& delivery_xsink);
    //! Gives a request the exception of the delivery of the end of its response (the I/O thread; qore#9779)
    DLLLOCAL void failDelivery(AbstractAsyncAction* action, ExceptionSink& delivery_xsink);
    //! Ends a request with the exception of the delivery of a part of its response (the I/O thread)
    /** Called before endIoDispatch(), which delivers the end; does nothing if the request was ended meanwhile
        (qore#9779)

        @return true if this call ended the request: its stream must be reset, as nobody takes the rest of the response
    */
    DLLLOCAL bool failIoDispatch(const std::string& sid, ExceptionSink& delivery_xsink);
    DLLLOCAL void fireReadyCallback(ExceptionSink* xsink);

    //! Returns a referenced snapshot of the current inner operation
    DLLLOCAL SocketPollOperationBase* refCurrentOp() const;

    //! Installs a new inner operation unless the outer operation has been closed
    DLLLOCAL bool replaceCurrentOp(SocketPollOperationBase* op, H2State state, ExceptionSink* xsink);

    //! Release the current inner operation
    DLLLOCAL void releaseCurrentOp(ExceptionSink* xsink);
};

DLLLOCAL QoreClass* initHttp2ClientPollOperationBaseClass(QoreNamespace& qorens);

//! Class ID — defined by the generated QPP code (qore_classid_t storage in
//! the generated .cpp file, initialised from the registered class).
DLLLOCAL extern qore_classid_t CID_HTTP2CLIENTPOLLOPERATIONBASE;

#ifdef DEBUG
//! Debug-only: holds the stream queue registrations of HTTP/2 client connections pending, or applies them again
/** Called by the dbg_h2_client_hold_stream_registrations() test hook.  While held, the I/O thread does not apply the
    stream queue registrations made by application threads (Http2ClientPollOperationPriv::registerStreamQueue()):
    they stay pending, as when no read cycle has drained the stream queues since they were made.

    @param hold true to hold the registrations pending from now on, false to apply them again
*/
DLLLOCAL void qore_dbg_h2_client_hold_stream_registrations(bool hold);

//! Debug-only: holds the next stream queue drain of an HTTP/2 client connection at the check of a stream's end
/** Called by the dbg_h2_client_hold_drain_stream_end() test hook.  When armed, the next drain that reaches the check
    of whether a registered stream has ended (after it took the stream's data) waits there, with the stream queues
    locked, until an abort() of an HTTP/2 client operation has closed its connection, or until the hook is disarmed;
    the wait is bounded by a hang guard of 60 seconds.  The hook is process-wide and one-shot.

    @param hold true to arm the hook, false to disarm it and let a held drain go on
*/
DLLLOCAL void qore_dbg_h2_client_hold_drain_stream_end(bool hold);

//! Debug-only: waits until a drain is held by the dbg_h2_client_hold_drain_stream_end() test hook
/** @param timeout_ms the maximum time to wait in milliseconds

    @return true if a drain is held, false if the time ran out first
*/
DLLLOCAL bool qore_dbg_h2_client_wait_drain_stream_end_held(int64_t timeout_ms);

//! Debug-only: arms or disarms the hold of an HTTP/2 client's stream queue drain at its read of a stream's data
/** Called by the dbg_h2_client_hold_drain_read() test hook (issue #7846).  When armed, the next read pass whose step
    returns a poll info is recorded, and its stream queue drain is held before its first read of a stream's data,
    while it holds the stream queues, until an abort() of a connection has closed it
    (qore_dbg_h2_client_release_drain_read()), so that the read fails as when the abort() closes the connection at
    that moment; qore_dbg_h2_client_wait_drain_read_pass() then reports what the pass did with its poll info.

    @param hold true to arm the hook, false to disarm it and let a held drain go on
*/
DLLLOCAL void qore_dbg_h2_client_hold_drain_read(bool hold);

//! Debug-only: lets a stream queue drain held by the dbg_h2_client_hold_drain_read() test hook go on
/** Called by Http2ClientPollOperationPriv::abort() once it has closed the connection
*/
DLLLOCAL void qore_dbg_h2_client_release_drain_read();

//! Debug-only: waits until a stream queue drain is held by the dbg_h2_client_hold_drain_read() test hook
/** @param timeout_ms the maximum time to wait

    @return true if a drain is held, false if the wait timed out
*/
DLLLOCAL bool qore_dbg_h2_client_wait_drain_read_held(int64_t timeout_ms);

//! Debug-only: waits until the read pass recorded by the dbg_h2_client_hold_drain_read() test hook has ended
/** @param timeout_ms the maximum time to wait

    @return what the pass did with the poll info of its step: \c "released" (it ended without returning it and
    released it), \c "returned" (it returned it for the next wait), \c "leaked" (it ended without returning or
    releasing it), or @ref nullptr if the wait timed out
*/
DLLLOCAL const char* qore_dbg_h2_client_wait_drain_read_pass(int64_t timeout_ms);

//! Debug-only: submits a GOAWAY frame on all active HTTP/2 client sessions and wakes the async I/O controller
DLLLOCAL int qore_dbg_h2_client_submit_goaway_all(int64_t error_code, ExceptionSink* xsink);
#endif

#endif // _QORE_CLASS_HTTP2CLIENTPOLLOPERATIONBASE_H
