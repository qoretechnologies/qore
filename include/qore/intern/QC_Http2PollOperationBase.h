/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QC_Http2PollOperationBase.h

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

#ifndef _QORE_CLASS_HTTP2POLLOPERATIONBASE_H

#define _QORE_CLASS_HTTP2POLLOPERATIONBASE_H

#include <qore/Qore.h>
#include <atomic>
#include "qore/intern/QC_SocketPollOperationBase.h"
#include "qore/QoreSocketObject.h"
#include "qore/intern/QoreConsumeHook.h"
#include "qore/intern/QoreSocketObjectPrivate.h"
#include "qore/intern/QorePollOperationValues.h"

#include <memory>
#include <unordered_map>
#include <unordered_set>
#include <vector>

// Forward declarations for stream queue support
class Queue;
class QoreEventNotifier;
class WebSocketStreamFrameState;
class Http2SentResponses;
class Http2Session;

//! C++ private data for Http2PollOperationBase
/** Core state machine and inner op lifecycle for HTTP/2 server-side poll operations.

    State machine:
    - INIT: initial state, first read operation injected
    - READING: delegating to inner read operation (SocketHttp2ServerPollOperation)
    - WAIT_READ: empty read (control frames only), waiting for new socket data
    - REQUEST_READY: a complete HTTP/2 request is available via getOutput()
    - SENDING: delegating to inner send operation (response or streaming response)
    - SENT: response send completed
    - CLOSED: connection closed or fatal error

    The C++ base drives inner ops (read/send) that are injected from the Qore wrapper
    via injectReadOp() / injectSendOp().  Inner ops are created by Qore Socket methods
    (startPollReadHttp2Request, startPollSendHttp2Response, etc.) and the C++ base
    extracts the SocketPollOperationBase priv to drive continuePoll() directly.

    Thread safety: continuePoll() runs on the I/O thread; handler-thread methods
    (getOutput, injectSendOp, injectReadOp, continueReading) acquire op_lock.

    The Qore wrapper (Http2PollOperation) adds:
    - Stream queue management for CONNECT handlers
    - Completion context (setCompletionContext, onComplete)
    - Push promises (pushResource, getPushResourceCallback)

    @since %Qore 3.0
*/
class DLLLOCAL Http2PollOperationPriv final : public SocketPollOperationBase, public QorePollOperationValues {
public:
    // what a method gives up, for the Qore method that calls it; defined below
    class ReleasedRegistrations;
    struct ReplacedRefs;

    //! HTTP/2 server poll operation states
    enum class H2ServerState {
        INIT,           //!< Initial state, first read op injected
        READING,        //!< Delegating to inner read operation
        WAIT_READ,      //!< Empty read, waiting for new socket data
        REQUEST_READY,  //!< Complete request available via getOutput()
        SENDING,        //!< Delegating to inner send operation
        SENT,           //!< Response send completed
        CLOSED          //!< Connection closed or fatal error
    };

    //! Creates the poll operation
    /** @param self the QoreObject wrapping this private data
        @param sock the client socket (ref'd, ownership transferred)
        @param initial_op the initial read SocketPollOperationBase (ref'd, ownership transferred)
        @param initial_op_obj the QoreObject wrapping initial_op (ref'd for DGC)
        @param headers_only if true, dispatch requests on HEADERS (before END_STREAM)
    */
    DLLLOCAL Http2PollOperationPriv(QoreObject* self, QoreSocketObject* sock,
        SocketPollOperationBase* initial_op, QoreObject* initial_op_obj, bool headers_only);

    DLLLOCAL ~Http2PollOperationPriv();

    //! Returns true when a request is ready or a send is complete
    DLLLOCAL bool goalReached() const override;

    //! Drives the state machine: delegates to inner ops, transitions on completion
    DLLLOCAL QoreHashNode* continuePoll(ExceptionSink* xsink) override;

    //! Forwards the timeout renewal of the response that the operation sends (qore#7280)
    /** A streamed response renews the operation's timeout with its progress while the connection's bounds are set
        (SocketHttp2SendStreamingResponsePollOperation::renewsTimeout())
    */
    DLLLOCAL bool renewsTimeout() override {
        AutoLocker al(op_lock);
        return h2_state == H2ServerState::SENDING && current_op && current_op->renewsTimeout();
    }

    //! Aborts the operation: aborts inner op, transitions to CLOSED
    DLLLOCAL void abort(ExceptionSink* xsink) override;

    //! Closes the operation after its socket was closed or replaced by another thread, without using the socket
    /** The asynchronous I/O controller does not continue the operation again (see
        qore_socket_poll_op_end_with_error()), so the registered Queues are ended here
    */
    DLLLOCAL void endWithError();

