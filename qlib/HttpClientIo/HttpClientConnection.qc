# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file HttpClientConnection.qc Abstract base for HTTP client connections

/* HttpClientConnection.qc Copyright 2026 Qore Technologies, s.r.o.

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
*/

#! Main namespace
public namespace HttpClientIo {

#! Abstract base class for HTTP client connections
/** This class provides the common interface and shared concrete methods for
    HTTP/1.1, HTTP/2, and HTTP/3 client connections.

    @par Thread Safety
    This class is thread-safe. All mutable state is protected by \c lock.

    @par Lock Ordering
    When both locks are needed, \c HttpClientConnection.lock must always be
    acquired before \c HttpClientPollOperation.stream_lock.  Never acquire
    in reverse order or a deadlock will result.
*/
public class HttpClientConnection inherits HttpClientConnectionBase {
    private {
        #! URL info (host, port, scheme)
        hash<auto> url_info;

        #! Lock for Qore-level shared members (last_activity, controller_ref); the stream reservations are counted
        #! in the C++ connection (HttpClientConnectionBase::tryReservePendingStream()), whose operation's idle timeout
        #! does not close a connection with a reservation (#6184)
        /** @note Connection state (state, ready_cond) is in the C++ base class
            AbstractHttpPollConnection. This lock only protects Qore members.
        */
        Mutex lock();

        #! Why the connection was closed: the first reason recorded (see setCloseReason()); qore#7443
        *string close_reason;

        #! Protects @ref close_reason, which is recorded also by code that holds @ref lock
        Mutex close_reason_lock();

        #! Maximum concurrent streams
        int max_concurrent_streams = DefaultMaxStreamsPerConnection;

        #! Connection ID
        int connection_id;

        #! Static counter for connection IDs (shared across protocols for globally unique IDs)
        static int next_connection_id = 0;

        #! Connect timeout
        timeout connect_timeout;

        #! Logger
        *LoggerInterface logger;

        #! Last activity timestamp (wall clock; reported, never used for eviction)
        date last_activity;

        #! Last activity on the monotonic clock, in microseconds
        /** Pool eviction ages must not be derived from the wall clock: it can be stepped
            (NTP, VM resume, manual set), and a backward step makes a connection that is past
            \c idle_timeout or \c max_age look young enough to hand out again, while a forward
            step evicts the whole pool at once.  @ref Qore::clock_get_monotonic_us() never goes
            backwards, so the age computed from it is always the real elapsed time.

            Kept alongside @ref last_activity rather than replacing it so that
            @ref getLastActivity() and @ref getConnectionInfo() keep reporting a wall-clock
            timestamp, which is what a human reading a connection dump expects.
        */
        int last_activity_mono_us;

        #! Connection creation timestamp (used by max_age eviction)
        /** Set once in the subclass constructor; never updated.  Used by
            @ref HttpClientConnectionManager to enforce
            @ref HttpClientConnectionManagerOptions::max_age at pool checkout.
        */
        date created_us;

        #! Connection creation time on the monotonic clock, in microseconds
        /** Set once in the constructor; never updated.  See @ref last_activity_mono_us for
            why @ref HttpClientConnectionManagerOptions::max_age is enforced against the monotonic clock and not @ref created_us.
        */
        int created_mono_us;

        #! Reference to AsyncSocketIoController for wake notifications
        *AsyncSocketIoController controller_ref;

        #! Proxy connection info (if using a proxy)
        *hash<auto> proxy_info;

        #! If GET requests can have a body; see @ref setAllowGetBody()
        bool allow_get_body = False;

        #! Weak reference to the connection manager (for completion dispatch)
        /** The manager holds the connection in its pool, and the I/O controller holds it while it is open: a strong
            reference would keep a manager that nobody uses any more until its last connection is closed.  The stream
            handles of the connection hold the manager (see @ref HttpClientStreamHandle::setManager()).
        */
        *HttpClientConnectionManager manager_ref;

        #! True once the manager processes the result that handleCompletion() gave it last
        /** The results of a connection are processed one after the other */
        bool manager_has_result = False;

        #! Pool key in the connection manager
        *string pool_key;

        #! True while this connection is exclusively leased for a persistent session
        /** A leased connection is skipped by the pool reuse scan (see
            @ref HttpClientConnectionManager::getConnection()), so no other request can
            borrow it.  Requests belonging to the lease reach it via the session pin
            (see @ref HttpClientConnectionManager::pinConnection()).  Used to keep a
            connection-scoped persistent transaction (HTTP/1.1) on exactly one socket. */
        bool leased = False;

        #! True once a request was submitted on the connection (qore#9143)
        /** See @ref markRequestCarried(); a single member, read and written without the connection's lock */
        bool carried_request = False;
    }

    private:internal {
        #! The test hook that a request calls right after it was submitted on its connection (see
        #! dbgSetAfterSubmitHook(); qore#10254): not readable by subclasses
        static *code<nothing(HttpClientConnection)> dbg_after_submit_hook;

        #! Static lock for connection ID counter
        static Mutex connection_id_lock();

        #! The ID of the Program whose code owns the connection, if known (qore#7544)
        /** The owner of the connection manager that created it, or the code that created it itself (see
            setConnectionOwner())
        */
        *int owner_pgm_id;

        #! True once the owner of the connection is set
        bool owner_set;

        #! The ID of the Program whose restricted code took the connection out of the pool (qore#7544)
        *int taker_pgm_id;

        #! The outcome of the happy-eyeballs race of which the connection was a candidate, once the race ended
        #! (qore#8913): \c error, the error of a race that failed (@ref nothing for a candidate that lost the race)
        *hash<auto> race_outcome;

        #! The error of the TCP candidate that failed before this HTTP/3 connection won their happy-eyeballs race, if
        #! any (qore#9096)
        *hash<auto> failed_leg_error;
    }

    #! Returns the protocol identifier: "h1", "h2", or "h3"
    abstract string getProtocol();

    #! Records the outcome of the async happy-eyeballs race of which the connection was a candidate; reserved for the
    #! code of this module (qore#8913)
    /** The connection manager records it, with the lock of its races held, before the race leaves the races in
        flight, so that a caller that sees that the connection is no longer an unresolved race leg (see
        @ref HttpClientConnectionManager::isUnresolvedRaceLeg()) also sees its outcome

        @param access the token of the module
        @param error the error of the race if it failed, or @ref nothing if another candidate won it (or the winner was
        not pooled, as the pool of its origin was full)

        @throw PERMISSION-DENIED the object is not the token

        @since HttpClientIo 1.0
    */
    final setRaceOutcomeFor(object access, *hash<ExceptionInfo> error) {
        HttpClientIoSocketAccess::check(access);
        race_outcome = {"error": error};
    }

    #! Returns @ref True if the connection was a candidate of an async happy-eyeballs race that ended without it
    /** Another candidate won the race and was pooled (or the winner was closed, as the pool of its origin was full):
        the connection was closed, which is not a failed connection attempt (qore#8922)

        @since HttpClientIo 1.0
    */
    bool lostRace() {
        return exists race_outcome && !race_outcome.error;
    }

    #! Returns the error of the async happy-eyeballs race of which the connection was a candidate, if the race failed
    /** The race failed (no candidate connected, the race was abandoned, or the manager is shutting down), and its
        error is the error of each of its candidates, for every caller that waited for the race (qore#8913)

        @return the error of the race, or @ref nothing if the connection was not a candidate of a race that failed

        @since HttpClientIo 1.0
    */
    *hash<ExceptionInfo> getRaceError() {
        return race_outcome.error;
    }

    #! Records the error of the TCP candidate that failed before the connection won their race; reserved for the code
    #! of this module (qore#9096)
    /** @param access the token of the module
        @param error the error of the poll operation of the HTTP/2 connection, or of the HTTP/1.1 connection that
        followed it

        @throw PERMISSION-DENIED the object is not the token

        @since HttpClientIo 1.28
    */
    final setFailedLegErrorFor(object access, hash<auto> error) {
        HttpClientIoSocketAccess::check(access);
        failed_leg_error = error;
    }

