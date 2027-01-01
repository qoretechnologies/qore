# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file Http3ClientConnectionImpl.qc HTTP/3 client connection implementation over QUIC

/* Http3ClientConnectionImpl.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! HTTP/3 client connection implementation over QUIC
/** This class wraps a Socket + Http3ClientPollOperation to provide a
    higher-level interface for HTTP/3 multiplexed client connections.

    A single QUIC connection can handle multiple concurrent streams, with
    responses dispatched to callbacks by stream ID. Unlike HTTP/2, streams
    are independent at the transport layer (no head-of-line blocking).

    @par Thread Safety
    This class is thread-safe. Stream submission uses the QuicSession's
    internal mutex for synchronization.
*/
public class Http3ClientConnection inherits HttpClientConnection {
    private {
        #! Poll operation for this connection
        Http3ClientPollOperation poll_op;
    }

    #! Creates a new HTTP/3 client connection
    /** @param url_info parsed URL info with host, port, scheme
        @param connect_timeout timeout for connection establishment
        @param logger optional logger for debug output
        @param max_streams maximum concurrent streams per connection
        @param ssl_verify_mode optional SSL certificate verification mode
        @param accept_all_certs if True, accept all server certificates
        @param client_cert optional client certificate for mutual TLS (mTLS)
        @param client_pk optional client private key for mutual TLS (mTLS)
        @param ssl_ca_file a PEM file with the CA certificates to verify the server with instead of the default CAs
        @param ssl_ca_path a directory with the CA certificates to verify the server with instead of the default CAs
        @param ssl_trust_store an in-memory trust store to verify the server with instead of the CA locations (since
            %HttpClientIo 1.0, qoretechnologies/qore#7248)
        @param address_family the address family to connect in; if not set, the connection attempts to the
            addresses of the host race (RFC 8305), and the first one whose handshake completes is used
        @param avoid_families address families to try last if the host also has an address in another family
        @param ssl_pinned_cert the certificate pinned for the server (since %HttpClientIo 1.0, qore#8723): the
            connection accepts the server if and only if its leaf certificate is this certificate, without verifying
            the certificate chain and the host name; see
            @ref Qore::Socket::setSslPinnedCertificate(*SSLCertificate) "Socket::setSslPinnedCertificate()"

        Creating the connection runs nothing that can block, so it can also be created on an async I/O thread: the
        host name is resolved and the UDP socket is bound by the connection's poll operation once it is submitted to
        the I/O controller (see @ref getAddressFamily())
        @throw PERMISSION-DENIED the calling code is restricted from the \c NETWORK functional domain, or from
        \c FILESYSTEM and CA certificate locations are given; checked at run time, when the object is created (see
        @ref httpclientio_caller_domains)
    */
    constructor(hash<auto> url_info, timeout connect_timeout = DefaultConnectTimeout,
            *LoggerInterface logger, int max_streams = DefaultMaxStreamsPerConnection,
            *int ssl_verify_mode, bool accept_all_certs = False,
            *SSLCertificate client_cert, *SSLPrivateKey client_pk, *string ssl_ca_file, *string ssl_ca_path,
            *SSLTrustStore ssl_trust_store,
            *int address_family, *list<int> avoid_families, *SSLCertificate ssl_pinned_cert)
            : HttpClientConnection(url_info, connect_timeout, logger, max_streams) {
        # the caller check comes first, before any code of a caller (such as the logger) runs (qore#6981)
        # the connection is owned by the owner of the manager that creates it, or by the code that creates it
        # (qore#7544)
        setConnectionOwner(HttpClientCallerExemption::check(ssl_ca_file, ssl_ca_path));
        log(LoggerLevel::DEBUG, "creating QUIC connection to %s:%d (max_streams=%d)",
            http_client_msg_host(url_info.host), url_info.port, max_streams);

        HttpClientCallerExemption exemption();
        poll_op = new Http3ClientPollOperation(url_info, connect_timeout, logger, ssl_verify_mode,
            accept_all_certs, client_cert, client_pk, self, ssl_ca_file, ssl_ca_path, ssl_trust_store, address_family,
            avoid_families, ssl_pinned_cert);
    }

    #! Copying is not supported
    private copy() {
        throw "COPY-ERROR", "Http3ClientConnection objects cannot be copied";
    }

    #! Returns the address family of the connection (@ref Qore::AF_INET or @ref Qore::AF_INET6)
    /** Does not block

        @return the address family the connection is made in, or @ref nothing if the host name has not been resolved
        yet
    */
    *int getAddressFamily() {
        return poll_op.getAddressFamily();
    }

    #! Returns the protocol identifier
    string getProtocol() {
        return "h3";
    }

    #! Returns the poll operation for this connection
    HttpClientPollOperation getPollOperation() {
        return poll_op;
    }

