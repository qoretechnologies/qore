# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file Http1ClientConnectionImpl.qc HTTP/1.1 client connection implementation

/* Http1ClientConnectionImpl.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! HTTP/1.1 client connection implementation
/** This class wraps a Socket + Http1ClientPollOperation to provide a
    higher-level interface for HTTP/1.1 client connections.

    HTTP/1.1 is a serial protocol — only one request can be in flight at a
    time on a given connection. The connection manager creates multiple
    connections for concurrent requests.

    @par Thread Safety
    This class is thread-safe. Stream submission uses the poll operation's
    internal mutex for synchronization.
*/
public class Http1ClientConnection inherits HttpClientConnection {
    private {
        #! Poll operation for this connection
        Http1ClientPollOperation poll_op;
        #! Cached socket reference — must return the same object on every call
        #! so the AsyncIoController's obj_to_sock_hash lookup works correctly
        Socket cached_socket;

        #! The stream ID of the last streaming request on the connection that asked for a protocol upgrade
        /** Its caller takes the socket over with @ref getSocket() (qore#7500)
        */
        *int upgrade_stream_id;

        #! The stream ID of the upgrade request whose caller took the socket over with @ref getSocket() (qore#7500)
        *int taken_over_stream_id;

        #! The ID of the Program of the code that submitted the upgrade request of @ref upgrade_stream_id (qore#7544)
        *int upgrade_owner_pgm_id;
    }

    #! Copying is not supported
    private copy() {
        throw "COPY-ERROR", "Http1ClientConnection objects cannot be copied";
    }

    #! Creates a new HTTP/1.1 client connection
    /** @param url_info parsed URL info with host, port, scheme
        @param connect_timeout timeout for connection establishment
        @param logger optional logger for debug output
        @param max_streams maximum concurrent streams (should be 1 for HTTP/1.1)
        @param ssl_verify_mode SSL verification mode (optional)
        @param accept_all_certs if True, accept all SSL certificates including self-signed
        @param proxy_info parsed HTTP proxy info (optional)
        @param client_cert X.509 client certificate for mutual TLS (optional)
        @param client_pk private key matching \a client_cert (optional)
        @param ssl_ca_file a PEM file with the CA certificates to verify the server with instead of the default CAs
        @param ssl_ca_path a directory with the CA certificates to verify the server with instead of the default CAs
        @param ssl_trust_store an in-memory trust store to verify the server with instead of the CA locations (since
            %HttpClientIo 1.0, qoretechnologies/qore#7248)
        @param ssl_pinned_cert the certificate pinned for the server (since %HttpClientIo 1.0, qore#8723): the
            connection accepts the server if and only if its leaf certificate is this certificate, without verifying
            the certificate chain and the host name; see
            @ref Qore::Socket::setSslPinnedCertificate(*SSLCertificate) "Socket::setSslPinnedCertificate()"
        @throw PERMISSION-DENIED the calling code is restricted from the \c NETWORK functional domain, or from
        \c FILESYSTEM and CA certificate locations are given; checked at run time, when the object is created (see
        @ref httpclientio_caller_domains)
    */
    constructor(hash<auto> url_info, timeout connect_timeout = DefaultConnectTimeout,
            *LoggerInterface logger, int max_streams = 1,
            *int ssl_verify_mode, bool accept_all_certs = False,
            *hash<auto> proxy_info,
            *SSLCertificate client_cert, *SSLPrivateKey client_pk, *string ssl_ca_file, *string ssl_ca_path,
            *SSLTrustStore ssl_trust_store, *SSLCertificate ssl_pinned_cert)
            : HttpClientConnection(url_info, connect_timeout, logger,
                    Http1ClientConnection::validateMaxStreams(max_streams),
                    proxy_info) {
        # the caller check comes first, before any code of a caller (such as the logger) runs (qore#6981); the
        # connection is owned by the owner of the manager that creates it, or by the code that creates it (qore#7544)
        setConnectionOwner(HttpClientCallerExemption::check(ssl_ca_file, ssl_ca_path));
        log(LoggerLevel::DEBUG, "creating HTTP/1.1 connection to %s:%d (ssl=%y proxy=%y mtls=%y)",
            http_client_msg_host(url_info.host), url_info.port, url_info.protocol == "https",
            proxy_info ? sprintf("%s:%d", http_client_msg_host(proxy_info.host), proxy_info.port) : NOTHING,
            client_cert ? True : False);

        HttpClientCallerExemption exemption();
        poll_op = new Http1ClientPollOperation(url_info, connect_timeout, logger,
            ssl_verify_mode, accept_all_certs, proxy_info, self, client_cert, client_pk, ssl_ca_file, ssl_ca_path,
            ssl_trust_store, ssl_pinned_cert);
    }

