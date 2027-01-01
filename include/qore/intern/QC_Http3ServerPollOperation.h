/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QC_Http3ServerPollOperation.h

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

#ifndef _QORE_CLASS_HTTP3SERVERPOLLOPERATION_H

#define _QORE_CLASS_HTTP3SERVERPOLLOPERATION_H

#include "qore/intern/HttpConnectionLimit.h"
#include "qore/intern/QC_SocketPollOperationBase.h"
#include "qore/intern/QC_SocketPollOperation.h"
#include "qore/intern/QoreSocketObjectPrivate.h"
#include "qore/intern/QoreIoClassesOps.h"
#include "qore/intern/qore_keyed_hash.h"
#include "qore/intern/QorePollOperationValues.h"

#include <atomic>
#include <chrono>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

// Forward declarations
class Queue;
class QoreSSLCertificate;
class QoreSSLPrivateKey;

//! A counted reference to the private data of a Queue registered with an HTTP/3 server poll operation (qore#9678)
/** The reference to the Queue object that the QPP layer holds does not keep the private data: the destructor of a
    Queue that is deleted releases it while the object is still referenced.  A deleted Queue whose private data is held
    refuses the values pushed to it.

    The reference must be released without the lock of the operation; see Http3QueueRefList
*/
class Http3QueueRef {
public:
    DLLLOCAL Http3QueueRef() = default;

    //! Takes over a reference to the private data
    DLLLOCAL explicit Http3QueueRef(Queue* queue) : queue(queue) {
    }

    DLLLOCAL Http3QueueRef(Http3QueueRef&& old) noexcept : queue(old.queue) {
        old.queue = nullptr;
    }

    DLLLOCAL Http3QueueRef& operator=(Http3QueueRef&& old) noexcept {
        std::swap(queue, old.queue);
        return *this;
    }

    DLLLOCAL ~Http3QueueRef();

    //! Returns the private data, which this reference keeps, or nullptr if there is none
    DLLLOCAL const Queue* get() const {
        return queue;
    }

    //! Returns true if the Queue holds values; a deleted Queue holds none
    DLLLOCAL bool hasData() const;

    //! Pushes a value without waiting, also if the Queue is bounded and full (issue #5859)
    /** The value is discarded if the Queue has been deleted or has an error set, as in Http2PollOperationPriv
    */
    DLLLOCAL void push(QoreValue v) const;

private:
    Queue* queue = nullptr;
};

//! Queue references that left the maps of an operation; declared before its lock is taken, so released after it
typedef std::vector<Http3QueueRef> Http3QueueRefList;

//! C++ implementation of Http3ServerPollOperation for I/O thread execution
/** Manages an HTTP/3 server connection lifecycle entirely in C++ so that
    continuePoll() runs on the I/O thread (same thread every time).  This fixes
    the STREAM-THREAD-ERROR caused by running Qore poll ops on random worker
    threads, where the one-shot reassignThread() on BinaryInputStream fails
    after the first call.

    State machine:
    - INIT -> READING -> REQUEST_READY -> SENDING -> SENT -> READING (loop)
    - DRAINING -> CLOSED (graceful shutdown via GOAWAY)

    Thread safety:
    - continuePoll() runs on the I/O thread (via SocketPollOperationBase fast path)
    - Handler-thread methods (startSendResponse, continueReading, shutdown) modify
      state under op_lock.  The I/O thread also acquires op_lock in continuePoll().
    - Completion context methods and stream registration are called from Qore code
      on handler/callback threads.

    Ownership model:
    - This class owns (refs): sock_obj, read_op, send_op, cached_request, error_info
    - cleanup() releases ALL refs — called from QPP destructor before deref()
    - getOutput() transfers cached_request ownership to caller
    - Stream queue and listener objects are stored as QoreObject* refs in the QPP layer

    @since %Qore 3.0
*/
class Http3ServerPollOperationPriv final : public SocketPollOperationBase, public QorePollOperationValues {
    friend class Http3ServerPollStateTest;
public:
    // what a method replaces, for the Qore method that calls it; defined below
    struct ReplacedRefs;

    //! HTTP/3 server connection states
    enum class H3State {
        INIT,
        READING,
        WAIT_READ,
        REQUEST_READY,
        SENDING,
        SENT,
        DRAINING,
        CLOSED
    };

    //! Creates the poll operation
    /** @param self the QoreObject wrapping this private data
        @param sock the QoreSocketObject (ref'd by caller, ownership transferred)
        @param drain_timeout drain timeout
        @param headers_only if true, dispatch on HEADERS before full body
    */
    DLLLOCAL Http3ServerPollOperationPriv(QoreObject* self, QoreSocketObject* sock,
            std::chrono::microseconds drain_timeout, bool headers_only, int64_t max_connections = 0);

    DLLLOCAL virtual ~Http3ServerPollOperationPriv();

    // --- SocketPollOperationBase overrides ---

    DLLLOCAL bool goalReached() const override {
        H3State s = h3_state.load(std::memory_order_acquire);
        return s == H3State::REQUEST_READY || s == H3State::SENT;
    }