    #! Returns the underlying socket
    /** The socket of a HTTP/3 connection carries the streams of every caller of its connection manager, so code that a
        sandbox restricts (@ref Qore::SandboxManager::isRestricted() "SandboxManager::isRestricted()") and whose
        %Program does not own the connection (the owner of the manager that created it, or the code that created it)
        cannot take it (qore#7544)

        @throw PERMISSION-DENIED the calling code is restricted by a sandbox and does not own the connection
    */
    Socket getSocket() {
        if (!callerOwnsConnection()) {
            throw "PERMISSION-DENIED", "code that a sandbox restricts cannot take the socket of a HTTP/3 connection of a "
                "connection manager that it does not own";
        }
        return HttpClientIoSocketAccess::socketOf(poll_op);
    }

    #! Returns the underlying socket for the connection's own code (qore#7544)
    private Socket getSocketIntern() {
        return HttpClientIoSocketAccess::socketOf(poll_op);
    }

    #! Returns @ref True once the QUIC handshake of the connection has completed, also after it has closed
    /** Does not block
    */
    bool isHandshakeComplete() {
        return poll_op.isHandshakeComplete();
    }

    #! Returns @ref True if the connection takes no new request for good: it is closed, or it is closing
    /** Extends the base class check: a connection that is ready whose QUIC session has closed (the server or a timeout
        closed it, as when the server refuses the client's certificate after the handshake) is closing; the connection
        is marked closed once its poll operation has recorded the error of the close, and until then
        @ref tryReserveStream() refuses it, as it refuses a closed connection

        Does not block
    */
    bool isClosing() {
        # the state is read before the session: a connection goes from ready only to draining or closed, and a closed
        # session never opens again, so a ready connection whose session is closed after the state was read is seen
        int cs = getConnectionState();
        return cs == HttpClientConnectionState::Closed || cs == HttpClientConnectionState::Draining
            || (cs == HttpClientConnectionState::Ready && !poll_op.isQuicSessionOpen());
    }

    #! Returns the QUIC session ID (0 if not yet connected)
    int getSessionId() {
        return poll_op.getSessionId();
    }

    #! Returns True if the connection can accept a new stream (advisory, no side effects)
    /** Extends the base class check with the discovered QUIC stream limit and
        QUIC session health.
    */
    bool canAcceptStream() {
        AutoLock al(lock);
        int cs = self.getConnectionState();
        if (cs != HttpClientConnectionState::Ready
                && cs != HttpClientConnectionState::Connecting) {
            return False;
        }
        int total = poll_op.getActiveStreamCount() + getPendingStreamCount();
        if (max_concurrent_streams && total >= max_concurrent_streams) {
            return False;
        }
        if (cs == HttpClientConnectionState::Connecting) {
            return getPendingStreamCount() < DefaultMaxPendingPerConnection;
        }
        # Check if the underlying QUIC session is still alive after the
        # handshake has completed. During CONNECTING the session may not yet
        # be open, but reserved stream handles will wait for readiness before
        # submitting any request bytes.
        if (!poll_op.isQuicSessionOpen()) {
            return False;
        }
        int quic_limit = poll_op.getQuicStreamLimit();
        if (quic_limit && total >= quic_limit) {
            return False;
        }
        return True;
    }

    #! Raises the error of the end of the QUIC session if a request could not be submitted because it ended
    /** A server can close the session at any time after the handshake, also after the stream of a request was
        reserved and before the request is submitted (an mTLS server that refuses a client without a certificate
        closes it right after the handshake).  The connection's I/O thread finds the close before it records the
        session's error and marks the connection closed, so the submit can fail with an internal error of the ended
        session (\c QUIC-ERROR, \c HTTP3-STATE-ERROR) while the connection is still ready, or find it closed.  The
        connection is then closed, which waits for its I/O thread, and the session's own error is raised, as by
        @ref HttpClientConnection::waitForReady() for a connection that ends before it is ready: a refused
        certificate or a denial of the sandbox as it is, another error as \c HTTPCLIENT-CONNECT-ERROR, which the
        connection manager handles as a failed connection (qore#9137).  Nothing is raised if the session has not
        ended, or if the connection ended without an error.  The close is recorded in the recent closes of the
        connection manager's @ref HttpClientConnectionManager::getStats().

        The request was not sent, which the argument of the error says with \c request_sent set to @ref False "False": the
        connection manager sends it again on a new connection of the same protocol, as the session ended after the
        connection was ready, which is not a failure of the protocol (a server ends sessions to recycle them, as
        nginx does after 1000 requests by default; qore#9143)

        @throw HTTPCLIENT-CONNECT-ERROR the session ended with an error, which is given in the argument, with
        \c request_sent set to @ref False
    */
    private raiseIfEndedOnSubmit() {
        # the session ended if the connection is closing (see isClosing()), unless it is draining with its session
        # still open; a connection goes from draining only to closed, and a closed session never opens again, so the
        # second read of the state cannot hide an ended session
        if (!isClosing() || (self.getConnectionState() == HttpClientConnectionState::Draining
                && poll_op.isQuicSessionOpen())) {
            return;
        }
        {
            # recorded with the manager like the close of a connection whose session ended before its first stream was
            # reserved, as the completion of the I/O operation that the close cancels records nothing; the close waits
            # for the I/O thread, which records the session's error before it marks the connection closed
            on_exit closeRecordedWithManager("its QUIC session ended before a request could be submitted");
            log(LoggerLevel::DEBUG,
                "closing the connection: its QUIC session ended before a request could be submitted");
        }
        *hash<auto> err = getPollOperation().getError();
        if (!err.err) {
            return;
        }
        if (http_is_connection_error_raised_as_is(err)) {
            throw err.err, err.desc, err;
        }
        throw "HTTPCLIENT-CONNECT-ERROR", sprintf("connection closed: %s: %s", err.err, err.desc ?? "unknown"),
            err + {"request_sent": False};
    }

