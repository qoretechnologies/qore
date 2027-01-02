# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file Http2ClientConnectionImpl.qc HTTP/2 client connection implementation

/* Http2ClientConnectionImpl.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! HTTP/2 client connection implementation
/** This class wraps a Socket + Http2ClientPollOperation to provide a
    higher-level interface for HTTP/2 multiplexed client connections.

    A single connection can handle multiple concurrent streams, with
    responses dispatched to callbacks by stream ID.

    @par Thread Safety
    This class is thread-safe. Stream submission uses the nghttp2 session's
    internal mutex for synchronization.
*/
public class Http2ClientConnection inherits HttpClientConnection {
    private {
        #! Poll operation for this connection
        Http2ClientPollOperation poll_op;
    }

    #! Copying is not supported
    private copy() {
        throw "COPY-ERROR", "Http2ClientConnection objects cannot be copied";
    }

    #! Creates a new HTTP/2 client connection
    /** @param url_info parsed URL info with host, port, scheme
        @param connect_timeout timeout for connection establishment
        @param logger optional logger for debug output
        @param max_streams maximum concurrent streams per connection
        @param ssl_verify_mode SSL verification mode (optional)
        @param accept_all_certs if True, accept all SSL certificates including self-signed
        @param proxy_info parsed HTTP proxy info (optional)
        @param client_cert X.509 client certificate for mutual TLS (optional)
        @param client_pk private key matching \a client_cert (optional)
        @param ssl_ca_file a PEM file with the CA certificates to verify the server with instead of the default CAs
        @param ssl_ca_path a directory with the CA certificates to verify the server with instead of the default CAs
        @param ssl_trust_store an in-memory trust store to verify the server with instead of the CA locations (since
            %HttpClientIo 1.0, qoretechnologies/qore#7248)
        @param offer_http11 if @ref True, TLS ALPN offers \c http/1.1 after \c h2 (for an automatic protocol
        selection that falls back to HTTP/1.1)
        @param ssl_pinned_cert the certificate pinned for the server (since %HttpClientIo 1.0, qore#8723): the
            connection accepts the server if and only if its leaf certificate is this certificate, without verifying
            the certificate chain and the host name; see
            @ref Qore::Socket::setSslPinnedCertificate(*SSLCertificate) "Socket::setSslPinnedCertificate()"
        @throw PERMISSION-DENIED the calling code is restricted from the \c NETWORK functional domain, or from
        \c FILESYSTEM and CA certificate locations are given; checked at run time, when the object is created (see
        @ref httpclientio_caller_domains)
    */
    constructor(hash<auto> url_info, timeout connect_timeout = DefaultConnectTimeout,
            *LoggerInterface logger, int max_streams = DefaultMaxStreamsPerConnection,
            *int ssl_verify_mode, bool accept_all_certs = False,
            *hash<auto> proxy_info,
            *SSLCertificate client_cert, *SSLPrivateKey client_pk, *string ssl_ca_file, *string ssl_ca_path,
            *SSLTrustStore ssl_trust_store,
            bool offer_http11 = False, *SSLCertificate ssl_pinned_cert)
            : HttpClientConnection(url_info, connect_timeout, logger,
                    max_streams, proxy_info) {
        # the caller check comes first, before any code of a caller (such as the logger) runs (qore#6981)
        # the connection is owned by the owner of the manager that creates it, or by the code that creates it
        # (qore#7544)
        setConnectionOwner(HttpClientCallerExemption::check(ssl_ca_file, ssl_ca_path));
        log(LoggerLevel::DEBUG, "creating connection to %s:%d (ssl=%y max_streams=%d proxy=%y mtls=%y)",
            http_client_msg_host(url_info.host), url_info.port, url_info.protocol == "https", max_streams,
            proxy_info ? sprintf("%s:%d", http_client_msg_host(proxy_info.host), proxy_info.port) : NOTHING,
            client_cert ? True : False);

        HttpClientCallerExemption exemption();
        poll_op = new Http2ClientPollOperation(url_info, connect_timeout, logger,
            ssl_verify_mode, accept_all_certs, proxy_info, self, client_cert, client_pk, ssl_ca_file, ssl_ca_path,
            ssl_trust_store,
            offer_http11, ssl_pinned_cert);
    }