    //! Returns the HTTP/2 request hash when ready (acquires op_lock)
    /** Clears request_pending so that concurrent continueReading() calls
        correctly throw instead of clearing a request being dispatched.
    */
    DLLLOCAL QoreValue getOutput() const override;

    //! Injects a send inner op (from Qore wrapper's startSendResponse)
    /** Called from the handler thread; takes op_lock.
        @param send_op the SocketPollOperationBase priv (ref'd, ownership transferred on success)
        @param send_op_obj the QoreObject wrapping send_op (ref'd for DGC, ownership transferred on success)
        @param replaced receives the references of the replaced operation, which the caller releases after op_lock and
        the pin of a registered object (qore#9678, qore#9746)
        @param xsink exception sink

        @return true if the operation has taken the references, false if not (an exception was raised)
    */
    DLLLOCAL bool injectSendOp(SocketPollOperationBase* send_op, QoreObject* send_op_obj,
        ReplacedRefs& replaced, ExceptionSink* xsink);

    //! Injects a read inner op (from Qore wrapper's startReadNextRequest)
    /** Called from the handler thread; takes op_lock.
        @param read_op the SocketPollOperationBase priv (ref'd, ownership transferred on success)
        @param read_op_obj the QoreObject wrapping read_op (ref'd for DGC, ownership transferred on success)
        @param replaced receives the references of the replaced operation, which the caller releases after op_lock and
        the pin of a registered object (qore#9678, qore#9746)
        @param xsink exception sink

        @return true if the operation has taken the references, false if not (an exception was raised)
    */
    DLLLOCAL bool injectReadOp(SocketPollOperationBase* read_op, QoreObject* read_op_obj,
        ReplacedRefs& replaced, ExceptionSink* xsink);

    //! Continues reading without creating a new read operation
    /** Called from the handler thread after a request has been dispatched in
        multiplexing mode.  The same underlying SocketHttp2ServerPollOperation
        continues reading frames.

        Thread safety: rejects the call if state is REQUEST_READY but the
        request hasn't been consumed via getOutput() yet.
    */
    DLLLOCAL void continueReading(ExceptionSink* xsink);

    //! Returns true if the connection is closed
    /** The state is read under @ref op_lock: it is changed by the I/O thread's continuePoll() and by abort() on other
        threads
    */
    DLLLOCAL bool isClosed() const {
        AutoLocker al(op_lock);
        return h2_state == H2ServerState::CLOSED;
    }

    //! Sends a GOAWAY with NO_ERROR before the server closes the connection because it stops (qore#5899)
    /** Does nothing if the connection is closed already.  The frame is written on the socket's I/O thread, which is the
        only thread that writes server session data; a caller on an ordinary thread waits for that write, and so the
        call must not be made with @ref op_lock held, since the I/O thread's continuePoll() takes it.  On an I/O thread
        or in a continuePoll worker the frame is only submitted, and the call does not wait.

        @return 0 for success, -1 if an exception was raised
    */
    DLLLOCAL int sendShutdownGoaway(ExceptionSink* xsink);

    //! Starts a graceful drain of the connection (qore#5899)
    /** Sends a GOAWAY; the streams open then are served to their end, and the operation closes the connection when
        none is left (see Http2Session::startDrain()).  Does nothing if the connection is closed.  Waits for the I/O
        thread like sendShutdownGoaway(), so must not be called with @ref op_lock held.

        @return 0 for success, -1 if an exception was raised
    */
    DLLLOCAL int startDrain(ExceptionSink* xsink);

    //! Returns true if the given stream can no longer carry data to the peer
    /** True when the peer reset the stream (RST_STREAM) or the whole connection
        is closed.  Used by long-lived stream owners (SSE response streams) that
        hold no inbound Queue and therefore learn about a dead stream only from
        the @c onStreamData() notification queued by
        @ref deliverPersistentSessionClose().

        @param stream_id the HTTP/2 stream ID
    */
    DLLLOCAL bool isStreamPeerClosed(int32_t stream_id) const {
        AutoLocker al(op_lock);
        // the operation has a record only of a watched stream; for the others, the session knows of the reset until the
        // request's dispatch has ended (lock order: op_lock, then the socket's locks)
        return h2_state == H2ServerState::CLOSED
            || peer_closed_streams.find(stream_id) != peer_closed_streams.end()
            || (sock && qore_socket_object_private(sock).isHttp2StreamPeerReset(stream_id));
    }