    #! Enforces the HTTP/1.1 single-stream cap before the parent constructor runs.
    /** Returns 1 unconditionally; throws if the caller asked for more than 1
        concurrent stream (HTTP/1.1 is serial — pipelining is not supported).
        Used inline in the parent-constructor argument list so the validation
        runs before any Qore-side state is touched.
    */
    static int validateMaxStreams(int max_streams) {
        if (max_streams > 1) {
            throw "HTTP1-OPTION-ERROR",
                sprintf("HTTP/1.1 connections support only 1 concurrent stream, got %d", max_streams);
        }
        return 1;
    }

    #! Returns the protocol identifier
    string getProtocol() {
        return "h1";
    }

    #! Returns the poll operation for this connection
    HttpClientPollOperation getPollOperation() {
        return poll_op;
    }

    #! Returns the underlying socket (cached for stable identity)
    /** After a streaming request that asked for a protocol upgrade was submitted on the connection, its caller takes
        the socket over with this call, which it makes when the request is answered with \c 101: the release of the
        request's stream handle then leaves the connection to the caller (see @ref closeUnclaimedUpgrade()).  The
        take-over is recorded also when the call comes before the \c 101 response has been fully processed, as it
        does when the caller takes the socket as soon as it has the response header.

        The connection's socket carries the requests of every caller of its connection manager, so code that a
        sandbox restricts (@ref Qore::SandboxManager::isRestricted() "SandboxManager::isRestricted()") and whose
        %Program does not own the connection (the owner of the manager that created it, or the code that created it)
        gets it only for a connection of its own: the switched stream of its own upgrade request, or an idle
        connection, which it then takes out of the pool for good, so that the manager gives it to no other request
        (qore#7544).

        @throw PERMISSION-DENIED the calling code is restricted by a sandbox, does not own the connection, and the
        connection is used by another request, or was taken by other code
    */
    Socket getSocket() {
        bool owner = callerOwnsConnection();
        *int caller = owner ? NOTHING : SandboxManager::getCallerProgramId();
        bool take_own;
        {
            AutoLock al(lock);
            if (exists upgrade_stream_id) {
                if (owner) {
                    taken_over_stream_id = upgrade_stream_id;
                    return getSocketIntern();
                }
                # restricted code takes the switched stream of its own upgrade request, while it is the
                # connection's: switched, or still active
                # the connection is taken in the same critical section, so that it cannot return to the pool and serve
                # another request between the check and the take
                if (exists caller && caller == upgrade_owner_pgm_id
                        && (poll_op.isProtocolSwitched() || poll_op.getActiveStreamCount() > 0)) {
                    if (!markTakenLocked(caller)) {
                        throw "PERMISSION-DENIED", "the socket of this HTTP connection was taken by other code";
                    }
                    taken_over_stream_id = upgrade_stream_id;
                    take_own = True;
                }
            }
        }
        # the connection is taken out of the pool for good, also when the server answers the upgrade request with
        # another status, after which the connection would serve other requests (qore#7544)
        if (take_own) {
            setLeased(True);
            return getSocketIntern();
        }
        if (!owner && !takeIdleForRestrictedCaller()) {
            throw "PERMISSION-DENIED", "code that a sandbox restricts cannot take the socket of a pooled HTTP "
                "connection of a connection manager that it does not own while another request uses it";
        }
        return getSocketIntern();
    }

    #! Returns @ref True if the caller of a request took the socket of the connection over
    bool isTakenOver() {
        {
            AutoLock al(lock);
            if (exists upgrade_stream_id && taken_over_stream_id == upgrade_stream_id) {
                return True;
            }
        }
        return HttpClientConnection::isTakenOver();
    }

    #! Records the latest request submitted on the connection: an upgrade request, whose caller takes the socket over
    #! after a \c 101 response, or another request, after which no upgrade request is the connection's (qore#7544)
    private recordSubmit(int sid, *hash<auto> headers) {
        bool upgrade = Http1ClientConnection::hasUpgradeHeader(headers);
        *int owner = upgrade ? SandboxManager::getCallerProgramId() : NOTHING;
        AutoLock al(lock);
        if (upgrade) {
            upgrade_stream_id = sid;
            upgrade_owner_pgm_id = owner;
        } else {
            remove upgrade_stream_id;
            remove upgrade_owner_pgm_id;
        }
    }

