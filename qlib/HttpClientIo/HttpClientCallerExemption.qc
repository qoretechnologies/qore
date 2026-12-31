# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file HttpClientCallerExemption.qc the caller check of the connections of HttpClientIo

/* HttpClientCallerExemption.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! The access of this module's code to the socket of a poll operation (qore#7544)
/** Not exported: only this module's code can name it, and so get its token.  The socket of a connection carries the
    requests of every caller of its connection manager: a poll operation gives it with
    @ref HttpClientIo::HttpClientPollOperation::getSocket() "getSocket()" to code that a sandbox restricts only for a
    connection of its own (see @ref HttpClientIo::HttpClientConnection::getSocket() "HttpClientConnection::getSocket()"),
    while this module's code, which uses the socket for every caller, takes it with
    @ref HttpClientIo::HttpClientPollOperation::getSocketFor() "getSocketFor()" and this class's token.
*/
class HttpClientIoSocketAccess {
    private:internal {
        #! the token
        static object token = new Mutex();
    }

    #! Returns the socket of a poll operation for the code of this module
    /** The token is given only to an operation of one of the poll operation classes of this module, whose methods
        that take it are final (Http1ClientPollOperation::getSocketFor(), Http2ClientPollOperation::getSocketFor(),
        Http3ClientPollOperation::getSocketFor(), HttpClientPollOperation::clearConnection()), so that no subclass can
        keep it; another operation (of a class that other code derives from HttpClientPollOperation) gives its socket
        with its public accessor, which applies the rules of the connection for the calling code (qore#7544)
    */
    static Socket socketOf(HttpClientPollOperation op) {
        if (HttpClientIoSocketAccess::isModuleOperation(op)) {
            return op.getSocketFor(token);
        }
        return op.getSocket();
    }

    #! Releases the connection of a poll operation for the code of this module; see socketOf()
    /** @param op the poll operation
        @param conn the connection that is closed: the operation releases only its own connection
    */
    static clearConnectionOf(HttpClientPollOperation op, HttpClientConnection conn) {
        if (HttpClientIoSocketAccess::isModuleOperation(op)) {
            op.clearConnection(token, conn);
        }
    }

    #! Returns the connection of a stream for the code of this module, which acts for the stream itself (qore#7570)
    /** The public accessor, HttpClientStreamHandle::getConnection(), refuses code that a sandbox restricts and that
        does not own the connection manager
    */
    static HttpClientConnection connectionOf(HttpClientStreamHandle stream) {
        return stream.getConnectionFor(token);
    }

    #! Removes a submitted HTTP/2 stream's connection from reuse after a terminal response timeout (qore#7053)
    /** Other streams can still finish, as after GOAWAY. The manager evicts the connection once it drains. */
    static retireTimedOutStream(*HttpClientStreamHandle stream) {
        if (stream instanceof Http2ClientStreamHandle && stream.isSubmitted()) {
            HttpClientConnection conn = connectionOf(stream);
            conn.setCloseReason("an HTTP/2 stream timed out waiting for its response");
            conn.setDraining();
        }
    }

    #! Returns a diagnostic suffix when an HTTP/1.x stream timed out waiting for EOF on a close-delimited body (qore#10081)
    static string closeDelimitedTimeoutSuffix(*HttpClientStreamHandle stream) {
        if (stream) {
            HttpClientConnection conn = connectionOf(stream);
            if (conn.getProtocol() == "h1") {
                HttpClientPollOperation op = conn.getPollOperation();
                if (op instanceof Http1ClientPollOperationBase
                        && cast<Http1ClientPollOperationBase>(op).isWaitingCloseDelimitedBody()) {
                    return "; the response header arrived, and the response body has no Content-Length or "
                        "Transfer-Encoding: chunked, so the client was waiting for the server to close the connection";
                }
            }
        }
        return "";
    }