    //! Records that a stream has an owner to notify when the peer resets it
    /** The record of a reset that came before is taken from the session, so that it is kept when the session releases
        its own at the end of the request's dispatch.  The session has no record of a reset that came after the handler
        released the stream, but the stream is closed then, which is recorded as well.
    */
    DLLLOCAL void watchStream(int32_t stream_id) {
        AutoLocker al(op_lock);
        watched_streams.insert(stream_id);
        if (sock && qore_socket_object_private(sock).isHttp2StreamGone(stream_id)) {
            peer_closed_streams.insert(stream_id);
        }
    }

    //! Ends watchStream() and drops the record of a reset
    DLLLOCAL void unwatchStream(int32_t stream_id) {
        AutoLocker al(op_lock);
        watched_streams.erase(stream_id);
        peer_closed_streams.erase(stream_id);
    }

    //! Returns the number of the streams whose end the operation has recorded
    DLLLOCAL size_t getPeerClosedStreamCount() const {
        AutoLocker al(op_lock);
        return peer_closed_streams.size();
    }

    //! Ends a stream whose request was not processed: RST_STREAM with REFUSED_STREAM
    DLLLOCAL void refuseStream(int32_t stream_id, ExceptionSink* xsink);

    //! Returns true if no more data of the given stream can arrive: the peer has ended or reset it
    DLLLOCAL bool isStreamBodyReceived(int32_t stream_id) const {
        return !sock || qore_socket_object_private(sock).isHttp2StreamBodyReceived(stream_id);
    }

    //! Returns true if an error occurred
    DLLLOCAL bool hasError() const {
        AutoLocker al(op_lock);
        return error_info != nullptr;
    }

    //! Returns true if the socket should be auto-closed on completion
    /** CLOSED and ERROR states mean the H2 connection is dead.
        REQUEST_READY and SENT states mean the socket will be reused.

        Called by the async I/O controller after continuePoll(), while another thread can abort() the operation, so
        the state is read under @ref op_lock
    */
    DLLLOCAL bool needsCloseOnComplete() const override {
        AutoLocker al(op_lock);
        return h2_state == H2ServerState::CLOSED || error_info != nullptr;
    }

    //! Returns why the operation closed the connection, or nullptr while it has not (qore#7443)
    /** A static description of the place that closed it: the details of an error are in @ref getErrorInfo()
    */
    DLLLOCAL const char* getCloseReason() const {
        return close_reason.load(std::memory_order_acquire);
    }

    //! Returns error information if an error occurred (ref'd)
    DLLLOCAL QoreHashNode* getErrorInfo() const {
        AutoLocker al(op_lock);
        if (error_info) {
            error_info->ref();
        }
        return error_info;
    }

    //! Returns the current H2 state as a string
    DLLLOCAL const char* getH2State() const {
        AutoLocker al(op_lock);
        return getH2StateLocked();
    }

    //! Returns the current H2 state as a string; @ref op_lock must be held
    DLLLOCAL const char* getH2StateLocked() const {
        switch (h2_state) {
            case H2ServerState::INIT:           return "init";
            case H2ServerState::READING:        return "reading";
            case H2ServerState::WAIT_READ:      return "wait_read";
            case H2ServerState::REQUEST_READY:  return "request_ready";
            case H2ServerState::SENDING:        return "sending";
            case H2ServerState::SENT:           return "sent";
            case H2ServerState::CLOSED:         return "closed";
            default:                            return "unknown";
        }
    }

    //! Returns true if the connection should be kept alive
    DLLLOCAL bool shouldKeepAlive() const {
        AutoLocker al(op_lock);
        return keep_alive && h2_state != H2ServerState::CLOSED && !error_info;
    }

    //! Information for a registered CONNECT stream queue
    struct DLLLOCAL StreamQueueInfo;

    //! Pushes data taken from a stream to its queue without waiting (issue #5859)
    /** @return 1 if the queue is full (the data is kept in @p info as pending data), otherwise 0 (pushed, or
        discarded by a queue that refused it)
    */
    DLLLOCAL int pushStreamQueueData(StreamQueueInfo& info, BinaryNode* data);

