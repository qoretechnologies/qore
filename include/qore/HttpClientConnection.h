/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    HttpClientConnection.h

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

#ifndef _QORE_HTTPCLIENTCONNECTION_H

#define _QORE_HTTPCLIENTCONNECTION_H

#include <qore/AbstractHttpPollConnection.h>
#include <qore/QoreThreadLock.h>

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <string>

// Forward declarations
class QoreHashNode;
class QoreObject;
class ExceptionSink;
class QoreChannel;
class HttpClientConnectionManagerBase;
class AbstractAsyncAction;
class HttpClientEventSink;
class QoreSandboxManager;

//! HTTP client protocol version
/** @since %Qore 3.0
*/
enum class HttpClientProtocol {
    H1,         //!< HTTP/1.1 over TCP or TCP+TLS
    H2,         //!< HTTP/2 over TCP (h2c direct) or TCP+TLS (ALPN "h2")
    H3,         //!< HTTP/3 over QUIC
    NEGOTIATE   //!< TCP+TLS with ALPN offer {"h2", "http/1.1"};
                //!< manager decides H1 vs H2 per connection
};

//! defined if HttpClientConnectionBase::tryReservePendingStream() is available and the idle timeout of a client
//! connection does not close it with a reserved stream (#6184)
/** @since %Qore 3.0
*/
#define QORE_HAS_HTTP_CLIENT_PENDING_RESERVATION 1

//! defined if HttpClientConnectionBase::setIdleCloseHold() is available (#6194)
/** @since %Qore 3.0
*/
#define QORE_HAS_HTTP_CLIENT_IDLE_CLOSE_HOLD 1

//! Abstract base for C++ HTTP client connections
/** This class wraps a protocol-specific poll operation (H1, H2, or H3) and
    a socket, submits the poll op to the global AsyncIoController, and exposes
    a small C++ API for synchronous submit-and-await semantics on top.

    This is the first phase (Phase P2) of porting the basics of
    @c HttpClientConnectionManager from Qore to C++.  Later phases add the
    pool, proxy handling, and protocol cache around this class and migrate
    @c QoreHttpClientObject (sync HTTPClient) to delegate here.

    The class inherits from @ref AbstractHttpPollConnectionPriv, which
    provides the connection state machine (CONNECTING → READY → CLOSED)
    used by the protocol-specific poll operation to signal readiness.

    @par Ownership
    The connection is ref-counted (via @ref AbstractPrivateData).  Callers
    typically hold a single strong ref and call @ref closeConnection before
    dropping the ref.  Dropping the last ref without calling
    @ref closeConnection triggers an implicit close in the destructor.

    @since %Qore 3.0
*/
class HttpClientConnectionBase : public AbstractHttpPollConnectionPriv {
    friend class qore_http_client_connection_base_ops;
public:
    //! Returns the protocol (H1, H2, or H3).
    /** Default returns H1.  Subclasses override.
    */
    DLLEXPORT virtual HttpClientProtocol getProtocol() const {
        return HttpClientProtocol::H1;
    }

    //! Returns the number of active streams on this connection.
    /** Default returns 0.  Subclasses override.
    */
    DLLEXPORT virtual int getActiveStreamCount() const {
        return 0;
    }

    //! Hook for the connection manager to push the configured idle timeout
    //! down to the protocol's poll-op proactive-close machinery.
    /** Default no-op.  H1 / H2 subclasses override to call
        @c setIdleTimeout on their poll-op priv.  H3 (QUIC) skips —
        ngtcp2's own idle / keepalive timers cover liveness.

        @param timeout_us idle timeout in microseconds; <=0 disables
    */
    DLLEXPORT virtual void setIdleTimeoutHook(int64_t timeout_us) {
        (void)timeout_us;
    }

    //! Hook for the connection manager to push the maximum size of a response body received into memory
    /** Default no-op.  The H1, H2, and H3 connections override it.  A response body that is returned whole and
        exceeds the maximum fails the request with \c HTTP-CLIENT-RESPONSE-BODY-TOO-LARGE; a body delivered
        incrementally to a streaming consumer is not limited.

        @param max_size the maximum size in bytes; <= 0 means no limit

        @since %Qore 3.0
    */
    DLLEXPORT virtual void setMaxResponseBodySizeHook(int64_t max_size) {
        (void)max_size;
    }