    #! Returns the error of the TCP candidate that failed before this HTTP/3 connection won their happy-eyeballs race
    /** The race succeeded, so nothing reports this error unless the winner fails before it served a request: the error
        of the request then names both (see @ref HttpClientConnectionManager::withFailedLegError())

        @return the error, or @ref nothing if no other candidate had failed when the connection won its race, or if it
        was not raced

        @since HttpClientIo 1.28
    */
    *hash<auto> getFailedLegError() {
        return failed_leg_error;
    }

    #! Sets the owner of the connection, once (qore#7544)
    /** Called by the constructor of a protocol's connection with the result of its caller check
        (HttpClientCallerExemption::check()): the owner of the connection manager that creates it, or the Program of
        the code that creates it itself

        @param owner_pgm_id the ID of the Program whose code owns the connection, if known

        @since HttpClientIo 1.0
    */
    private setConnectionOwner(*int owner_pgm_id) {
        AutoLock al(lock);
        if (owner_set) {
            return;
        }
        self.owner_pgm_id = owner_pgm_id;
        owner_set = True;
    }

    #! Returns @ref True if the calling code may take the socket of the connection as it is (qore#7544)
    /** Code that no sandbox restricts (@ref Qore::SandboxManager::isRestricted() "SandboxManager::isRestricted()"),
        and the code of the Program that owns the connection; fails closed: @ref False for restricted code whose
        Program is not known

        @since HttpClientIo 1.0
    */
    private bool callerOwnsConnection() {
        if (!SandboxManager::isRestricted()) {
            return True;
        }
        *int caller = SandboxManager::getCallerProgramId();
        AutoLock al(lock);
        return exists caller && exists owner_pgm_id && caller == owner_pgm_id;
    }

    #! Takes the connection out of the pool for restricted code that does not own it, if it is idle (qore#7544)
    /** The connection then belongs to the code that took it: its stream is reserved for good, so that the connection
        manager gives it to no other request, and it is leased, so that it is not closed for its idle time; the code that
        took it can take it again

        @return @ref True if the calling code took the connection, now or before; @ref False if it is not idle (another
        request uses it or reserved it), was taken by other code, or the calling code's Program is not known

        @since HttpClientIo 1.0
    */
    private bool takeIdleForRestrictedCaller() {
        *int caller = SandboxManager::getCallerProgramId();
        if (!exists caller) {
            return False;
        }
        {
            AutoLock al(lock);
            if (exists taker_pgm_id) {
                return taker_pgm_id == caller;
            }
        }
        # the reservation fails if a request uses the connection or reserved it, or if it is leased (its session's,
        # qore#6194), in one critical section; it is not released
        if (getOutstandingStreamCount() || !tryReserveStreamIntern(True)) {
            return False;
        }
        markTaken(caller);
        return True;
    }

    #! Takes the connection out of the pool for good for the restricted code of the given %Program (qore#7544)
    /** The manager gives it to no other request (see @ref tryReserveStream()), and it is leased, so that it is not
        closed for its idle time

        @param caller the ID of the %Program whose code takes the connection

        @return @ref True if the connection is that code's now, @ref False if other code took it before

        @since HttpClientIo 1.0
    */
    private bool markTaken(int caller) {
        {
            AutoLock al(lock);
            if (!markTakenLocked(caller)) {
                return False;
            }
        }
        setLeased(True);
        return True;
    }

    #! Takes the connection out of the pool for the code of the given %Program; the caller holds \c lock
    /** The caller leases the connection (setLeased()) once it released \c lock

        @return @ref True if the connection is that code's now, @ref False if other code took it before

        @since HttpClientIo 1.0
    */
    private bool markTakenLocked(int caller) {
        if (exists taker_pgm_id) {
            return taker_pgm_id == caller;
        }
        taker_pgm_id = caller;
        return True;
    }

    #! Returns @ref True if the calling code is restricted by a sandbox and does not own the connection (qore#7570)
    /** The code that the connection's caller checks refuse (see callerOwnsConnection()): it gets the connection of its
        request only as a view (@ref HttpClientStreamHandle::getConnectionView()).  Reserved for the code of this
        module (see HttpClientIoSocketAccess::callerIsRestrictedNonOwner())

        @param access the token of the module

        @since HttpClientIo 1.0
    */
    final bool callerIsRestrictedNonOwnerFor(object access) {
        HttpClientIoSocketAccess::check(access);
        return !callerOwnsConnection();
    }

    #! Returns @ref True if the restricted code of the given %Program took the connection out of the pool (qore#7570)
    /** @param access the token of the module (see HttpClientIoSocketAccess)
        @param pgm_id the ID of the %Program

        @since HttpClientIo 1.0
    */
    final bool isTakenByFor(object access, int pgm_id) {
        HttpClientIoSocketAccess::check(access);
        AutoLock al(lock);
        return exists taker_pgm_id && taker_pgm_id == pgm_id;
    }

    #! Returns @ref True if code that a sandbox restricts took the connection out of the pool (qore#7544)
    /** @since HttpClientIo 1.0
    */
    bool isTaken() {
        AutoLock al(lock);
        return exists taker_pgm_id;
    }

    #! Returns the poll operation for this connection
    abstract HttpClientPollOperation getPollOperation();

    #! Returns the underlying socket
    abstract Socket getSocket();

    #! Submits a request on this connection (protocol-specific)
    /** @param method HTTP method
        @param path request path
        @param headers request headers (optional)
        @param body request body (optional)
        @param promise Promise to resolve with the response (pure C++ dispatch)
        @param sent if given, to be set to @ref True as soon as the request can have reached the server, also when the
        method then raises an exception (qore#10254)
    */
    abstract int submitRequestImpl(string method, string path, *hash<auto> headers,
        *data body, Promise promise, *reference<bool> sent);

    #! Submits a request using CompositeAction (Promise + EventNotifier) — protocol-specific
    /** @param method HTTP method
        @param path request path
        @param headers request headers (optional)
        @param body request body (optional)
        @param promise Promise to resolve with the response
        @param notifier EventNotifier to signal after the Promise is resolved
        @param sent as for @ref submitRequestImpl()
    */
    abstract int submitRequestWithNotifierImpl(string method, string path, *hash<auto> headers,
        *data body, Promise promise, EventNotifier notifier, *reference<bool> sent);

    #! Cancels a request (protocol-specific)
    abstract cancelRequestImpl(int stream_id);

    #! Closes the connection (protocol-specific)
    abstract closeImpl(*timeout close_timeout);

    #! Common initialisation for every HttpClientConnection subclass.
    /** Centralises the bookkeeping every connection needs (URL, timeouts,
        logger, proxy, stream cap, activity / creation timestamps,
        connection ID) so subclasses can't drift.  Invoked from each
        subclass constructor via the parent-constructor syntax:
        @code
        constructor(...) : HttpClientConnection(url_info, connect_timeout,
                                                logger, max_streams, proxy_info) {
            # ... protocol-specific setup
        }
        @endcode

        Validation that must happen before this runs (e.g.\ H1's
        single-stream cap) belongs in a static helper called inside the
        parent-constructor argument list.

        @param url_info parsed URL info hash (host, port, scheme)
        @param connect_timeout TCP/TLS connect timeout
        @param logger optional logger
        @param max_streams maximum concurrent streams (H1 must pass 1)
        @param proxy_info parsed HTTP-proxy info (\c NOTHING for H3)
    */
    constructor(hash<auto> url_info, timeout connect_timeout,
            *LoggerInterface logger, int max_streams,
            *hash<auto> proxy_info) {
        self.url_info = url_info;
        self.connect_timeout = connect_timeout;
        self.logger = logger;
        self.proxy_info = proxy_info;
        self.max_concurrent_streams = max_streams;
        self.last_activity = now_us();
        self.created_us = self.last_activity;
        self.last_activity_mono_us = clock_get_monotonic_us();
        self.created_mono_us = self.last_activity_mono_us;
        connection_id = allocateConnectionId();
    }

    #! Sets whether GET requests on this connection can have a body
    /** Set by the connection manager from its \c allow_get_body option

        @since HttpClientIo 1.0
    */
    setAllowGetBody(bool allow) {
        allow_get_body = allow;
    }

