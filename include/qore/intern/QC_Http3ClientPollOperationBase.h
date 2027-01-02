/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QC_Http3ClientPollOperationBase.h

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

#ifndef _QORE_CLASS_HTTP3CLIENTPOLLOPERATIONBASE_H

#define _QORE_CLASS_HTTP3CLIENTPOLLOPERATIONBASE_H

#include "qore/intern/QC_SocketPollOperationBase.h"
#include "qore/intern/QC_SocketPollOperation.h"
#include "qore/intern/QorePollOperationValues.h"
#include "qore/intern/AsyncCompletionAction.h"
#include "qore/intern/HttpClientIdleCheck.h"
#include "qore/intern/QC_AbstractHttpPollConnection.h"
#include "qore/intern/AbstractHttpPollConnectionLink.h"
#include "qore/intern/QoreSocketObjectPrivate.h"

#include <algorithm>
#include <atomic>
#include <deque>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

class HttpClientEventSink;
class QorePollCompletionError;

class Http3ClientConnection;

//! C++ base for Http3ClientPollOperation providing SocketPollOperationBase fast path
/** This class implements the HTTP/3 client poll state machine (connecting, reading,
    wait_read, closed) entirely in C++, enabling the AsyncIoController to use the
    direct C++ continuePoll() fast path instead of evalMethod().

    The inner SocketQuicClientPollOperation handles QUIC packet I/O (ngtcp2/nghttp3).
    This class manages the HTTP/3 application-level state: stream callbacks, response
    draining, connection readiness notification, and error handling.

    Thread safety: continuePoll() runs on the I/O thread. submitRequest helper methods
    (beginSubmit, endSubmitOk, registerStream, etc.) run on application threads.
    Shared state is protected by stream_lock with careful lock ordering:
    sock->priv->m (held by inner continuePoll) -> stream_lock.

    @since %Qore 3.0
*/
class DLLLOCAL Http3ClientPollOperationPriv : public SocketPollOperationBase, public QorePollOperationValues {
#ifdef DEBUG
    friend class Http3ClientResponseRegistrationTest;
    friend class Http3ClientClosedRegistrationTest;
#endif
public:
    //! HTTP/3 client connection states
    enum class H3State {
        CONNECTING,
        READING,
        WAIT_READ,
        CLOSED
    };

    //! Creates the poll operation wrapping an inner QUIC client operation
    /** @param self the QoreObject wrapping this private data
        @param sock the UDP socket (referenced by caller, ownership transferred)
        @param inner the SocketQuicClientPollOperation (referenced by caller, ownership transferred)
    */
    DLLLOCAL Http3ClientPollOperationPriv(QoreObject* self, QoreSocketObject* sock,
            SocketQuicClientPollOperation* inner,
            AbstractHttpPollConnectionPriv* connection_priv);

    DLLLOCAL virtual ~Http3ClientPollOperationPriv();

    //! Disarms the link to the connection
    /** @see Http2ClientPollOperationPriv::disarmConnectionPriv
        @since %Qore 3.0
    */
    DLLLOCAL void disarmConnectionPriv() {
        if (connection_link) {
            connection_link->disarm();
        }
    }

    // --- SocketPollOperationBase overrides ---

    DLLLOCAL bool goalReached() const override {
        return false;  // long-running multiplexed operation
    }

    DLLLOCAL bool needsCloseOnComplete() const override {
        // Client QUIC connections use a dedicated UDP socket per connection;
        // close it when the connection reaches terminal state to prevent fd leak
        return h3_state.load(std::memory_order_acquire) == H3State::CLOSED
            && !controller_error.load(std::memory_order_acquire);
    }

    DLLLOCAL QoreHashNode* continuePoll(ExceptionSink* xsink) override;
    DLLLOCAL void abort(ExceptionSink* xsink) override;
    //! Fails the requests in progress if the controller ended the operation with an error of its own (qore#9096)
    DLLLOCAL bool handleCompletion(bool canceled, const QoreHashNode* ex_hash, ExceptionSink* xsink) override;
    DLLLOCAL QoreValue getOutput() const override;

    // --- Stream management (called from Qore app thread) ---

    //! Phase 1: advisory capacity check under lock
    DLLLOCAL void checkCapacity(int max_streams, ExceptionSink* xsink);

    //! Phase 2 enter: increment submits_in_progress under lock
    DLLLOCAL void beginSubmit();

    //! Phase 2 exit (success): add to pending_stream_ids, decrement submits_in_progress
    DLLLOCAL void endSubmitOk(int64_t stream_id);

    //! Phase 2 exit (failure): decrement submits_in_progress
    DLLLOCAL void endSubmitFail();