    //! Sets the encoding assumed for text response bodies whose encoding is not determined otherwise
    /** Default no-op.  The H1 and H2 connections override it; H3 response bodies are decoded by the caller.

        @param enc the assumed encoding; nullptr means ISO-8859-1

        @since %Qore 3.0
    */
    DLLEXPORT virtual void setAssumedEncodingHook(const QoreEncoding* enc) {
        (void)enc;
    }

    //! Returns the maximum concurrent streams this connection can host.
    /** Default 1 (HTTP/1.1 semantics).  H2 connections override to return
        their negotiated MAX_CONCURRENT_STREAMS setting (or the cap from
        the manager's options).  H3 connections similarly.

        @return the per-connection concurrent stream cap, or 0 for unlimited
    */
    DLLEXPORT virtual int getMaxConcurrentStreams() const {
        return 1;
    }

    //! Atomically checks capacity and reserves a stream slot.
    /** Returns @c true if a slot was reserved, @c false if the connection
        is at capacity or accepts no further requests (it is draining or
        closed).

        The code that took a reservation owns it and releases it exactly once with
        @ref releaseStreamReservation: after the submit of its request returns, whether the submit succeeded or
        failed (a submitted request is counted as an active stream of the connection before the submit returns), or
        when it abandons the request without submitting it.  No submit function releases a reservation (qore#7309):
        - the submit succeeds: the code that took the reservation releases it after the submit returns
        - the submit fails: the code that took the reservation releases it after the submit returns
        - the request is abandoned before it is submitted: the code that took the reservation releases it
        - the reservation is handed over (ex: @ref HttpClientConnectionManagerBase::finalizeAsyncConnection): the code
          that it is handed over to releases it

        The library's own callers release it with this method directly, not through the virtual
        HttpClientConnectionManagerBase::releaseConnection(), which does the same.

        Compares @ref getActiveStreamCount + @ref pending_stream_count
        against @ref getMaxConcurrentStreams under @ref reserve_lock —
        no TOCTOU race with concurrent reservers.

        When @a streaming_send is true, also reserves the per-connection
        streaming-send state used by H2/H3 DATA-frame push APIs.  This is
        separate from the protocol's multiplexed active-stream count:
        H2/H3 can carry many response streams, but each connection object
        has a single incremental request-body stream id.

        @param streaming_send true for a request whose body will be pushed
            incrementally via @ref pushSendData

        @return @c true on success, @c false at capacity or if the connection
            accepts no further requests

        @since %Qore 3.0
    */
    DLLEXPORT bool tryReserveStream(bool streaming_send = false);

    //! Releases a previously-reserved stream slot.
    /** Decrements @ref pending_stream_count; called exactly once for each reservation, by the code that took it (see
        @ref tryReserveStream).  A release without a reservation is an error of the caller: debug builds assert, and
        release builds leave the count at 0.

        @param streaming_send true when releasing a reservation created with
            @ref tryReserveStream "tryReserveStream(true)" whose request was not given to
            @ref submitRequestStreamingSend, which takes the streaming-send slot of the reservation whether it
            succeeds or fails; the stream reservation is released with this flag unset after that submit

        @since %Qore 3.0
    */
    DLLEXPORT void releaseStreamReservation(bool streaming_send = false);

    //! Converts a pending streaming-send reservation into active state.
    /** Direct users that bypass the connection manager also use this to
        claim the per-connection streaming-send slot before submitting a
        streaming-send request.

        @return @c true if the caller owns the streaming-send slot

        @since %Qore 3.0
    */
    DLLEXPORT bool beginStreamingSend();

    //! Releases the active streaming-send slot after end-of-request-body.
    /** This does not touch active response streams; it only makes the
        connection eligible for another incremental request body after
        @ref pushSendData "pushSendData(nullptr, 0)" has closed the previous one.

        If the body cannot be completed, this is called without @ref pushSendData "pushSendData(nullptr, 0)", which would
        make the server take the data sent so far for the whole body, and the request is given up with
        @ref cancelRequest() or HttpClientConnectionManagerBase::abandonRequest().

        @since %Qore 3.0
    */
    DLLEXPORT void finishStreamingSend();

    //! Returns the current pending (reserved-but-not-yet-submitted) count.
    DLLEXPORT int getPendingStreamCount() const;