    #! Atomically checks capacity and reserves a stream slot (QUIC-specific)
    /** Extends the base class with QUIC session health and stream limit checks.
    */
    bool tryReserveStream() {
        AutoLock al(lock);
        int cs = self.getConnectionState();
        if (cs != HttpClientConnectionState::Ready
                && cs != HttpClientConnectionState::Connecting) {
            return False;
        }
        # the stream limit: the active streams and the reservations are counted against it under the reservation lock
        # of the C++ connection, where a request that is being submitted, whose reservation is released after its
        # active stream is counted, is in one of the two counts
        int limit = max_concurrent_streams;
        if (cs == HttpClientConnectionState::Connecting) {
            # Cap pending reservations on Connecting connections to limit
            # blast radius of a handshake failure.
            if (getPendingStreamCount() >= DefaultMaxPendingPerConnection) {
                return False;
            }
        } else {
            if (!poll_op.isQuicSessionOpen()) {
                return False;
            }
            int quic_limit = poll_op.getQuicStreamLimit();
            if (quic_limit && (!limit || quic_limit < limit)) {
                limit = quic_limit;
            }
        }
        # counted in the C++ connection, as by the base class (#6184)
        return tryReservePendingStream(poll_op, limit);
    }

    #! Wakes the async I/O controller to flush pending QUIC writes
    /** Queued QUIC packets are produced and sent by the controller's I/O
        thread; this method only wakes the controller.

    */
    flushPendingWrites() {
        notifyPendingData();
    }

    #! Submits a request on this connection (protocol-specific)
    /** The capacity check is performed atomically inside poll_op.submitRequest()
        under the stream_lock.
        @throw HTTPCLIENT-REQUEST-BODY-ERROR a GET request specifies a body or enables request-body streaming
        @throw HTTPCLIENT-REQUEST-HEADER-ERROR a header field is refused (see @ref httpclientio_request_headers)
    */
    int submitRequestImpl(string method, string path, *hash<auto> headers,
            *data body, Promise promise, *reference<bool> sent) {
        sent = False;
        checkRequestBody(method, headers, body);
        try {
            return poll_op.submitRequest(method, path, headers, body, promise,
                max_concurrent_streams, False, \sent);
        } catch (hash<ExceptionInfo> ex) {
            # only a request that could not be submitted raises the ended session as a connect error (qore#9137);
            # a request that was already sent keeps its post-submit close error such as HTTP3-PEER-CLOSE (qore#7011, qore#9379)
            if (!sent) {
                raiseIfEndedOnSubmit();
            }
            rethrow;
        }
    }

    #! Submits a request using CompositeAction (Promise + EventNotifier) — HTTP/3
    int submitRequestWithNotifierImpl(string method, string path, *hash<auto> headers,
            *data body, Promise promise, EventNotifier notifier, *reference<bool> sent) {
        sent = False;
        checkRequestBody(method, headers, body);
        try {
            return poll_op.submitRequestWithNotifier(method, path, headers, body, promise,
                notifier, max_concurrent_streams, \sent);
        } catch (hash<ExceptionInfo> ex) {
            if (!sent) {
                raiseIfEndedOnSubmit();
            }
            rethrow;
        }
    }

    #! Cancels a request (protocol-specific)
    cancelRequestImpl(int stream_id) {
        poll_op.cancelRequest(stream_id);
    }

    #! Releases the datagrams of a request that was cancelled before its caller had its stream ID
    private releaseDroppedRequestImpl(int stream_id) {
        releaseStream(stream_id);
    }