    //! Phase 3: register completion action; if buffered responses exist, claims drain ownership
    //! and returns a new strong reference to @a action (taken under stream_lock) for
    //! dispatchBufferedResponses(), which consumes that reference; otherwise returns nullptr
    /** @param stream_id the QUIC stream ID
        @param action the completion action (ownership of caller's initial ref transferred on success)
        @param need_cancel set to true if connection died
        @param xsink for exception handling
        @return referenced @a action if buffered responses must be dispatched by the caller, or nullptr
    */
    DLLLOCAL AbstractAsyncAction* registerStream(int64_t stream_id, AbstractAsyncAction* action,
        bool& need_cancel, ExceptionSink* xsink);

    //! Returns true if the end of the response of the stream is buffered (its whole response arrived before the
    //! stream's action was registered); stream_lock must be held
    DLLLOCAL bool hasBufferedResponseEndLocked(const std::string& sid) const;

    //! Dispatches buffered responses (and any responses queued by the I/O thread during dispatch, including a stream
    //! reset) in FIFO order, consuming the strong @a action reference returned by registerStream(), so no I/O-thread
    //! output overtakes a buffered response or releases @a action while it is dispatched (qore#8220, qore#8513)
    DLLLOCAL void dispatchBufferedResponses(int64_t stream_id, AbstractAsyncAction* action,
        ExceptionSink* xsink);

    //! Ends a non-final I/O-thread delivery after handleReading() invoked action->execute() outside stream_lock
    //! (qore#8221): releases active dispatch ownership and delivers any deferred cancel or connection-close error once
    DLLLOCAL void endIoPartialDispatch(int64_t stream_id, AbstractAsyncAction* action, ExceptionSink* xsink);

    //! Wakes the listeners of the given streams, whose requests the failure of the connection ended (issue #6965)
    /** The streams registered for notifications (@ref notify_streams) are removed from it and queued in
        @ref data_ready_streams; takes stream_lock
    */
    DLLLOCAL void wakeFailedStreamListeners(const std::vector<int64_t>& failed_streams);

    //! Complete a stream normally: removes and derefs the action without signaling an error
    /** Removes the stream from @ref stream_actions (or moves an SSE-eligible ChannelAction to
        @ref completed_channel_actions) and decrements @ref active_stream_count.
    */
    DLLLOCAL bool completeStream(int64_t stream_id, ExceptionSink* xsink);

    //! Mark a client-side HTTP/3 response stream for incremental body delivery
    DLLLOCAL int setStreamStreaming(int64_t stream_id, ExceptionSink* xsink);

#ifdef DEBUG
    //! Wakes the I/O thread and holds at QoreDbgHttpHoldPoint::Http3Register if armed
    DLLLOCAL void dbgHoldBeforeRegister();
#endif

    //! Cancel a stream: removes and derefs the action
    /** The action of a stream whose responses are being dispatched by an active owner (@ref buffered_dispatch) is
        not called here: the owner delivers the cancel's error (dispatchBufferedResponses() / endIoPartialDispatch()),
        so that the request's result is delivered once (qore#8214, qore#8221)

        @param stream_id the QUIC stream ID
        @param xsink for exception handling
        @return true if the stream was found and cancelled, or if its response had completed while the stream is still
        open (it must then still be reset; qore#7443)
    */
    DLLLOCAL bool cancelStream(int64_t stream_id, ExceptionSink* xsink);

    //! Records on the stream's frame state that the application sends its close frame itself; see
    //! ChannelAction::markFrameStateCloseSent()
    DLLLOCAL int markFrameStateCloseSent(int64_t stream_id, ExceptionSink* xsink);

    //! Installs a WebSocket frame-state decoder on a CONNECT stream's action
    /** Attaches a WebSocketStreamFrameState to the ChannelAction already
        registered for @a stream_id.  The install drains items buffered in
        the channel into the decoder and publishes the frame state under
        the ChannelAction's per-action mutex, so no drain-vs-install race
        with in-flight I/O-thread execute() calls is possible.

        @param stream_id    the QUIC stream ID to upgrade
        @param msg_queue    Queue for typed frame hash delivery (ref transferred)
        @param initial      optional already-consumed response item whose body
                            bytes are fed to the decoder before the drain
        @param xsink        exception sink (raises HTTPCLIENT-STREAM-CLOSED if
                            the stream is not found or already complete)

        @since %Qore 3.0
    */
    DLLLOCAL void installFrameState(int64_t stream_id, Queue* msg_queue,
        QoreValue initial, int64_t max_message_size, ExceptionSink* xsink);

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

    //! Wait on stream_capacity_cond (for STREAM_ID_BLOCKED retry)
    DLLLOCAL void waitStreamCapacity(int64_t timeout_ms);

    //! Set error and close state (for connection death during submit)
    /** @param err the error code
        @param desc the description
        @param arg the argument of the error, if any, for example the TLS alert of the peer (qore#9096); the caller's
        reference is not taken over
    */
    DLLLOCAL void setSubmitError(const char* err, const char* desc, QoreValue arg = QoreValue());