    //! Called by the I/O thread when the connection's idle timeout expires: false if a stream is reserved or active
    /** Under @ref reserve_lock: with no hold (setIdleCloseHold()), no reserved stream and no active one (a request
        submitted since the operation found the connection idle; read with \a active_streams, or
        getActiveStreamCount() if it is nullptr), the
        connection is marked as closing for its idle timeout and accepts no further reservation (tryReserveStream()
        and tryReservePendingStream() fail), and true is returned; otherwise false is returned and the operation
        starts a new idle period, so that the reserved request is not closed under (#6184)

        @since %Qore 3.0
    */
    DLLEXPORT bool tryBeginIdleClose(active_stream_count_t active_streams, const void* op) override;

    //! Reserves a stream for a connection whose active streams are counted by its operation (a Qore-level connection)
    /** Like tryReserveStream(), with the active streams read with \a active_streams from the operation \a op and the
        limit given by the caller: fails if the connection is draining, closed or closing for its idle timeout, or if
        \a max_streams is not 0 and the active streams and the reservations reach it.  The active streams are read
        under @ref reserve_lock, as in tryBeginIdleClose(), which a release of a reservation takes: a submit counts its
        active stream before it releases its reservation, so a request that is being submitted is in one of the two
        counts, and two requests cannot reserve the last stream of a connection.  The draining and closed states are
        checked after the count, as in tryReserveStream(): a connection stops accepting requests before the response
        that ends it releases its stream, so a connection whose released stream is counted is seen draining.  The
        reservation is released with releaseStreamReservation(), as one of tryReserveStream(); the idle timeout of the
        connection's operation does not close a connection with a reservation (#6184).

        @param active_streams returns the active streams of the operation \a op
        @param op the connection's operation
        @param max_streams the most streams of the connection; 0: no limit

        @return true if a stream was reserved

        @since %Qore 3.0 (@ref QORE_HAS_HTTP_CLIENT_PENDING_RESERVATION)
    */
    DLLEXPORT bool tryReservePendingStream(active_stream_count_t active_streams, const void* op, int max_streams);

    //! Holds the connection against its idle timeout, or releases the hold
    /** While held, tryBeginIdleClose() returns false: the idle timeout of the connection's operation does not close
        it, whether or not a stream is reserved; for a connection that a session holds between its requests (a leased
        connection of the Qore-level connection manager, #6194).  Set the hold before the reservation that it replaces
        is released, so that the connection is never without both.

        @param hold true to hold the connection, false to release the hold

        @since %Qore 3.0 (@ref QORE_HAS_HTTP_CLIENT_IDLE_CLOSE_HOLD)
    */
    DLLEXPORT void setIdleCloseHold(bool hold);

    //! Returns true if a response has been received on this connection
    /** A connection that has served a request can be closed by the peer while it is idle in the pool, so a
        request that fails on it because it was closed can be retried on a new connection

        @since %Qore 3.0
    */
    DLLLOCAL bool hasServedRequest() const {
        return served_request.load(std::memory_order_acquire);
    }

    //! Records that a response has been received on this connection
    /** @since %Qore 3.0
    */
    DLLLOCAL void setServedRequest() {
        served_request.store(true, std::memory_order_release);
    }

    //! Registers (or clears) the owning manager back-pointer for close
    //! notifications.
    /** When the connection's state transitions to CLOSED for the first
        time, @ref AbstractHttpPollConnectionPriv::onClosedHook fires; if
        a manager has been registered via this setter, the hook invokes
        @c manager->onConnectionClosed(this) so the manager can evict the
        connection from its pool promptly.

        Callback lifetime: @ref onClosedHook holds @c onclose_lock while it
        invokes the manager's nonblocking notification hook.  Therefore
        @c setManager(nullptr) does not return until any callback that already
        observed the manager has completed.  See section 7.2 of
        @c design/http-client-manager-cpp-port.md for the full ordering
        rules.

        @param mgr the manager to notify on close, or @c nullptr to clear

        @note Callers MUST clear the back-pointer (via
        @c setManager(nullptr)) before destroying the manager — otherwise
        the I/O thread could fire @ref AbstractHttpPollConnectionPriv::onClosedHook
        on a manager that is mid-destruction (UAF).  This applies to every
        reference the manager releases without keeping the connection in its
        pool, also to a connection that is already closed: the connection is
        marked closed, and its waiters are woken, before the I/O thread calls
        the hook, so the hook of a connection found closed can still be to
        come.  HttpClientConnectionManagerBase::getAttachedConnectionCount()
        counts the connections whose back-pointer is set to a manager.

        @since %Qore 3.0
    */
    DLLEXPORT void setManager(HttpClientConnectionManagerBase* mgr);