    DLLLOCAL QoreHashNode* continuePoll(ExceptionSink* xsink) override;
    DLLLOCAL void abort(ExceptionSink* xsink) override;

    //! Closes the operation and ends its streams after its socket was closed or replaced by another thread
    /** The asynchronous I/O controller does not continue the operation again (see
        qore_socket_poll_op_end_with_error())
    */
    DLLLOCAL void endWithError();

    DLLLOCAL QoreValue getOutput() const override;

    //! Forwards the timeout renewal of the response that the operation sends (qore#7280)
    /** A streamed response renews the operation's timeout with its progress while the connection's bounds are set
        (SocketQuicSendStreamingResponsePollOperation::renewsTimeout())
    */
    DLLLOCAL bool renewsTimeout() override {
        AutoLocker al(op_lock);
        return h3_state.load(std::memory_order_acquire) == H3State::SENDING && send_op && send_op->renewsTimeout();
    }

    // --- Handler-thread methods (called from Qore code under op_lock) ---

    //! Starts sending an HTTP/3 response
    /** Creates a SocketQuicSendResponsePollOperation and transitions to SENDING.
        @param status_code HTTP status code
        @param headers response headers (may be nullptr)
        @param body response body (may be nullptr)
        @param xsink exception sink
    */
    DLLLOCAL void startSendResponse(int status_code, const QoreHashNode* headers,
            const AbstractQoreNode* body, ExceptionSink* xsink);

    //! Starts sending a streaming HTTP/3 response
    /** Creates a SocketQuicSendStreamingResponsePollOperation and transitions to SENDING.
        @param status_code HTTP status code
        @param headers response headers (may be nullptr)
        @param body_stream InputStream providing body data (ownership transferred, also on error)
        @param body_obj QoreObject wrapping the InputStream (ref'd, ownership transferred, also on error)
        @param chunk_size chunk size for reading from the InputStream
        @param replaced receives the send operation replaced, which the caller releases without a lock and after the
        pin of a registered object (qore#9746)
        @param xsink exception sink
    */
    DLLLOCAL void startSendStreamingResponse(int status_code, const QoreHashNode* headers,
            InputStream* body_stream, QoreObject* body_obj, int64_t chunk_size, ReplacedRefs& replaced,
            ExceptionSink* xsink);

    //! Starts reading the next request (after sending a response)
    DLLLOCAL void startReadNextRequest(ExceptionSink* xsink);

    //! Continues reading without creating a new read operation
    DLLLOCAL void continueReading(ExceptionSink* xsink);

    //! Gracefully shuts down the QUIC connection
    /** @param session_id optional session ID; if 0, uses the cached request's session_id
    */
    DLLLOCAL void shutdown(int64_t session_id, ExceptionSink* xsink);

    // --- Stream data dispatch ---

    //! Registers a Queue for stream data delivery
    /** Closes the H3 op's shutdown race for extended-CONNECT (RFC 9220) tunnels: if the H3 op was already aborted (so
        @c stream_queues_closed is set) the caller's Queue would otherwise be stranded with no I/O thread to drain it,
        and an entry of a stream whose session has closed would never be erased (qore#7836).  In those cases a NOTHING
        sentinel is pushed directly to the Queue so the caller's read loop unblocks immediately, and the map insert is
        skipped.

        @param session_id the QUIC session of the stream
        @param stream_key composite key "session_id:stream_id"
        @param queue the counted reference to the Queue's private data; released after the lock if it is not stored, as
        that of a Queue that it replaces is (qore#9678)
        @param tunnel true if the stream is a CONNECT tunnel that carries raw data

        @return true if the Queue is registered; false if the operation's Queues are closed or the stream's session
        has closed, in which case the end of the stream is pushed to the Queue and nothing is kept for it: the close
        of a session is delivered once (closeSessionStreams()), so an entry registered after it would never be
        erased (qore#7836)
    */
    DLLLOCAL bool registerStreamQueue(int64_t session_id, const std::string& stream_key, Http3QueueRef&& queue,
            bool tunnel = false) {
        AutoLocker al(op_lock);
        // lock order: op_lock, then the socket's locks, as in deliverSessionLifecycleEvents(); a session that closes
        // after this check has its close delivered under op_lock after the registration, which then erases it
        if (stream_queues_closed
                || (sock_obj && qore_socket_object_private(sock_obj).isQuicSessionClosedOrGone(session_id))) {
            // Push the NOTHING sentinel so the handler thread's read loop exits cleanly.  Pushed without waiting,
            // even if the Queue is bounded and full (issue #5859).
            queue.push(QoreValue());
            return false;
        }
        if (tunnel) {
            tunnel_stream_keys.insert(stream_key);
        }
        // the reference that it replaces is given to the caller, which releases it after the lock
        std::swap(stream_queues[stream_key], queue);
        return true;
    }