    #! Acquires a connection step of a manager for the code of this module (qore#7813)
    /** The public acquireConnectionAsync() refuses code that a sandbox restricts and that does not own the manager:
        this module's code acquires the connection for the request that such code makes with the manager, and keeps it
    */
    static *EventNotifier acquireConnectionAsync(HttpClientConnectionManager mgr, string url,
            reference<*HttpClientConnection> conn_out, reference<*HttpClientUndecidedWait> undecided_out,
            *bool verify_tls, bool alpn_h1_fallback) {
        return mgr.acquireConnectionAsyncFor(token, url, \conn_out, \undecided_out, verify_tls, alpn_h1_fallback);
    }

    #! Returns the authenticator that the manager keeps for a request, for the code that makes the request
    /** The public getRequestAuthenticator() gives code that a sandbox restricts and that does not own the manager a
        copy: this module's code acts for the request that such code makes with the manager, whose challenges the
        manager's own authenticator answers
    */
    static *HttpAuthenticator getRequestAuthenticator(HttpClientConnectionManager mgr, string url,
            *hash<HttpClientCredentials> credentials) {
        return mgr.getRequestAuthenticatorFor(token, url, credentials);
    }

    #! Processes the proxy challenge of a connection error for the code of this module (qore#7830)
    /** The public processProxyConnectFailure() refuses code that a sandbox restricts and that does not own the manager:
        this module's code acts for the request that such code makes with the manager
    */
    static bool processProxyConnectFailure(HttpClientConnectionManager mgr, string url, *hash<auto> err) {
        return mgr.processProxyConnectFailureFor(token, url, err);
    }

    #! Returns the headers of the next request of a redirect chain for the code that makes the request (qore#7837)
    static hash<auto> prepareRequestHeaders(HttpClientConnectionManager mgr, HttpRedirectFollower rf,
            *HttpAuthenticator auth, reference<hash<auto>> auth_state, bool decoded = True) {
        return mgr.prepareRequestHeadersFor(token, rf, auth, \auth_state, decoded);
    }

    #! Processes an authentication challenge for the code that makes the request (qore#7837)
    static bool processAuthChallenge(HttpClientConnectionManager mgr, int status_code, *hash<auto> resp_headers,
            *HttpAuthenticator auth, reference<hash<auto>> auth_state) {
        return mgr.processAuthChallengeFor(token, status_code, resp_headers, auth, \auth_state);
    }

    #! Stores the cookies of a response for the code that makes the request (qore#7837)
    static storeStateCookies(HttpClientConnectionManager mgr, hash<auto> state, HttpRedirectFollower rf,
            *hash<auto> resp_headers) {
        mgr.storeStateCookiesFor(token, state, rf, resp_headers);
    }

    #! Records the outcome of the async happy-eyeballs race of which a connection was a candidate (qore#8913)
    /** @param conn the candidate
        @param error the error of the race if it failed, or @ref nothing if the candidate lost the race
    */
    static setRaceOutcome(HttpClientConnection conn, *hash<ExceptionInfo> error) {
        conn.setRaceOutcomeFor(token, error);
    }

    #! Records the error of the TCP candidate that failed before the connection won their race
    /** See @ref HttpClientConnection::setFailedLegErrorFor() (qore#9096)
    */
    static setFailedLegError(HttpClientConnection conn, hash<auto> error) {
        conn.setFailedLegErrorFor(token, error);
    }

    #! Records the close of a connection with its manager, which closes it, for the code of this module (qore#9137)
    /** @param mgr the connection manager of the connection
        @param conn the connection that is closed
        @param reason why it is closed
    */
    static closeRecorded(HttpClientConnectionManager mgr, HttpClientConnection conn, string reason) {
        mgr.closeRecordedFor(token, conn, reason);
    }

    #! Records the close of a connection with its manager and closes it, for the code of this module (qore#9155)
    /** @param conn the connection that is closed
        @param reason why it is closed
    */
    static closeWithReason(HttpClientConnection conn, string reason) {
        conn.closeWithReasonFor(token, reason);
    }