    #! Returns @ref True if GET requests on this connection can have a body
    /** @since HttpClientIo 1.0
    */
    bool getAllowGetBody() {
        return allow_get_body;
    }

    #! Checks the framing of a request: its body, and the header fields that frame it or are specific to the connection
    /** @throw HTTPCLIENT-REQUEST-BODY-ERROR a GET request specifies a body or enables request-body streaming, and
        the \c allow_get_body option of the connection manager is not set
        @throw HTTPCLIENT-REQUEST-HEADER-ERROR a header field is refused on the protocol of this connection (see
        @ref httpclientio_request_headers)

        @since HttpClientIo 1.0
    */
    checkRequestBody(string method, *hash<auto> headers, *data body, bool body_streaming = False) {
        check_http_request_headers(headers, getProtocol() == "h1", body, body_streaming);
        if (!allow_get_body) {
            check_http_request_body(method, body, body_streaming);
        }
    }

    #! Sets the connection manager context for completion dispatch
    /** The connection does not keep the manager.

        @param mgr the connection manager that owns this connection
        @param key the pool key for this connection
        @note Called once during connection setup, before submission to the controller.
    */
    setManagerContext(HttpClientConnectionManager mgr, string key) {
        manager_ref := mgr;
        pool_key = key;
    }

    #! Called by the poll operation when onComplete fires
    /** Forwards to the connection manager's handleConnectionResult().  If the manager was deleted, or is being deleted
        in another thread, the connection serves no request any more, and is closed.

        @param result the poll result hash
        @note Called from a worker thread (dispatched by AsyncIoControllerPriv).
    */
    handleCompletion(hash<SocketPollResultInfo> result) {
        if (!exists pool_key) {
            return;
        }
        # held by this call, so that the manager is not deleted during it when its last holder releases it
        if (*HttpClientConnectionManager mgr = manager_ref) {
            manager_has_result = False;
            try {
                mgr.handleConnectionResult(pool_key, self, result);
                return;
            } catch (hash<ExceptionInfo> ex) {
                # the manager refuses the call only while it is being deleted
                if (manager_has_result || ex.err != "OBJECT-ALREADY-DELETED") {
                    rethrow;
                }
            }
        }
        # the code that took the socket over closes the connection
        if (isTakenOver()) {
            return;
        }
        defer_thread_cancel(sub () {
            setCloseReason("its connection manager was deleted");
            try {
                close();
            } catch () {
            }
        });
    }

    #! Records that the connection manager processes the result of the operation; for the code of this module
    /** @param access the token of the module
    */
    final setManagerHasResultFor(object access) {
        HttpClientIoSocketAccess::check(access);
        manager_has_result = True;
    }

    #! Returns @ref True if other code than the connection manager took the connection or its socket over
    /** That is code restricted by a sandbox that took the connection out of the pool (see @ref isTaken()) or the caller
        of an HTTP/1.1 upgrade request.  That code closes the connection: it stays open when the connection manager is
        deleted.
    */
    bool isTakenOver() {
        return isTaken();
    }

    #! Returns True if the connection can accept a new stream (advisory, no side effects)
    /** Allows both Ready and Connecting connections to accept streams, since
        the stream handle's request() method will wait for the connection to
        become ready before submitting the request.

        @note This is a pure query — it does not reserve a slot. Use
        \c tryReserveStream() for atomic check-and-reserve in connection
        selection paths where multiple threads compete.
    */
    bool canAcceptStream() {
        AutoLock al(lock);
        int cs = self.getConnectionState();
        return (cs == HttpClientConnectionState::Ready
                || cs == HttpClientConnectionState::Connecting)
            && (!max_concurrent_streams
                || (getPollOperation().getActiveStreamCount() + getPendingStreamCount())
                    < max_concurrent_streams);
    }

    #! Returns True if a request could reserve a stream of the connection now (advisory, no side effects; qore#8896)
    /** As @ref tryReserveStream() decides, without a reservation: a connection that restricted code took out of the
        pool has none, otherwise see @ref canAcceptStream()

        @note The connection manager's pool scan skips a leased connection before it calls this method, and a
        connection that restricted code took is leased; but it is leased after it is taken (markTakenLocked() runs
        under \c lock, setLeased() once \c lock is released), and a scan in between finds it taken and not leased:
        the check of the taker refuses it then, as @ref tryReserveStream() does
    */
    bool hasFreeStream() {
        {
            AutoLock al(lock);
            if (exists taker_pgm_id) {
                return False;
            }
        }
        return canAcceptStream();
    }

    #! Returns @ref True if the connection takes no new request for good: it is closed, or it is closing
    /** A connection is closing when it is draining (the server sent \c GOAWAY), or, for an HTTP/3 connection, when its
        QUIC session has closed (the server or a timeout closed it), which marks the connection closed next.  A
        connection that is closing never becomes usable again, so @ref tryReserveStream() fails for it.

        Does not block

        @since HttpClientIo 1.0
    */
    bool isClosing() {
        int cs = getConnectionState();
        return cs == HttpClientConnectionState::Closed || cs == HttpClientConnectionState::Draining;
    }

    #! Atomically checks capacity and reserves a stream slot
    /** Returns True if a reservation was made, False if the connection is at
        capacity or not in a usable state.

        @note The caller owns the reservation and releases it exactly once with \c releaseStreamReservation():
        after the submit of its request returns, whether the submit succeeded or failed (a submitted request is
        counted as an active stream before the submit returns), or when it abandons the request without submitting
        it.  No submit of the connection releases a reservation (qore#7309); a stream handle releases the reservation
        that the connection manager took for it (see @ref HttpClientStreamHandle::markReservationHeld()).

        @par Thread Safety
        The check and reservation happen under \c lock in one critical section,
        eliminating the TOCTOU gap that exists with separate
        \c canAcceptStream() + manual reservation..
    */
    bool tryReserveStream() {
        return tryReserveStreamIntern(False);
    }

    #! Reserves a stream slot; with \a unleased_only, only on a connection that is not leased (qore#7544)
    private:internal bool tryReserveStreamIntern(bool unleased_only) {
        AutoLock al(lock);
        # a connection that restricted code took out of the pool is never given to another request, whatever its
        # reservation and lease counters say: they can be changed with the connection's public methods (qore#7544)
        if (exists taker_pgm_id || (unleased_only && leased)) {
            return False;
        }
        int cs = self.getConnectionState();
        if (cs != HttpClientConnectionState::Ready
                && cs != HttpClientConnectionState::Connecting) {
            return False;
        }
        # the reservation is counted in the C++ connection, where the idle timeout of its operation sees it (#6184)
        # the active streams of the operation are read under the reservation lock of the C++ connection, so that a
        # request that is being submitted, whose reservation is released after its active stream is counted, cannot
        # leave its stream to another reservation
        return tryReservePendingStream(getPollOperation(), max_concurrent_streams);
    }

    #! Releases a pending stream reservation
    /** Called once for each reservation (see @ref tryReserveStream()), by the code that took it: after the submit of
        its request returns, on success or failure, or when the request is abandoned before submission (qore#7309)
    */
    releaseStreamReservation() {
        HttpClientConnectionBase::releaseStreamReservation();
    }

    #! Releases the stream reservation of a request whose time ran out before the connection was ready
    /** Several requests can reserve streams of a connection that is still connecting, each with its own deadline
        (see @ref tryReserveStream()), and asynchronous waiters can wait for it with a notifier.  A request whose
        deadline passes gives up only its own reservation, and the connection is not closed: the deadline belongs to
        the request, not to the connection, which keeps connecting, bounded by its own connect timeout, for the other
        waiters and, once ready, for later requests; the connection manager's idle eviction does not close a
        connection with a reservation (#6184, #6429, #6430).

        @param reserved @ref True if the request holds a reservation of the connection, which is released

        @since HttpClientIo 1.0
    */
    releaseExpiredReservation(bool reserved) {
        if (reserved) {
            HttpClientConnectionBase::releaseStreamReservation();
        }
    }