    struct DLLLOCAL StreamQueueInfo {
        Queue* queue = nullptr;             //!< ref'd Queue for data delivery
        QoreObject* queue_obj = nullptr;    //!< ref'd QoreObject wrapping queue (for DGC)
        QoreEventNotifier* notifier = nullptr;  //!< ref'd EventNotifier for wake-up, or nullptr
        QoreObject* notifier_obj = nullptr; //!< ref'd QoreObject wrapping notifier, or nullptr
        //! Optional C++ frame state for RFC 8441 WebSocket CONNECT tunnels
        /** When set, drainStreamQueues() feeds raw stream bytes into the frame
            state instead of pushing them to @c queue; the frame state decodes
            WebSocket frames and pushes typed message hashes onto @c queue.
            This eliminates Qore-side O(N²) binary concatenation for large WS
            messages on H2 tunnels (mirrors the H3 path). */
        std::shared_ptr<WebSocketStreamFrameState> frame_state;
        //! True if the queue receives a request body, False for a CONNECT tunnel
        /** A request body that ends without the client's END_STREAM (the stream was reset, the connection was
            closed, or the server stopped reading it) ends with an \c HTTP-BODY-INCOMPLETE error hash instead of
            the NOTHING sentinel, so a consumer can never take the part it received for the complete body; a
            tunnel always ends with NOTHING.
        */
        bool request_body = false;
        //! Data taken from the stream that the queue, which is bounded and was full, has not taken yet (owned)
        /** Pushed first when the queue has room (issue #5859); the rest of the stream's data stays in the stream until
            then, without stream credit (this chunk was credited when it was taken)
        */
        BinaryNode* pending = nullptr;
        //! Told when the queue has room again; added to the queue when it is first found full (issue #5859)
        std::shared_ptr<QoreQueueRoomListener> room;
    };

    //! The references of registrations that left the operation (qore#9678)
    /** Declared before op_lock is taken, so that they are released after it: the release of a Queue or a notifier can
        run the destructor of an object, which can run any code, also a method of this operation.
    */
    class ReleasedRegistrations {
    public:
        //! @param xsink receives the exceptions of destructors; if nullptr, they are reported as unhandled
        DLLLOCAL explicit ReleasedRegistrations(ExceptionSink* xsink = nullptr) : xsink(xsink) {
        }

        DLLLOCAL ~ReleasedRegistrations();

        ReleasedRegistrations(const ReleasedRegistrations&) = delete;
        ReleasedRegistrations& operator=(const ReleasedRegistrations&) = delete;

        //! Makes room for \a n more registrations, so that the next \a n calls of add() cannot fail
        DLLLOCAL void reserve(size_t n) {
            infos.reserve(infos.size() + n);
        }

        //! Returns a new empty registration, which receives the references to release; valid until the next call
        DLLLOCAL StreamQueueInfo& add() {
            infos.emplace_back();
            return infos.back();
        }

    private:
        std::vector<StreamQueueInfo> infos;
        ExceptionSink* xsink;
    };

    //! Releases the references of a registration; must be called without the locks of the operation
    /** @param xsink receives the exceptions of destructors; if nullptr, they are reported as unhandled
    */
    DLLLOCAL static void releaseRegistration(StreamQueueInfo& info, ExceptionSink* xsink);

    //! Owns the references of a new registration until it is queued, also if a C++ exception is thrown (qore#9678)
    /** Declared before a lock is taken, so that the references are released after it.  The exceptions of destructors
        are reported as unhandled, but for those that a frame state discards when it releases its Queue.
    */
    struct NewRegistration {
        StreamQueueInfo info;
        //! Set when the registration has been queued: the operation owns the references then
        bool queued = false;

        DLLLOCAL ~NewRegistration();
    };

    //! Returns the error hash that ends a request body that was not received completely
    /** @param stream_id the HTTP/2 stream ID
        @param reason why the body ended
        @param xsink exception sink
    */
    DLLLOCAL static QoreHashNode* makeBodyIncompleteError(int32_t stream_id, const char* reason,
            ExceptionSink* xsink);

    //! Pushes the end of the data on a stream to its queue
    /** Pushes the NOTHING sentinel, or for a request body not ended by END_STREAM, an \c HTTP-BODY-INCOMPLETE error
        hash; see StreamQueueInfo::request_body.

        @param stream_id the HTTP/2 stream ID
        @param info the stream's queue
        @param complete True if the client ended the stream with END_STREAM
        @param reason why the body ended, if it is not complete
        @param xsink exception sink
    */
    DLLLOCAL static void pushStreamEnd(int32_t stream_id, const StreamQueueInfo& info, bool complete,
            const char* reason, ExceptionSink* xsink);

    //! Registers a Queue (and optional EventNotifier) for a CONNECT stream
    /** Called from the Qore wrapper when dispatching an extended CONNECT handler.
        The Queue is used for non-blocking data delivery from the I/O thread.
        The EventNotifier is signaled after data is pushed to the Queue so the
        handler thread can wake up.

        @param stream_id the HTTP/2 stream ID
        @param queue the Queue for data delivery (ref transferred)
        @param queue_obj the QoreObject wrapping queue (ref transferred)
        @param notifier optional EventNotifier for wake-up (ref transferred), or nullptr
        @param notifier_obj optional QoreObject wrapping notifier (ref transferred), or nullptr
        @param request_body True if the queue receives a request body; see StreamQueueInfo::request_body
    */
    DLLLOCAL void registerStreamQueue(int32_t stream_id, Queue* queue, QoreObject* queue_obj,
        QoreEventNotifier* notifier, QoreObject* notifier_obj, bool request_body, ReleasedRegistrations& released);