    //! Records stream data that arrived before a listener was registered
    /** @param stream_key composite key "session_id:stream_id"
        @param known true if the stream can still have a listener to come although its Queue is released: the
        notification took the release of its Queue alone (see takeStreamRelease()), as a drain ended its tunnel

        Recorded only for a stream that a listener can still register for: its Queue is registered, its listener is
        notified of the close of its session, or @p known; a notification that runs after the release of a stream's
        registrations records nothing, so that nothing is kept for the stream (qore#7802)
    */
    DLLLOCAL void markStreamDataPending(const std::string& stream_key, bool known = false) {
        AutoLocker al(op_lock);
        if (known || stream_queues.find(stream_key) != stream_queues.end()
                || close_notify_streams.find(stream_key) != close_notify_streams.end()) {
            pending_stream_data.insert(stream_key);
        }
    }

    //! Takes the release of the registrations of a stream: its Queue object and, for a released tunnel, its listener
    /** Called by onStreamData() on a worker before the stream's notification, which releases them after it, as the
        QoreObject references are held in the QPP layer's member hashes, which only Qore code changes, never the I/O
        thread (qore#7802); a release taken is counted until endStreamRelease().

        @param stream_key composite key "session_id:stream_id"
        @param queue_released set to true if the stream's Queue object is released: the stream's entry has left
        @ref stream_queues (its tunnel was released, its session closed or a drain ended it), and the I/O thread does
        not use the Queue any more
        @param tunnel_released set to true if the stream's listener is released: its tunnel has closed and its
        dispatch has returned, or its session has closed, so no listener registers for it any more (one that
        registers after its session closed is released at once, see registerStreamListener()); its other records are
        erased too
    */
    DLLLOCAL void takeStreamRelease(const std::string& stream_key, bool& queue_released, bool& tunnel_released) {
        AutoLocker al(op_lock);
        queue_released = released_queue_keys.erase(stream_key) > 0;
        tunnel_released = released_tunnel_keys.erase(stream_key) > 0;
        if (tunnel_released) {
            close_notify_streams.erase(stream_key);
            peer_closed_streams.erase(stream_key);
            pending_stream_data.erase(stream_key);
        }
        if (queue_released || tunnel_released) {
            ++releases_in_progress;
        }
    }

    //! Ends a release taken by takeStreamRelease(), once the registrations are released
    DLLLOCAL void endStreamRelease() {
        AutoLocker al(op_lock);
        assert(releases_in_progress);
        --releases_in_progress;
    }

    //! Returns true if no notification of a stream of a session that has closed is to come
    /** True if the session has closed, the stream's entry is not in @ref stream_queues and no release of its
        registrations is recorded.  Called by registerStreamListener() only for a listener whose registration found
        the session closed (registerStreamCloseNotify()), which then got the close in the registration's replay: with
        no Queue entry and no release left, no notification of the stream is to come, so the listener is released at
        once (qore#7802)
    */
    DLLLOCAL bool isClosedSessionStreamReleased(int64_t session_id, const std::string& stream_key) const {
        {
            AutoLocker al(op_lock);
            if (stream_queues.find(stream_key) != stream_queues.end()
                    || released_queue_keys.find(stream_key) != released_queue_keys.end()
                    || released_tunnel_keys.find(stream_key) != released_tunnel_keys.end()) {
                return false;
            }
        }
        return sock_obj && qore_socket_object_private(sock_obj).isQuicSessionClosedOrGone(session_id);
    }

    //! Returns the numbers of the registrations of the operation's streams; see getStreamRegistrationInfo()
    DLLLOCAL void getStreamRegistrationCounts(size_t& queues, size_t& pending, size_t& close_notify,
            size_t& peer_closed, size_t& released_queues, size_t& released_listeners, size_t& releasing) const {
        AutoLocker al(op_lock);
        queues = stream_queues.size();
        pending = pending_stream_data.size();
        close_notify = close_notify_streams.size();
        peer_closed = peer_closed_streams.size();
        released_queues = released_queue_keys.size();
        released_listeners = released_tunnel_keys.size();
        releasing = releases_in_progress;
    }

    //! Consumes a pending stream-data notification or detects queued data
    /** Called after listener registration to replay notifications that raced
        with the handler setup path.  The queue check covers the window where
        data has already been pushed to the Queue but the worker-dispatched
        onStreamData() callback has not run yet.

        @param stream_key composite key "session_id:stream_id"
        @return true if the listener should be notified immediately
    */
    DLLLOCAL bool consumePendingOrQueueReady(const std::string& stream_key) {
        AutoLocker al(op_lock);
        bool pending = pending_stream_data.erase(stream_key) > 0;
        auto i = stream_queues.find(stream_key);
        bool queue_ready = i != stream_queues.end() && i->second.hasData();
        return pending || queue_ready;
    }

    //! Returns and clears the list of stream keys with data available
    /** Called by the I/O controller after continuePoll().
    */
    DLLLOCAL std::vector<std::string> getAndClearDataReadyStreams() {
        AutoLocker al(op_lock);
        std::vector<std::string> result;
        result.swap(data_ready_streams);
        return result;
    }