    #! Closes the connection (protocol-specific)
    closeImpl(*timeout close_timeout) {
        # a close whose caller gave no reason (qore#7443)
        setCloseReason("closed");
        self.setClosed();
        *AsyncSocketIoController ctl;
        {
            AutoLock al(lock);
            ctl = controller_ref;
        }
        if (ctl) {
            try {
                ctl.cancelAndClose(sock: getSocketIntern());
            } catch () {
                # Ignore close errors during close
            }
        }
        try {
            getSocketIntern().close();
        } catch () {
            # Ignore close errors (socket may already be closed)
        }
    }

    #! Registers a stream for notifications and sets a listener
    /** @param stream_id the QUIC stream ID
        @param listener an object with a notifyIo() method; see
        @ref HttpClientConnectionView::registerStreamListener()
    */
    registerStreamNotifyAndListener(int stream_id, object listener) {
        poll_op.registerStreamNotifyAndListener(stream_id, listener);
    }

    #! Removes the listener of a stream; see @ref HttpClientConnectionView::removeStreamListener()
    /** @param stream_id the QUIC stream ID

        @since HttpClientIo 1.47
    */
    removeStreamListener(int stream_id) {
        poll_op.removeStreamListener(stream_id);
    }

    #! Records on the stream's frame state that the application sends its WebSocket close frame itself
    /** See
        @ref Qore::Http3ClientPollOperationBase::markFrameStateCloseSent() "Http3ClientPollOperationBase::markFrameStateCloseSent()"

        @return 0 if the stream has no frame state, 1 if the close is recorded (the caller sends its close frame), 2
        if the frame state sent a close frame before (the caller sends none)

        @since HttpClientIo 1.0
    */
    int markFrameStateCloseSent(int stream_id) {
        return poll_op.markFrameStateCloseSent(stream_id);
    }

    #! Installs a WebSocket frame-state decoder on an existing CONNECT stream
    /** @param stream_id the QUIC stream ID
        @param msg_queue Queue to receive typed frame hashes
        @param initial_body optional body bytes already consumed before
        installing the frame state
        @param max_message_size maximum incoming message size in bytes (0 uses the 16 MiB default)
    */
    installFrameState(int stream_id, Queue msg_queue, *data initial_body, int max_message_size = 0) {
        poll_op.installFrameState(stream_id, msg_queue, initial_body, max_message_size);
    }

    #! Installs an SSE parser on an existing streaming request
    /** @param stream_id the QUIC stream ID
        @param queue Queue to receive parsed SSE events
        @param notifier optional EventNotifier signaled after queue updates
        @param initial_body optional body bytes already consumed before
        installing the parser
        @param max_event_size the maximum size of an event in bytes; <= 0 means 128 MiB (qore#10305)
    */
    installSseState(int stream_id, Queue queue, *EventNotifier notifier,
            *data initial_body, int max_event_size = 0) {
        poll_op.installSseState(stream_id, queue, notifier, initial_body, max_event_size);
    }

    #! Installs a decoder of the AWS binary event stream on a streaming request (qore#7247)
    installEventStreamState(int stream_id, Queue queue, *EventNotifier notifier,
            *data initial_body) {
        poll_op.installEventStreamState(stream_id, queue, notifier, initial_body);
    }

    #! Returns the monotonic timestamp (in microseconds) of the last non-empty data received on a stream, or 0
    int getStreamLastDataUs(int stream_id) {
        return poll_op.getStreamLastDataUs(stream_id);
    }

    #! Returns @ref True if a stream had no data to read for the idle period
    /** @see HttpClientStreamHandle::isIdle()
    */
    bool isStreamIdle(int stream_id, int since_us, int idle_us) {
        *bool rv = poll_op.isStreamIdle(stream_id, since_us, idle_us);
        if (exists rv) {
            return rv;
        }
        *AsyncSocketIoController ctl;
        {
            AutoLock al(lock);
            ctl = controller_ref;
        }
        # without a controller, nothing reads the connection's data
        if (!ctl) {
            return True;
        }
        ctl.wakeSocket(sock: getSocketIntern());
        return False;
    }

    #! Releases the listener of a stream that the caller is done with, and the records that the session keeps for it
    /** Called by the stream handle when it is destroyed; see
        @ref Qore::Http3ClientPollOperationBase::releaseStream() "Http3ClientPollOperationBase::releaseStream()"

        @param stream_id the ID of the stream

        @since HttpClientIo 1.0
    */
    releaseStream(int stream_id) {
        # also if the release raises an exception
        on_exit poll_op.removeStreamListener(stream_id);
        poll_op.releaseStream(stream_id);
    }