    //! Submit a request to the QUIC layer with the full multi-phase protocol
    /** Handles checkCapacity, beginSubmit, inner op submit, registerStream,
        endSubmitOk/Fail. Called from Http3ClientConnection C++ methods.
        @param method HTTP method
        @param path request path
        @param headers request headers (QoreHashNode*)
        @param body request body (may be nullptr)
        @param body_len body length
        @param streaming if true, submit as streaming (no END_STREAM on headers)
        @param action completion action (ownership transferred; deref'd on failure)
        @param max_streams max concurrent streams
        @param xsink exception sink
        @return stream ID on success, -1 on failure
    */
    DLLLOCAL int64_t submitRequest(const char* method, const char* path,
        const QoreHashNode* headers, const void* body, size_t body_len,
        bool streaming, AbstractAsyncAction* action, int max_streams,
        ExceptionSink* xsink);

    //! Accounts for streaming request body bytes before pushing them on @a stream_id
    DLLLOCAL void prepareStreamSendData(int64_t stream_id, int64_t bytes);

    //! Rolls back pre-accounted streaming request body bytes if the push failed
    DLLLOCAL void rollbackStreamSendData(int64_t stream_id, int64_t bytes);

    //! Stamps streaming request upload completion and advances recv_start_us before sending FIN; returns stamped ts
    DLLLOCAL int64_t prepareStreamSendEnd(int64_t stream_id, int64_t& saved_recv_start_us,
            int64_t& saved_recv_last_us);

    //! Rolls back pre-stamped streaming request upload completion if sending FIN failed
    DLLLOCAL void rollbackStreamSendEnd(int64_t stream_id, int64_t stamped_us, int64_t saved_recv_start_us,
            int64_t saved_recv_last_us);

    //! Marks streaming request upload complete on @a stream_id and emits send stats/warnings
    DLLLOCAL void finishStreamSendData(int64_t stream_id);

    // --- Accessors ---

    DLLLOCAL bool isClosed() const {
        return h3_state.load(std::memory_order_acquire) == H3State::CLOSED;
    }

    DLLLOCAL bool isReady() const {
        H3State s = h3_state.load(std::memory_order_acquire);
        return s == H3State::READING || s == H3State::WAIT_READ;
    }

    //! Waits for the server's HTTP/3 SETTINGS before an extended CONNECT request (RFC 9220); raises and returns -1 on
    //! timeout
    /** The connection is ready at the end of the QUIC handshake, and the server's SETTINGS, the first frame of its
        control stream (RFC 9114 section 6.2.1), can arrive after it; a client must not send an extended CONNECT
        before the SETTINGS advertised SETTINGS_ENABLE_CONNECT_PROTOCOL (RFC 9220 section 3), and every other request
        is sent at once (RFC 9114 section 7.2.4.2).  The wait ends when the SETTINGS arrive or the connection is
        closed (then the submission reports why), or at the connect deadline (see setConnectTimeout()), with
        HTTP3-EXTENDED-CONNECT-ERROR.  The I/O thread and the continuePoll() workers never wait, as the I/O thread
        reads the SETTINGS: there, a request made before the SETTINGS arrived gets HTTP3-EXTENDED-CONNECT-ERROR from
        QuicSession::checkExtendedConnectAllowed()
    */
    DLLLOCAL int waitForExtendedConnectSettings(ExceptionSink* xsink);

    //! Sets the connect timeout, which also bounds the wait of an extended CONNECT for the server's SETTINGS
    /** Called once at construction, before the connection starts; the deadline is the time of the call plus the
        timeout (see waitForExtendedConnectSettings()); 0 or less means no deadline
    */
    DLLLOCAL void setConnectTimeout(int64_t connect_timeout_ms) {
        settings_deadline_us = connect_timeout_ms > 0
            ? q_clock_getmicros_monotonic() + connect_timeout_ms * 1000
            : 0;
    }

    //! Tells that no code can read datagrams of the connection: it belongs to a C++ connection (HTTPClient)
    /** Its requests are not released, unlike those of the stream handles of the Qore class
        (QuicSession::setApplicationReleasesStreams()), so datagrams would be kept until the connection closes.  Called
        once at construction, before the connection starts
    */
    DLLLOCAL void setNoDatagrams() {
        no_datagrams = true;
    }