    #! Wakes the async I/O controller to flush pending protocol writes
    /** For HTTP/3 (QUIC), pending packets are produced and sent by the
        controller's I/O thread after a wake.  For HTTP/1.1 and HTTP/2
        (TCP), this is a no-op since TCP writes are synchronous.

    */
    flushPendingWrites() {
        # No-op for TCP-based protocols (H1, H2) — writes are synchronous
    }

    #! Returns the number of active streams
    int getActiveStreamCount() {
        return getPollOperation().getActiveStreamCount();
    }

    #! Returns the number of active streams plus pending reservations
    /** Pending reservations are stream handles assigned to this connection but
        not yet submitted to the protocol layer.  They must be treated as
        outstanding work for checkout-time eviction decisions.
    */
    int getOutstandingStreamCount() {
        AutoLock al(lock);
        # the reservations are read first: a submit counts its active stream before it releases its reservation, so
        # a request that is being submitted shows in one of the two counts (#6194)
        int pending = getPendingStreamCount();
        return pending + getPollOperation().getActiveStreamCount();
    }

    #! Returns the connection ID
    int getConnectionId() {
        return connection_id;
    }

    #! Records that a request was submitted on the connection (qore#9143)
    /** Called by @ref HttpClientStreamHandle when its request is submitted, outside of the locks of the stream and
        of the connection

        @note Internal API

        @since HttpClientIo 1.4
    */
    markRequestCarried() {
        carried_request = True;
    }

    #! Returns @ref True if a request was submitted on the connection
    /** A connection that only connected (as the one that a @ref HttpClientRequestPollOperation connects before it
        takes a stream for its request) carried none: the server cannot have ended it after it served requests, as
        it recycles connections (see @ref HttpClientConnectionManager::isRecycledConnectionFailure())

        @since HttpClientIo 1.4
    */
    bool hasCarriedRequest() {
        return carried_request;
    }

    #! Returns the last activity timestamp
    date getLastActivity() {
        AutoLock al(lock);
        return last_activity;
    }

    #! Returns the connection creation timestamp (born-at, never updated)
    date getCreationTime() {
        return created_us;
    }

    #! Returns the last activity time on the monotonic clock, in microseconds
    /** Use this, not @ref getLastActivity(), for any elapsed-time decision — see
        @ref last_activity_mono_us.
    */
    int getLastActivityMonotonicUs() {
        AutoLock al(lock);
        return last_activity_mono_us;
    }

    #! Returns the connection creation time on the monotonic clock, in microseconds
    /** Use this, not @ref getCreationTime(), for any elapsed-time decision — see
        @ref last_activity_mono_us.
    */
    int getCreationMonotonicUs() {
        return created_mono_us;
    }

    #! Records activity on this connection, updating both the wall and monotonic timestamps
    /** @note the caller must hold @ref lock
    */
    private touchActivityLocked() {
        last_activity = now_us();
        last_activity_mono_us = clock_get_monotonic_us();
    }

    #! Sets the controller reference for wake notifications
    setControllerRef(AsyncSocketIoController controller) {
        AutoLock al(lock);
        controller_ref = controller;
    }

    #! Handles the failure of a request's submit
    /** A connection-fatal error (see HttpClientConnectionManager::isConnectionErrorStatic()) ends the connection's
        use: it takes no new request.  The streams in progress on a multiplexed connection are not failed with it:
        their requests were sent and are being answered, so the connection drains (as after a GOAWAY) and is closed
        once they have completed; a request sent on it would otherwise be failed or sent again on another connection
        for the failure of a request that never got a stream (ex: the session had no stream ID left; qore#7443).
        Another error leaves the connection as it is.

        @param ex the error of the submit
    */
    private submitFailed(hash<ExceptionInfo> ex) {
        if (!HttpClientIo::HttpClientConnectionManager::isConnectionErrorStatic(ex.err)) {
            return;
        }
        # the request that failed has no stream: the active streams are those of other requests
        if (getActiveStreamCount() && !isClosed()) {
            setCloseReason(sprintf("a request could not be submitted (%s), and the streams in progress were "
                "completed first", log_get_masked_exception_summary(ex)));
            self.setDraining();
            return;
        }
        setCloseReason(sprintf("a request could not be submitted: %s", log_get_masked_exception_summary(ex)));
        self.setClosed();
    }

    #! Raises the error of a request that cannot be submitted because the connection is not ready
    /** If the connection ended, the error of its end (see @ref raiseIfEndedOnSubmit()), otherwise
        \c HTTPCLIENT-STATE-ERROR, whose argument has \c request_sent set to @ref False "False": nothing was sent, and the request
        can be sent again on another connection (qore#9143)

        @throw HTTPCLIENT-STATE-ERROR the connection is not ready
    */
    private throwNotReadyForSubmit() {
        raiseIfEndedOnSubmit();
        throw "HTTPCLIENT-STATE-ERROR", sprintf("connection not ready: state=%y", self.getConnectionState()),
            {"request_sent": False};
    }

    #! Raises the error of the connection's end if a request could not be submitted because the connection ended
    /** This implementation raises only an error that another connection would get too: with TLS 1.3, the handshake of
        the client ends before the server checks its certificate, so the server's refusal can close the connection
        before its first request is submitted (qore#9096); see also @ref Http3ClientConnection::raiseIfEndedOnSubmit()
        (qore#9137)
    */
    private raiseIfEndedOnSubmit() {
        if (!isClosed()) {
            return;
        }
        *hash<auto> err = getPollOperation().getError();
        if (http_is_terminal_connection_error(err)) {
            http_throw_terminal_connection_error(err);
        }
    }

    #! Records why the connection is closed with its connection manager and closes it, for the code of this module
    #! (qore#9155)
    /** The reason is recorded with the connection and the connection is marked closed first, so that the pool gives
        it to no request from then on, and its first reason is this one; then its manager records the close, and then
        the connection is closed, also if the record fails.  The cancellation of the thread is deferred meanwhile, as
        the record takes a lock, which is a cancellation point (see
        @ref HttpClientConnectionManager::closeOutsidePool()).  Reserved for the code of this module (see
        HttpClientIoSocketAccess::closeWithReason())

        @param access the token of the module
        @param reason why the connection is closed

        @since HttpClientIo 1.2
    */
    final closeWithReasonFor(object access, string reason) {
        HttpClientIoSocketAccess::check(access);
        defer_thread_cancel(sub () {
            on_exit close();
            setCloseReason(reason);
            self.setClosed();
            closeRecordedWithManager(reason);
        });
    }

    #! Records why the connection is closed with its connection manager, if any, and closes it
    /** The manager records the connection in the recent closes of its @ref HttpClientConnectionManager::getStats(),
        as when it closes the connection itself; without a manager only the reason is recorded (see
        @ref setCloseReason()) (qore#9137).  The close is logged after the connection is closed.  An error of the close
        is not raised.

        @param reason why the connection is closed
    */
    private closeRecordedWithManager(string reason) {
        if (*HttpClientConnectionManager mgr = manager_ref) {
            try {
                HttpClientIoSocketAccess::closeRecorded(mgr, self, reason);
                return;
            } catch (hash<ExceptionInfo> ex) {
                # the manager is being deleted
                if (ex.err != "OBJECT-ALREADY-DELETED") {
                    rethrow;
                }
            }
        }
        setCloseReason(reason);
        try { close(); } catch () {}
    }

    #! Records why the connection is closed; the first reason recorded is kept (qore#7443)
    /** Called where the connection is closed or marked closed, before it is: the reason is reported in
        @ref getConnectionInfo() and in the recent closes of its manager's @ref HttpClientConnectionManager::getStats().
        It is only formatted when the connection closes, never on the path of a request.

        @param reason why the connection is closed
    */
    setCloseReason(string reason) {
        AutoLock al(close_reason_lock);
        if (!close_reason) {
            close_reason = reason;
        }
    }

    #! Returns why the connection was closed, or nothing while it is not closed (see setCloseReason())
    *string getCloseReason() {
        AutoLock al(close_reason_lock);
        return close_reason;
    }

    #! Returns @ref True if the connection is made with TLS to the server of the request
    /** An \c http request that is sent through a proxy with TLS has no TLS connection to its server

        @since HttpClientIo 1.41
    */
    bool usesTls() {
        return url_info.protocol == "https";
    }