    #! Raises HTTP3-CONNECTION-CLOSED if the connection or its poll operation is closed
    /** A connection whose QUIC session ended is reported as closed whether or not the I/O thread has recorded the end
        yet: once it has, the connection and its poll operation are closed, and the state checks of the sends would
        raise HTTP3-STATE-ERROR, while before then the check of the session raises HTTP3-CONNECTION-CLOSED; the error
        that the poll operation recorded, if any, is the exception's argument
    */
    private:internal throwIfClosed() {
        if (self.isClosed() || poll_op.isClosed()) {
            throw "HTTP3-CONNECTION-CLOSED", "QUIC connection is closed", poll_op.getError();
        }
    }

    #! Sends trailers that end the request body of a streaming request
    /** @param stream_id the HTTP/3 stream ID
        @param trailers the trailer fields

        @throw HTTP3-STATE-ERROR if the connection is neither ready nor draining (nor closed)
        @throw HTTP3-CONNECTION-CLOSED if the connection or its QUIC session is closed
        @throw QUIC-ERROR if the trailers cannot be sent

        @since HttpClientIo 1.0
    */
    sendTrailers(int stream_id, hash<string, string> trailers) {
        # Sample readiness before checking closed so a close between the two checks cannot raise
        # HTTP3-STATE-ERROR (Closed is terminal).
        bool can_send = self.canSendOnStreams();
        throwIfClosed();
        # a draining connection completes the streams in progress
        if (!can_send) {
            throw "HTTP3-STATE-ERROR",
                sprintf("cannot send trailers in state: %y", self.getConnectionState());
        }
        Socket sock = HttpClientIoSocketAccess::socketOf(poll_op);
        if (sock.isQuicSessionClosed()) {
            setCloseReason("its QUIC session is closed");
            self.setClosed();
            throw "HTTP3-CONNECTION-CLOSED",
                "QUIC session closed; connection evicted from pool", poll_op.getError();
        }
        *AsyncSocketIoController ctl;
        {
            AutoLock al(lock);
            touchActivityLocked();
            ctl = controller_ref;
        }
        log(LoggerLevel::DEBUG, "sending trailers on stream %d", stream_id);
        try {
            sock.sendQuicClientTrailers(stream_id, trailers);
        } catch (hash<ExceptionInfo> ex) {
            if ((ex.err == "QUIC-ERROR" && ex.desc == "no active QUIC session on this socket")
                    || ex.err == "SOCKET-CLOSED") {
                setCloseReason("its QUIC session is closed");
                self.setClosed();
                throw "HTTP3-CONNECTION-CLOSED", "QUIC connection is closed", poll_op.getError();
            }
            rethrow;
        }
        if (ctl) {
            ctl.wakeSocket(sock: sock);
        }
    }

