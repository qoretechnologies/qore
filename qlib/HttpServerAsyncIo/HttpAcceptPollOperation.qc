# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file HttpAcceptPollOperation.qc Composite poll operation for HTTP accept

/* HttpAcceptPollOperation.qc Copyright 2024 - 2026 Qore Technologies, s.r.o.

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
public namespace HttpServerAsyncIo {

#! Poll operation for TCP accept and optional SSL handshake
/** This poll operation handles accepting a new TCP connection and optionally
    performing an SSL handshake:

    1. TCP Accept - wait for incoming connection
    2. SSL Handshake (optional) - for HTTPS listeners

    After the operation completes, the caller should handle HTTP header reading
    separately to allow the listener to accept new connections concurrently.

    The core poll state machine (continuePoll) runs in pure C++ via
    HttpAcceptPollOperationBase.  This Qore wrapper adds:
    - Completion context (setCompletionContext / onComplete) for the async
      I/O controller callback
*/
public class HttpAcceptPollOperation inherits HttpAcceptPollOperationBase {
    private {
        #! SSL certificate for the listener (if SSL) - can be SSLCertificate or data
        *union<SSLCertificate, string, binary> cert;

        #! SSL private key for the listener (if SSL) - can be SSLPrivateKey or data
        *union<SSLPrivateKey, string, binary> key;

        #! Controller for completion callback
        /** Assigned with the opaque reference operator \c "@=" - see
            @ref HttpServerAsyncIo::HttpConnectionPollOperationBase::completion_controller "HttpConnectionPollOperationBase::completion_controller" for why the collector must
            not follow an operation's reference back to its controller.
        */
        *HttpAsyncSocketIoController completion_controller;

        #! Listener socket for completion callback
        *Socket completion_listener;

        #! Target for completion callback
        *HttpAsyncTarget completion_target;

        #! HTTP version for completion callback
        *string completion_http_version;

        #! Owner identifier for completion callback
        *string completion_owner;

        #! the registration of the listener that submitted the operation (see HttpListenerInfo.registration); 0 if not given
        int completion_registration = 0;
    }

    #! Creates the poll operation
    /** @param listener the server socket to accept connections from (Socket or any subclass like HttpListener); the
        type is nullable so that the async I/O controller can pass the socket of its accept operation, which is
        nullable as a socket that was deleted is no value for its class type (qore#7760), without the cost of a
        runtime argument check per accept; a socket with no value raises \c HTTP-ACCEPT-POLL-ERROR
        @param ssl if True, perform SSL handshake after accept
        @param cert SSL certificate (SSLCertificate object or PEM/DER data); if not given, that of \a listener
        is used
        @param key SSL private key (SSLPrivateKey object or PEM/DER data); if not given, that of \a listener is
        used
        @param ssl_verify_flags SSL verification flags for client certificate verification (e.g. SSL_VERIFY_PEER);
        with SSL_VERIFY_NONE, the accepted connection has the mode of \a listener; if this operation runs the
        handshake, a client certificate that is verified with that mode is kept only if \a listener captures it (see
        @ref Qore::Socket::captureRemoteCertificates() "Socket::captureRemoteCertificates()")
        @param ssl_accept_all_certs if True, accept all client certificates including self-signed ones; if not given,
        the accepted connection has the setting of \a listener
        @param http_version HTTP version mode: "auto", "1.0", "1.1", "2.0", or "h2c"; if not given, "auto" is used, and
        the ALPN protocols of \a listener are offered, if it has any; if given, the connection offers the protocols of
        that version
                           - "h2c" enables HTTP/2 cleartext (prior knowledge) on non-SSL connections
        @param do_ssl_handshake if False, defer SSL handshake to the caller. When deferred, the operation accepts the
               TCP connection only, also when \a listener has a certificate (which otherwise makes the accept run
               the handshake), and the caller must complete the handshake with the poll operation from
               @ref Qore::Socket::startPollUpgradeServerToSSL() "Socket::startPollUpgradeServerToSSL()" before
               proceeding with HTTP communication.  This allows the caller to give each handshake a deadline of its
               own, so that a peer that does not complete its handshake does not hold the accept operation.  A caller
               that needs the certificate of the client calls
               @ref Qore::Socket::captureRemoteCertificates() "Socket::captureRemoteCertificates()" before it.

        If \a ssl is True, the accepted connection has the TLS settings given here, whether this operation runs the
        handshake or its caller.  The other TLS settings of the connection, such as the trust store for client
        certificates, are those of \a listener.  If \a ssl is False, no TLS setting given here is used.

        @throw HTTP-ACCEPT-POLL-ERROR \a listener has no value (it was deleted, for example)
        @throw HTTPACCEPTPOLLOPERATIONBASE-ERROR the operation has to run the handshake, and neither it nor
        \a listener has a certificate and a private key, or the private key is not that of the certificate
        (those of \a listener are checked as they are when the operation is created)
    */
    constructor(*Qore::Socket listener, bool ssl = False, *union<SSLCertificate, string, binary> cert = NOTHING,
            *union<SSLPrivateKey, string, binary> key = NOTHING, int ssl_verify_flags = SSL_VERIFY_NONE,
            *bool ssl_accept_all_certs, *string http_version, bool do_ssl_handshake = True)
            : HttpAcceptPollOperationBase(listener,
                HttpAcceptPollOperation::startAccept(listener),
                ssl, HttpAcceptPollOperation::ensureCert(cert), HttpAcceptPollOperation::ensureKey(key),
                ssl_verify_flags, ssl_accept_all_certs, http_version, do_ssl_handshake) {
        # Store cert/key for onComplete callback (which needs them for handleAcceptResult)
        self.cert = cert;
        self.key = key;
    }