    #! Checks that the connection has TLS exactly if the URL of a request asks for it
    /** @param required @ref True for an \c https URL

        @throw HTTPCLIENT-TLS-MISMATCH the connection has TLS and the URL has the scheme \c http, or the other way
        round

        @since HttpClientIo 1.41
    */
    checkTls(bool required) {
        if (usesTls() != required) {
            throw "HTTPCLIENT-TLS-MISMATCH", sprintf("the URL of the request asks for a connection %s TLS, but this "
                "one was made %s TLS; the request was not sent", required ? "with" : "without",
                required ? "without" : "with");
        }
    }

    #! Returns connection info
    hash<HttpClientConnectionInfo> getConnectionInfo() {
        *string reason = getCloseReason();
        AutoLock al(lock);
        return <HttpClientConnectionInfo>{
            "close_reason": reason,
            "host": url_info.host,
            "port": url_info.port,
            "state": cast<HttpClientConnectionState>(self.getConnectionState()),
            "active_streams": getPollOperation().getActiveStreamCount(),
            "max_concurrent_streams": max_concurrent_streams,
            "connection_id": connection_id,
            "protocol": getProtocol(),
            "ssl": usesTls(),
        };
    }

    #! Submits a new request on this connection
    /** Validates state and delegates to the protocol-specific submitRequestImpl().
        The result is delivered via the returned Future (pure C++ Promise resolution
        on the I/O thread — no user code executes on the I/O thread).

        @param method HTTP method (e.g., \c "GET", \c "POST")
        @param path request path (e.g., \c "/api/users")
        @param headers request headers (optional)
        @param body request body (optional)
        @param suppress_wake if True, suppresses the I/O controller wake after
        submitting the request.
        @param sent if given, set to @ref True as soon as the request can have reached the server, also when this call
        then fails: such a request counts as sent (qore#10254)

        @return a hash with "stream_id" (int) and "future" (Future) keys

        @throw HTTPCLIENT-STATE-ERROR if the connection is not ready
        @throw HTTPCLIENT-REQUEST-BODY-ERROR a GET request specifies a body or enables request-body streaming
        @throw HTTPCLIENT-REQUEST-HEADER-ERROR a header field is refused (see @ref httpclientio_request_headers)

        @note No stream reservation is released: the code that reserved the stream of the request (see
        @ref tryReserveStream()) releases it after this call returns, on success or failure (qore#7309)
    */
    hash<auto> submitRequest(string method, string path, *hash<auto> headers, *data body,
            bool suppress_wake = False, *reference<bool> sent) {
        sent = False;
        checkRequestBody(method, headers, body);
        *AsyncSocketIoController ctl;
        bool ready;
        {
            AutoLock al(lock);
            if (ready = self.isReady()) {
                touchActivityLocked();
                ctl = controller_ref;
            }
        }
        if (!ready) {
            throwNotReadyForSubmit();
        }

        log(LoggerLevel::DEBUG, "submitting request: %s %s", method, http_client_diagnostic_target(path));
        Promise p();
        Future f = p.getFuture();
        int stream_id;
        try {
            stream_id = submitRequestImpl(method, path, headers, body, p, \sent);
        } catch (hash<ExceptionInfo> ex) {
            # Mark connection Closed only for connection-fatal errors so the
            # pool evicts it immediately; transient errors leave it Ready
            submitFailed(ex);
            rethrow;
        }
        @assert(stream_id >= 0);
        sent = True;
        # see dropSubmittedRequest()
        on_error defer_thread_cancel(\dropSubmittedRequest(), stream_id);

        # the active stream of the request was counted by submitRequestImpl(); the caller releases its reservation
        # after this call, whatever its result (qore#7309)

        callAfterSubmitHookIfSet();
        if (!suppress_wake && ctl) {
            ctl.wakeSocket(sock: HttpClientIoSocketAccess::socketOf(getPollOperation()));
        }

        # Return the Promise alongside the Future so the caller keeps it alive
        # until the Future is consumed. The Promise must not be destroyed before
        # the I/O thread resolves it.
        return {
            "stream_id": stream_id,
            "future": f,
            "promise": p,
        };
    }

    #! Submits an async request using CompositeAction (Promise + EventNotifier)
    /** Like submitRequest() but additionally signals @a notifier when the
        response arrives, allowing a continuePoll() state machine to call
        Future::get() non-blockingly — no background thread needed.

        @param method HTTP method
        @param path request path
        @param headers request headers (optional)
        @param body request body (optional)
        @param notifier EventNotifier to signal on response completion
        @param sent if given, set to @ref True as soon as the request can have reached the server, also when this call
        then fails: such a request counts as sent (qore#10254)

        @return a hash with "stream_id" (int), "future" (Future), and "promise" (Promise)
        @throw HTTPCLIENT-REQUEST-BODY-ERROR a GET request specifies a body or enables request-body streaming
        @throw HTTPCLIENT-REQUEST-HEADER-ERROR a header field is refused (see @ref httpclientio_request_headers)

        @note No stream reservation is released, as by @ref submitRequest() (qore#7309)
    */
    hash<auto> submitRequestWithNotifier(string method, string path, *hash<auto> headers,
            *data body, EventNotifier notifier, *reference<bool> sent) {
        sent = False;
        checkRequestBody(method, headers, body);
        *AsyncSocketIoController ctl;
        bool ready;
        {
            AutoLock al(lock);
            if (ready = self.isReady()) {
                touchActivityLocked();
                ctl = controller_ref;
            }
        }
        if (!ready) {
            throwNotReadyForSubmit();
        }

        log(LoggerLevel::DEBUG, "submitting request with notifier: %s %s", method, http_client_diagnostic_target(path));
        Promise p();
        Future f = p.getFuture();
        int stream_id;
        try {
            stream_id = submitRequestWithNotifierImpl(method, path, headers, body, p, notifier, \sent);
        } catch (hash<ExceptionInfo> ex) {
            submitFailed(ex);
            rethrow;
        }
        @assert(stream_id >= 0);
        sent = True;
        # see dropSubmittedRequest()
        on_error defer_thread_cancel(\dropSubmittedRequest(), stream_id);

        callAfterSubmitHookIfSet();
        if (ctl) {
            ctl.wakeSocket(sock: HttpClientIoSocketAccess::socketOf(getPollOperation()));
        }

        return {
            "stream_id": stream_id,
            "future": f,
            "promise": p,
        };
    }

%ifdef QoreDebug
    #! Sets the test hook that a request calls right after it was submitted on its connection
    /** For tests (qore#10254): the hook is process-wide (it is called by every submit of an HTTP client connection), so
        only trusted code with process control can set it, and the method exists only in a debug build of the library

        @param hook the hook, called with the connection in the requesting thread, after the request was given to the
        protocol and before the I/O thread is woken for it, or @ref nothing to remove it; an exception that it raises
        leaves the submit, as an error of the wake does

        @throw SANDBOX-REGISTRATION-ERROR the caller is restricted code or acts for it; code that a sandbox governs
        registers only values that record no sandbox provenance and run no code of a sandboxed Program (create them in
        Qore::SandboxManager::callDetached())
        @throw PERMISSION-DENIED the caller is restricted from process control by a sandbox; a caller restricted with
        @ref Qore::PO_NO_PROCESS_CONTROL cannot call the method (its functional domain)
    */
    static dbgSetAfterSubmitHook(*code<nothing(HttpClientConnection)> hook) [dom=PROCESS_CONTROL] {
        SandboxManager::checkProcessWideRegistrationOf("set the after-submit hook of HTTP client connections", hook);
        if (SandboxManager::isCallerRestricted(DOM_PROCESS_CONTROL)) {
            throw "PERMISSION-DENIED", "cannot set the after-submit hook of HTTP client connections from a context "
                "with restricted process control";
        }
        dbg_after_submit_hook = hook;
    }
%endif

    #! Calls the after-submit test hook if one is set (see dbgSetAfterSubmitHook())
    private final callAfterSubmitHookIfSet() {
        if (Option::HAVE_LIBRARY_DEBUGGING && dbg_after_submit_hook) {
            dbg_after_submit_hook(self);
        }
    }