    //! @ref AbstractHttpPollConnectionPriv hook — invoked exactly once on
    //! the first close transition (from any thread).  Forwards to the
    //! registered manager (if any).
    /** Subclasses generally do NOT need to override this — the base
        class implementation handles dispatch via the @ref setManager
        back-pointer.  Override only when additional close-time work is
        needed (e.g., a protocol-specific notification beyond the
        manager dispatch).

        @since %Qore 3.0
    */
    DLLEXPORT void onClosedHook() override;

    //! Submit a request; returns a hash with @c stream_id (int) and
    //! @c future (Future) keys.
    /** The returned Future resolves with the response hash when the I/O
        thread completes the request, or rejects with a protocol error
        if the request fails.  The protocol-specific @c PromiseAction holds
        its own ref on the underlying @c QorePromise so the Promise stays
        alive until the action runs — callers therefore only need to keep
        the Future ref.

        @param method HTTP method (e.g. "GET", "POST")
        @param path request path (e.g. "/api/users")
        @param headers optional request headers (may be nullptr)
        @param body optional request body (may be nullptr if @a body_len is 0)
        @param body_len request body length in bytes
        @param xsink exception sink
        @param event_sink optional event sink reporting the protocol events of this request to the
            event queue of the client that issued it; the sink is attached to the completion action of
            the request, because the connection is shared between requests

        @note The submit functions release no stream reservation: the code that reserved the stream of the request
        (@ref tryReserveStream) releases it after the submit returns, on success or failure (qore#7309)

        @return a newly-allocated hash with the keys described above
            (caller owns); @c nullptr on error (@a xsink is set)

        @throw HTTPCLIENT-STATE-ERROR if the connection is not READY
            (call @ref waitForReadyOrError first) or has been closed
        @throw HTTP1-ERROR (or protocol equivalent) if the request body
            is of an unsupported type
    */
    DLLEXPORT virtual QoreHashNode* submitRequest(const char* method, const char* path,
        const QoreHashNode* headers, const void* body, size_t body_len,
        ExceptionSink* xsink, HttpClientEventSink* event_sink = nullptr);

    //! Submits a streaming request with Channel-based response delivery
    /** Like @ref submitRequest but uses a @c QoreChannel for incremental
        response delivery (headers, body chunks, end_stream sentinel).

        @param method HTTP method (GET, POST, etc.)
        @param path request path
        @param headers optional request headers
        @param body optional complete request body
        @param body_len body length in bytes
        @param channel_out receives a ref'd QoreChannel* on success
        @param xsink exception sink
        @param event_sink optional event sink for the protocol events of this request; see
            @ref submitRequest
        @return stream ID on success; -1 on error

        @since %Qore 3.0
    */
    DLLEXPORT virtual int64_t submitRequestStreaming(const char* method, const char* path,
        const QoreHashNode* headers, const void* body, size_t body_len,
        QoreChannel*& channel_out, ExceptionSink* xsink,
        HttpClientEventSink* event_sink = nullptr);

    //! Submits a request with a caller-provided async completion action.
    /** Like @ref submitRequest but uses the caller's
        @ref AbstractAsyncAction instead of creating a PromiseAction
        internally.  Used by the conn_mgr poll operation to install a
        @c PromiseNotifierAction that signals an @c EventNotifier when
        the response is ready.

        Default implementation raises @c HTTPCLIENT-NOT-IMPLEMENTED;
        H1/H2/H3 subclasses override to dispatch through their
        protocol-specific poll operation.

        @param method HTTP method
        @param path request path
        @param headers optional request headers
        @param body optional request body (may be nullptr)
        @param body_len body length
        @param action the action to use — ownership transferred on
            success, dereffed on failure
        @param xsink exception sink

        @return stream id on success, -1 on failure

        @since %Qore 3.0
    */
    DLLEXPORT virtual int64_t submitRequestWithAction(const char* method, const char* path,
        const QoreHashNode* headers, const void* body, size_t body_len,
        AbstractAsyncAction* action, ExceptionSink* xsink);