    //! Sets the state of the open connection (READING or WAIT_READ) unless it was closed meanwhile; I/O thread only
    /** H3State::CLOSED is final.  Other threads close the operation too: a submitting thread records a refused
        submission with setSubmitError(), and abort() runs on any thread.  Such a close can happen while the I/O
        thread is between its check of the state and its store of the next one, so the store is a compare-exchange
        that never replaces H3State::CLOSED: a plain store would make the closed connection ready again, and it
        would take requests and never be closed by the I/O controller (see needsCloseOnComplete()).

        @param s the new state: H3State::READING or H3State::WAIT_READ
        @param site where the state is set, for the debug hook (see PollStateCloseHook)
    */
    DLLLOCAL void setOpenState(H3State s, const char* site);


    //! Can be called from any thread: reads @ref has_error, which is set when the error is stored under the stream lock
    DLLLOCAL bool hasError() const {
        return has_error.load(std::memory_order_acquire);
    }

    //! Returns the recorded error with a new reference, or nullptr if none was recorded; can be called from any thread
    /** Read under @c stream_lock, which the writers (setError(), setSubmitError()) hold while they record the error,
        so the hash is returned complete and safely published to the calling thread
    */
    DLLLOCAL QoreHashNode* getErrorInfo() const;

    //! Returns the code, description and argument of the recorded error; returns false if no error was recorded
    /** Read under @c stream_lock, as getErrorInfo()
    */
    DLLLOCAL bool getStoredError(std::string& err, std::string& desc, ValueHolder& arg) const;

    //! Raises the error of the end of the connection for a request that cannot be submitted because of it
    /** The error recorded for the connection, or, if the I/O thread has not recorded it yet, the one of the close of
        its QUIC session, with its argument, for example the TLS alert with which the server refused the client's
        certificate (qore#9096)

        @return true if the error has been raised, false if neither is known
    */
    DLLLOCAL bool raiseEndOnSubmit(ExceptionSink* xsink) const;

    //! Returns the number of active streams
    /** Read under @c stream_lock: every write happens under that lock, so an
        unlocked read is a data race that can return a stale count on a
        weakly-ordered host.  The connection manager's checkout reads this value
        twice — once unlocked via isConnectionAlive(), once under the
        reservation lock of the connection via tryReserveStream() — and a stale non-zero followed by a
        true zero makes an expired pooled connection look busy to the eviction check
        and free to the capacity check.  Matches
        Http2ClientPollOperationPriv::getActiveStreamCount().
    */
    DLLLOCAL int getActiveStreamCount() const {
        AutoLocker al(stream_lock);
        return active_stream_count;
    }

    //! Returns the stream limit set with setQuicStreamLimit(); read under @c stream_lock, which the setter holds
    DLLLOCAL int getQuicStreamLimit() const {
        AutoLocker al(stream_lock);
        return quic_stream_limit;
    }

    DLLLOCAL void setQuicStreamLimit(int limit) {
        AutoLocker al(stream_lock);
        quic_stream_limit = limit;
    }

    //! Sets the maximum size of a response body that is returned whole
    /** The QUIC session reads the value from the socket on each poll; see
        qore_socket_private::max_response_body_size

        @param max_size the maximum size in bytes; <= 0 means no limit
    */
    DLLLOCAL void setMaxResponseBodySize(int64_t max_size) {
        if (sock_obj) {
            qore_socket_object_private(sock_obj).setMaxResponseBodySize(max_size);
        }
    }

    //! Returns the time in microseconds since data was last received on the connection, or -1 if none was received
    /** Can be called from any thread
    */
    DLLLOCAL int64_t getDataIdleUs() const {
        return sock_obj ? qore_socket_object_private(sock_obj).getDataIdleUs() : -1;
    }

    DLLLOCAL int64_t getSessionId() const {
        return session_id.load(std::memory_order_acquire);
    }

    //! Releases the records that the session keeps for a stream that the caller is done with
    /** @param stream_id the stream ID
        @param application true if the application is done with the stream, which drops the datagrams that it has not
        read (QuicSession::releaseStream()); false when the response has ended (QuicSession::releaseStreamRecords())
    */
    DLLLOCAL void releaseStream(int64_t stream_id, bool application = false) {
        int64_t sid = session_id.load(std::memory_order_acquire);
        if (sock_obj && sid) {
            qore_socket_object_private(sock_obj).releaseQuicStream(sid, stream_id, application);
        }
    }

    //! Returns the address family of the connection once resolved, or AF_UNSPEC
    /** Can be called from any thread
    */
    DLLLOCAL int getAddressFamily() const {
        return inner_op ? inner_op->getAddressFamily() : AF_UNSPEC;
    }

    //! Returns true once the QUIC handshake has completed, also after the connection has closed
    /** Can be called from any thread
    */
    DLLLOCAL bool isHandshakeComplete() const {
        return inner_op && inner_op->isHandshakeComplete();
    }

    DLLLOCAL bool isQuicSessionOpen() const {
        if (!inner_op) {
            return false;
        }
        return inner_op->isOpen();
    }

    DLLLOCAL bool isGoawayReceived() const {
        return goaway_received.load(std::memory_order_acquire);
    }

