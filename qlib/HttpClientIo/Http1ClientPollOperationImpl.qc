# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file Http1ClientPollOperationImpl.qc HTTP/1.1 client poll operation implementation

/** Http1ClientPollOperationImpl.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! HTTP/1.1 poll operation implementation
/** This poll operation manages an HTTP/1.1 client connection lifecycle:

    1. Connect (optionally upgrading to SSL/TLS)
    2. Send a serialized HTTP/1.1 request
    3. Read and parse the response header
    4. Read the response body (Content-Length, chunked, or connection-close)
    5. Resolve the response Promise (or push to Channel for streaming) and return to idle

    The C++ base class (Http1ClientPollOperationBase) provides the
    SocketPollOperationBase fast path for the AsyncIoController, implementing
    the continuePoll() state machine entirely in C++.

    @par Response Delivery
    Responses are delivered via C++ completion actions (PromiseAction for
    request/response, ChannelAction for streaming) — no closures on the I/O thread.
*/
public class Http1ClientPollOperation inherits Http1ClientPollOperationBase, HttpClientPollOperation {
    private {
        #! Logger (kept for Qore-level logging)
        *LoggerInterface h1_logger;
    }

    #! Creates the poll operation for a new HTTP/1.1 connection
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
        return Http1ClientPollOperationBase::getSocket();
    }

    #! Returns the socket of the connection for the code of this module (qore#7544)
    /** @param access the token of the module's code (not exported)

        @throw PERMISSION-DENIED \a access is not the module's token
    */
    final Socket getSocketFor(object access) {
        HttpClientIoSocketAccess::check(access);
        return Http1ClientPollOperationBase::getSocket();
    }

    constructor(hash<auto> url_info, timeout connect_timeout = DefaultConnectTimeout,
            *LoggerInterface logger, *int ssl_verify_mode, bool accept_all_certs = False,
            *hash<auto> proxy_info, HttpClientConnection connection,
            *SSLCertificate client_cert, *SSLPrivateKey client_pk, *string ssl_ca_file, *string ssl_ca_path,
            *SSLTrustStore ssl_trust_store, *SSLCertificate ssl_pinned_cert) :
            Http1ClientPollOperationBase(
                Http1ClientPollOperation::createAndConfigureSocket(url_info, ssl_verify_mode,
                    accept_all_certs, client_cert, client_pk, ssl_ca_file, ssl_ca_path, ssl_trust_store,
                    proxy_info.ssl ? True : False, ssl_pinned_cert),
                Http1ClientPollOperation::computeConnectTarget(url_info, proxy_info),
                url_info.host, url_info.port,
                url_info.protocol == "https",
                proxy_info && url_info.protocol == "https" ? True : False,
                proxy_info && url_info.protocol != "https" ? True : False,
                connection,
                # an HTTPS proxy: the connection to the proxy uses TLS
                proxy_info.ssl ? True : False) {
        h1_logger = logger;
        # bound the connect phase independently of the caller's request budget; the
        # deadline is enforced by the I/O thread in the C++ poll operation, never by a
        # caller-side wait (see Http1ClientPollOperationBase::setConnectTimeout())
        Http1ClientPollOperationBase::setConnectTimeout(connect_timeout);
        # the credentials for the proxy are sent to the proxy only
        if (proxy_info.authorization) {
            Http1ClientPollOperationBase::setProxyAuthorization(proxy_info.authorization);
        }
        # Store connection in Qore data hash for DGC cycle detection
        setConnection(connection);
    }

    #! Prevent copying — shared socket/mutex/state would corrupt
    private copy() {
        throw "COPY-ERROR", "Http1ClientPollOperation cannot be copied";
    }

    #! Cancels a pending request
    /** @param stream_id the stream ID to cancel
    */
    cancelRequest(int stream_id) {
        if (!self.cancelStream(stream_id)) {
            log(LoggerLevel::DEBUG, "cancel ignored: stream %d not found (already completed)",
                stream_id);
            return;
        }
        log(LoggerLevel::DEBUG, "cancelled request: stream_id=%d", stream_id);
    }

    #! Handles the AsyncIoController's onComplete callback and dispatches to
    #! the owning connection so \c HttpClientConnectionManager::handleConnectionResult()
    #! can remove closed/errored connections from the pool.
    /** This override is <b>required</b> even though \c HttpClientPollOperation
        already defines \c onComplete.  \c Http1ClientPollOperation inherits
        from both \c Http1ClientPollOperationBase (a QPP C++ class whose
        ancestor \c AbstractPollOperation defines \c onComplete as a C++
        no-op) and \c HttpClientPollOperation (Qore-level override).
        Qore's method resolution walks the first-listed parent first, so
        without this concrete override the controller's
        \c evalMethod("onComplete") dispatches the C++ no-op from
        \c AbstractPollOperation and the Qore override in
        \c HttpClientPollOperation is never invoked — \c handleCompletion()
        doesn't fire, \c handleConnectionResult() doesn't run, and closed
        or errored connections are never removed from the pool.  Declaring
        \c onComplete directly on the concrete subclass forces method
        resolution to pick this class first.

        Protocol-switch completions (HTTP/1.1 → WebSocket via
        \c 101 \c Switching \c Protocols) must NOT dispatch to
        \c handleCompletion because the socket is hijacked to a separate
        WebSocket poll operation and the \c HttpClientConnection is no
        longer a normal keep-alive connection under manager ownership;
        \c handleConnectionResult()'s \c continueReading() fallback would
        throw \c HTTPCLIENT-STATE-ERROR and close the socket the
        WebSocket layer is still using.  \c isProtocolSwitched() stays
        @ref True when the operation is aborted or closed after the switch:
        the completion is delivered on a worker at any time, and for a
        closed operation \c handleConnectionResult() would close the
        connection, canceling the WebSocket operation on its socket
        (issue #5985).

        See also \c Http2ClientPollOperation::onComplete() which has the
        same override (without the protocol-switch check, since H2 doesn't
        hijack sockets the same way).
    */
    nothing onComplete(hash<SocketPollResultInfo> result) {
        if (self.isProtocolSwitched()) {
            return;
        }
        # read once: the connection's close clears the member from another thread (#6427)
        *HttpClientConnection conn = connection_ref;
        if (conn) {
            conn.handleCompletion(result);
        }
    }

    #! Internal: creates and configures a TCP socket for HTTP/1.1
    /** No ALPN is set — HTTP/1.1 is the default protocol.

        The verification and trust settings apply to every TLS connection of the socket: to the target server, and to
        an HTTPS proxy, also when the request to the target is plain HTTP (qore#8721); a pinned certificate applies to
        the TLS connection to the target server only (qore#8723)
    */
    private static Socket createAndConfigureSocket(hash<auto> url_info, *int ssl_verify_mode,
            bool accept_all_certs, *SSLCertificate client_cert, *SSLPrivateKey client_pk, *string ssl_ca_file,
            *string ssl_ca_path, *SSLTrustStore ssl_trust_store, bool proxy_ssl = False,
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
        }
        # the certificate pinned for the target server; the TLS connection to an HTTPS proxy does not check it
        if (ssl_required && ssl_pinned_cert) {
            sock.setSslPinnedCertificate(ssl_pinned_cert);
        }
        return sock;
    }

    #! Internal: computes the connect target string: \c host:port, or the socket path for a UNIX domain socket
    private static string computeConnectTarget(hash<auto> url_info, *hash<auto> proxy_info) {
        if (proxy_info) {
            return sprintf("%s:%d", proxy_info.host, proxy_info.port);
        }
        if (HttpClientConnectionManager::isUnixSocketTarget(url_info)) {
            return url_info.host;
        }
        return sprintf("%s:%d", url_info.host, url_info.port);
    }

    #! Internal: logging helper
    private log(int level, string fmt) {
        if (h1_logger) {
            call_function_args(\h1_logger.log(), (level, "Http1ClientPollOperation: " + fmt) + argv);
        }
    }
}

} # namespace HttpClientIo