    //! Submits a request with streaming send (body pushed incrementally via pushSendData)
    /** The initial request headers are sent without a body. The caller then pushes
        body chunks via @ref pushSendData and signals end-of-body with pushSendData(nullptr, 0).
        If @a streaming_recv is true, the response is delivered via @a channel_out;
        otherwise a Future hash is returned in the result.

        The streaming-send slot of a reservation taken with @ref tryReserveStream "tryReserveStream(true)" is taken
        by this call whether it succeeds or fails: it becomes the active streaming-send state of the connection
        (see @ref beginStreamingSend), or it is released.  The stream reservation stays with the caller, which
        releases it with @ref releaseStreamReservation "releaseStreamReservation(false)" after this call returns
        (qore#7309).

        @param method HTTP method
        @param path request path
        @param headers optional request headers
        @param streaming_recv if true, response delivered incrementally via Channel
        @param channel_out receives a ref'd QoreChannel* when streaming_recv is true
        @param xsink exception sink
        @param event_sink optional event sink for the protocol events of this request; see
            @ref submitRequest
        @return result hash on success, nullptr on error

        @since %Qore 3.0
    */
    DLLEXPORT virtual QoreHashNode* submitRequestStreamingSend(const char* method, const char* path,
        const QoreHashNode* headers, bool streaming_recv,
        QoreChannel*& channel_out, ExceptionSink* xsink,
        HttpClientEventSink* event_sink = nullptr);

    //! Push body data for a streaming send request
    /** @param data body chunk pointer (nullptr signals end-of-body)
        @param len data length (0 when data is nullptr)
        @param xsink exception sink

        @since %Qore 3.0
    */
    DLLEXPORT virtual void pushSendData(const void* data, size_t len, ExceptionSink* xsink);

    //! Set HTTP trailers for a streaming send request
    /** Must be called before the final pushSendData(nullptr, 0).

        @param trailers hash of trailer key-value pairs
        @param xsink exception sink

        @since %Qore 3.0
    */
    DLLEXPORT virtual void setTrailers(const QoreHashNode* trailers, ExceptionSink* xsink);

    //! Abandons a request whose caller has stopped waiting for its response.
    /** Called when a synchronous submit-and-await caller leaves its wait
        without a result — thread cancellation, a request timeout, or any
        other interruption.  The submitted request is still live on the I/O
        controller at that point: its completion action still holds the
        caller's %Promise, the protocol still counts the stream as active,
        and the peer is still serving (or waiting to serve) the exchange.
        Returning without abandoning it strands all three.

        The implementation settles the request's completion action with a
        protocol-specific cancellation error and stops the exchange on the
        wire.  HTTP/1.1 is serial and cannot resynchronize mid-response, so
        an exchange that already started closes the connection (the peer
        sees EOF and the connection is never reused); a request that has not
        reached the wire is dropped and the connection stays usable.
        Multiplexed protocols reset only this stream, so unrelated
        concurrent streams on the same connection survive.

        This is best-effort and race-free against completion: a request that
        finished while the caller was leaving its wait is reported as not
        cancelled, and nothing is torn down.

        @param stream_id the stream ID returned in the @c stream_id key of
            @ref submitRequest's result hash
        @param xsink exception sink for an error that kept the exchange from
            being stopped on the wire: the peer can go on sending the response,
            and the caller closes the connection; callers pass a sink separate
            from the one carrying the exception that ended the wait

        @return @c true if the request was still in flight and was
            cancelled; @c false if it had already completed (nothing was
            cancelled and the connection was left untouched)

        @note Default implementation returns @c false; H1 / H2 / H3
        subclasses override.

        @since %Qore 3.0
    */
    DLLEXPORT virtual bool cancelRequest(int64_t stream_id, ExceptionSink* xsink);

    //! Close the connection and release controller resources
    /** After this call, @ref AbstractHttpPollConnectionPriv::isClosed returns true and no further requests
        can be submitted.  Any in-flight request is rejected with
        @c HTTP1-ABORT (or protocol equivalent).

        Default: calls @ref setClosed.  Subclasses override to also abort
        the poll op and cancel the controller submission.
    */
    DLLEXPORT virtual void closeConnection(ExceptionSink* xsink);

protected:
    //! RAII cleanup for a claimed streaming-send slot.
    /** Used by protocol subclasses while constructing a streaming-send
        request.  If setup fails, the guard releases the active flag.  It
        does not end the body of a request that has been submitted: the
        subclass gives such a request up.

        @since %Qore 3.0
    */
    class DLLEXPORT StreamingSendSetupGuard {
    public:
        DLLEXPORT explicit StreamingSendSetupGuard(HttpClientConnectionBase* conn);
        DLLEXPORT ~StreamingSendSetupGuard();