    //! Registers a Queue backed by a C++ WebSocketStreamFrameState for a CONNECT stream
    /** Identical to @ref registerStreamQueue() except that incoming stream
        bytes are fed into a @ref WebSocketStreamFrameState that decodes
        WebSocket frames in C++ and pushes one typed message hash per
        completed WebSocket message to the caller-supplied Queue.  Server-side
        (is_server=true) so outbound auto-pong frames are unmasked.

        @param stream_id the HTTP/2 stream ID
        @param queue the Queue to receive typed message hashes (ref transferred)
        @param queue_obj the QoreObject wrapping queue (ref transferred) */
    DLLLOCAL void registerStreamFrameState(int32_t stream_id, Queue* queue,
        QoreObject* queue_obj, ReleasedRegistrations& released);

    DLLLOCAL void setStreamWebSocketMessageLimit(int32_t stream_id, size_t size);

    //! Binds a Queue to receive the persistent-session close signal for this connection
    /** HTTP/2 has one persistent session per TCP connection.  When the peer
        resets a stream on a still-open connection (e.g. a timed-out request),
        continuePoll() pushes a \c {"type":"close"} hash to this Queue so a
        persistent dedicated handler thread parked on it is released and runs its
        teardown on the binding thread — rather than leaking until full
        connection close.  Mirrors the HTTP/3 persistent-session rail.

        @param queue the persistent-session Queue (ref transferred)
        @param queue_obj the QoreObject wrapping queue (ref transferred)
        @param released receives the references of the queue replaced, or of \a queue if the connection is closed; the
        caller releases them after the pin of a registered object (qore#9746)
    */
    DLLLOCAL void registerPersistentSessionQueue(Queue* queue, QoreObject* queue_obj,
        ReleasedRegistrations& released);

    //! Unbinds the persistent-session close Queue; \a released receives the held refs
    DLLLOCAL void deregisterPersistentSessionQueue(ReleasedRegistrations& released);

    //! Returns and clears the list of stream IDs that had data drained
    /** Called by the controller after continuePoll() returns. For each
        stream ID, the controller dispatches onStreamData() to the worker pool.
    */
    DLLLOCAL std::vector<int32_t> getAndClearDataReadyStreams() {
        std::vector<int32_t> result;
        result.swap(data_ready_streams);
        return result;
    }

    //! Returns and clears the transmission results of watched responses
    /** Called by the controller after continuePoll() returns.  For each result, the controller dispatches
        onStreamSendResult() to the worker pool.
    */
    DLLLOCAL std::vector<std::pair<int32_t, bool>> getAndClearResponseSendResults() {
        std::vector<std::pair<int32_t, bool>> result;
        result.swap(response_send_results);
        return result;
    }

    //! Watches the response on a stream so that the result of its transmission is reported
    /** Must be called on a handler thread before the response is submitted; the result is dispatched as
        onStreamSendResult().

        @param stream_id the HTTP/2 stream ID
        @param xsink exception sink
    */
    DLLLOCAL void watchResponseSend(int32_t stream_id, ExceptionSink* xsink);

    //! Returns true if the watched response on the stream has been sent, and forgets the stream
    /** Works also after the connection has been closed.

        @param stream_id the HTTP/2 stream ID
    */
    DLLLOCAL bool takeResponseSent(int32_t stream_id);

    //! Drains all registered stream queues after a read poll cycle
    /** Reads all available data from each registered stream's per-stream buffer
        and pushes it to the corresponding Queue.  When a stream is closed, a
        NOTHING sentinel is pushed and the registration is removed; a request body that
        was not ended by END_STREAM ends with an error hash instead (see
        StreamQueueInfo::request_body).

        Pure C++ — no Qore interpreter calls.

        @param released receives the references of the registrations that end, which the caller releases after op_lock
        @param xsink exception sink

        @note op_lock must be held
    */
    DLLLOCAL void drainStreamQueues(ReleasedRegistrations& released, ExceptionSink* xsink);

    //! Clears all stream queue registrations (called in abort/cleanup)
    /** Pushes NOTHING sentinels to all queues, notifies all EventNotifiers,
        and derefs all queue/notifier objects; a request body ends with an error hash
        instead, because it was not received completely (see
        StreamQueueInfo::request_body).

        @param released receives the references of the registrations, which the caller releases without a lock

        @note takes op_lock
    */
    DLLLOCAL void clearStreamQueues(ReleasedRegistrations& released);

    //! Clears all stream queue registrations; op_lock must be held, unless the operation is being destroyed
    /** @param released receives the references of the registrations, which the caller releases after op_lock
    */
    DLLLOCAL void clearStreamQueuesLocked(ReleasedRegistrations& released);