    //! Requests a connection migration, which the I/O thread runs in its next read cycle
    /** Each request is one migration; requests are run in the order they were made.  The caller then wakes the
        socket of the connection on its controller and waits for the result with waitForMigration().

        Must not be called on an async I/O thread: the result can only be waited for on another thread.

        @param xsink raises \c HTTP3-CONNECTION-CLOSED if the connection is closed, \c HTTP3-STATE-ERROR if it is
        not connected yet, \c SOCKET-SYNC-ON-IO-THREAD-ERROR on an async I/O thread

        @return the ID of the request for waitForMigration(), or -1 if an exception was raised
    */
    DLLLOCAL int64_t requestMigration(ExceptionSink* xsink);

    //! Waits for the result of a migration requested with requestMigration()
    /** The timeout applies only while the migration has not been started by the I/O thread: when it expires, the
        request is withdrawn, so the connection is not migrated.  A migration that has started is always waited
        for; it makes no blocking calls.  The wait ends at once if the thread is cancelled or its program is
        interrupted; a migration that has started then still completes, and its result is discarded.

        @param id the ID returned by requestMigration()
        @param timeout_ms the time to wait for the I/O thread to start the migration; <= 0 means no timeout
        @param xsink raises the error of a failed migration (e.g. \c QUIC-MIGRATION-ERROR or \c SOCKET-CLOSED),
        \c HTTP3-MIGRATION-TIMEOUT, \c HTTP3-CONNECTION-CLOSED if the connection closed before the migration ran,
        or \c HTTP3-STATE-ERROR for an unknown request ID

        @return 0 if the connection was migrated, -1 if an exception was raised
    */
    DLLLOCAL int waitForMigration(int64_t id, int64_t timeout_ms, ExceptionSink* xsink);

    //! Get the socket object (returns a referenced QoreObject*)
    DLLLOCAL QoreObject* getReferencedSocket() const {
        if (self) {
            ExceptionSink xsink;
            return getReferencedSocketObject(&xsink);
        }
        return nullptr;
    }

    //! Registers a stream for onStreamData() notifications
    /** Called from Qore when setting up a CONNECT stream (WebSocket/SSE) to
        receive async notifications when data is dispatched for this stream.
        @param stream_id the QUIC stream ID
    */
    DLLLOCAL void registerStreamNotify(int64_t stream_id) {
        AutoLocker al(stream_lock);
        notify_streams.insert(stream_id);
    }

    //! Returns and clears the list of stream IDs with dispatched data
    /** Called by the controller after continuePoll() returns.
    */
    DLLLOCAL std::vector<int64_t> getAndClearDataReadyStreams() {
        AutoLocker al(stream_lock);
        std::vector<int64_t> result;
        result.swap(data_ready_streams);
        return result;
    }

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

#ifdef DEBUG
    //! Returns the private data of the operation's socket, the target of the QUIC client hold points (qore#9552)
    DLLLOCAL const void* dbgSocketKey() const {
        return sock_obj;
    }
#endif

protected:
    DLLLOCAL const char* getStateImpl() const override;

private:
    //! Inner C++ QUIC client poll operation (ref'd)
    SocketQuicClientPollOperation* inner_op;

#ifdef DEBUG
    //! True if the test hook held the responses during the last read pass; I/O thread only (issue #5839)
    bool dbg_read_pass_held = false;
#endif

    //! The socket object (ref'd)
    QoreSocketObject* sock_obj;

    //! tells idle streams from those whose data was not read yet
    HttpClientIdleCheck idle_check;

    //! Connection state (atomic for lock-free reads from app threads)
    std::atomic<H3State> h3_state{H3State::CONNECTING};

    //! QUIC session ID (set when handshake completes)
    std::atomic<int64_t> session_id{0};

    //! True when GOAWAY received from server
    std::atomic<bool> goaway_received{false};

    //! The deadline of the wait of an extended CONNECT for the server's SETTINGS (monotonic us; 0 = none)
    /** The start of the connection plus its connect timeout (see setConnectTimeout()); immutable after construction
    */
    int64_t settings_deadline_us = 0;

    //! True if no code can read datagrams of the connection (see setNoDatagrams()); immutable after construction
    bool no_datagrams = false;

    //! A connection migration requested by an application thread with requestMigration()
    struct MigrationRequest {
        enum class State {
            //! waiting for the I/O thread; the requester withdraws it when its timeout expires
            PENDING,
            //! being run by the I/O thread
            RUNNING,
            //! finished; @ref err has the error of a failed migration, if any
            DONE,
        };