        StreamingSendSetupGuard(const StreamingSendSetupGuard&) = delete;
        StreamingSendSetupGuard& operator=(const StreamingSendSetupGuard&) = delete;

        //! Marks that a protocol stream was submitted
        DLLEXPORT void markSubmitted();

        //! Leaves the active streaming-send slot open for caller-driven
        //! @ref pushSendData calls.
        DLLEXPORT void keepOpen();

    private:
        HttpClientConnectionBase* conn;
        bool submitted = false;
        bool keep_open = false;
    };

public:

    //! Blocks until the connection transitions out of CONNECTING
    /** @param timeout_ms wait budget in milliseconds; 0 returns at once if the connection is not ready yet, and a
            negative value waits without a limit
        @param xsink exception sink — set with a connection error if the
            connection transitioned to CLOSED with an error during the wait,
            or with \c THREAD-CANCELLED or \c PROGRAM-INTERRUPTED if the
            thread was cancelled or its program interrupted, which ends the
            wait at once

        @return @c true if the connection is READY; @c false if the wait
            timed out (no exception raised), the connection is CLOSED or the
            wait was interrupted (exception raised via @a xsink)
    */
    DLLEXPORT bool waitForReadyOrError(int64_t timeout_ms, ExceptionSink* xsink);

    //! Target hostname used for Host header and connect
    DLLEXPORT const char* getTargetHost() const {
        return target_host.c_str();
    }

    //! Target port
    DLLEXPORT int getTargetPort() const {
        return target_port;
    }

    //! True if the connection requires SSL/TLS
    DLLEXPORT bool isSslRequired() const {
        return ssl_required;
    }

    //! Default constructor for Qore subclass construction.
    /** Qore subclasses (HttpClientIo::HttpClientConnection) create the
        C++ priv via this default constructor; protocol-specific state
        lives in the Qore layer.

        The connection is opened for the calling code: its network sandbox, if any, is recorded (see
        checkSandboxUse()).
    */
    DLLEXPORT HttpClientConnectionBase();

    
    //! Sets the pool key for O(1) eviction by the connection manager
    /** Called by the manager when inserting the connection into the pool, with the pool's lock held.

        The key is set with the lock of the close notification (onClosedHook()), which reads it: a connection whose
        close notification has been sent already, which happens when a connection that is still connecting fails
        while it is added to the pool, gets no key, and the manager must not pool it, as no notification would
        remove it; a connection that gets the key sends its notification with it.

        @param key the pool key string

        @return true if the key was set, false if the connection's close notification has been sent already

        @since %Qore 3.0
    */
    DLLEXPORT bool setPoolKey(const std::string& key);

    //! Returns the pool key (empty if not in a pool)
    /** @since %Qore 3.0
    */
    DLLEXPORT const std::string& getPoolKey() const;

    //! Returns the referenced protocol-specific error hash (if any)
    /** The returned hash has @c err (string) and @c desc (string) keys;
        caller owns the returned ref (or nullptr if no error info is
        available).  Called internally by @ref waitForReadyOrError, and
        externally by async poll wrappers when the connection transitions
        to CLOSED.

        @since %Qore 3.0
    */
    DLLEXPORT virtual QoreHashNode* getReferencedErrorInfo() {
        return nullptr;
    }