    //! Gives a stream's queue the data that is still there and the end of the stream
    /** @param stream_id the stream
        @param info the registration
        @param reason the reason for the error of a request body that is not complete

        The data of a WebSocket stream is decoded first; on another thread than the I/O thread, the control frames in it
        are not answered.  The caller holds op_lock, or nothing else has the operation
    */
    DLLLOCAL void endStream(int32_t stream_id, StreamQueueInfo& info, const char* reason);

    //! Ends a request body that exceeds the maximum size with an error
    DLLLOCAL void pushStreamTooLarge(int32_t stream_id, const StreamQueueInfo& info);

    //! Returns the headers_only flag
    DLLLOCAL bool isHeadersOnly() const {
        return headers_only;
    }

    //! Releases all internal references
    DLLLOCAL void cleanup(ExceptionSink* xsink);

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

    //! gives the values of the operation (qore#9732)
    DLLLOCAL int getValuesForCheck(QoreListNode& values) const override;

protected:
    DLLLOCAL const char* getStateImpl() const override;

private:
    QoreSocketObject* sock;                     //!< ref'd client socket
    //! the session of the connection that the operation was created for
    /** Kept here, as the session leaves the socket when the connection is closed, and the socket can have the session
        of another connection then, whose streams have the same numbers
    */
    std::shared_ptr<Http2Session> session;
    SocketPollOperationBase* current_op;         //!< ref'd inner poll operation (read or send)
    QoreObject* current_op_obj;                 //!< ref'd QoreObject wrapping current_op (for DGC)
    mutable QoreHashNode* request;              //!< ref'd, last completed request
    QoreHashNode* error_info;                   //!< ref'd error info
    //! The state; atomic: goalReached(), isClosed() and the other accessors read it without op_lock, from other
    //! threads too, while the I/O thread and abort() change it with op_lock held
    std::atomic<H2ServerState> h2_state;
    //! why the connection was closed: a static string, set once, so that recording it costs nothing (qore#7443)
    std::atomic<const char*> close_reason{nullptr};

    //! Closes the connection and ends all registered streams: the only way to close it; op_lock must be held
    /** Nothing continues a closed operation, which its handler threads can keep alive, so a handler thread that waits
        for the data of a stream gets the end of the stream here

        @param released receives the references of the registrations, which the caller releases after op_lock
        @param reason the reason (a static string); the first reason given is kept
    */
    DLLLOCAL void setClosed(ReleasedRegistrations& released, const char* reason);

    //! Closes the operation if its step raised an exception, as it is not continued after that; under @ref op_lock
    DLLLOCAL void closeOnError(ReleasedRegistrations& released, ExceptionSink* xsink) {
        if (*xsink && h2_state != H2ServerState::CLOSED) {
            setClosed(released, "a step of the operation raised an exception");
        }
    }

    //! set by startDrain(); read on every read cycle, so only the drain itself pays for the session check
    std::atomic<bool> drain_requested{false};
    //! shared cancellation flag for a lightweight session flush operation submitted when returning REQUEST_READY
    //! (qore#9967); under op_lock
    std::shared_ptr<std::atomic<bool>> flush_cancelled;
    //! true once abort() has taken the inner operation to abort it without op_lock (qore#8496); under op_lock
    bool current_op_taken = false;
    //! the aborts of the inner operation: another abort returns once the one that took it has aborted it (qore#8496)
    ServerInnerAbortGate inner_abort_gate;

    //! Returns true if a drain was started and is complete; called on the I/O thread at the end of a read cycle
    DLLLOCAL bool isDrainComplete() const {
        return drain_requested.load(std::memory_order_acquire) && sock && qore_socket_object_private(sock).isHttp2DrainComplete();
    }

    //! Closes the connection if its session has ended; called on the I/O thread at the end of a read cycle
    /** nghttp2 wants to neither read nor write once it has sent the GOAWAY frame of a connection error, after which
        the connection must be closed (RFC 9113 section 5.4.1), or once a GOAWAY frame has been sent or received and
        no stream is active.  The connection was left open before: its client waited for an answer until its own
        timeout (qore#7770)

        @return true if the connection was closed
    */
    DLLLOCAL bool closeIfSessionDone(ReleasedRegistrations& released) {
        if (!sock || !qore_socket_object_private(sock).isHttp2SessionDone()) {
            return false;
        }
        setClosed(released, qore_socket_object_private(sock).getHttp2GoawayErrorSent() >= 0
            ? "the server ended the connection for a connection error with a GOAWAY frame (see the log)"
            : "the session ended: a GOAWAY frame was sent or received and no stream is active");
        return true;
    }
    bool headers_only;                          //!< dispatch on HEADERS before END_STREAM
    mutable bool request_pending;               //!< set by continuePoll, cleared by getOutput
    bool keep_alive;                            //!< HTTP/2 connections are persistent by default
    int empty_read_count;                       //!< consecutive empty reads (control frames only)
    mutable QoreThreadLock op_lock;             //!< protects handler-thread methods