    #! Sends data on a streaming HTTP/3 request
    /** @param stream_id the stream ID to send data on
        @param data the data to send (can be NOTHING to send END_STREAM only)
        @param end_stream if True, signals end of stream
        @param drain_timeout the time to wait for the stream's send buffer to drain when it is full (the peer has not
        granted enough flow-control credit for the data staged): the data is sent once there is room; with a timeout
        of zero or less, a full buffer raises \c HTTP3-FLOW-CONTROL at once.  The timeout bounds the time the buffer
        makes no progress, not the total wait: the wait goes on after a period of the timeout in which the peer
        acknowledged more of the stream's data (see @ref Qore::Socket::getQuicClientStreamAckedBytes()), so that a
        large send that a slow or loaded peer takes does not fail while it is taken.  A send that raises
        \c HTTP3-FLOW-CONTROL took none of the data, so it can be made again; after any other error it is not known
        whether the data was sent

        @return 0 on success, -1 on error

        @throw HTTP3-STATE-ERROR if the connection is neither ready nor draining (a draining connection completes the
        streams in progress) nor closed
        @throw HTTP3-CONNECTION-CLOSED if the connection or its QUIC session is closed, also when the session ends while
        the send waits for the stream's send buffer to drain
        @throw HTTP3-FLOW-CONTROL if the stream's send buffer did not drain within \a drain_timeout; nothing was
        sent
        @throw QUIC-STREAM-CLOSED if the server stopped reading the stream or closed it without an error and
        \a data is not empty or \a end_stream is not set; an empty send with \a end_stream set on such a stream is
        a no-op
        @throw QUIC-STREAM-RESET if the server reset the stream with an error
    */
    int sendStreamData(int stream_id, *data data, bool end_stream = False, timeout drain_timeout = 0) {
        # Sample readiness before checking closed so a close between the two checks cannot raise
        # HTTP3-STATE-ERROR (Closed is terminal).
        bool can_send = self.canSendOnStreams();
        throwIfClosed();
        # a draining connection completes the streams in progress
        if (!can_send) {
            throw "HTTP3-STATE-ERROR",
                sprintf("cannot send data in state: %y", self.getConnectionState());
        }
        Socket sock = HttpClientIoSocketAccess::socketOf(poll_op);
        # Check if the underlying QUIC session is dead before sending
        if (sock.isQuicSessionClosed()) {
            setCloseReason("its QUIC session is closed");
            self.setClosed();
            throw "HTTP3-CONNECTION-CLOSED",
                "QUIC session closed; connection evicted from pool";
        }
        *AsyncSocketIoController ctl;
        {
            AutoLock al(lock);
            touchActivityLocked();
            ctl = controller_ref;
        }

        log(LoggerLevel::DEBUG, "sending data on stream %d", stream_id);
        # a full send buffer takes nothing: the send waits for the buffer to drain and is made again, at most
        # drain_timeout, as on HTTP/2; the wait is woken when the stream's staged data is handed to the transport and
        # when the stream closes, so a reset ends it at once (a fixed retry bound was a hidden timeout)
        # the wait is bounded by drain_timeout of STALLED time, not of total time: a large request that the peer takes
        # slowly (a loaded host) makes progress all the while, and a wait that ended without the peer having
        # acknowledged more of the stream's data than at its start raises (issue #6968)
        while (True) {
            int rv = poll_op.sendStreamData(stream_id, data, end_stream);
            if (ctl) {
                ctl.wakeSocket(sock: sock);
            }
            if (rv != 1) {
                return rv;
            }
            if (drain_timeout <= 0) {
                throw "HTTP3-FLOW-CONTROL", sprintf("stream %d: the send buffer is full; the data was not sent",
                    stream_id);
            }
            # 0: drained, 1: timed out, -1: the stream has no data staged any more (sent or closed); the send is
            # made again in each case, and reports a closed or reset stream
            # the progress of the wait: the bytes the peer acknowledged at its start, and at its end if it timed out
            int acked_before = -1;
            int acked_after = -1;
            try {
                acked_before = sock.getQuicClientStreamAckedBytes(stream_id);
                if (sock.waitForQuicClientStreamDrain(stream_id, drain_timeout) == 1) {
                    acked_after = sock.getQuicClientStreamAckedBytes(stream_id);
                }
            } catch (hash<ExceptionInfo> wait_ex) {
                # a stop of the thread is not an error of the stream: it is raised, and nothing is sent after it
                # (qore#9738)
                if (HttpClientHandOutStopErrors{wait_ex.err}) {
                    rethrow;
                }
                # the wait failed (for example, the session is gone, or the wait was made on the I/O thread): the
                # send is made once more, so that it reports the stream's state, or the data is sent
                rv = poll_op.sendStreamData(stream_id, data, end_stream);
                if (ctl) {
                    ctl.wakeSocket(sock: sock);
                }
                if (rv != 1) {
                    return rv;
                }
                throw "HTTP3-FLOW-CONTROL", sprintf("stream %d: the send buffer is full and cannot be waited for "
                    "(%s: %s); the data was not sent", stream_id, wait_ex.err, wait_ex.desc);
            }
            # no drain in drain_timeout: a stall only if the peer acknowledged nothing meanwhile
            if (acked_after >= 0 && acked_after <= acked_before) {
                throw "HTTP3-FLOW-CONTROL", sprintf("stream %d: the send buffer did not drain within %d ms and the "
                    "peer acknowledged no data meanwhile; the data was not sent", stream_id, drain_timeout);
            }
        }
    }

    #! Submits a request with streaming support (HTTP/3-specific)
    /** @param method HTTP method
        @param path request path
        @param headers request headers
        @param body request body (optional)
        @param promise Promise to resolve with the response
        @param streaming if True, enable streaming mode (HEADERS without END_STREAM)
        @param sent if given, set to @ref True as soon as the request can have reached the server, also when this call
        then fails: such a request counts as sent (qore#10254)

        @return the stream ID

        @note The capacity check is performed atomically inside
        poll_op.submitRequest() under stream_lock, so there is no TOCTOU gap.
        @throw HTTPCLIENT-REQUEST-BODY-ERROR a GET request specifies a body or enables request-body streaming
        @throw HTTPCLIENT-REQUEST-HEADER-ERROR a header field is refused (see @ref httpclientio_request_headers)
    */
    int submitRequestStreaming(string method, string path, *hash<auto> headers, *data body,
            Promise promise, bool streaming = False, *reference<bool> sent) {
        sent = False;
        checkRequestBody(method, headers, body, streaming);
        *AsyncSocketIoController ctl;
        if (!self.isReady()) {
            throwNotReadyForSubmit();
        }
        {
            AutoLock al(lock);
            touchActivityLocked();
            ctl = controller_ref;
        }

        log(LoggerLevel::DEBUG, "submitting request: %s %s (streaming=%y)",
            method, http_client_diagnostic_target(path), streaming);
        int stream_id;
        try {
            stream_id = poll_op.submitRequest(method, path, headers, body, promise, max_concurrent_streams,
                streaming, \sent);
        } catch (hash<ExceptionInfo> ex) {
            if (!sent) {
                raiseIfEndedOnSubmit();
            }
            rethrow;
        }

        # see dropSubmittedRequest()
        on_error defer_thread_cancel(\dropSubmittedRequest(), stream_id);
        callAfterSubmitHookIfSet();
        if (ctl) {
            ctl.wakeSocket(sock: getSocketIntern());
        }

        return stream_id;
    }