    //! Lifetime barrier: concurrent-safe guard against use-after-free.
    /** Qore's connection APIs are reachable from any thread; a well-formed
        Qore program can <tt>delete rc</tt> from one thread while another is still
        executing <tt>rc.get()</tt>.  Libqore's contract is "Qore code cannot crash
        libqore", so the C++ connection MUST keep itself alive for the
        duration of any in-flight public method call regardless of when
        the destructor is invoked.

        @par Design

        A single atomic @c uint32_t packs two pieces of state:
          - Bit 31 (@ref INVALIDATED_BIT): set exactly once, by
            @ref markInvalidated, when the connection is being destroyed
            or @ref closeConnection is called.  Sticky — once set, never
            clears.
          - Bits 0..30 (@c IN_FLIGHT_MASK): count of @ref MethodGuard
            instances currently in the @em acquired state.

        @par Methods

        Every public method that dereferences protocol-specific state
        begins with @code{.cpp}
            MethodGuard g(this);
            if (!g.acquired()) {
                xsink->raiseException("HTTPCLIENT-STATE-ERROR",
                    "connection has been closed");
                return ...;
            }
        @endcode The guard's constructor CAS-increments the in-flight
        count unless the invalidated bit is already set, in which case it
        reports @c acquired()==false and the method returns a clean Qore
        exception.  The guard's destructor decrements the count and, if
        it observes the decrement dropping the count to zero while the
        invalidated bit is set, wakes a closer waiting in
        @ref drainInFlight.

        @par Close path

        @ref closeConnection (and the destructor, which calls
        @ref closeConnection) must invoke @ref markInvalidated then
        @ref drainInFlight before dereferencing protocol-specific members.
        After @ref drainInFlight returns, no in-flight call exists and no
        new one can start — the subsequent teardown is race-free.

        @par Concurrency properties
          - Uncontended cost per method call: one acq-rel CAS + one
            acq-rel fetch_sub on a single atomic.  On x86_64 both are
            hardware-LOCK ops, ~10-15 ns total.
          - Parallel method calls from multiple threads do not serialize
            against each other — the guard is a reader-writer pattern
            with close as the single writer.
          - Destructor waits for the specific in-flight calls that were
            already running; it never preempts a live method body.

        @since %Qore 3.0
    */
    static constexpr uint32_t INVALIDATED_BIT = 0x80000000u;
    static constexpr uint32_t IN_FLIGHT_MASK  = 0x7FFFFFFFu;

    //! RAII entry barrier for public methods.  See @c lifetime_state_.
    /** Acquire on method entry.  Check @ref acquired() before dereferencing
        any protocol-specific member; if @c false, the connection is in the
        process of being closed / destroyed and the method must return an
        error without touching further state.  Release is automatic at
        scope exit.

        Designed to be trivially cheap on the uncontended path.  Supports
        recursive acquisition on the same thread (via the count — not a
        mutex): nested calls each add one to the count and each release
        subtracts one.

        @since %Qore 3.0
    */
    class DLLEXPORT MethodGuard {
    public:
        DLLEXPORT explicit MethodGuard(HttpClientConnectionBase* c);
        DLLEXPORT ~MethodGuard();

        //! Non-copyable, non-movable — guards are stack-local.
        MethodGuard(const MethodGuard&) = delete;
        MethodGuard& operator=(const MethodGuard&) = delete;

        //! @return @c true if the guard incremented the in-flight count;
        //!     @c false if the connection was already invalidated.
        bool acquired() const { return acquired_; }

    private:
        HttpClientConnectionBase* conn_;
        bool acquired_;
    };

    //! Atomically sets the invalidated bit and returns the prior state.
    /** Idempotent — subsequent calls are no-ops w.r.t. the bit but still
        return the current state.  Called from @ref closeConnection (and
        the destructor) before @ref drainInFlight.

        @return the prior @c lifetime_state_ value; the caller can mask
            with @c IN_FLIGHT_MASK to observe how many calls were
            in flight at the moment of invalidation.
        @since %Qore 3.0
    */
    DLLEXPORT uint32_t markInvalidated();

    //! Returns @c true once @ref markInvalidated has been called: the connection is being closed or destroyed
    /** New calls on the connection are refused from then on, before @ref isClosed reports the close.

        @since %Qore 3.0
    */
    bool isInvalidated() const {
        return lifetime_state_.load(std::memory_order_acquire) & INVALIDATED_BIT;
    }

    //! Blocks until every in-flight @ref MethodGuard has released.
    /** Must be called AFTER @ref markInvalidated (otherwise new guards
        would keep acquiring while the caller waits).  Returns promptly
        when no call was in flight at invalidation time.

        @since %Qore 3.0
    */
    DLLEXPORT void drainInFlight();

    //! Returns the time that the connection was created, in microseconds on the monotonic clock
    /** The value is q_get_monotonic_us() when the connection was created, not a time of day: it only serves to measure
        the connection's age, which a step of the system clock does not change.  Set once in the protected
        constructor; never updated.  Used by
        @ref HttpClientConnectionManagerBase to enforce
        @ref HttpClientConnectionManagerBase::Options::max_age_ms at pool checkout.  Pure stored-state
        read — no syscall, no I/O thread coupling.
    */
    DLLEXPORT int64_t getCreatedUs() const {
        return created_us_;
    }

protected:
    //! Creates the connection for the calling code, whose network sandbox, if any, is recorded
    DLLEXPORT HttpClientConnectionBase(std::string target_host, int target_port, bool ssl_required);

    //! Releases the recorded network sandbox of the code that opened the connection
    DLLEXPORT ~HttpClientConnectionBase() override;