    //! Lock protecting only pending_stream_registrations (app→I/O command queue)
    mutable QoreThreadLock sq_lock;

    //! Pending stream queue registrations from app threads (under sq_lock)
    std::vector<std::pair<int32_t, StreamQueueInfo>> pending_stream_registrations;

    //! Set under sq_lock at the start of clearStreamQueues so any concurrent
    //! @ref registerStreamQueue / @ref registerStreamFrameState call from a
    //! handler thread that races shutdown can short-circuit and push a
    //! NOTHING sentinel directly to the caller's Queue (instead of leaving
    //! the queue stranded in pending_stream_registrations after shutdown
    //! has already drained the live entries — observed as a 30s body-read
    //! timeout in HttpServer.stop() for in-flight requests whose body
    //! arrives after server.stop() began).
    bool stream_queues_closed = false;

    // --- data of the I/O thread and of abort(), clearStreamQueues() and setStreamWebSocketMessageLimit() on other
    // threads, under op_lock ---

    //! Registered stream queues, under op_lock; getValuesForCheck() reads them
    // keyed by stream ID (std::hash): bounded by the streams that the session may have open (qore#7750)
    std::unordered_map<int32_t, StreamQueueInfo> stream_queues;

    //! Stream IDs that had data drained — I/O-thread-only
    std::vector<int32_t> data_ready_streams;

    //! Transmission results of watched responses taken from the session — I/O-thread-only
    std::vector<std::pair<int32_t, bool>> response_send_results;

    //! The watched responses that have been sent, shared with the session; set under op_lock
    std::shared_ptr<Http2SentResponses> sent_responses;

    //! Takes the transmission results of watched responses from the session (continuePoll(), under op_lock)
    DLLLOCAL void collectResponseSendResults();

    //! Stream IDs with an owner to notify when the peer resets the stream (watchStream()); protected by @c op_lock
    // keyed by stream ID (std::hash): bounded by the listeners of the connection's streams (qore#7750)
    std::unordered_set<int32_t> watched_streams;

    //! Watched stream IDs that the peer reset (RST_STREAM) on a still-open connection
    /** Written by @ref deliverPersistentSessionClose() on the I/O thread and
        read by @ref isStreamPeerClosed() from handler / worker threads, so
        access is serialized with @c op_lock (which continuePoll() already
        holds when the write happens).

        Only streams the peer abandoned individually are recorded here; a
        connection-wide close is reported through the @c h2_state check in
        @ref isStreamPeerClosed().  A reset of a stream that is not watched is not recorded: a client can reset any
        number of streams on a connection.  Entries are dropped by @ref unwatchStream().
    */
    // keyed by stream ID (std::hash): a subset of watched_streams (qore#7750)
    std::unordered_set<int32_t> peer_closed_streams;

    //! Persistent-session close-delivery Queue for this connection, or nullptr.
    /** One persistent session per H2 connection.  continuePoll() pushes
        {"type":"close"} here on a peer stream reset.  Protected by op_lock; the
        QoreObject ref (persistent_session_queue_obj) keeps the Queue alive
        across the I/O-thread push.
    */
    Queue* persistent_session_queue = nullptr;
    QoreObject* persistent_session_queue_obj = nullptr;

    //! Deliver a persistent-session close if the peer reset a stream this cycle
    /** @param released receives the references of the binding, which the caller releases after op_lock
        @param xsink exception sink
    */
    DLLLOCAL void deliverPersistentSessionClose(ReleasedRegistrations& released, ExceptionSink* xsink);

    //! Moves the pending registrations to the active map; op_lock must be held
    /** A registration that replaces another one takes the data that the other's Queue had no room for.

        @param released receives the references of the registrations that are replaced
        @param close if true, later registrations are refused
    */
    DLLLOCAL void applyPendingRegistrations(ReleasedRegistrations& released, bool close);

public:
    //! The references that a method replaces under op_lock (qore#9678)
    /** Declared before op_lock is taken, so that they are released after it: the release can run the destructor of an
        object, which can run any code, also a method of this operation
    */
    struct ReplacedRefs {
        ReferenceHolder<QoreHashNode> request;
        ReferenceHolder<QoreObject> op_obj;
        // released first
        ReferenceHolder<SocketPollOperationBase> op;