    //! Records that the response on a stream is watched; see QuicSession::watchResponseSend()
    /** @param stream_key composite key "session_id:stream_id"

        @return false if the operation is closed, in which case no result will be reported
    */
    DLLLOCAL bool addResponseSendWatch(const std::string& stream_key) {
        AutoLocker al(op_lock);
        if (h3_state.load(std::memory_order_acquire) == H3State::CLOSED) {
            return false;
        }
        response_send_watches.insert(stream_key);
        return true;
    }

    //! Registers the watch of a response with its QUIC session; see QuicSession::watchResponseSend()
    /** Must not be called with @c op_lock held: the registration runs on the async I/O execution path.

        @return 0 on success, -1 if an exception was raised
    */
    DLLLOCAL int watchQuicResponseSend(int64_t session_id, int64_t stream_id, ExceptionSink* xsink) {
        return qore_socket_object_private(sock_obj).watchQuicResponseSend(session_id, stream_id, xsink);
    }

    DLLLOCAL void setStreamWebSocketMessageLimit(int64_t session_id, int64_t stream_id, size_t size) {
        qore_socket_object_private(sock_obj).setQuicWebSocketMessageLimit(session_id, stream_id, size);
    }

    //! Drops a watch added with addResponseSendWatch() whose registration with the QUIC session failed
    DLLLOCAL void removeResponseSendWatch(const std::string& stream_key) {
        AutoLocker al(op_lock);
        response_send_watches.erase(stream_key);
    }

    //! Returns true if the watched response on the stream has been sent, and forgets the stream
    /** @param stream_key composite key "session_id:stream_id"
    */
    DLLLOCAL bool takeResponseSent(const std::string& stream_key) {
        AutoLocker al(op_lock);
        return sent_responses.erase(stream_key);
    }

    //! Returns and clears the transmission results of watched responses
    /** Called by the I/O controller after continuePoll(); for each result, it dispatches onStreamSendResult() to
        the worker pool.
    */
    DLLLOCAL std::vector<std::pair<std::string, bool>> getAndClearResponseSendResults() {
        AutoLocker al(op_lock);
        std::vector<std::pair<std::string, bool>> result;
        result.swap(response_send_results);
        return result;
    }

    //! Records that a stream key has a Qore-side listener wanting close notification
    /** Mirrors, in the priv, the QPP layer's @c stream_listeners member hash so
        the I/O thread can queue an @c onStreamData() wakeup for a listener-only
        stream (one with no inbound Queue, i.e. an SSE response stream) when its
        QUIC session dies.  @ref closeSessionStreams() can only walk C++ state;
        the QoreObject member hash is not reachable from there.

        A session that closed before the listener registered left no trace for the stream: its close is a one-shot
        event that @ref closeSessionStreams() reported only to the streams registered then, and a closed session
        sends no further events.  The stream is then recorded as peer-closed here, under the lock that
        @ref closeSessionStreams() runs under, so that the registration's replay check (@ref isStreamPeerClosed())
        reports it; a session that closes later finds the registered stream (qore#6202).  The same applies to a stream
        that the peer reset before: the session keeps the record of the reset until the request's dispatch has ended.

        @param session_id the QUIC session of the stream
        @param stream_id the QUIC stream
        @param stream_key composite key "session_id:stream_id"

        @return true if the session had closed when the listener registered: its listener then gets its close from
        the registration's replay, if not from the notification of the session's close (qore#7802)
    */
    DLLLOCAL bool registerStreamCloseNotify(int64_t session_id, int64_t stream_id, const std::string& stream_key) {
        AutoLocker al(op_lock);
        close_notify_streams.insert(stream_key);
        // lock order: op_lock, then the socket's locks, as in deliverSessionLifecycleEvents()
        if (sock_obj && qore_socket_object_private(sock_obj).isQuicSessionClosedOrGone(session_id)) {
            peer_closed_streams.insert(stream_key);
            return true;
        }
        // a stream that is closed counts as well: the session has no record of a reset that came after the handler
        // released the stream
        if (sock_obj && qore_socket_object_private(sock_obj).isQuicStreamGone(session_id, stream_id)) {
            peer_closed_streams.insert(stream_key);
        }
        return false;
    }

    //! Drops a stream key registered with @ref registerStreamCloseNotify()
    /** @param stream_key composite key "session_id:stream_id"

        @return true if the stream could no longer carry data to the peer (see isStreamPeerClosed()): the record of it
        is dropped here, so a listener that is registered later would not learn of it
    */
    DLLLOCAL bool deregisterStreamCloseNotify(const std::string& stream_key) {
        AutoLocker al(op_lock);
        close_notify_streams.erase(stream_key);
        bool closed = peer_closed_streams.erase(stream_key) > 0;
        // a wakeup that arrives after the listener is gone records pending data that nothing reads any more
        pending_stream_data.erase(stream_key);
        return closed || h3_state.load(std::memory_order_acquire) == H3State::CLOSED;
    }