    //! Raises the stored protocol error for a closed connection, if available
    DLLEXPORT void raiseClosedSubmitError(const char* fallback_desc,
        ExceptionSink* xsink);

    std::string target_host;
    int target_port = 0;
    bool ssl_required = false;

    //! The network sandbox of the code that opened the connection, if any (referenced)
    /** Set when the connection is created, on the thread of the code that opens it, where the connect operation
        resolves the sandbox that it checks the connection against; see checkSandboxUse().
    */
    QoreSandboxManager* opener_policy = nullptr;

    //! Connection creation timestamp (epoch microseconds), born-at TTL.
    int64_t created_us_ = 0;

    //! Lock protecting @ref pending_stream_count.
    /** This is a leaf lock — it does not nest with other connection
        locks.  See section 7.2 of @c design/http-client-manager-cpp-port.md
        for the full lock-ordering rules.
    */
    mutable QoreThreadLock reserve_lock;

    //! Reserved-but-not-yet-submitted stream slots.  Protected by
    //! @ref reserve_lock.
    int pending_stream_count = 0;

    //! True once the connection's idle timeout decided to close it: no reservation is taken.  Protected by
    //! @ref reserve_lock (#6184)
    bool idle_closing = false;

    //! True while the connection is held against its idle timeout (setIdleCloseHold()).  Protected by
    //! @ref reserve_lock (#6194)
    bool idle_close_hold = false;

    //! The request bodies that a thread is sending on the connection now.  Protected by @ref reserve_lock.
    /** The connection is in use meanwhile, also if the server has answered the request already and no stream is active.
        Not @ref streaming_send_active, which stays set after a tunnel (extended CONNECT) that was dropped without
        an end (qore#9919)
    */
    int body_send_count = 0;

    //! Pending streaming-send reservations.  Protected by @ref reserve_lock.
    /** At most one is allowed because H2/H3 connection objects keep one
        active streaming-send stream id for incremental body pushes.
    */
    int pending_streaming_send_count = 0;

    //! True while an incremental request body is still open.
    /** Protected by @ref reserve_lock.  Cleared when the caller pushes
        the end-of-body sentinel or when the connection is closed.
    */
    bool streaming_send_active = false;

    //! Lock protecting @ref manager_ and its callback lifetime.
    /** @ref onClosedHook holds this lock through the manager notification.
        The notification only takes the manager's independent close-queue
        mutex and never @c pool_lock, so there is no connection/pool lock
        inversion.  A manager clearing the pointer waits here for a callback
        that already observed it, preventing a callback into destroyed
        manager state.
    */
    mutable QoreThreadLock onclose_lock;

    //! Owning manager back-pointer (raw, no ref).  Protected by
    //! @ref onclose_lock.
    /** Set/cleared by @ref setManager.  Read by @ref onClosedHook to
        dispatch the eviction call.  The manager destructor MUST call
        @c setManager(nullptr) on every connection it owns BEFORE
        freeing manager state — see the lifetime contract in section
        7.3 of @c design/http-client-manager-cpp-port.md.
    */
    HttpClientConnectionManagerBase* manager_ = nullptr;

    //! Pool key for O(1) eviction.  Set by setPoolKey() with @ref onclose_lock and the manager's pool lock held,
    //! read by the manager's onConnectionClosed (with @ref onclose_lock held) and closeAndEvict (with the pool lock
    //! held).
    std::string pool_key_;

    //! True once the close notification (onClosedHook()) has run; protected by @ref onclose_lock
    bool close_notified_ = false;

    //! Lifetime barrier state — see @ref MethodGuard.
    /** Packed: top bit @ref INVALIDATED_BIT + low 31 bits in-flight count.
        Declared @c mutable so @c const methods can also guard (we don't
        add one today, but future @c isFoo() reads could participate).
    */
    mutable std::atomic<uint32_t> lifetime_state_{0};

    //! True once a response has been received on this connection
    std::atomic<bool> served_request{false};

    //! Mutex + condvar coordinating @ref drainInFlight with the final
    //! @ref MethodGuard release.  @c close_cv_ is notified from
    //! @ref MethodGuard's destructor when it observes the count dropping
    //! to zero while @ref INVALIDATED_BIT is set, waking a closer blocked
    //! in @ref drainInFlight.
    mutable std::mutex close_mu_;
    mutable std::condition_variable close_cv_;
};

#endif // _QORE_HTTPCLIENTCONNECTION_H