        State state = State::PENDING;
        //! true if the requester stopped waiting while the migration ran; the I/O thread then discards the result
        bool abandoned = false;
        //! true once the I/O thread found no spare connection ID for the migration; it stays pending until one
        //! arrives
        bool conn_id_blocked = false;
        //! the error code of a failed migration; empty if the migration was made
        /** An exception is counted as active on the thread that raises it until it is handled on that thread, so
            the error is kept as its code, description and argument and raised again on the requester's thread,
            as for the error of a Future
        */
        std::string err;
        //! the description of the error of a failed migration
        std::string desc;
        //! the argument of the error of a failed migration
        QoreValue arg;
        //! true if trusted code raised the error: it is raised again with that origin (qore#9181)
        bool host_origin = false;

        DLLLOCAL ~MigrationRequest() {
            ExceptionSink xsink;
            arg.discard(&xsink);
        }

        //! Takes the error of a failed migration from a sink of the thread that raised it; clears the sink
        DLLLOCAL void takeError(ExceptionSink& xs);

        //! Sets the error of a migration that was not made
        DLLLOCAL void setError(const char* e, const char* d) {
            err = e;
            desc = d;
        }
    };

    //! True while a migration request is pending; read by the I/O thread without @ref migration_lock
    std::atomic<bool> migration_pending{false};

    //! Guards the migration request members; a leaf lock, never held while a migration runs
    mutable QoreThreadLock migration_lock;
    //! Signaled when a migration request is done, and when the operation closes
    QoreCondition migration_cond;
    //! Migration requests by ID, in the order they were made; guarded by @ref migration_lock
    std::map<int64_t, std::unique_ptr<MigrationRequest>> migration_requests;
    //! The ID of the last migration request; guarded by @ref migration_lock
    int64_t migration_seq = 0;
    //! True once the operation is closed: requests are refused; guarded by @ref migration_lock
    bool migration_closed = false;

    //! True while the first pending migration waits for a spare connection ID; I/O thread only
    /** The server replaces a connection ID that a migration retired a PTO after it was retired (see
        runMigrations()), in a NEW_CONNECTION_ID frame, so the migration is retried after each read of incoming
        packets
    */
    bool migration_blocked = false;

    //! Runs the pending migration requests in order (I/O thread, from handleReading())
    /** A migration for which the server has provided no spare connection ID stays pending, and the requests after
        it wait for it; @ref migration_blocked is set until it can be made.
    */
    DLLLOCAL void runMigrations();

    //! Fails the pending migration requests and refuses new ones; called when the operation closes
    DLLLOCAL void failMigrations();

    //! Consecutive empty reads counter
    int empty_read_count = 0;

    //! Set when a stream callback was dispatched during the current continuePoll
    bool response_dispatched = false;

    // --- Shared data (under stream_lock) ---

    mutable QoreThreadLock stream_lock;
    QoreCondition stream_capacity_cond;
    int stream_blocked_waiters = 0;
    int active_stream_count = 0;
    int submits_in_progress = 0;

    // QUIC client request IDs increase by four, but submissions can report them out of order.  Keep only
    // gaps below the largest reported ID while submissions overlap, never a record per completed request.
    int64_t highest_submitted_id = -4;
    std::map<int64_t, int64_t> submit_gaps;  // inclusive last ID -> inclusive first ID
    DLLLOCAL bool awaitingRegistrationLocked(const std::string& sid) const;

    int quic_stream_limit = 0;

    //! Stream completion actions: stream_id string -> ref'd action
    /** Actions are pure C++ (no Qore interpreter) — execute/executeError
        are called directly on the I/O thread without execValue().
    */
    std::unordered_map<std::string, AbstractAsyncAction*> stream_actions;

    //! Per-stream transfer timing for socket warning / usage accounting (protected by stream_lock)
    struct StreamTiming {
        int64_t send_start_us = 0;
        int64_t send_done_us = 0;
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

    //! Syncs QUIC-packet-written client request send progress from QuicSession into stream_timings
    DLLLOCAL void syncClientSendProgress(ExceptionSink* xsink);

    //! Completed raw streaming actions kept briefly for post-header parser install
    std::unordered_map<std::string, ChannelAction*> completed_channel_actions;

    //! Pending responses buffered during submit race window: stream_id -> FIFO of ref'd hashes
    std::unordered_map<std::string, std::deque<QoreHashNode*>> pending_responses;

    //! Per-stream active dispatch state (single FIFO drain owner for buffered dispatch or in-flight I/O partial delivery)
    struct BufferedDispatchState {
        //! FIFO of ref'd response hashes owned by the active drain owner (qore#8220)
        std::deque<QoreHashNode*> queue;
        //! Non-null if cancelStream() cancelled the stream during dispatch: holds the registration's ref (qore#8214)
        AbstractAsyncAction* cancelled_action = nullptr;
    };