    #! Closes the connection of a request that asked for a protocol upgrade, unless the caller took its socket over
    /** Called when the stream handle of a request that asked for a protocol upgrade with an \c Upgrade header is
        released.  After a \c 101 response, the connection belongs to the caller of the request, who takes its socket
        over with @ref getSocket() or closes it; a connection that the caller did neither for would keep its active
        stream for the life of the connection manager, which never gives it to another request (qore#7500).  The
        request is canceled, which closes the connection if the request is still active on it (it was answered with
        \c 101, or its response has not been received yet); the connection manager then removes it from its pool.  A
        connection whose socket the caller took over is left as it is.

        @param stream_id the stream ID of the request

        @since HttpClientIo 1.0
    */
    closeUnclaimedUpgrade(int stream_id) {
        {
            AutoLock al(lock);
            if (taken_over_stream_id == stream_id) {
                return;
            }
        }
        if (poll_op.isClosed()) {
            return;
        }
        log(LoggerLevel::DEBUG, "closing the connection of upgrade stream %d, whose handle was released without "
            "the socket being taken over", stream_id);
        cancelRequest(stream_id);
    }

    #! Returns @ref True if the request header fields have an \c Upgrade field, which asks for a protocol upgrade
    static bool hasUpgradeHeader(*hash<auto> headers) {
        foreach string key in (keys headers) {
            if (key.lwr() == "upgrade") {
                return True;
            }
        }
        return False;
    }

    #! Returns the underlying socket (cached for stable identity) without taking it over
    private Socket getSocketIntern() {
        if (!cached_socket) {
            cached_socket = HttpClientIoSocketAccess::socketOf(poll_op);
        }
        return cached_socket;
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
        int sid = poll_op.submitRequest(method, path, headers, body, promise,
            max_concurrent_streams);
        sent = True;
        # see dropSubmittedRequest()
        on_error defer_thread_cancel(\dropSubmittedRequest(), sid);
        recordSubmit(sid, headers);
        # Wake the I/O controller so it processes the queued request
        *AsyncSocketIoController ctl;
        {
            AutoLock al(lock);
            ctl = controller_ref;
        }
        if (ctl) {
            ctl.wakeSocket(sock: getSocketIntern());
        }
        return sid;
    }

    #! Submits a request using CompositeAction (Promise + EventNotifier) — HTTP/1.1
    int submitRequestWithNotifierImpl(string method, string path, *hash<auto> headers,
            *data body, Promise promise, EventNotifier notifier, *reference<bool> sent) {
        checkRequestBody(method, headers, body);
        int sid = poll_op.submitRequestWithNotifier(method, path, headers, body, promise,
            notifier, max_concurrent_streams);
        sent = True;
        # see dropSubmittedRequest()
        on_error defer_thread_cancel(\dropSubmittedRequest(), sid);
        recordSubmit(sid, headers);
        return sid;
    }

    #! Submits a streaming request on this connection
    /** Each response phase is pushed to the Channel:
        - Headers: hash with \c status_code and \c headers
        - Body data: hash with \c body (binary chunk)
        - End of stream: hash with \c end_stream: \c True

        @param method HTTP method
        @param path request path
        @param headers request headers (optional)
        @param body request body (optional)
        @param channel Channel for incremental response delivery
        @param streaming if \c True, enable streaming mode (incremental body delivery)
        @param body_streaming if \c True, request body data will be sent incrementally
        @param notifier optional EventNotifier signaled after channel updates
        @param sse_install_eligible permits installing the SSE parser for a qualifying response
        @param sent if given, set to @ref True as soon as the request can have reached the server, also when this call
        then fails: such a request counts as sent (qore#10254)

        @return the stream ID

        @see submitRequestImpl()
        @throw HTTPCLIENT-REQUEST-BODY-ERROR a GET request specifies a body or enables request-body streaming
        @throw HTTPCLIENT-REQUEST-HEADER-ERROR a header field is refused (see @ref httpclientio_request_headers)
    */
    int submitRequestStreaming(string method, string path, *hash<auto> headers,
            *data body, Channel channel, bool streaming = True,
            bool body_streaming = False, *EventNotifier notifier,
            bool sse_install_eligible = False, *reference<bool> sent) {
        sent = False;
        checkRequestBody(method, headers, body, body_streaming);
        int sid = poll_op.submitRequestStreaming(method, path, headers, body, channel,
            max_concurrent_streams, streaming, body_streaming, notifier,
            sse_install_eligible);
        sent = True;
        # see dropSubmittedRequest()
        on_error defer_thread_cancel(\dropSubmittedRequest(), sid);
        # the caller of a request that asks for an upgrade takes the socket over after a 101 response (qore#7500)
        recordSubmit(sid, headers);
        callAfterSubmitHookIfSet();
        # Wake the I/O controller so it processes the queued request
        *AsyncSocketIoController ctl;
        {
            AutoLock al(lock);
            ctl = controller_ref;
        }
        if (ctl) {
            ctl.wakeSocket(sock: getSocketIntern());
        }
        return sid;
    }