    //! Returns true if the given stream can no longer carry data to the peer
    /** True when the peer reset the stream, when its QUIC session closed, or
        when the whole listener operation is closed.  The operation has a record only of a stream with a listener; for
        the others, the session knows of the reset until the request's dispatch has ended.

        @param session_id the QUIC session of the stream
        @param stream_id the QUIC stream
        @param stream_key composite key "session_id:stream_id"
    */
    DLLLOCAL bool isStreamPeerClosed(int64_t session_id, int64_t stream_id, const std::string& stream_key) const {
        if (h3_state.load(std::memory_order_acquire) == H3State::CLOSED) {
            return true;
        }
        // lock order: op_lock, then the socket's locks, as in deliverSessionLifecycleEvents()
        AutoLocker al(op_lock);
        return peer_closed_streams.find(stream_key) != peer_closed_streams.end()
            || (sock_obj && qore_socket_object_private(sock_obj).isQuicStreamPeerClosed(session_id, stream_id));
    }

    //! Ends a stream whose request was not processed: both sides are reset with H3_REQUEST_REJECTED
    DLLLOCAL void refuseStream(int64_t session_id, int64_t stream_id, ExceptionSink* xsink);

    //! Returns the number of the session's request streams that have closed while their dispatch runs
    DLLLOCAL int64_t getHeldStreamCount(int64_t session_id) const;

    //! Lets the unread data of a request that waits for a handler use only its stream's window
    DLLLOCAL void creditWaitingStream(int64_t session_id, int64_t stream_id, ExceptionSink* xsink);

    //! Registers a Queue to receive the persistent-session close signal
    /** Bound to a QUIC session: when the peer resets a stream on that session or
        the session closes, continuePoll() pushes a \c {"type":"close"} hash to
        this Queue — the same I/O-thread Queue-push path used for stream data —
        so a persistent dedicated handler thread parked on the Queue is released
        and runs its teardown on the binding thread.  The operation holds a
        counted reference to the Queue's private data (qore#9678); the QPP
        layer's \c persistent_session_queue_objs member hash holds the object.

        @param session_id the QUIC session ID
        @param queue the counted reference to the Queue's private data; released
        after the lock if it is not stored, as that of a Queue that it replaces is
    */
    /** @return false if the op is already CLOSED (aborted) and the binding was
        refused — the caller must then drop the owning ref it holds for the
        queue instead of leaving it parked in the QPP member hash.  CLOSED is
        terminal, so continuePoll() could never deliver the close signal for a
        binding registered after abort(); accepting it would defer the owning
        ref's release to QoreObject destruction, the deferred-deref path that
        Http3ServerPollOperationPriv::abort() exists to avoid.
    */
    DLLLOCAL bool registerPersistentSessionQueue(int64_t session_id, Http3QueueRef&& queue) {
        AutoLocker al(op_lock);
        if (h3_state.load(std::memory_order_acquire) == H3State::CLOSED) {
            return false;
        }
        std::swap(persistent_session_queues_[session_id], queue);
        return true;
    }

    //! Deregisters the persistent-session close Queue for a session
    /** Erases the C++ map entry under op_lock; the QPP layer drops the
        QoreObject ref only after this returns, so a concurrent continuePoll()
        delivery on the I/O thread either sees the entry (with its reference to
        the Queue's private data) or sees nothing.

        @return the reference to the Queue's private data, if any, which the caller releases without a lock
    */
    DLLLOCAL Http3QueueRef deregisterPersistentSessionQueue(int64_t session_id) {
        Http3QueueRef released;
        AutoLocker al(op_lock);
        auto i = persistent_session_queues_.find(session_id);
        if (i != persistent_session_queues_.end()) {
            std::swap(released, i->second);
            persistent_session_queues_.erase(i);
        }
        return released;
    }

    // --- Accessors ---

    DLLLOCAL bool isClosed() const {
        return h3_state.load(std::memory_order_acquire) == H3State::CLOSED;
    }

    //! Returns true if an error was recorded; can be called from any thread (reads @ref has_error, without a lock)
    DLLLOCAL bool hasError() const;

    //! Returns the recorded error with a new reference, or nullptr if none was recorded; can be called from any thread
    /** Read under @ref error_lock, which the writer holds while it stores the complete error hash, so the hash is
        returned complete and safely published to the calling thread
    */
    DLLLOCAL QoreHashNode* getErrorInfo() const;

    DLLLOCAL bool shouldKeepAlive() const {
        H3State s = h3_state.load(std::memory_order_acquire);
        return keep_alive && s != H3State::CLOSED && s != H3State::DRAINING && !hasError();
    }

    //! Cleanup all referenced objects (must be called before destructor)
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

    //! Close all registered stream queues and reject future registrations
    /** Sets @c stream_queues_closed=true under op_lock and pushes a NOTHING
        sentinel to every entry in @c stream_queues so handler threads
        blocked in @c Queue::get() on RFC 9220 extended-CONNECT tunnels
        unblock immediately.  Mirrors @c Http2PollOperationPriv::clearStreamQueues
        — the H2 fix in commit @c af761a3d9 closes the same race for the H2
        side, this is the H3 analogue.

        Called from @ref abort() and @ref cleanup() so any subsequent
        @ref registerStreamQueue() call from a handler thread that races
        the shutdown observes the closed flag and pushes the sentinel
        directly to its caller's Queue (without inserting into the map).
    */
    DLLLOCAL void closeStreamQueues();