    #! Cancels a pending request
    /** The peer gets the reset also if the calling thread is cancelled or a sandbox limit of its code is over
    */
    cancelRequest(int stream_id) {
        {
            # wakes the I/O thread also if a logger ends the call with an exception
            on_exit defer_thread_cancel(sub () { notifyPendingData(); });
            cancelRequestImpl(stream_id);
        }
        # after the reset: a logger can take any time or raise an exception
        log(LoggerLevel::DEBUG, "cancelled the request: stream_id=%d", stream_id);
    }

    #! Cancels a request that was submitted, but whose submission is stopped by an exception
    /** An interrupt or a cancellation of the calling thread, or a sandbox limit of its code, can stop it when the
        request is with the protocol already and before its caller has the stream ID.  Nobody could cancel the request
        then, and it would use the connection until the server answers it (qore#9806).  Called with these deferred
        (@ref Qore::defer_thread_cancel() "defer_thread_cancel()").

        @param stream_id the stream ID of the request
    */
    private final dropSubmittedRequest(int stream_id) {
        try {
            # also when the request has ended already or its cancel fails
            on_exit releaseDroppedRequestImpl(stream_id);
            cancelRequest(stream_id);
        } catch (hash<ExceptionInfo> ex) {
            log(LoggerLevel::WARN, "cancel stream %d failed: %s", stream_id, log_get_masked_exception_summary(ex));
        }
    }

    #! Releases what the connection keeps for a request that was cancelled and that nobody else can release
    private releaseDroppedRequestImpl(int stream_id) {
    }

    #! Wakes the I/O controller or poll notifier to flush pending writes
    /** Call this after queuing data outside of the normal request path
        (e.g., QUIC datagrams via submitQuicDatagram()) so the poll loop
        triggers a write cycle promptly.
    */
    notifyPendingData() {
        *AsyncSocketIoController ctl;
        {
            AutoLock al(lock);
            ctl = controller_ref;
        }
        if (ctl) {
            ctl.wakeSocket(sock: HttpClientIoSocketAccess::socketOf(getPollOperation()));
        }
    }

    #! Handles poll result from AsyncSocketIoController
    /** Updates state under lock, then calls handlePollResultImpl() for
        protocol-specific handling (e.g. GOAWAY check) after releasing the lock.
    */
    handlePollResult() {
        {
            AutoLock al(lock);
            touchActivityLocked();
        }

        if (getPollOperation().isClosed()) {
            *hash<auto> err = getPollOperation().getError();
            setCloseReason(err
                ? sprintf("its I/O operation closed: %s", log_get_masked_exception_summary(err))
                : "its I/O operation closed");
            self.setClosed();
        }

        # Protocol-specific hook (not called under Qore lock — C++ base handles state)
        handlePollResultImpl();
    }

    #! Protocol-specific poll result hook, called after the base state update
    /** Default no-op; override for protocol-specific handling (e.g. GOAWAY check).
        @note Called without \c lock held — implementations may acquire it if needed.
    */
    private handlePollResultImpl() {
    }

    #! Returns the time in microseconds since data was last received on the connection, or -1 if none was received
    /** Used for the inactivity timeout of requests; see the \c io_timeout option of
        @ref HttpClientConnectionManagerOptions

        @since HttpClientIo 1.0
    */
    int getIdleTime() {
        return getPollOperation().getIdleTime();
    }

    #! Waits for the connection to become ready
    /** Delegates to the C++ base class waitForReady() for the condition wait,
        then checks for errors (the C++ base returns False for both timeout
        and closed-with-error).

        @throw HTTPCLIENT-CONNECT-ERROR the connection closed before becoming
        ready; the underlying poll-operation error hash (\c err, \c desc) is
        passed as the exception argument so callers can dispatch on the real
        protocol-level error code (e.g. \c HTTP2-ALPN-ERROR) instead of parsing
        it back out of the description string
        @throw HTTPCLIENT-STATE-ERROR the server started to close the connection (an HTTP/2 or HTTP/3 \c GOAWAY)
        before the request could use it: the connection takes no new request; the argument has \c request_sent set
        to @ref False, as the request was not sent, and the connection manager sends it again on another connection,
        as when the connection drains right before the request is submitted (qore#9143)
        @throw SOCKET-SSL-ERROR certificate verification failed; the original reason is preserved and the refusal
        is not retried as a transient connection failure
        @throw NETWORK-ACCESS-DENIED the @ref sandboxing "sandbox" denies the connection or the bind of its socket;
        the denial is raised as it is and is not retried
        @throw FILESYSTEM-ACCESS-DENIED the @ref sandboxing "sandbox" denies the file of a UNIX domain socket
        @throw THREAD-CANCELLED the thread was cancelled (with @ref Qore::cancel_thread() "cancel_thread()" or by the
        request of a @ref Qore::Thread::CancellationScope "CancellationScope") while it waited; the wait is a
        cancellation point
        @throw PROGRAM-INTERRUPTED the program was interrupted while it waited
    */
    bool waitForReady(timeout timeout_ms = 30s) {
        log(LoggerLevel::DEBUG, "waitForReady() timeout=%y", timeout_ms);
        bool ready = AbstractHttpPollConnection::waitForReady(timeout_ms: timeout_ms);

        if (self.isClosed()) {
            *hash<auto> err = getPollOperation().getError();
            if (http_is_connection_error_raised_as_is(err)) {
                throw err.err, err.desc, err;
            }
            # a connection closed locally, by its owner, can wake a waiting request before the error of the abort is
            # recorded (#6430)
            if (!err.err) {
                throw "HTTPCLIENT-CONNECT-ERROR", sprintf("connection %d to %s:%d was closed without an error %s",
                    connection_id, http_client_msg_host(url_info.host), url_info.port ?? 0,
                    ready ? "after it became ready" : "before the request could use it"), err;
            }
            throw "HTTPCLIENT-CONNECT-ERROR",
                ready ? sprintf("connection closed: %s: %s", err.err, err.desc ?? "unknown")
                    : sprintf("%s: %s", err.err, err.desc ?? "unknown"),
                err;
        }
        # a connection that the server started to close (GOAWAY) takes no new stream (RFC 9113 section 6.8, RFC 9114
        # section 5.2): the request that waited for it was not sent, and is sent again on another connection; before,
        # the wait returned at once and the request failed with a timeout that was never reached (qore#9143)
        if (!ready && self.getConnectionState() == HttpClientConnectionState::Draining) {
            # not a connection error: the connection works, and the request does not fall back to another protocol
            throw "HTTPCLIENT-STATE-ERROR", sprintf("connection %d to %s:%d is draining (the server ended it with "
                "GOAWAY) before the request could use it; the request was not sent", connection_id,
                http_client_msg_host(url_info.host), url_info.port ?? 0), {"request_sent": False};
        }

        return ready;
    }

    #! Returns @ref True if the streams in progress on the connection can still send data
    /** That is, if the connection is ready or draining: a server's GOAWAY ends new requests only, and the streams in
        progress are completed (RFC 9113 section 6.8, RFC 9114 section 5.2), so their request bodies can still be sent

        @since HttpClientIo 1.0
    */
    bool canSendOnStreams() {
        int cs = self.getConnectionState();
        return cs == HttpClientConnectionState::Ready || cs == HttpClientConnectionState::Draining;
    }

    #! Sets the connection to draining state (GOAWAY received)
    setDraining() {
        AbstractHttpPollConnection::setDraining();
        log(LoggerLevel::DEBUG, "connection draining");
    }

    #! Closes the connection
    /** The connection is closed also if the calling thread is cancelled or a sandbox limit of its code is over
    */
    close(*timeout close_timeout) {
        # the locks of the connection would raise the exception of a cancellation or of a limit before the socket is
        # closed; the wait for the I/O thread that closes it can't be cancelled in any case
        defer_thread_cancel(sub () {
            closeImpl(close_timeout);
            # the connection and its poll operation reference each other: the cycle is broken once the connection is
            # closed, or neither is ever released (#6286)
            HttpClientIoSocketAccess::clearConnectionOf(getPollOperation(), self);
        });
        log(LoggerLevel::DEBUG, "closing connection");
    }