    //! Streams with an active single-owner response dispatch (buffered dispatch on the registering thread, or a
    //! non-final delivery on the I/O thread; qore#8200, qore#8214, qore#8220, qore#8221)
    /** While a stream is in @ref buffered_dispatch:
        - Its action stays registered when the connection fails meanwhile (notifyPendingStreams()): the owner delivers
          queued responses first, and if none ended the stream, delivers the connection error once (qore#8200).
        - A cancel during dispatch (cancelStream()) removes the action from @ref stream_actions and keeps its ref in
          @ref BufferedDispatchState::cancelled_action for the owner, discarding undispatched queued responses and
          letting the owner deliver HTTP3-CANCELLED once outside @ref stream_lock (qore#8214, qore#8221).
        - Responses read by the I/O thread meanwhile (takeResponseAction()) are appended to
          @ref BufferedDispatchState::queue for the owner in FIFO order instead of being delivered concurrently or
          freeing the action (qore#8220).
        Removed by the owner when its queue empties, when an end_stream response is claimed, on callback exception,
        or in cleanup(). Guarded by @ref stream_lock.
    */
    std::unordered_map<std::string, BufferedDispatchState> buffered_dispatch;

    //! Stream IDs registered for onStreamData() notifications
    /** Populated by registerStreamNotify(); checked in handleReading() to signal
        data_ready_streams after ChannelAction dispatch, and in notifyPendingStreams(), which removes the streams that
        the failure of the connection notifies (issue #7695).  Guarded by stream_lock.
    */
    // keyed by stream ID (std::hash): bounded by the streams that the session may have open (qore#7750)
    std::unordered_set<int64_t> notify_streams;

    //! Stream IDs that had data dispatched in the last continuePoll cycle
    /** Populated by handleReading(); consumed by the controller via
        getAndClearDataReadyStreams() for onStreamData() worker dispatch.
    */
    std::vector<int64_t> data_ready_streams;

    //! Stream IDs between Phase 2 and Phase 3 of submit
    std::unordered_set<std::string> pending_stream_ids;

    //! The response headers of requests that were not registered when their header arrived: stream_id -> headers
    /** Kept for a request that is still being submitted or registered (the rule of takeResponseAction()), and
        reported by the thread that claims the request first, before the request's response is dispatched: the
        registration (registerStream()) or the dispatch of a response on the I/O thread (takeResponseAction()).
        The response of such a request can be complete before it is registered, so its header is not left for a
        later read cycle, which would report it after the response, or never.
    */
    std::unordered_map<std::string, std::vector<QuicResponseHeaderEvent>> pending_header_events;

    //! Error info (ref'd or nullptr)
    QoreHashNode* error_info = nullptr;
    //! Set (release) when @ref error_info is stored, under the lock that protects it; read (acquire) without a lock
    //! by hasError()
    std::atomic<bool> has_error{false};
    //! true after an error of the I/O controller itself: the controller decides whether the socket is closed
    /** The descriptor that the operation waited for may have been replaced; the new one is not the operation's
    */
    std::atomic<bool> controller_error{false};

    //! Connection C++ priv pointer guarded by @ref stream_lock.
    /** The constructor takes an explicit C++ ref for this pointer so the
        I/O thread can safely report ready/closed transitions even while an
        app thread clears user-visible connection refs.  The ref is released
        by @ref disarmConnectionPriv, @ref cleanup, or the first terminal
        direct notification path that clears this member.
    */
    //! The weak link to the connection C++ priv (qore#9092): the connection clears it when it is destroyed, and a use
    //! takes a reference of the connection from it; released in cleanup()
    AbstractHttpPollConnectionLink* connection_link = nullptr;


    static constexpr int MAX_DRAIN_ITERATIONS = 100;
    static constexpr int MAX_EMPTY_READS = 100;

    // --- Internal methods (I/O thread only) ---

    DLLLOCAL QoreHashNode* handleConnecting(ExceptionSink* xsink);
    /** @param xsink for exceptions
        @param ended the error with which the I/O controller ended the operation, if it did: the responses that have
        arrived are dispatched without more I/O, and the other requests fail with it
    */
    DLLLOCAL QoreHashNode* handleReading(ExceptionSink* xsink, const QorePollCompletionError* ended = nullptr);

    //! Routes a response drained from the QUIC session to its stream's request
    /** Returns the action of the response's stream, or buffers the response for a request that is still being
        submitted or registered (see registerStream()), which takes the buffered response when it registers.  The
        check and the buffering are made in one critical section under stream_lock, so a registration made at the
        same time either finds the response buffered or registered its action before the check; otherwise the
        response could be buffered after the registration had looked for it, and the request would never complete.

        @param sid the stream ID
        @param output the response; uniquely referenced, as a buffered response is modified; a buffered response is
        referenced for the buffer
        @param buffered set to true if the response was buffered
        @param xsink for exception handling
        @return the stream's action (referenced; the caller releases it), or nullptr if the response was buffered or
        belongs to no request
    */
    DLLLOCAL AbstractAsyncAction* takeResponseAction(const std::string& sid, QoreHashNode* output, bool& buffered,
            int64_t chunk_bytes, StreamTiming& completed_timing, bool& have_completed_timing,
            int64_t& chunk_usage_bytes, int64_t& chunk_usage_us, ExceptionSink* xsink);

