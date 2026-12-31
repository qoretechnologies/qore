# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file Http2ClientPollOperationImpl.qc HTTP/2 client poll operation implementation

/* Http2ClientPollOperationImpl.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! HTTP/2 poll operation implementation
/** This poll operation manages an HTTP/2 client connection lifecycle:

    1. Connect and negotiate HTTP/2 via ALPN
    2. Exchange connection preface (SETTINGS frames)
    3. Submit multiple concurrent requests
    4. Read HTTP/2 frames and dispatch responses by stream ID
    5. Handle GOAWAY for graceful shutdown

    The C++ base class (Http2ClientPollOperationBase) provides the
    SocketPollOperationBase fast path for the AsyncIoController, implementing
    the continuePoll() state machine entirely in C++.

    @par Response Delivery
    Responses are delivered via C++ completion actions (PromiseAction for
    request/response, ChannelAction for streaming) — no closures on the I/O thread.
*/
public class Http2ClientPollOperation inherits Http2ClientPollOperationBase, HttpClientPollOperation {
    private {
        #! Logger (kept for Qore-level logging)
        *LoggerInterface h2_logger;

        #! The listeners of the streams, which are called from the controller's worker pool when the I/O thread has
        #! moved data to the queue of their stream
        HttpClientStreamListeners stream_listeners;
    }

    #! Creates the poll operation for a new connection
    /** @param url_info parsed URL info with host, port, scheme
        @param connect_timeout timeout for connection establishment
        @param logger optional logger for debug output
        @param ssl_verify_mode SSL verification mode (optional)
        @param accept_all_certs if True, accept all SSL certificates including self-signed
        @param proxy_info optional proxy configuration
        @param connection the owning HttpClientConnection
        @param client_cert X.509 client certificate for mutual TLS (optional)
        @param client_pk private key matching \a client_cert (optional)
        @param ssl_ca_file a PEM file with the CA certificates to verify the server with instead of the default CAs
        @param ssl_ca_path a directory with the CA certificates to verify the server with instead of the default CAs
        @param ssl_trust_store an in-memory trust store to verify the server with instead of the CA locations (since
            %HttpClientIo 1.0, qoretechnologies/qore#7248)
        @param offer_http11 if @ref True, ALPN offers \c http/1.1 after \c h2, so that a TLS server without HTTP/2
        selects it (the connection then fails with \c HTTP2-ALPN-ERROR, which an automatic protocol selection falls
        back to HTTP/1.1 on) instead of refusing the handshake
        @param ssl_pinned_cert the certificate pinned for the server (since %HttpClientIo 1.0, qore#8723): the
            connection accepts the server if and only if its leaf certificate is this certificate, without verifying
            the certificate chain and the host name; see
            @ref Qore::Socket::setSslPinnedCertificate(*SSLCertificate) "Socket::setSslPinnedCertificate()"
        @throw PERMISSION-DENIED the calling code is restricted from the \c NETWORK functional domain, or from
        \c FILESYSTEM and CA certificate locations are given; checked at run time, when the object is created (see
        @ref httpclientio_caller_domains)
    */

    #! Returns the socket of the connection
    /** The socket of a connection carries the requests of every caller of its connection manager: code that a sandbox
        restricts (@ref Qore::SandboxManager::isRestricted() "SandboxManager::isRestricted()") gets it as the
        connection gives it (see @ref HttpClientIo::HttpClientConnection::getSocket()
        "HttpClientConnection::getSocket()"): only for a connection of its own (qore#7544)

        @throw PERMISSION-DENIED the calling code is restricted by a sandbox and the connection gives it no socket
    */
    Socket getSocket() {
        if (SandboxManager::isRestricted()) {
            *HttpClientConnection conn = connection_ref;
            if (!conn) {
                throw "PERMISSION-DENIED", "code that a sandbox restricts cannot take the socket of an HTTP client "
                    "poll operation that has no connection";
            }
            return conn.getSocket();
        }
        return Http2ClientPollOperationBase::getSocket();
    }

    #! Returns the socket of the connection for the code of this module (qore#7544)
    /** @param access the token of the module's code (not exported)

        @throw PERMISSION-DENIED \a access is not the module's token
    */
    final Socket getSocketFor(object access) {
        HttpClientIoSocketAccess::check(access);
        return Http2ClientPollOperationBase::getSocket();
    }