    #! Marks (or unmarks) the connection as exclusively leased for a persistent session
    /** While leased, the pool reuse scan skips this connection so no other request borrows
        it, and its idle timeout does not close it between the requests of the session (#6194);
        see @ref HttpClientConnectionManager::leaseConnection(). */
    setLeased(bool l) {
        AutoLock al(lock);
        leased = l;
        setIdleCloseHold(l);
    }

    #! Returns @ref True while the connection is exclusively leased out of the pool
    bool isLeased() {
        AutoLock al(lock);
        return leased;
    }

    #! Returns the pool key that this connection is stored under (see @ref HttpClientConnectionManager::getPoolKey()),
    #! or @ref nothing
    *string getPoolKey() {
        return pool_key;
    }

    #! Migrates the connection to a new network path; only HTTP/3 connections can be migrated
    /** This implementation makes no migration and returns @ref False; see @ref Http3ClientConnection::migrate()

        @param migration_timeout the maximum time to wait for the migration to start; see
        @ref Http3ClientConnection::migrate()

        @return @ref True if the connection was migrated, @ref False if the protocol of the connection does not
        support migration
    */
    bool migrate(*timeout migration_timeout) {
        return False;
    }

    #! Internal: allocates a unique connection ID
    private int allocateConnectionId() {
        AutoLock al(connection_id_lock);
        return ++next_connection_id;
    }

    #! Internal: logging helper
    private log(int level, string fmt) {
        if (logger) {
            call_function_args(\logger.log(),
                (level, sprintf("HttpClientConnection[%d/%s]: ", connection_id, getProtocol()) + fmt) + argv);
        }
    }
}

#! A view of the connection of a request, for code that a sandbox restricts and that does not own the connection manager
#! (qore#7570)
/** A connection manager that other code lends to restricted code serves the requests of both from one pool, so the
    connection of a request of the restricted code is given to the host's later requests.  The restricted code must act
    on it only for its own request: @ref HttpClientStreamHandle::getConnection() and
    @ref HttpClientConnectionManager::leaseConnection() refuse restricted code that does not own the manager, and
    @ref HttpClientStreamHandle::getConnectionView() gives it this view instead.  Each call checks that the request that
    gave the view its connection is active (or that the code took the connection out of the pool for good, which
    @ref HttpClientConnection::getSocket() does for the socket of its own upgrade request), and then does what the
    connection does; the view of code that is not restricted, or that owns the manager, is never ended.

    @note the view offers what the client modules that run for restricted code need: the state and identity of the
    connection, closing it, cancelling a stream, waking its I/O, its socket, and the registration of the stream's
    queue and listener on HTTP/2 and HTTP/3.  The calls of the connection that reach its socket keep their own rules
    for restricted code (see @ref HttpClientConnection::getSocket())

    @since HttpClientIo 1.0
*/
public class HttpClientConnectionView {
    private:internal {
        #! the connection
        HttpClientConnection conn;

        #! the stream of the request that gave the view its connection
        HttpClientStreamHandle stream;

        #! True if the code that got the view is restricted and does not own the connection manager
        bool restricted;

        #! the ID of the %Program of the code that got the view, if known
        *int caller_pgm_id;
    }

    #! Creates the view; reserved for the code of this module (HttpClientStreamHandle::getConnectionView())
    constructor(object access, HttpClientConnection conn, HttpClientStreamHandle stream, bool restricted,
            *int caller_pgm_id) {
        HttpClientIoSocketAccess::check(access);
        self.conn = conn;
        self.stream = stream;
        self.restricted = restricted;
        self.caller_pgm_id = caller_pgm_id;
    }

    #! Returns @ref True if the view can still be used
    /** @return @ref False if the view is the one of restricted code and its stream does not hold the connection any
        more: its request has ended, or the stream gave up its reservation of the connection before it sent a request
        (its wait for the connection expired, its start failed, or it was cancelled; qore#9155), so that the
        connection may be serving other requests
    */
    bool isActive() {
        if (!restricted || (!HttpClientIoSocketAccess::streamEnded(stream)
                && !HttpClientIoSocketAccess::streamReleasedUnsent(stream))) {
            return True;
        }
        return exists caller_pgm_id && HttpClientIoSocketAccess::isTakenBy(conn, caller_pgm_id);
    }

    #! Throws an exception if the view cannot be used any more
    /** @throw PERMISSION-DENIED the view is the one of restricted code, and its stream does not hold the connection
        any more (see @ref isActive())
    */
    private checkActive() {
        if (!isActive()) {
            throw "PERMISSION-DENIED", "the request that gave this view of a HTTP connection its connection has "
                "ended, or it gave up the connection before it was sent: code that a sandbox restricts acts on the "
                "pooled connection of a connection manager that it does not own only for its own request";
        }
    }

    #! Raises \c PERMISSION-DENIED if restricted code names a stream other than the one of its own request (qore#9155)
    private checkOwnStream(int stream_id, string what) {
        if (restricted && stream_id != stream.getStreamId()) {
            throw "PERMISSION-DENIED", sprintf("code that a sandbox restricts %s only the stream of its own request on "
                "the pooled connection of a connection manager that it does not own", what);
        }
    }

    #! Returns the ID of the connection
    int getConnectionId() {
        return conn.getConnectionId();
    }

    #! Returns the protocol identifier: \c "h1", \c "h2" or \c "h3"
    string getProtocol() {
        return conn.getProtocol();
    }

    #! Returns @ref True if the connection is ready for requests
    /** @throw PERMISSION-DENIED the view is the one of restricted code, and its stream does not hold the connection
        any more (see @ref isActive())
    */
    bool isReady() {
        checkActive();
        return conn.isReady();
    }

    #! Waits for the connection to become ready; see @ref HttpClientConnection::waitForReady()
    /** @throw PERMISSION-DENIED the view is the one of restricted code, and its stream does not hold the connection
        any more (see @ref isActive())
    */
    bool waitForReady(timeout timeout_ms = 30s) {
        checkActive();
        return conn.waitForReady(timeout_ms);
    }

    #! Closes the connection
    /** @throw PERMISSION-DENIED the view is the one of restricted code, and its stream does not hold the connection
        any more (see @ref isActive())
    */
    close() {
        # takes the lock of the stream, which a thread that is cancelled or whose time is over does not get otherwise
        defer_thread_cancel(sub () { checkActive(); });
        conn.close();
    }

    #! Cancels a stream of the connection; see @ref HttpClientConnection::cancelRequest()
    /** @param stream_id the ID of the stream; restricted code can cancel only the stream of its own request

        @throw PERMISSION-DENIED the view is the one of restricted code, and its stream does not hold the connection
        any more (see @ref isActive()), or it names another request's stream
    */
    cancelRequest(int stream_id) {
        # takes the lock of the stream, which a thread that is cancelled or whose time is over does not get otherwise
        defer_thread_cancel(sub () { checkActive(); });
        if (restricted && stream_id != stream.getStreamId()) {
            throw "PERMISSION-DENIED", "code that a sandbox restricts cancels only the stream of its own request on "
                "the pooled connection of a connection manager that it does not own";
        }
        conn.cancelRequest(stream_id);
    }

    #! Flushes the data that the connection has not sent yet; see @ref HttpClientConnection::flushPendingWrites()
    /** @throw PERMISSION-DENIED the view is the one of restricted code, and its stream does not hold the connection
        any more (see @ref isActive())
    */
    flushPendingWrites() {
        checkActive();
        conn.flushPendingWrites();
    }

    #! Wakes the I/O of the connection to send pending data; see @ref HttpClientConnection::notifyPendingData()
    /** @throw PERMISSION-DENIED the view is the one of restricted code, and its stream does not hold the connection
        any more (see @ref isActive())
    */
    notifyPendingData() {
        checkActive();
        conn.notifyPendingData();
    }

    #! Returns the socket of the connection, with the rules of @ref HttpClientConnection::getSocket()
    /** @throw PERMISSION-DENIED the view is the one of restricted code, its request has ended, or the connection's
        rules refuse the socket to it
    */
    Socket getSocket() {
        return conn.getSocket();
    }