    #! Submits a streaming request with Channel-based response delivery
    /** Each response chunk is pushed to the Channel via ChannelAction (pure C++).
        @param method HTTP method
        @param path request path
        @param headers request headers
        @param body request body (optional)
        @param channel Channel to push response chunks to
        @param streaming if True, enable bidirectional streaming mode
        @param notifier optional EventNotifier signaled after channel updates
        @param sse_install_eligible permits installing the SSE parser for a qualifying response
        @param sent if given, set to @ref True as soon as the request can have reached the server, also when this call
        then fails: such a request counts as sent (qore#10254)

        @return the stream ID

        @throw HTTPCLIENT-REQUEST-BODY-ERROR a GET request specifies a body or enables request-body streaming
        @throw HTTPCLIENT-REQUEST-HEADER-ERROR a header field is refused (see @ref httpclientio_request_headers)
    */
    int submitRequestStreamingWithChannel(string method, string path, *hash<auto> headers,
            *data body, Channel channel, bool streaming = False,
            *EventNotifier notifier, bool sse_install_eligible = False, *reference<bool> sent) {
        sent = False;
        checkRequestBody(method, headers, body, streaming);
        if (!self.isReady()) {
            throwNotReadyForSubmit();
        }
        *AsyncSocketIoController ctl;
        {
            AutoLock al(lock);
            touchActivityLocked();
            ctl = controller_ref;
        }

        log(LoggerLevel::DEBUG, "submitting streaming request: %s %s (streaming=%y)",
            method, http_client_diagnostic_target(path), streaming);
        int stream_id;
        try {
            stream_id = poll_op.submitRequestWithChannel(method, path, headers, body, channel, max_concurrent_streams,
                streaming, notifier, sse_install_eligible, \sent);
        } catch (hash<ExceptionInfo> ex) {
            if (!sent) {
                raiseIfEndedOnSubmit();
            }
            rethrow;
        }

        # see dropSubmittedRequest()
        on_error defer_thread_cancel(\dropSubmittedRequest(), stream_id);
        callAfterSubmitHookIfSet();
        if (ctl) {
            ctl.wakeSocket(sock: getSocketIntern());
        }

        return stream_id;
    }

    #! Submits an SSE request with Queue-based parsed event delivery
    /** Like submitRequestStreamingWithChannel() but creates an SseAction that parses
        SSE events on the I/O thread and pushes parsed SseMessageInfo hashes to a Queue.

        @param method HTTP method
        @param path request path
        @param headers request headers (optional)
        @param body request body (optional)
        @param queue Queue for parsed SSE event delivery
        @param notifier optional EventNotifier signaled after queue updates
        @param sent if given, set to @ref True as soon as the request can have reached the server, also when this call
        then fails: such a request counts as sent (qore#10254)
        @param max_event_size the maximum size of an event in bytes; <= 0 means 128 MiB (qore#10305)

        @return the stream ID
        @throw HTTPCLIENT-REQUEST-BODY-ERROR a GET request specifies a body or enables request-body streaming
        @throw HTTPCLIENT-REQUEST-HEADER-ERROR a header field is refused (see @ref httpclientio_request_headers)
    */
    int submitRequestSse(string method, string path, *hash<auto> headers, *data body,
            Queue queue, *EventNotifier notifier, *reference<bool> sent,
            int max_event_size = 0) {
        sent = False;
        checkRequestBody(method, headers, body);
        if (!self.isReady()) {
            throwNotReadyForSubmit();
        }
        *AsyncSocketIoController ctl;
        {
            AutoLock al(lock);
            touchActivityLocked();
            ctl = controller_ref;
        }

        log(LoggerLevel::DEBUG, "submitting SSE request: %s %s", method, http_client_diagnostic_target(path));
        int stream_id;
        try {
            stream_id = poll_op.submitRequestWithQueue(method, path, headers, body, queue, max_concurrent_streams,
                notifier, \sent, max_event_size);
        } catch (hash<ExceptionInfo> ex) {
            if (!sent) {
                raiseIfEndedOnSubmit();
            }
            rethrow;
        }

        # see dropSubmittedRequest()
        on_error defer_thread_cancel(\dropSubmittedRequest(), stream_id);
        callAfterSubmitHookIfSet();
        if (ctl) {
            ctl.wakeSocket(sock: getSocketIntern());
        }

        return stream_id;
    }