    #! Returns the protocol identifier
    string getProtocol() {
        return "h2";
    }

    #! Returns the poll operation for this connection
    HttpClientPollOperation getPollOperation() {
        return poll_op;
    }

    #! Returns the underlying socket
    /** The socket of a HTTP/2 connection carries the streams of every caller of its connection manager, so code that a
        sandbox restricts (@ref Qore::SandboxManager::isRestricted() "SandboxManager::isRestricted()") and whose
        %Program does not own the connection (the owner of the manager that created it, or the code that created it)
        cannot take it (qore#7544)

        @throw PERMISSION-DENIED the calling code is restricted by a sandbox and does not own the connection
    */
    Socket getSocket() {
        if (!callerOwnsConnection()) {
            throw "PERMISSION-DENIED", "code that a sandbox restricts cannot take the socket of a HTTP/2 connection of a "
                "connection manager that it does not own";
        }
        return HttpClientIoSocketAccess::socketOf(poll_op);
    }

    #! Returns the underlying socket for the connection's own code (qore#7544)
    private Socket getSocketIntern() {
        return HttpClientIoSocketAccess::socketOf(poll_op);
    }

    #! Submits a request on this connection (protocol-specific)
    /** The capacity check is performed atomically inside poll_op.submitRequest()
        under the stream_lock.
        @throw HTTPCLIENT-REQUEST-BODY-ERROR a GET request specifies a body or enables request-body streaming
        @throw HTTPCLIENT-REQUEST-HEADER-ERROR a header field is refused (see @ref httpclientio_request_headers)
    */
    int submitRequestImpl(string method, string path, *hash<auto> headers,
            *data body, Promise promise, *reference<bool> sent) {
        checkRequestBody(method, headers, body);
        int sid;
        # see http_client_is_submit_refused()
        sent = True;
        try {
            sid = poll_op.submitRequest(method, path, headers, body, promise,
                max_concurrent_streams);
        } catch (hash<ExceptionInfo> ex) {
            if (http_client_is_submit_refused(ex, poll_op.getError())) {
                sent = False;
            }
            rethrow;
        }
        return sid;
    }

    #! Submits a request using CompositeAction (Promise + EventNotifier) — HTTP/2
    int submitRequestWithNotifierImpl(string method, string path, *hash<auto> headers,
            *data body, Promise promise, EventNotifier notifier, *reference<bool> sent) {
        checkRequestBody(method, headers, body);
        int sid;
        # see http_client_is_submit_refused()
        sent = True;
        try {
            sid = poll_op.submitRequestWithNotifier(method, path, headers, body, promise,
                notifier, max_concurrent_streams);
        } catch (hash<ExceptionInfo> ex) {
            if (http_client_is_submit_refused(ex, poll_op.getError())) {
                sent = False;
            }
            rethrow;
        }
        return sid;
    }