    #! Returns the socket of the connection's poll operation, with the rules of that operation's public accessor
    /** @throw PERMISSION-DENIED the view is the one of restricted code, its request has ended, or the rules of the
        poll operation refuse the socket to it
    */
    Socket getPollSocket() {
        return conn.getPollOperation().getSocket();
    }

    #! Registers the queue of a stream of an HTTP/2 connection; returns @ref False for another protocol
    /** @param stream_id the ID of the stream
        @param queue the queue that receives the stream's data

        @throw PERMISSION-DENIED the view is the one of restricted code, and its stream does not hold the connection
        any more (see @ref isActive()), or it names another request's stream
    */
    bool registerStreamQueue(int stream_id, Queue queue) {
        checkActive();
        checkOwnStream(stream_id, "registers a queue for");
        if (!(conn instanceof Http2ClientConnection)) {
            return False;
        }
        cast<Http2ClientConnection>(conn).registerStreamQueue(stream_id, queue);
        return True;
    }

    #! Registers the listener of a stream of an HTTP/2 connection; returns @ref False for another protocol
    /** @param stream_id the ID of the stream
        @param listener the object whose \c notifyIo() method is called when the stream's data arrives; it is called
        for one notification at a time, and again if more data arrived during the call, and it can register a listener
        in this call.  The connection keeps it until the stream handle is destroyed.  A listener that itself
        holds the stream handle keeps that handle from being destroyed, so it is kept until the connection ends

        @throw PERMISSION-DENIED the view is the one of restricted code, and its stream does not hold the connection
        any more (see @ref isActive()), or it names another request's stream
    */
    bool registerStreamListener(int stream_id, object listener) {
        checkActive();
        checkOwnStream(stream_id, "registers a listener for");
        if (!(conn instanceof Http2ClientConnection)) {
            return False;
        }
        cast<Http2ClientConnection>(conn).registerStreamListener(stream_id, listener);
        return True;
    }

    #! Removes the listener of a stream of an HTTP/2 or HTTP/3 connection; returns @ref False for another protocol
    /** For a caller that no longer reads the stream but keeps its handle for a time.  A call of the listener that has
        begun is not waited for.

        @param stream_id the ID of the stream

        @throw PERMISSION-DENIED the view is the one of restricted code, and its stream does not hold the connection
        any more (see @ref isActive()), or it names another request's stream

        @since HttpClientIo 1.47
    */
    bool removeStreamListener(int stream_id) {
        checkActive();
        checkOwnStream(stream_id, "removes the listener of");
        if (conn instanceof Http2ClientConnection) {
            cast<Http2ClientConnection>(conn).removeStreamListener(stream_id);
        } else if (conn instanceof Http3ClientConnection) {
            cast<Http3ClientConnection>(conn).removeStreamListener(stream_id);
        } else {
            return False;
        }
        return True;
    }

    #! Registers the notification and the listener of a stream of an HTTP/3 connection; returns @ref False for another
    #! protocol
    /** @param stream_id the ID of the stream
        @param listener the object whose \c notifyIo() method is called when the stream's data arrives; it is called
        for one notification at a time, and again if more data arrived during the call, and it can register a listener
        in this call.  The connection keeps it until the stream handle is destroyed.  A listener that itself
        holds the stream handle keeps that handle from being destroyed, so it is kept until the connection ends

        @throw PERMISSION-DENIED the view is the one of restricted code, and its stream does not hold the connection
        any more (see @ref isActive()), or it names another request's stream
    */
    bool registerStreamNotifyAndListener(int stream_id, object listener) {
        checkActive();
        checkOwnStream(stream_id, "registers a listener for");
        if (!(conn instanceof Http3ClientConnection)) {
            return False;
        }
        cast<Http3ClientConnection>(conn).registerStreamNotifyAndListener(stream_id, listener);
        return True;
    }
}

#! The state of a pooled connection that the connection manager is establishing, for the code that waits for it (qore#7813)
/** A connection of a manager is shared by the requests of every caller of the manager, so
    @ref HttpClientConnectionManager::acquireConnectionAsync() gives the connection itself only to code that no sandbox
    restricts or that owns the manager.  The code that only waits for a connection to be established, and counts the
    attempts that fail, uses @ref HttpClientConnectionManager::acquireConnectionStatusAsync(), which gives the state of
    the connection with these methods and nothing that acts on it: such code does not need more, and restricted code that
    does not own the manager gets no handle on the connection that it could close or lease while a request of another
    caller uses it.

    If the caller waits for connections that its sandbox cannot decide on yet (see \c max_connections_per_host in
    @ref HttpClientConnectionManagerOptions), the status is that of the wait: it is not ready while all of them are
    still being made, and it never fails, as a connection of other code that fails is no failed attempt of the caller.

    Not constructible by other code (the constructor takes the token of this module).
*/
public class HttpClientConnectionStatus {
    private:internal {
        #! the connection, if the caller waits for one that it can use
        *HttpClientConnection conn;
        #! the wait for connections that the caller's sandbox cannot decide on yet (qore#10221)
        *HttpClientUndecidedWait undecided;
    }

    #! Creates the status; reserved for the code of this module (HttpClientConnectionManager::acquireConnectionStatusAsync())
    constructor(object access, *HttpClientConnection conn, *HttpClientUndecidedWait undecided) {
        HttpClientIoSocketAccess::check(access);
        @assert(exists conn || exists undecided);
        self.conn = conn;
        self.undecided = undecided;
    }

    #! Returns the protocol identifier: \c "h1", \c "h2" or \c "h3"
    string getProtocol() {
        return conn ? conn.getProtocol() : undecided.getProtocol();
    }

    #! Returns @ref True if the connection is ready for requests
    /** For the wait for connections that the caller's sandbox cannot decide on yet, @ref True means only that the wait
        has ended: one of them is made or has failed, and the caller acquires a connection again
    */
    bool isReady() {
        return conn ? conn.isReady() : !undecided.isPending();
    }

    #! Returns @ref True if the connection is closed
    bool isClosed() {
        return conn ? conn.isClosed() : False;
    }

    #! Returns @ref True if the connection failed: it is closed, or its poll operation recorded an error
    /** The poll operation's error is recorded before the connection is marked closed
    */
    bool failed() {
        return conn ? (conn.isClosed() || conn.getPollOperation().hasError()) : False;
    }

    #! Returns the error that the connection's poll operation recorded, if any
    *hash<auto> getError() {
        return conn ? conn.getPollOperation().getError() : NOTHING;
    }

    #! Returns the error of the TCP candidate that failed before the connection won their happy-eyeballs race, if any
    /** See @ref HttpClientConnection::getFailedLegError() (qore#9096)

        @since HttpClientIo 1.28
    */
    *hash<auto> getFailedLegError() {
        return conn ? conn.getFailedLegError() : NOTHING;
    }

    #! Returns @ref True if the connection is a candidate of a happy-eyeballs race of the given manager that is still unresolved
    /** Also @ref True while the caller waits for connections that its sandbox cannot decide on yet: the notifier of
        the acquisition is signaled when that ends

        @param mgr the connection manager that gave the status; see
        @ref HttpClientConnectionManager::isUnresolvedRaceLeg()
    */
    bool isUnresolvedRaceLeg(HttpClientConnectionManager mgr) {
        return conn ? mgr.isUnresolvedRaceLeg(conn) : undecided.isPending();
    }

    #! Returns @ref True if the connection was a candidate of an async happy-eyeballs race that ended without it
    /** See @ref HttpClientConnection::lostRace(): not a failed connection attempt (qore#8922)

        @since HttpClientIo 1.0
    */
    bool lostRace() {
        return conn ? conn.lostRace() : False;
    }

    #! Returns the error of the async happy-eyeballs race of which the connection was a candidate, if the race failed
    /** See @ref HttpClientConnection::getRaceError() (qore#8913)

        @since HttpClientIo 1.0
    */
    *hash<ExceptionInfo> getRaceError() {
        return conn ? conn.getRaceError() : NOTHING;
    }
}

} # namespace HttpClientIo