    #! Protocol-specific poll result hook, called after the base state update
    /** Checks for GOAWAY received from server after the base state update completes.
        @note Called without \c lock held.
    */
    private handlePollResultImpl() {
        if (poll_op.isGoawayReceived() && self.isReady()) {
            self.setDraining();
            log(LoggerLevel::DEBUG, "GOAWAY detected, transitioning to Draining");
        }
    }

    #! Migrates the QUIC connection to a new network path (RFC 9000 section 9)
    /** The connection gets a new UDP socket with a new local port, and the QUIC layer moves the connection to the
        new path: it validates the path with the server in the background while requests continue on it.  The
        migration is made by the I/O thread that drives the connection; this method returns once the I/O thread
        has made it, and raises its error if it failed.  Requests in progress continue on the new path.

        Each call makes one migration; concurrent calls are made one after the other, in order.

        Each migration uses a spare connection ID that the server provided, and retires the ID of the path it
        leaves.  When the server has no spare connection ID for a new path, the migration waits until the server
        provides one: the I/O thread tries it again each time packets arrive, as the server sends a new ID in a
        \c NEW_CONNECTION_ID frame.  A server replaces a retired ID only after a while: one probe timeout (PTO, about
        the round-trip time of the connection plus the peer's acknowledgment delay) after it learned of the
        retirement, and an ngtcp2-based server, as the Qore server is, keeps at most 8 connection IDs including the
        retired ones, so a client can make at most 7 migrations in a row before a migration waits for the server.

        @par Example:
        @code{.py}
int old_port = conn.getSocket().getSocketInfo().port;
try {
    conn.migrate(5s);
    printf("migrated from local port %d to %d\n", old_port, conn.getSocket().getSocketInfo().port);
} catch (hash<ExceptionInfo> ex) {
    if (ex.err == "QUIC-MIGRATION-ERROR" || ex.err == "HTTP3-MIGRATION-TIMEOUT") {
        # the connection stays on its previous path; for example, the server provided no spare connection ID
        # within the timeout
        printf("not migrated: %s\n", ex.desc);
    } else {
        rethrow;
    }
}
        @endcode

        @param migration_timeout the maximum time to wait for the migration to start: for the I/O thread to start
        it, and for a spare connection ID if the server has none for a new path; when it expires, the migration is
        withdrawn and the connection is not migrated.  A migration that has started is always waited for; it makes
        no blocking calls.  If no value is given, the connection's connect timeout is used; a value <= 0 means no
        timeout.

        @return @ref True "True": the connection was migrated

        @throw HTTP3-STATE-ERROR the connection is not ready yet (nor closed)
        @throw QUIC-MIGRATION-ERROR the QUIC layer refused the migration (for example, the handshake is not
        confirmed yet, or the server disabled active migration), or the new socket could not be created; the
        connection stays on its previous path
        @throw SOCKET-CLOSED the socket of the connection was closed during the migration
        @throw HTTP3-MIGRATION-TIMEOUT the migration did not start within \a migration_timeout: the server provided
        no spare connection ID in time (the description says so), or the I/O thread did not start it; the
        connection was not migrated
        @throw HTTP3-CONNECTION-CLOSED the connection is closed, or closed before it was migrated
        @throw SOCKET-SYNC-ON-IO-THREAD-ERROR called on an async I/O thread, which drives the connections and so
        could never see the result

        @see @ref HttpClientConnectionManager::migrateAll()
    */
    bool migrate(*timeout migration_timeout) {
        throwIfClosed();
        if (!self.isReady()) {
            throw "HTTP3-STATE-ERROR",
                sprintf("cannot migrate: connection not ready (state=%y)", self.getConnectionState());
        }
        *AsyncSocketIoController ctl;
        {
            AutoLock al(lock);
            touchActivityLocked();
            ctl = controller_ref;
        }

        Socket sock = getSocketIntern();
        int old_port = sock.getSocketInfo().port;
        log(LoggerLevel::DEBUG, "initiating QUIC connection migration from local port %d", old_port);
        int id = poll_op.migrate();

        # the I/O thread runs the migration in its next read cycle
        if (ctl) {
            ctl.wakeSocket(sock: sock);
        }

        poll_op.waitForMigration(id, migration_timeout ?? (connect_timeout > 0 ? connect_timeout : -1));
        log(LoggerLevel::DEBUG, "QUIC connection migrated from local port %d to %d", old_port,
            sock.getSocketInfo().port);
        return True;
    }

}

} # namespace HttpClientIo