    //! Closes the extended-CONNECT stream queues owned by one QUIC session
    /** Pushes the NOTHING sentinel to every @c stream_queues entry keyed
        "<session_id>:<stream_id>", erases them, and queues each stream key in
        @c data_ready_streams so the controller dispatches @c onStreamData() to a
        worker — that runs the listener's @c notifyIo(), which observes the
        sentinel-latched closed context and unblocks the handler thread.

        Unlike @ref closeStreamQueues() this does NOT set @c stream_queues_closed:
        the H3 poll operation serves every QUIC session on the listener's shared
        UDP socket, so one session dying must not stop the others from
        registering.

        @param session_id the QUIC session whose streams are being torn down
        @param released receives the references of the entries removed, which the caller releases after @c op_lock

        @note op_lock must be held; called on the I/O thread from
        @ref deliverSessionLifecycleEvents().
    */
    DLLLOCAL void closeSessionStreams(int64_t session_id, Http3QueueRefList& released);

    //! Closes the streams of all sessions when the operation is closed by an error or at the end of its drain
    /** Each stream ends as with closeSessionStreams(); later registrations are refused.  Without this, a handler that
        waits for its Queue waits until the operation is destroyed, while the handler itself can hold a reference to it.

        @param released receives the references of the entries removed, which the caller releases after @c op_lock

        @note op_lock must be held; called on the I/O thread at the end of continuePoll()
    */
    DLLLOCAL void closeAllStreamsLocked(Http3QueueRefList& released);

    //! The references that a method replaces, or gives up on an error, under op_lock (qore#9678)
    /** Declared before op_lock is taken, so that they are released after it: a send operation can hold the last
        reference to the InputStream of its body, whose destructor can run any code, also a method of this operation
    */
    struct ReplacedRefs {
        ReferenceHolder<QoreHashNode> request;
        ReferenceHolder<SocketQuicServerPollOperation> read_op;
        ReferenceHolder<SocketPollOperationBase> send_op;

        DLLLOCAL explicit ReplacedRefs(ExceptionSink* xsink) : request(xsink), read_op(xsink), send_op(xsink) {
        }
    };

    //! Starts the read request operation (creates a new SocketQuicServerPollOperation)
    /** Called from the QPP constructor and from startReadNextRequest(); op_lock must be held, but in the constructor.

        @param replaced receives the references of the old operations, which the caller releases after op_lock
        @param xsink exception sink
    */
    DLLLOCAL void startReadRequest(ReplacedRefs& replaced, ExceptionSink* xsink);

    //! Takes the inner operations to abort once the caller has released op_lock; must be called with op_lock held
    /** The inner operations are taken once: a caller that finds them taken already gets none, so that no two threads
        abort them at the same time.  The state must be CLOSED, which is final: no step of the operation continues
        them any more, and its methods use them no more, except deliverSessionLifecycleEvents(), which the OnExit
        of continuePoll() still runs in CLOSED and which takes the session lifecycle events of the read operation
        concurrently with its abort; that is safe because both take the socket's lock.  So they can be aborted without
        op_lock.  Their aborts wait for the I/O thread of the socket (a streamed response cancels its stream, an
        HTTP/3 request stream, with a command that the I/O thread runs), which takes op_lock when it continues the
        operation or checks its timeout renewal: aborted under op_lock, they would deadlock with it (qore#8496).

        @param r set to the read operation, with a reference for the caller, or nullptr
        @param s set to the send operation, with a reference for the caller, or nullptr

        @return true if another caller took the inner operations and aborts them now: the caller waits until they are
        aborted (see abortInnerOps())
    */
    DLLLOCAL bool takeInnerOpsToAbortLocked(ReferenceHolder<SocketQuicServerPollOperation>& r,
            ReferenceHolder<SocketPollOperationBase>& s);

    //! Aborts the inner operations taken with takeInnerOpsToAbortLocked(); must be called without op_lock
    /** If none were taken and @p wait is true, waits until the caller that took them has aborted them, unless the
        current thread is an I/O thread of the asynchronous I/O controller (see ServerInnerAbortGate).  The I/O thread
        can complete the closed operation, and deliver its result, before the inner operations are aborted.
    */
    DLLLOCAL void abortInnerOps(ReferenceHolder<SocketQuicServerPollOperation>& r,
            ReferenceHolder<SocketPollOperationBase>& s, bool wait, ExceptionSink* xsink);

    //! Sets the maximum request body size on the underlying QUIC server operation
    DLLLOCAL void setMaxRequestBodySize(int64_t size);

    //! Sets the listener's default bounds of the response bodies of its sessions (qore#7653)
    /** Kept for the QUIC server operations that startReadRequest() creates later, which accept new sessions
    */
    DLLLOCAL void setInputStreamSendBoundDefault(int64_t min_rate, int64_t window_ms, int64_t stall_ms);

    //! Attaches a shared connection limit counter (propagated to current and future QUIC server operations)
    DLLLOCAL void setConnectionLimit(std::shared_ptr<HttpConnectionLimit> limit);