    #! Cancels a request (protocol-specific)
    cancelRequestImpl(int stream_id) {
        poll_op.cancelRequest(stream_id);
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
        } else {
            try {
                poll_op.abort();
            } catch () {
                # Ignore abort errors during close
            }
        }
        try {
            getSocketIntern().close();
        } catch () {
            # Ignore close errors during close
        }
    }

    #! Sends data on a stream (HTTP/2-specific streaming support)
    /** @param stream_id the stream ID to send data on
        @param data the data to send (can be string or binary)
        @param end_stream if True, signals end of stream
        @param drain_timeout the time to wait for the stream's send buffer to drain when it is full (the peer has not
        granted enough flow-control credit for the data buffered): the data is sent once there is room; with a
        timeout of zero or less, a full buffer raises \c HTTP2-FLOW-CONTROL at once.  The timeout bounds the time the
        buffer makes no progress, not the total wait: the wait goes on after a period of the timeout in which the
        connection took more of the stream's buffered data (see
        @ref Qore::Socket::getHttp2StreamTakenBytes()), so that a large send that a slow or loaded peer takes does not
        fail while it is taken.  A send that raises \c HTTP2-FLOW-CONTROL took none of the data, so it can be made
        again; after any other error it is not known whether the data was sent

        @throw HTTP2-CONNECTION-CLOSED if the connection or its HTTP/2 session is closed
        @throw HTTP2-ERROR if the stream ID is not found
        @throw HTTP2-FLOW-CONTROL if the stream's send buffer did not drain within \a drain_timeout; nothing was sent
        @throw HTTP2-STATE-ERROR if the connection is neither ready nor draining (nor closed; a draining connection
        completes the streams in progress)
        @throw HTTP2-STREAM-CLOSED if the stream closed without an error and \a data is not empty or
        \a end_stream is not set; an empty send with \a end_stream set on such a stream is a no-op
        @throw HTTP2-STREAM-RESET if the server reset the stream with an error
    */
    sendStreamData(int stream_id, data data, bool end_stream = False, timeout drain_timeout = 0) {
        # Sample readiness before checking closed so a close between the two checks cannot raise
        # HTTP2-STATE-ERROR (Closed is terminal).
        bool can_send = self.canSendOnStreams();
        throwIfClosed();
        # a draining connection completes the streams in progress
        if (!can_send) {
            throw "HTTP2-STATE-ERROR",
                sprintf("cannot send data in state: %y", self.getConnectionState());
        }
        *AsyncSocketIoController ctl;
        {
            AutoLock al(lock);
            touchActivityLocked();
            ctl = controller_ref;
        }

        log(LoggerLevel::DEBUG, "sending data on stream %d", stream_id);
        # a full send buffer takes nothing: the send waits for the buffer to drain and is made again, as on HTTP/3;
        # the wait is woken by the I/O thread when it hands the stream's data to the transport, and when the stream
        # closes or is reset, so a cancel or a reset ends it at once (issue #5879)
        # the wait is bounded by drain_timeout of STALLED time, not of total time: a large request that the peer takes
        # slowly (a loaded host) makes progress all the while, and a wait of drain_timeout in which the connection
        # took no more of the stream's buffered data raises (issue #6968, as on HTTP/3)
        while (True) {
            # the progress of the wait: the bytes taken at its start, and at its end if it timed out
            int taken_before = -1;
            int taken_after = -1;
            try {
                poll_op.sendStreamData(stream_id, data, end_stream);
                break;
            } catch (hash<ExceptionInfo> ex) {
                if (ex.err != "HTTP2-FLOW-CONTROL" || drain_timeout <= 0) {
                    rethrow;
                }
                # the buffered data is sent by the I/O thread
                if (ctl) {
                    ctl.wakeSocket(sock: getSocketIntern());
                }
                # 0: drained, 1: timed out, -1: the stream has no data buffered any more (sent or closed); the send
                # is made again in each case, and reports a closed or reset stream
                try {
                    taken_before = getSocketIntern().getHttp2StreamTakenBytes(stream_id);
                    if (getSocketIntern().waitForHttp2StreamDrain(stream_id, drain_timeout) == 1) {
                        taken_after = getSocketIntern().getHttp2StreamTakenBytes(stream_id);
                    }
                } catch (hash<ExceptionInfo> wait_ex) {
                    # a stop of the thread is not an error of the stream: it is raised, and nothing is sent after it
                    # (qore#9738)
                    if (HttpClientHandOutStopErrors{wait_ex.err}) {
                        rethrow;
                    }
                    # the wait failed (for example, the session is gone, or the wait was made on the I/O thread):
                    # the send is made once more, so that it reports the stream's state, or the data is sent; if
                    # the buffer is still full, HTTP2-FLOW-CONTROL is raised with the reason the wait failed
                    try {
                        poll_op.sendStreamData(stream_id, data, end_stream);
                        break;
                    } catch (hash<ExceptionInfo> ex2) {
                        if (ex2.err == "HTTP2-FLOW-CONTROL") {
                            throw "HTTP2-FLOW-CONTROL", sprintf("stream %d: the send buffer is full and cannot be "
                                "waited for (%s: %s); the data was not sent", stream_id, wait_ex.err, wait_ex.desc);
                        }
                        rethrow;
                    }
                }
            }
            # no drain in drain_timeout: a stall only if the connection took nothing meanwhile
            if (taken_after >= 0 && taken_after <= taken_before) {
                throw "HTTP2-FLOW-CONTROL", sprintf("stream %d: the send buffer did not drain within %d ms and the "
                    "peer granted no credit meanwhile; the data was not sent", stream_id, drain_timeout);
            }
        }

        if (ctl) {
            ctl.wakeSocket(sock: getSocketIntern());
        }
    }

    #! Releases the listener of a stream that the caller is done with, and the records that the session keeps for it
    /** Called by the stream handle when it is destroyed; see
        @ref Qore::Http2ClientPollOperationBase::releaseStream() "Http2ClientPollOperationBase::releaseStream()"

        @param stream_id the ID of the stream

        @since HttpClientIo 1.0
    */
    releaseStream(int stream_id) {
        # also if the release raises an exception
        on_exit poll_op.removeStreamListener(stream_id);
        poll_op.releaseStream(stream_id);
    }

    #! Raises HTTP2-CONNECTION-CLOSED if the connection or its poll operation is closed
    /** A closed connection is reported as closed whether or not the I/O thread has recorded the end yet: once it has,
        the connection and its poll operation are closed, and the state checks of the sends would raise
        HTTP2-STATE-ERROR, while before then a send on the closed session raises HTTP2-CONNECTION-CLOSED; the error
        that the poll operation recorded, if any, is the exception's argument (qore#9387)
    */
    private:internal throwIfClosed() {
        if (self.isClosed() || poll_op.isClosed()) {
            throw "HTTP2-CONNECTION-CLOSED", "HTTP/2 connection is closed", poll_op.getError();
        }
    }

    #! Sends trailers that end the request body of a streaming request
    /** @param stream_id the HTTP/2 stream ID
        @param trailers the trailer fields

        @throw HTTP2-CONNECTION-CLOSED if the connection or its HTTP/2 session is closed
        @throw HTTP2-STATE-ERROR if the connection is neither ready nor draining (nor closed)
        @throw HTTP2-STREAM-CLOSED if the stream has ended, such as after a complete early response
        @throw HTTP2-STREAM-RESET if the server reset the stream
        @throw HTTP2-STREAM-REFUSED if the server refused the stream without processing the request
        @throw HTTP2-ERROR if the trailers cannot be sent for another reason

        @since HttpClientIo 1.0
    */
    sendTrailers(int stream_id, hash<string, string> trailers) {
        # Sample readiness before checking closed so a close between the two checks cannot raise
        # HTTP2-STATE-ERROR (Closed is terminal).
        bool can_send = self.canSendOnStreams();
        throwIfClosed();
        # a draining connection completes the streams in progress
        if (!can_send) {
            throw "HTTP2-STATE-ERROR",
                sprintf("cannot send trailers in state: %y", self.getConnectionState());
        }
        *AsyncSocketIoController ctl;
        {
            AutoLock al(lock);
            touchActivityLocked();
            ctl = controller_ref;
        }
        log(LoggerLevel::DEBUG, "sending trailers on stream %d", stream_id);
        try {
            getSocketIntern().sendHttp2Trailers(stream_id, trailers);
        } catch (hash<ExceptionInfo> ex) {
            if ((ex.err == "HTTP2-ERROR" && ex.desc == "no HTTP/2 session active")
                    || ex.err == "SOCKET-CLOSED") {
                throw "HTTP2-CONNECTION-CLOSED", "HTTP/2 connection is closed", poll_op.getError();
            }
            rethrow;
        }
        if (ctl) {
            ctl.wakeSocket(sock: getSocketIntern());
        }
    }

    #! Registers a Queue for async stream data delivery
    /** @param stream_id the HTTP/2 stream ID
        @param queue the Queue for data delivery; a Queue with a maximum size is supported (the I/O thread never
        waits for room in it; the data that it has no room for stays in the stream)
    */
    registerStreamQueue(int stream_id, Queue queue) {
        poll_op.registerStreamQueue(stream_id, queue);
    }

    #! Registers a listener to be notified when stream data arrives
    /** @param stream_id the HTTP/2 stream ID
        @param listener an object with a notifyIo() method; see
        @ref HttpClientConnectionView::registerStreamListener()
    */
    registerStreamListener(int stream_id, object listener) {
        poll_op.registerStreamListener(stream_id, listener);
    }

    #! Removes the listener of a stream; see @ref HttpClientConnectionView::removeStreamListener()
    /** @param stream_id the HTTP/2 stream ID

        @since HttpClientIo 1.47
    */
    removeStreamListener(int stream_id) {
        poll_op.removeStreamListener(stream_id);
    }

    #! Records on the stream's frame state that the application sends its WebSocket close frame itself
    /** See
        @ref Qore::Http2ClientPollOperationBase::markFrameStateCloseSent() "Http2ClientPollOperationBase::markFrameStateCloseSent()"

        @return 0 if the stream has no frame state, 1 if the close is recorded (the caller sends its close frame), 2
        if the frame state sent a close frame before (the caller sends none)

        @since HttpClientIo 1.0
    */
    int markFrameStateCloseSent(int stream_id) {
        return poll_op.markFrameStateCloseSent(stream_id);
    }

    #! Installs a WebSocket frame-state decoder on an existing CONNECT stream
    /** @param stream_id the HTTP/2 stream ID
        @param msg_queue Queue to receive typed frame hashes
        @param initial_body optional body bytes already consumed before
        installing the frame state
        @param max_message_size maximum incoming message size in bytes (0 uses the 16 MiB default)
    */
    installFrameState(int stream_id, Queue msg_queue, *data initial_body, int max_message_size = 0) {
        poll_op.installFrameState(stream_id, msg_queue, initial_body, max_message_size);
    }

    #! Installs an SSE parser on an existing streaming request
    /** @param stream_id the HTTP/2 stream ID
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

    #! Submits a request with streaming support (HTTP/2-specific)
    /** @param method HTTP method
        @param path request path
        @param headers request headers
        @param body request body (optional)
        @param channel Channel for incremental response delivery
        @param streaming if True, enable streaming mode
        @param notifier optional EventNotifier signaled after channel updates
        @param sse_install_eligible permits installing the SSE parser for a qualifying response
        @param sent if given, set to @ref True as soon as the request can have reached the server, also when this call
        then fails: such a request counts as sent (qore#10254)

        @return the stream ID

        @note The capacity check is performed atomically inside
        poll_op.submitRequestStreaming() under stream_lock, so there is no TOCTOU gap.
        @throw HTTPCLIENT-REQUEST-BODY-ERROR a GET request specifies a body or enables request-body streaming
        @throw HTTPCLIENT-REQUEST-HEADER-ERROR a header field is refused (see @ref httpclientio_request_headers)
    */
    int submitRequestStreaming(string method, string path, *hash<auto> headers, *data body,
            Channel channel, bool streaming = False, *EventNotifier notifier,
            bool sse_install_eligible = False, *reference<bool> sent) {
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

        log(LoggerLevel::DEBUG, "submitting request: %s %s (streaming=%y)",
            method, http_client_diagnostic_target(path), streaming);
        int stream_id;
        # see http_client_is_submit_refused()
        sent = True;
        try {
            stream_id = poll_op.submitRequestStreaming(method, path, headers, body, channel,
                max_concurrent_streams, streaming, notifier, sse_install_eligible);
        } catch (hash<ExceptionInfo> ex) {
            if (http_client_is_submit_refused(ex, poll_op.getError())) {
                sent = False;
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
    /** Like submitRequestStreaming() but creates an SseAction that parses SSE
        events on the I/O thread and pushes parsed SseMessageInfo hashes to a Queue.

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
        # see http_client_is_submit_refused()
        sent = True;
        try {
            stream_id = poll_op.submitRequestSse(method, path, headers, body, queue,
                max_concurrent_streams, notifier, max_event_size);
        } catch (hash<ExceptionInfo> ex) {
            if (http_client_is_submit_refused(ex, poll_op.getError())) {
                sent = False;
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
}

} # namespace HttpClientIo