    #! Marks the reservation that the connection manager took for a new stream as held by the stream (qore#9155)
    static markReservationHeld(HttpClientStreamHandle stream) {
        stream.markReservationHeld(token);
    }

    #! Records that the connection manager processes the result of the operation of a connection
    static setManagerHasResult(HttpClientConnection conn) {
        conn.setManagerHasResultFor(token);
    }

    #! Lets a new stream hold the connection manager that made it
    static setManager(HttpClientStreamHandle stream, HttpClientConnectionManager manager) {
        stream.setManager(token, manager);
    }

    #! Sets if the connection of a new stream must have TLS, as the URL of its request says
    static setTlsRequired(HttpClientStreamHandle stream, bool required) {
        stream.setTlsRequired(token, required);
    }

    #! Creates the status of a pooled connection for the code that waits for it (qore#7813)
    static HttpClientConnectionStatus newStatus(*HttpClientConnection conn, *HttpClientUndecidedWait undecided) {
        return new HttpClientConnectionStatus(token, conn, undecided);
    }

    #! Returns @ref True if the calling code is restricted and does not own the connection (qore#7570)
    static bool callerIsRestrictedNonOwner(HttpClientConnection conn) {
        return conn.callerIsRestrictedNonOwnerFor(token);
    }

    #! Returns @ref True if restricted code of the given %Program took the connection out of the pool (qore#7570)
    static bool isTakenBy(HttpClientConnection conn, int pgm_id) {
        return conn.isTakenByFor(token, pgm_id);
    }

    #! Returns @ref True if the request of a stream has ended: the pool may give its connection to other requests
    /** (qore#7570) */
    static bool streamEnded(HttpClientStreamHandle stream) {
        return stream.isEndedFor(token);
    }

    #! Returns @ref True if a stream gave up the reservation of its connection before it sent a request (qore#9155)
    /** The connection may then serve other requests; see HttpClientStreamHandle::releasedUnsentFor()
    */
    static bool streamReleasedUnsent(HttpClientStreamHandle stream) {
        return stream.releasedUnsentFor(token);
    }

    #! Records that the request of a stream has ended (qore#7570)
    static markStreamEnded(HttpClientStreamHandle stream) {
        stream.markEndedFor(token);
    }

    #! Creates the view of a stream's connection (qore#7570)
    static HttpClientConnectionView newView(HttpClientConnection conn, HttpClientStreamHandle stream,
            bool restricted, *int caller_pgm_id) {
        return new HttpClientConnectionView(token, conn, stream, restricted, caller_pgm_id);
    }

    #! Returns @ref True if the operation is of a poll operation class of this module (or a subclass of one)
    private:internal static bool isModuleOperation(HttpClientPollOperation op) {
        return op instanceof Http1ClientPollOperation || op instanceof Http2ClientPollOperation
            || op instanceof Http3ClientPollOperation;
    }

    #! Raises an exception if the given object is not the token
    /** @throw PERMISSION-DENIED the object is not the token
    */
    static check(object access) {
        if (access !== token) {
            throw "PERMISSION-DENIED", "this method of an HTTP client poll operation is reserved for the code of the "
                "HttpClientIo module";
        }
    }
}