    //! Stages a certificate / private key swap to be applied on the I/O thread
    /** Safe to call from any thread. The actual swap happens at the top of the
        next continuePoll() iteration on the I/O thread, where we can update the
        udp_sock's cert/pk and free the cached shared QUIC server SSL_CTX without
        deadlocking against the I/O thread's own hold on the socket mutex.

        cert and pk must already be referenced by the caller; ownership of those
        references transfers to this object (consumed on apply or in cleanup()).
    */
    DLLLOCAL void setPendingCertificate(QoreSSLCertificate* cert, QoreSSLPrivateKey* pk);

    //! Protects Qore-side stream listener / queue object member maps
    /** The C++ queue state is protected by @c op_lock.  The QPP layer also keeps
        QoreObject refs in internal member hashes so objects remain alive while a
        stream is active.  Those hashes are mutated from handler and worker
        threads, so their copy/replace updates need separate serialization.
    */
    mutable QoreThreadLock stream_member_lock;

    //! gives the values of the operation (qore#9732)
    DLLLOCAL int getValuesForCheck(QoreListNode& values) const override;

protected:
    DLLLOCAL const char* getStateImpl() const override;

private:
    //! Inner C++ read operation (ref'd, or nullptr)
    SocketQuicServerPollOperation* read_op = nullptr;

    //! Inner C++ send operation (ref'd, or nullptr; only during SENDING)
    SocketPollOperationBase* send_op = nullptr;

    //! The socket object (ref'd)
    QoreSocketObject* sock_obj = nullptr;

    //! Connection state (atomic for lock-free reads; mutable for getOutput() const)
    mutable std::atomic<H3State> h3_state{H3State::INIT};

    //! Mutex for thread safety between I/O thread and handler threads
    mutable QoreThreadLock op_lock;

    //! Cached completed request hash (ref'd, or nullptr)
    mutable QoreHashNode* cached_request = nullptr;

    //! Protects @ref error_info, which the thread driving the operation records and any thread reads
    /** A leaf lock: no other lock is taken and no Qore code runs while it is held
    */
    mutable QoreThreadLock error_lock;

    //! Error info hash (ref'd, or nullptr); protected by @ref error_lock
    QoreHashNode* error_info = nullptr;
    //! Set (release) when @ref error_info is stored, under the lock that protects it; read (acquire) without a lock
    //! by hasError()
    std::atomic<bool> has_error{false};

    //! Keep-alive flag (QUIC connections are persistent)
    bool keep_alive = true;

    //! Headers-only mode
    bool headers_only;
    //! the maximum request body size (0 = unlimited), applied to each QUIC server operation that startReadRequest()
    //! creates, so that the connections accepted after startReadNextRequest() have it too
    int64_t max_request_body_size = 0;

    //! the listener's default bounds of the response bodies, applied to each QUIC server operation (qore#7653)
    bool send_bound_set = false;
    int64_t send_bound_min_rate = 0;
    int64_t send_bound_window_ms = 0;
    int64_t send_bound_stall_ms = 0;

    //! Shared connection limit counter, propagated to each QUIC server operation that startReadRequest() creates
    std::shared_ptr<HttpConnectionLimit> connection_limit;

    //! Effective drain timeout
    std::chrono::microseconds drain_timeout;

    //! Consecutive empty reads counter
    mutable int empty_read_count = 0;

    //! Timestamp when draining started
    std::chrono::steady_clock::time_point drain_start;

    //! Session ID being drained
    int64_t drain_session_id = 0;

    //! True once the inner operations have been taken to be aborted (see takeInnerOpsToAbortLocked()); under op_lock
    bool inner_ops_taken = false;
    //! the aborts of the inner operations: another abort returns once the one that took them has aborted them
    //! (qore#8496)
    ServerInnerAbortGate inner_abort_gate;

    //! True while shutdown() submits the shutdown notice of a session without op_lock; under op_lock
    bool shutdown_notice_pending = false;

    //! Set to true by continuePoll() when a request is stored; cleared by getOutput()
    mutable bool request_pending = false;

    //! Registered stream data Queues (composite key -> counted reference to the private data)
    /** The references are used for checks and pushes on the I/O thread without Qore interpreter overhead; they keep the
        private data when the Queue is deleted, which the references of the QPP layer to the objects do not (qore#9678).
        Protected by @c op_lock.
    */
    qore_keyed_string_map<Http3QueueRef> stream_queues;
    //! The keys of the stream_queues entries that are CONNECT tunnels (no WebSocket frame state); a draining server
    //! ends them (see checkStreamQueues()), protected by op_lock
    qore_keyed_string_set tunnel_stream_keys;

    //! Set under @c op_lock at the start of @ref closeStreamQueues() so any concurrent
    //! @ref registerStreamQueue() call from a handler thread that races shutdown
    //! short-circuits and pushes the NOTHING sentinel directly to the caller's
    //! Queue.  Mirrors @c Http2PollOperationPriv::stream_queues_closed.
    bool stream_queues_closed = false;