    constructor(hash<auto> url_info, timeout connect_timeout = DefaultConnectTimeout, *LoggerInterface logger,
            *int ssl_verify_mode, bool accept_all_certs = False,
            *hash<auto> proxy_info, HttpClientConnection connection,
            *SSLCertificate client_cert, *SSLPrivateKey client_pk, *string ssl_ca_file, *string ssl_ca_path,
            *SSLTrustStore ssl_trust_store,
            bool offer_http11 = False, *SSLCertificate ssl_pinned_cert) :
            Http2ClientPollOperationBase(
                Http2ClientPollOperation::createAndConfigureSocket(url_info, ssl_verify_mode,
                    accept_all_certs, client_cert, client_pk, ssl_ca_file, ssl_ca_path, ssl_trust_store, offer_http11,
                    proxy_info.ssl ? True : False, ssl_pinned_cert),
                Http2ClientPollOperation::computeConnectTarget(url_info, proxy_info),
                url_info.host, url_info.port,
                url_info.protocol == "https",
                proxy_info && url_info.protocol == "https" ? True : False,
                connection,
                # an HTTPS proxy: the connection to the proxy uses TLS
                proxy_info.ssl ? True : False) {
        h2_logger = logger;
        stream_listeners = new HttpClientStreamListeners(logger);
        # bound the connect phase independently of the caller's request budget; the
        # deadline is enforced by the I/O thread in the C++ poll operation, never by a
        # caller-side wait (see Http2ClientPollOperationBase::setConnectTimeout())
        Http2ClientPollOperationBase::setConnectTimeout(connect_timeout);
        # the credentials for the proxy are sent to the proxy only
        if (proxy_info.authorization) {
            Http2ClientPollOperationBase::setProxyAuthorization(proxy_info.authorization);
        }
        # Store connection in Qore data hash for DGC cycle detection
        setConnection(connection);
    }

    #! Prevent copying — shared socket/mutex/state would corrupt
    private copy() {
        throw "COPY-ERROR", "Http2ClientPollOperation cannot be copied";
    }

    #! Handles the AsyncIoController's onComplete callback and dispatches to
    #! the owning connection so \c HttpClientConnectionManager::handleConnectionResult()
    #! can remove closed/errored connections from the pool.
    /** Required to win Qore's method resolution over the C++ no-op from
        \c AbstractPollOperation::onComplete() inherited via
        \c Http2ClientPollOperationBase → \c SocketPollOperationBase →
        \c AbstractPollOperation.  Without this concrete override,
        \c evalMethod("onComplete") dispatches the base class no-op and
        closed/errored connections are never removed from the pool.

        See \c Http1ClientPollOperation::onComplete() for the full rationale.
    */
    nothing onComplete(hash<SocketPollResultInfo> result) {
        # read once: the connection's close clears the member from another thread (#6427)
        *HttpClientConnection conn = connection_ref;
        if (conn) {
            conn.handleCompletion(result);
        }
    }

    #! Registers a listener to be notified when stream data arrives
    /** @param stream_id the HTTP/2 stream ID
        @param listener an object with a notifyIo() method; see
        @ref HttpClientConnectionView::registerStreamListener()
    */
    registerStreamListener(int stream_id, object listener) {
        stream_listeners.set(stream_id.toString(), listener);
    }

    #! Called on a worker thread when stream data has been drained to a Queue
    /** Dispatched by the async I/O controller after the C++ drain pushes data.
        Wakes the handler thread for the given stream.
        @param stream_key stream identifier (string representation of stream_id)
    */
    nothing onStreamData(string stream_key) {
        stream_listeners.notify(stream_key);
    }

    #! Removes the listener of a stream that the caller is done with
    /** @param stream_id the ID of the stream

        @since HttpClientIo 1.23
    */
    removeStreamListener(int stream_id) {
        stream_listeners.drop(stream_id.toString());
    }