#! The caller check of the connections and poll operations of the module, and its exemption (qore#6981)
/** Not exported: only this module's code can create one.  A connection
    (@ref HttpClientIo::Http1ClientConnection "Http1ClientConnection", @ref HttpClientIo::Http2ClientConnection
    "Http2ClientConnection", @ref HttpClientIo::Http3ClientConnection "Http3ClientConnection") and a poll operation
    (@ref HttpClientIo::Http1ClientPollOperation "Http1ClientPollOperation", @ref HttpClientIo::Http2ClientPollOperation
    "Http2ClientPollOperation", @ref HttpClientIo::Http3ClientPollOperation "Http3ClientPollOperation") connect to the
    host that they are given and read the CA certificate locations that they are given, so code restricted from the
    \c NETWORK functional domain (or from \c FILESYSTEM, with CA locations) cannot create one (check()).

    The connection manager, which checks its caller when it is created, creates its connections, and a connection its
    poll operation, with an exemption: an object of this class, which exempts the next check on its thread, so a
    manager that the host creates and lends to restricted code is a capability that connects for it.  The exemption
    is kept in a static member of this class, by thread, so code outside the class can neither read nor create it (a
    class that other code declares with the same name and signature has static members of its own); the check takes
    it, so it covers one creation only, and the object removes it when it goes out of scope if it was not taken, also
    when an exception is raised.  The manager creates it just before it creates a connection, after evaluating
    everything that the connection is given, and a connection checks its caller before it runs any other code (its
    logger, for example), so no code of a caller runs while an exemption is held.
*/
class HttpClientCallerExemption {
    private:internal {
        #! the token of this exemption; the exemption of the thread while it is held
        object token = new Mutex();

        #! the key of this exemption's thread
        string tid = string(gettid());

        #! the exemptions held, by thread: the token of the exemption and the ID of the Program that owns the
        #! connection that it is for, if known (qore#7544); the object itself is not held, so that it is destroyed
        #! when it goes out of scope
        static hash<string, hash<auto>> active = {};

        #! the lock of \c active
        static Mutex lock();
    }

    #! Grants the exemption to the next check in this thread
    /** @param owner_pgm_id the ID of the Program that owns the connection that is created with the exemption: the
        owner of the connection manager that creates it (qore#7544)
    */
    constructor(*int owner_pgm_id) {
        AutoLock al(lock);
        active{tid} = {"token": token, "owner": owner_pgm_id};
    }

    #! Removes the exemption if it was not taken
    /** Also if the calling code has used up the time that its cleanups have after a limit of its sandbox: the lock
        would raise the limit again, and the exemption would stay for a later call of the thread
    */
    destructor() {
        defer_thread_cancel(\removeIntern());
    }

    #! Removes the exemption if it was not taken; called with interrupts deferred
    private:internal removeIntern() {
        AutoLock al(lock);
        if (active{tid}.token === token) {
            remove active{tid};
        }
    }

    #! Refuses a caller restricted from the functional domains of a connection, unless an exemption is held
    /** @param ssl_ca_file the CA certificate file of the connection, if any
        @param ssl_ca_path the CA certificate directory of the connection, if any

        @return the ID of the Program that owns the connection, if known: the owner of the connection manager that
        holds the exemption, else the Program of the calling code (qore#7544)

        @throw PERMISSION-DENIED the calling code is restricted from \c NETWORK, or from \c FILESYSTEM and CA
        locations are given
    */
    static *int check(*string ssl_ca_file, *string ssl_ca_path) {
        *hash<auto> exemption = HttpClientCallerExemption::take();
        if (exemption) {
            return exemption.owner;
        }
        if (SandboxManager::isCallerRestricted(DOM_NETWORK)) {
            throw "PERMISSION-DENIED", "the calling code may not create an HTTP client connection, as it is "
                "restricted from the NETWORK functional domain";
        }
        # the CA locations are read for the calling code, also when a lent object's method passes them on (qore#7052)
        if ((ssl_ca_file || ssl_ca_path) && SandboxManager::isLentToRestricted(DOM_FILESYSTEM)) {
            throw "PERMISSION-DENIED", "the calling code may not give an HTTP client connection CA certificate "
                "locations, as it is restricted from the FILESYSTEM functional domain";
        }
        return SandboxManager::getCallerProgramId();
    }

    #! Takes the exemption of the thread, if one is held
    private:internal static *hash<auto> take() {
        AutoLock al(lock);
        return remove active{string(gettid())};
    }
}
}