    #! Sends a request-body chunk on a streaming-send H1 request
    /** Used by @ref Http1ClientStreamHandle::sendData() to feed the
        chunked request body of a stream submitted with
        \c body_streaming = \c True.

        HTTP/1.1 chunked streaming is full-duplex: the response header/body
        are read concurrently with the still-open chunked request body, so a
        server can reply mid-request.  Callers can interleave \c sendData() /
        \c readData() freely; the request-body chunks queue until the I/O
        thread sends them, and the response chunks queue in the data channel
        until the caller reads them.

        After a \c 101 response that the server sent before the request body was complete, the body is completed
        (RFC 9110 section 7.8): the data given before the response is sent before the end of the response stream is
        delivered, and the data given after it is written to the socket in the calling thread, each write bounded by
        \a timeout_ms (qore#7503).

        @param stream_id the stream ID returned by \c submitRequestStreaming
            or a negative value for the current request.  If the connection
            carries another request, data are refused, and the end of the body
            is ignored
        @param data the chunk (string or binary)
        @param end_stream if \c True, signal end-of-request-body — the
            poll op writes the final \c "0\\r\\n" terminator and any
            trailers; the response continues to be read to completion
        @param timeout_ms the time to wait for a write of the request body in the calling thread after a \c 101
            response; a negative value means no limit

        @throw HTTP1-STATE-ERROR if the connection is not READY
        @throw HTTPCLIENT-STATE-ERROR data is given after the end of the request body, after the request was
            cancelled before it was sent, or after a \c 101 response with which the request body was complete or could
            not be completed; the connection carries another request than \a stream_id

        @since %Qore 3.0
    */
    sendStreamData(int stream_id, data data, bool end_stream = False, timeout timeout_ms = -1) {
        if (!self.isReady()) {
            throw "HTTP1-STATE-ERROR",
                sprintf("cannot send data in state: %y", self.getConnectionState());
        }
        *AsyncSocketIoController ctl;
        {
            AutoLock al(lock);
            touchActivityLocked();
            ctl = controller_ref;
        }
        log(LoggerLevel::DEBUG,
            "sending data on H1 stream %d (end_stream=%y)", stream_id, end_stream);
        if (data.size() > 0) {
            poll_op.pushSendData(data, timeout_ms, stream_id);
        }
        if (end_stream) {
            poll_op.pushSendData(NOTHING, timeout_ms, stream_id);  # NOTHING = EOF sentinel
        }
        if (ctl) {
            ctl.wakeSocket(sock: getSocketIntern());
        }
    }

    #! Sets HTTP/1.1 chunked-transfer trailers on a streaming-send request
    /** Trailers are emitted after the final \c "0\\r\\n" terminator when
        @ref sendStreamData is called with \c end_stream = \c True.  Each
        call replaces any previously-set trailers.

        @param trailers map of trailer header name to value; pass \c NOTHING
            to clear
        @param stream_id the stream ID of the request that the trailers belong to; a negative value means the
            current request

        @note Trailers set before a request is submitted are not sent with it

        @throw HTTPCLIENT-STATE-ERROR the request body has ended, the request was cancelled before it was sent, or the
        connection carries another request than \a stream_id

        @since %Qore 3.0
    */
    setTrailers(*hash<string, string> trailers, int stream_id = -1) {
        poll_op.setTrailers(trailers, stream_id);
    }

    #! Installs an SSE parser on an existing streaming request
    /** @param stream_id the HTTP/1.1 stream ID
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
    int submitRequestSse(string method, string path, *hash<auto> headers,
            *data body, Queue queue, *EventNotifier notifier, *reference<bool> sent,
            int max_event_size = 0) {
        sent = False;
        checkRequestBody(method, headers, body);
        int sid = poll_op.submitRequestSse(method, path, headers, body, queue,
            max_concurrent_streams, notifier, max_event_size);
        sent = True;
        # see dropSubmittedRequest()
        on_error defer_thread_cancel(\dropSubmittedRequest(), sid);
        recordSubmit(sid, headers);
        callAfterSubmitHookIfSet();
        # Wake the I/O controller so it processes the queued request
        *AsyncSocketIoController ctl;
        {
            AutoLock al(lock);
            ctl = controller_ref;
        }
        if (ctl) {
            ctl.wakeSocket(sock: getSocketIntern());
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
}

} # namespace HttpClientIo