    #! Cancels a pending request
    /** @param stream_id the stream ID to cancel
    */
    cancelRequest(int stream_id) {
        *hash<ExceptionInfo> err;
        # True until the stream is known to have ended
        bool open = True;
        {
            # also if the end of the request raises an exception here: the stream is not found a second time
            on_exit if (open) {
                err = resetStream(stream_id);
            }
            open = self.cancelStream(stream_id);
        }
        if (!open) {
            log(LoggerLevel::DEBUG, "cancel ignored: stream %d not found (already completed)", stream_id);
            return;
        }
        if (err) {
            # a failed RST_STREAM means the peer keeps streaming into a stream nobody is
            # reading, so this is a resource leak worth surfacing, not diagnostic noise
            log(LoggerLevel::WARN, "cancel stream %d failed: %s", stream_id, log_get_masked_exception_summary(err));
        }
        log(LoggerLevel::DEBUG, "cancelled request: stream_id=%d", stream_id);
    }

    #! Resets a stream; returns the exception if that fails
    /** The I/O thread takes the reset, and the call waits for it: a wait that a cancellation or a sandbox limit ended
        would take the reset back, and the server would never learn that the stream has ended.  Both are deferred; the
        wait does not depend on the server.  Only the reset is made here, no log call: nothing could stop the code of
        a logger meanwhile.
    */
    private:internal *hash<ExceptionInfo> resetStream(int stream_id) {
        *hash<ExceptionInfo> err;
        defer_thread_cancel(sub () {
            try {
                # Cancel at the nghttp2 level; the RST_STREAM enqueue is safe from any thread, including
                # a continuePoll worker delivering events, so a failure here is a real error worth
                # reporting rather than something to swallow silently
                Http2ClientPollOperationBase::getSocket().cancelHttp2Stream(stream_id);
            } catch (hash<ExceptionInfo> ex) {
                err = ex;
            }
        });
        return err;
    }

    #! Internal: creates and configures a TCP socket for HTTP/2
    /** The verification and trust settings apply to every TLS connection of the socket: to the target server, and to
        an HTTPS proxy (qore#8721)
    */
    private static Socket createAndConfigureSocket(hash<auto> url_info, *int ssl_verify_mode,
            bool accept_all_certs, *SSLCertificate client_cert, *SSLPrivateKey client_pk, *string ssl_ca_file,
            *string ssl_ca_path, *SSLTrustStore ssl_trust_store, bool offer_http11, bool proxy_ssl = False,
            *SSLCertificate ssl_pinned_cert) {
        # the caller check of the operation, which this method runs first (qore#6981)
        HttpClientCallerExemption::check(ssl_ca_file, ssl_ca_path);
        bool ssl_required = url_info.protocol == "https";
        Socket sock = ssl_required ? http_client_tls_socket(url_info, client_cert, client_pk) : new Socket();
        if (ssl_required || proxy_ssl) {
            if (exists ssl_verify_mode) {
                sock.setSslVerifyMode(ssl_verify_mode);
            }
            if (accept_all_certs) {
                sock.acceptAllCertificates(True);
            }
            if (ssl_ca_file || ssl_ca_path) {
                sock.setSslCaLocations(ssl_ca_file, ssl_ca_path);
            }
            # an in-memory trust store, which takes precedence over the CA locations (qoretechnologies/qore#7248)
            if (ssl_trust_store) {
                sock.setSslTrustStore(ssl_trust_store);
            }
            # with an automatic protocol selection, a server without HTTP/2 can select http/1.1; offered h2 alone, a
            # strict server refuses the TLS handshake (no_application_protocol), which gave no HTTP/1.1 fallback
            # (issue #5671); the protocols are offered to the target server only
            if (ssl_required) {
                sock.setAlpnProtocols(offer_http11 ? ("h2", "http/1.1") : ("h2",));
            }
        }
        # the certificate pinned for the target server; the TLS connection to an HTTPS proxy does not check it
        # (qore#8723)
        if (ssl_required && ssl_pinned_cert) {
            sock.setSslPinnedCertificate(ssl_pinned_cert);
        }
        return sock;
    }

    #! Internal: computes the TCP connect target string
    private static string computeConnectTarget(hash<auto> url_info, *hash<auto> proxy_info) {
        if (proxy_info) {
            return sprintf("%s:%d", proxy_info.host, proxy_info.port);
        }
        return sprintf("%s:%d", url_info.host, url_info.port);
    }

    #! Internal: logging helper
    private log(int level, string fmt) {
        if (h2_logger) {
            call_function_args(\h2_logger.log(), (level, "Http2ClientPollOperation: " + fmt) + argv);
        }
    }
}

} # namespace HttpClientIo