    //! Stream data notifications that arrived before listener registration
    qore_keyed_string_set pending_stream_data;

    //! The streams whose entries left @ref stream_queues, whose Queue objects onStreamData() releases (qore#7802)
    /** Protected by @c op_lock; each has a notification queued in @ref data_ready_streams, so the set is bounded by the
        notifications that have not run yet
    */
    qore_keyed_string_set released_queue_keys;

    //! The streams whose listeners onStreamData() releases (qore#7802): the tunnels whose records their sessions
    //! released, and the streams of a session that closed
    /** Protected by @c op_lock; bounded as @ref released_queue_keys
    */
    qore_keyed_string_set released_tunnel_keys;

    //! The releases taken by takeStreamRelease() whose registrations are not released yet; protected by @c op_lock
    size_t releases_in_progress = 0;

    //! Stream keys with data available (populated by continuePoll, consumed by controller)
    std::vector<std::string> data_ready_streams;

    //! Stream keys whose response transmission result is reported; see addResponseSendWatch().  Protected by
    //! @c op_lock.
    qore_keyed_string_set response_send_watches;

    //! Transmission results of watched responses awaiting dispatch by the controller.  Protected by @c op_lock.
    std::vector<std::pair<std::string, bool>> response_send_results;

    //! Stream keys of the watched responses that have been sent and whose callbacks have not been taken yet
    /** The operation can end before a worker delivers the result; see takeResponseSent().  Protected by @c op_lock.
    */
    qore_keyed_string_set sent_responses;

    //! Stream keys whose Qore-side listener wants a close notification
    /** Populated by @ref registerStreamCloseNotify() from
        @c Http3ServerPollOperation::registerStreamListener() and cleared by
        @ref deregisterStreamCloseNotify().  Protected by @c op_lock.
    */
    qore_keyed_string_set close_notify_streams;

    //! Stream keys with a listener that the peer reset, or whose QUIC session closed
    /** Read by @ref isStreamPeerClosed() from worker threads; written by @ref registerStreamCloseNotify() and, on the
        I/O thread, by @ref deliverSessionLifecycleEvents() / @ref closeSessionStreams().  Protected by @c op_lock.
        A reset of a stream without a listener is not recorded here: a client can reset any number of streams on a
        connection, and nothing would remove their entries, as this operation lives as long as the listener.  Entries
        are dropped by @ref deregisterStreamCloseNotify() and @ref takeStreamRelease(), so the set is bounded by the
        registered listeners.
    */
    qore_keyed_string_set peer_closed_streams;

    //! Persistent-session close-delivery Queues (session_id -> counted reference to the private data)
    /** Bound via registerPersistentSessionQueue(); continuePoll() pushes a
        {"type":"close"} hash on peer stream reset / session close.  Each entry
        holds a counted reference to the Queue's private data, as in stream_queues;
        the QPP layer holds the objects (persistent_session_queue_objs).  Protected
        by op_lock.
    */
    std::unordered_map<int64_t, Http3QueueRef> persistent_session_queues_;

    //! Lock for the pending-cert staging slot (separate from op_lock and the
    //! socket's priv->m so that setPendingCertificate() never contends with I/O)
    mutable QoreThreadLock pending_cert_lock;

    //! Pending replacement certificate (ref'd, or nullptr)
    QoreSSLCertificate* pending_cert = nullptr;

    //! Pending replacement private key (ref'd, or nullptr)
    QoreSSLPrivateKey* pending_pk = nullptr;

    //! Cheap flag probed on each continuePoll() entry to skip the lock fast path
    std::atomic<bool> has_pending_cert{false};

    static constexpr int MAX_EMPTY_READS = 100;

    // --- Internal methods (I/O thread only) ---

    DLLLOCAL QoreHashNode* handleReading(ExceptionSink* xsink);
    DLLLOCAL QoreHashNode* handleSending(ExceptionSink* xsink);
    DLLLOCAL QoreHashNode* handleDraining(ExceptionSink* xsink);
    DLLLOCAL void setError(const char* err, const char* desc, ExceptionSink* xsink);

    //! Check stream queues and populate data_ready_streams
    /** @param released receives the references of the entries removed, which the caller releases after @c op_lock */
    DLLLOCAL void checkStreamQueues(Http3QueueRefList& released);

    //! Deliver read_op's per-session lifecycle events to bound persistent-session
    //! Queues.  Drains peer-reset + session-close events from read_op and pushes
    //! {"type":"close"} to any persistent_session_queues_ entry for the affected
    //! session.  Called from continuePoll() under op_lock (I/O thread).
    /** @param released_queues receives the references of the entries removed, which the caller releases after
        @c op_lock
    */
    DLLLOCAL void deliverSessionLifecycleEvents(Http3QueueRefList& released_queues);

    //! Apply any staged cert/key swap; runs on the I/O thread before op_lock
    DLLLOCAL void applyPendingCertificate();
};

DLLLOCAL QoreClass* initHttp3ServerPollOperationClass(QoreNamespace& qorens);

#endif // _QORE_CLASS_HTTP3SERVERPOLLOPERATION_H