    #! Starts the accept poll operation
    /** @param listener the server socket; one with no value raises \c HTTP-ACCEPT-POLL-ERROR
        @return the SocketPollOperation from listener.startPollAccept()

        @throw HTTP-ACCEPT-POLL-ERROR \a listener has no value
    */
    private static AbstractPollOperation startAccept(*Socket listener) {
        if (!listener) {
            throw "HTTP-ACCEPT-POLL-ERROR", "the listener socket has no value; it may have been deleted";
        }
        return listener.startPollAccept();
    }

    #! Ensures the certificate is an SSLCertificate object
    /** Converts PEM string or DER binary data to SSLCertificate if needed.
        @param cert the certificate value (SSLCertificate, string, binary, or NOTHING)
        @return SSLCertificate object or NOTHING
    */
    private static *SSLCertificate ensureCert(*union<SSLCertificate, string, binary> cert) {
        if (!cert) {
            return NOTHING;
        }
        if (cert instanceof SSLCertificate) {
            return cert;
        }
        # PEM string or DER binary data
        return new SSLCertificate(cert);
    }

    #! Ensures the key is an SSLPrivateKey object
    /** Converts PEM string or DER binary data to SSLPrivateKey if needed.
        @param key the key value (SSLPrivateKey, string, binary, or NOTHING)
        @return SSLPrivateKey object or NOTHING
    */
    private static *SSLPrivateKey ensureKey(*union<SSLPrivateKey, string, binary> key) {
        if (!key) {
            return NOTHING;
        }
        if (key instanceof SSLPrivateKey) {
            return key;
        }
        # PEM string or DER binary data
        return new SSLPrivateKey(key);
    }

    #! Sets the completion context so that onComplete() can dispatch the result
    /** @param controller the async I/O controller
        @param listener the server listener socket; nullable, as the socket that the controller passes is (see
        HttpAsyncSocketIoController::handleAcceptResult())
        @param target the async target; a target that was deleted is no value (qore#7760), and the controller refuses
        the connection that the operation accepts (qore#8011)
        @param http_version the HTTP version string
        @param owner the owner identifier
        @param registration the registration of the listener that submits the operation, which the result is handled
        for: a listener that was removed and added again has another one; \c 0 for the current registration

        @throw PERMISSION-DENIED the controller or the target is an object of a class of code that may not control
        threads, as their methods are called on other threads (see @ref sandbox_thread_callables)

        @note after an exception the completion context is undefined, and the operation must not be submitted: set
        the context again or drop the operation
    */
    nothing setCompletionContext(HttpAsyncSocketIoController controller, *Socket listener,
            *HttpAsyncTarget target, string http_version, string owner, int registration = 0) {
        # the methods of both are called on the controller's threads
        check_thread_callable(controller, "HttpAcceptPollOperation::setCompletionContext()");
        if (target) {
            check_thread_callable(target, "HttpAcceptPollOperation::setCompletionContext()");
        }
        # the objects that are replaced are released when all new values are set: the destructor of one of them can
        # raise an exception, which would otherwise end this call with a part of the context set
        *HttpAsyncSocketIoController old_controller;
        if (completion_controller !== controller) {
            old_controller = completion_controller;
        }
        *Socket old_listener;
        if (completion_listener !== listener) {
            old_listener = completion_listener;
        }
        *HttpAsyncTarget old_target;
        if (completion_target !== target) {
            old_target = completion_target;
        }
        # The controller owns this operation for as long as the connection is registered, and
        # removes it on close, so this back-reference can never hold a collectable cycle: while
        # the controller is reachable, everything it registers is reachable with it.  A scan
        # rooted at an operation would otherwise walk the controller's entire graph - every
        # listener, every other connection, the handler pool and the logger - on every
        # dereference, which is what made concurrent accepts serialize on cycle scans.
        completion_controller @= controller;
        completion_listener = listener;
        completion_target = target;
        completion_http_version = http_version;
        completion_owner = owner;
        completion_registration = registration;
    }

    #! Called when the operation completes; dispatches result to the controller
    nothing onComplete(hash<SocketPollResultInfo> result) {
        if (completion_controller) {
            completion_controller.handleAcceptResult(result, completion_listener, completion_target,
                isSsl(), cert, key, completion_http_version, completion_owner, completion_registration);
        }
    }
}

} # namespace HttpServerAsyncIo