        DLLLOCAL explicit ReplacedRefs(ExceptionSink* xsink) : request(xsink), op_obj(xsink), op(xsink) {
        }
    };

private:
    //! Replaces the inner operation; op_lock must be held
    /** @param op the new inner operation (takes the reference)
        @param op_obj its object (takes the reference)
        @param replaced receives the references of the old one, which the caller releases after op_lock
    */
    DLLLOCAL void replaceCurrentOpLocked(SocketPollOperationBase* op, QoreObject* op_obj, ReplacedRefs& replaced);

    //! Maximum consecutive empty reads before closing the connection
    static constexpr int MAX_EMPTY_READS = 100;

    //! Releases the current inner operation and its wrapper object, when no other thread uses this operation
    /** Must be called without op_lock: the destructor of the object of an operation that a subclass implements can call
        the methods of this one (see replaceCurrentOpLocked())
    */
    DLLLOCAL void releaseCurrentOp(ExceptionSink* xsink);

    //! Drives the read state (INIT, READING, WAIT_READ)
    /** @param released receives the references of the registrations that end, which the caller releases after op_lock
        @param pending_flush_events set to the poll events (SOCK_POLLIN / SOCK_POLLOUT) needed by remaining outbound
        HTTP/2 session data when a request completes (REQUEST_READY), or 0 otherwise (qore#9967)
        @param xsink exception sink

        @return poll info hash if more polling needed, nullptr if done
    */
    DLLLOCAL QoreHashNode* continueReadPoll(ReleasedRegistrations& released, int& pending_flush_events,
        ExceptionSink* xsink);

    //! Drives the send state (SENDING)
    /** @param released receives the references of ended registrations, which the caller releases after op_lock
        @param xsink exception sink

        @return poll info hash if more polling needed, nullptr if done
    */
    DLLLOCAL QoreHashNode* continueSendPoll(ReleasedRegistrations& released, ExceptionSink* xsink);

#ifdef DEBUG
    //! The poll info of the read pass in progress, not referenced; the I/O thread only, with op_lock held
    /** Read by the dbg_h2_server_fail_drain_read() test hook (see dbgFailDrainRead())
    */
    const QoreHashNode* dbg_pass_poll_info = nullptr;

    //! The poll info of the pass whose drain read the test hook failed, referenced; with op_lock held
    QoreHashNode* dbg_drain_read_pass_info = nullptr;

    //! Fails the stream queue drain's read of a stream's data when the dbg_h2_server_fail_drain_read() hook is armed
    /** Called after a read that has the stream's data; the read fails only in a pass whose step returned a poll info,
        and a pass without data for the stream (one that only flushed a response, for example) leaves the hook armed,
        so that the read that fails is the one of the data that the test sends (issue #8112); the hook then takes a
        reference to the poll info, which shows at the end of the pass whether the pass released its own (see
        dbgFinishDrainReadPass())

        @return true if the read fails (an exception was raised in \a xsink)
    */
    DLLLOCAL bool dbgFailDrainRead(ExceptionSink* xsink);

    //! Reports the end of a read pass whose drain read the test hook failed: whether it released, returned or leaked
    //! its poll info
    /** @param rv the poll info that the pass returns
        @param xsink for releasing the hook's reference
    */
    DLLLOCAL void dbgFinishDrainReadPass(const QoreHashNode* rv, ExceptionSink* xsink);
#endif
};

#ifdef DEBUG
//! Debug-only: arms or disarms the failure of an HTTP/2 server connection's stream queue drain at its read of a stream
//! (issue #7846)
/** Called by the dbg_h2_server_fail_drain_read() test hook.  When armed, the stream queue drain of the next read pass
    of an HTTP/2 server connection whose step returned a poll info fails its first read of a stream's data, as when
    the connection's HTTP/2 session is gone; qore_dbg_h2_server_wait_drain_read_pass() then reports what the pass did
    with its poll info.

    @param arm true to arm the hook, false to disarm it
*/
DLLLOCAL void qore_dbg_h2_server_fail_drain_read(bool arm);

//! Debug-only: waits until the read pass whose drain read dbg_h2_server_fail_drain_read() failed has ended
/** @param timeout_ms the maximum time to wait

    @return what the pass did with the poll info of its step: \c "released" (it ended without returning it and
    released it), \c "returned" (it returned it for the next wait), \c "leaked" (it ended without returning or
    releasing it), or @ref nullptr if the wait timed out
*/
DLLLOCAL const char* qore_dbg_h2_server_wait_drain_read_pass(int64_t timeout_ms);
#endif

DLLLOCAL QoreClass* initHttp2PollOperationBaseClass(QoreNamespace& qorens);

#endif // _QORE_CLASS_HTTP2POLLOPERATIONBASE_H