    DLLLOCAL AbstractAsyncAction* takeResponseAction(const std::string& sid, QoreHashNode* output, bool& buffered,
            ExceptionSink* xsink) {
        StreamTiming ignored_timing;
        bool ignored_have = false;
        int64_t ignored_bytes = 0;
        int64_t ignored_us = 0;
        return takeResponseAction(sid, output, buffered, 0, ignored_timing, ignored_have,
            ignored_bytes, ignored_us, xsink);
    }

    //! Removes @a sid from @ref stream_actions (or moves an SSE-eligible ChannelAction to
    //! @ref completed_channel_actions) and decrements @ref active_stream_count; stream_lock must be held.
    //! Any action whose reference is dropped is returned in @a released_action to be deref'd outside stream_lock.
    DLLLOCAL bool completeStreamLocked(const std::string& sid, ReferenceHolder<AbstractAsyncAction>& released_action);

    //! Cleans up active dispatch state after a callback raised an exception (*xsink set): removes @a sid from
    //! @ref buffered_dispatch, @ref stream_actions, and @ref notify_streams, drops queued responses and action refs
    //! outside @ref stream_lock with a clean ExceptionSink, and releases the stream's records
    DLLLOCAL void cleanupDispatchOnException(int64_t stream_id, const std::string& sid, ExceptionSink* xsink);

    //! Reports the response header events of the streams whose header arrived, before their responses are dispatched
    /** Takes every response header recorded by the QUIC session: the header of a registered request is reported to
        the request's event sink, and the header of a request that is still being submitted or registered is kept in
        @ref pending_header_events until the request is claimed.  Called by the I/O thread before it dispatches the
        completed responses of a read cycle.

        @return 0 for OK, -1 if an exception was raised
    */
    DLLLOCAL int reportResponseHeaderEvents(QuicSession& session, ExceptionSink* xsink);

    //! Reports the response headers kept for a request in @ref pending_header_events and removes them
    /** Called with @ref stream_lock held by the thread that claims the request: the registration or the dispatch of
        a response, so that the header is reported before the response completes the request.  Reporting only queues
        the event (see HttpClientEventSink) and runs no Qore code.

        @param sid the stream ID
        @param action the request's action, whose event sink receives the events
    */
    DLLLOCAL void reportPendingHeaderEventsLocked(const std::string& sid, AbstractAsyncAction* action);

    //! Reports one response header event to an event sink
    /** @return 0 for OK, -1 if an exception was raised
    */
    DLLLOCAL static int reportResponseHeaderEvent(HttpClientEventSink& sink, const QuicResponseHeaderEvent& event,
            ExceptionSink* xsink);

    //! Records the error of the operation and closes it
    /** @param err the error code
        @param desc the error description
        @param xsink for exceptions
        @param arg the exception argument of the error, if any; kept in the \c arg key of the error info, so that a
        refused certificate (\c SOCKET-SSL-ERROR with \c ssl_verify_error) can be told apart from a failed connection
    */
    DLLLOCAL void setError(const char* err, const char* desc, ExceptionSink* xsink, QoreValue arg = QoreValue());
    //! Fails the requests that wait for a response with the error
    /** @param err the error code
        @param desc the error description
        @param xsink for exceptions
        @param arg the exception argument of the error, if any; not taken over
    */
    DLLLOCAL void notifyPendingStreams(const char* err, const char* desc, ExceptionSink* xsink,
            QoreValue arg = QoreValue());
    DLLLOCAL void cleanupPendingState();
    DLLLOCAL void fireReadyCallback(ExceptionSink* xsink);

    //! Wakes the threads waiting for the server's SETTINGS when the connection is closed
    DLLLOCAL void wakeSettingsWaiters();
};

DLLLOCAL QoreClass* initHttp3ClientPollOperationBaseClass(QoreNamespace& qorens);

//! Holds a reference to an HTTP/3 client poll operation taken by a reader of its connection
/** The connection releases the operation in a teardown that can run at any time, so a reader takes a reference of its
    own; a reader holds it while it runs in the connection's method (under its method guard, or under a lock of the
    caller), so its release must not run the operation's cleanup in the reader's thread
*/
typedef QorePollOpOffThreadRef<Http3ClientPollOperationPriv> Http3PollOperationReaderRef;

#endif // _QORE_CLASS_HTTP3CLIENTPOLLOPERATIONBASE_H
