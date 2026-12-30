/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    SSLSocketHelper.h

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

#ifndef _QORE_SSLSOCKETHELPER_H

#define _QORE_SSLSOCKETHELPER_H

#include <openssl/ssl.h>

#include <atomic>
#include <string>
#include <vector>

struct qore_socket_private;
struct QoreTlsExporterArgs;
class BinaryNode;

//! Sets the host name or IP address that the certificate of the peer must be valid for (qore#3808)
/** As SSL_set1_host(), which OpenSSL 4.0 deprecates for SSL_set1_dnsname() and SSL_set1_ipaddr() (qore#8464):
    with OpenSSL 4.0 and later, the expected DNS names and IP addresses are cleared, then \a host is the expected IP
    address if it parses as one and otherwise the expected DNS name, as OpenSSL 4.0's own SSL_set1_host() does; with
    an earlier OpenSSL, SSL_set1_host() is called

    @return 1 for success, 0 if \a host cannot be set
*/
DLLLOCAL inline int qore_ssl_set1_host(SSL* ssl, const char* host) {
#if OPENSSL_VERSION_NUMBER >= 0x40000000L
    (void)SSL_set1_dnsname(ssl, nullptr);
    (void)SSL_set1_ipaddr(ssl, nullptr);
    if (!host) {
        return 1;
    }
    return SSL_set1_ipaddr(ssl, host) || SSL_set1_dnsname(ssl, host);
#else
    return SSL_set1_host(ssl, host);
#endif
}

typedef enum {
    READ,
    WRITE,
    PEEK,
} SslAction;

//! Classifies the OpenSSL call that reported a failure
/** Only calls that read from or write to the socket can fail because of the peer or the transport.
    An empty OpenSSL error queue means something different for each kind: for a transport call it
    says the connection went away, while for a setup call it says only that the TLS library gave no
    reason — the socket is not involved and must not be blamed or closed.
*/
enum class SslCall : unsigned char {
    //! a local call: context or handle creation and configuration; never touches the socket
    Setup,
    //! a call that reads from or writes to the socket
    Transport,
    //! a write to the socket that failed because the peer closed or reset the connection
    /** Reported like @ref SslCall::Transport, but the socket is left open: what the peer sent before it closed is
        still in the receive buffer and can be read, as after a failed write of a plain socket.

        @since %Qore 3.0
    */
    Write,
};

//! What a read does when the connection fails, as with a reset by the peer (qore#9962)
enum class SslReadFailure : unsigned char {
    //! a failure of the transport is reported as the end of the connection, and the socket is closed
    AsClose,
    //! a failure of the transport raises an exception, and the socket is closed
    Raise,
    //! any failure raises an exception, and the socket is left open
    /** For a read that has data already: it returns the data and keeps the error for the next read
        (qore_socket_private::deferRecvError())
    */
    RaiseKeepOpen,
};

class QoreStringNode;

//! Returns why a certificate failed verification, for the error raised for the refused TLS handshake
/** Shared by TLS connections over TCP and QUIC, so that a refused certificate is described in the same way whatever
    the transport (issue #3818)

    @param x509_ctx the store context of the verify callback call that reports the failure

    @return a new string of the form <tt>verify error <code> depth <depth>: <reason>: <subject></tt>, with the issuer
    added when the issuer certificate cannot be found; the caller owns the reference
*/
DLLLOCAL QoreStringNode* q_ssl_get_verify_error_desc(X509_STORE_CTX* x509_ctx);

//! The description of a TLS server refused because its certificate is not the pinned certificate (qore#8723)
/** No contents of either certificate are given
*/
#define QORE_SSL_PINNED_CERT_MISMATCH "the certificate of the peer does not match the pinned certificate"

//! Returns true if the DER encoding of the certificate is exactly the given bytes (qore#8723)
/** @param cert the certificate; may be null, then false is returned
    @param der the DER bytes of the pinned certificate
*/
DLLLOCAL bool q_ssl_cert_matches_der(X509* cert, const std::string& der);

//! Checks the leaf certificate of a TLS peer against a pinned certificate; a certificate verification callback
/** Used with SSL_CTX_set_cert_verify_callback() by the TLS client connections over TCP and QUIC that have a pinned
    certificate (qore#8723): it replaces the verification of the certificate chain, so no chain and no host name is
    verified; the peer is accepted if and only if its leaf certificate has the DER bytes of the pin.  A refused peer
    gets the verification error \c X509_V_ERR_APPLICATION_VERIFICATION.

    @param x509_ctx the store context of the certificate of the peer
    @param der the DER bytes of the pinned certificate
    @return 1 if the peer is accepted, 0 if it is refused
*/
DLLLOCAL int q_ssl_check_pinned_cert(X509_STORE_CTX* x509_ctx, const std::string& der);

static inline const char* get_action_method(SslAction action) {
    switch (action) {
        case READ: return "SSL_read";
        case WRITE: return "SSL_write";
        case PEEK: return "SSL_peek";
    }
    assert(false);
    return "<unknown>";
}

class SSLSocketHelper {
    friend class SSLSocketReferenceHelper;
#ifdef DEBUG
    friend class TlsDuplexPollTest;
#endif
public:
    DLLLOCAL SSLSocketHelper(qore_socket_private& qs) : qs(qs) {
    }

    //! Runs the one-time initialization of the TLS code; called when the library is initialized
    /** Creates the process-wide BIO methods of TLS connections, so that a child process created with fork()
        cannot inherit its initialization in progress in another thread
    */
    DLLLOCAL static void initLibrary();

    //! Releases a reference; the last one deletes the object
    /** The references are released by different threads: a thread closing the socket releases the socket's own
        reference while a thread in an I/O call holds another one, so the count is atomic.
    */
    DLLLOCAL bool deref() {
        if (refs.fetch_sub(1, std::memory_order_acq_rel) == 1) {
            delete this;
            return true;
        }
        return false;
    }

    //! Takes a reference
    /** The caller must hold a reference already, or hold qore_socket_private::close_m while the socket holds its
        own; see qore_socket_private::getSsl()
    */
    DLLLOCAL void ref() {
        refs.fetch_add(1, std::memory_order_relaxed);
    }

    //! Returns true if no reference other than the socket's own is held
    /** Called with qore_socket_private::close_m held while the socket holds its reference: the references of other
        threads are only taken with that lock held, so no SSL call on another thread can be in progress or start
        until the lock is released.
    */
    DLLLOCAL bool onlySocketReference() const {
        return refs.load(std::memory_order_acquire) == 1;
    }

    // do nonblocking I/O for polling
    /** returns:
        - SOCK_POLLIN = wait for read and call this again
        - SOCK_POLLOUT = wait for write and call this again
        - 0 = done
        - < 0 = error (exception raised)
    */
    DLLLOCAL int doNonBlockingIo(ExceptionSink* xsink, const char* mname, void* buf, size_t size, SslAction action,
            size_t& real_io, size_t* awaiting_drain = nullptr,
            SslReadFailure read_failure = SslReadFailure::AsClose, bool keep_open_on_eof = false);

    //! A write is acknowledged to its owner only after the record reaches the transport.
    DLLLOCAL int sendNonBlocking(ExceptionSink* xsink, const char* mname, void* buf, size_t size,
            size_t& real_io, size_t& awaiting_drain) {
        return doNonBlockingIo(xsink, mname, buf, size, WRITE, real_io, &awaiting_drain);
    }

    DLLLOCAL bool mustRetryWrite() const {
        return retry_events.load(std::memory_order_relaxed)
            && retry_action.load(std::memory_order_relaxed) == WRITE;
    }

    DLLLOCAL bool mustRetryRead() const {
        return retry_events.load(std::memory_order_relaxed) && retry_action.load(std::memory_order_relaxed) == READ;
    }

    //! Appends the state of the connection's output and of an unfinished TLS operation to \a str (qore#7826)
    /** For the error of a request that timed out: the ciphertext that waits for the transport, and the TLS operation
        that must be retried before another one, with what it waits for.  Can be called from any thread that holds a
        reference to the connection; the values are read one by one while the I/O thread can change them.
    */
    DLLLOCAL void describeIoState(QoreString& str) const;

    //! Sets up a client TLS connection
    /** @param to_target false for a connection to an HTTPS proxy, to which a certificate pinned on the socket does
        not apply (qore#8723)
    */
    DLLLOCAL int setClient(ExceptionSink* xsink, const char* mname, const char* sni_target_host, int sd,
            QoreSSLCertificate* cert = nullptr, QoreSSLPrivateKey* pkey = nullptr, bool to_target = true);
    DLLLOCAL int setServer(ExceptionSink* xsink, const char* mname, int sd, QoreSSLCertificate* cert = nullptr,
            QoreSSLPrivateKey* pkey = nullptr);

    //! Sets up a client TLS connection whose records are carried by another TLS connection
    /** Used for a TLS connection to a server through a tunnel of an HTTPS proxy: the outer connection is the
        connection to the proxy.  All data of this connection is read and written through the outer connection, so
        waiting for the socket to become readable or writable works as for a TLS connection on the socket itself.

        @param xsink exception sink
        @param mname the method name for exceptions
        @param sni_target_host the host name to send with SNI, if any
        @param outer the TLS connection that carries this connection; this object takes over one reference to it,
        which is released when this object is destroyed
        @param cert the client certificate, if any
        @param pkey the private key of the client certificate, if any

        @return 0 for success, -1 for error (exception raised); the reference to \a outer is taken over in any case

        @since %Qore 3.0
    */
    DLLLOCAL int setLayeredClient(ExceptionSink* xsink, const char* mname, const char* sni_target_host,
            SSLSocketHelper* outer, QoreSSLCertificate* cert = nullptr, QoreSSLPrivateKey* pkey = nullptr);

    //! Returns true if this connection is carried by another TLS connection
    /** @since %Qore 3.0
    */
    DLLLOCAL bool isLayered() const {
        return outer != nullptr;
    }
    //! Sends the close_notify alert once, without blocking and without waiting for the peer's
    /** For a connection whose write side is about to be closed (RFC 8446 section 6.1).  Nothing is sent if the alert
        (or a fatal alert) was sent already, or if the handshake did not complete.  The descriptor is made
        non-blocking for the attempt and restored afterwards: an alert that cannot be sent at once because the send
        buffer is full is not sent.  A connection carried by another TLS connection sends its alert first, then the
        carrying connection sends its own.

        @param fd the descriptor of the connection

        @since %Qore 3.0
    */
    DLLLOCAL void sendCloseNotify(int fd);
    // returns 0 for success
    DLLLOCAL int shutdown(ExceptionSink* xsink);

    //! Starts an SSL negotiation for a client in nonblocking mode
    DLLLOCAL int startConnect(ExceptionSink* xsink);

    //! Starts an SSL negotiation for a server in nonblocking mode
    DLLLOCAL int startAccept(ExceptionSink* xsink);

    //! Starts an SSL shutdown in nonblocking mode
    DLLLOCAL int startShutdown(ExceptionSink* xsink);

    DLLLOCAL const char* getCipherName() const;
    DLLLOCAL const char* getCipherVersion() const;
    DLLLOCAL X509* getPeerCertificate() const;
    DLLLOCAL long verifyPeerCertificate() const;

    //! Returns the exporter value of the connection (RFC 5705, RFC 8446 section 7.5; qore#9152)
    /** @return the value, or nullptr if it cannot be returned (TLS-EXPORTER-ERROR raised); see
        qore_tls_export_keying_material()
    */
    DLLLOCAL BinaryNode* exportKeyingMaterial(const QoreTlsExporterArgs& args, const char* mname,
            ExceptionSink* xsink) const;

    //! The return value of setVerifyMode() when the host that the certificate must be valid for cannot be set
    static constexpr int VERIFY_HOST_ERROR = -2;

    //! Sets the verification mode
    /** @return 0 for success, -1 if the configured CA locations cannot be loaded, or @ref VERIFY_HOST_ERROR if
        \a target cannot be set as the host that the certificate of the peer must be valid for (qore#8464): OpenSSL 4.0
        refuses some names that earlier versions take, such as a fully qualified name with its trailing dot.
        On failure, installs a fail-closed verification callback and marks @ref verify_setup_failed so that any
        subsequent verification check rejects the peer (qore#8538).
    */
    DLLLOCAL int setVerifyMode(int mode, bool accept_all_certs, const std::string& target);

    //! Applies the verification mode and raises SOCKET-SSL-ERROR on \a xsink (if non-null) on failure
    /** @return 0 for success, -1 on failure (with the SSL session left fail-closed)
    */
    DLLLOCAL int applyVerifyMode(ExceptionSink* xsink, const char* mname, int mode, bool accept_all_certs,
            const std::string& target);

    //! Re-applies the verification settings of the socket to this established session (qore#8721)
    /** A client session applies the mode that a client connection of the socket would be set up with now (see
        qore_socket_private::getClientSslVerifyMode()): a socket that sets no mode follows the process-wide TLS
        verification mode; a server session applies the mode set on the socket, as the process-wide mode applies to
        client connections only

        @return 0 for success, -1 on failure (with the SSL session left fail-closed and an exception raised on
        \a xsink, if non-null)
    */
    DLLLOCAL int reapplyVerifyMode(ExceptionSink* xsink, const char* mname);

#ifdef DEBUG
    //! Debug-only: invokes the currently installed OpenSSL verify callback on this live SSL session (qore#8538)
    /** @param preverify_ok the preverify_ok flag passed to the verify callback (0 or 1)
        @param has_callback set to true if a verify callback is installed on the SSL object
        @param out_error set to the X509_STORE_CTX error code after the callback returns (X509_V_OK if no callback)
        @param xsink exception sink for allocation/initialization errors
        @return callback return value (0 = reject, non-zero = accept), or -1 on error
    */
    DLLLOCAL int dbgInvokeVerifyCallback(int preverify_ok, bool& has_callback, int& out_error, ExceptionSink* xsink);

    //! Debug-only: verifies the certificate chain that the peer gave in the handshake again (qore#8721)
    /** The chain is verified with the verification parameters that the session has now (the host name or IP address
        that the certificate must be valid for, and the trusted CA certificates), as OpenSSL verifies it in a
        handshake, but without the verify callback, so that the result is the verification itself whatever the
        verification mode; this shows what a re-application of the verification settings
        (reapplyVerifyMode()) set on an established session

        @param out_error set to the X509 verification result (X509_V_OK if the chain is valid)
        @param xsink exception sink for allocation/initialization errors
        @return 1 if the chain is valid, 0 if not, -1 if the peer gave no certificate or on error (with an exception
        raised in \a xsink)
    */
    DLLLOCAL int dbgReverifyPeer(int& out_error, ExceptionSink* xsink);
#endif

    DLLLOCAL bool captureRemoteCert() const;
    DLLLOCAL void clearRemoteCertContext() const;

    //! Sets ALPN protocols for client-side negotiation (must be called before connect)
    /** @param protocols list of protocol strings in preference order (e.g., {"h2", "http/1.1"})
        @return 0 on success, -1 on error
        @since Qore 3.0
    */
    DLLLOCAL int setAlpnProtocols(const std::vector<std::string>& protocols);

    //! Sets supported ALPN protocols for server-side negotiation (must be called before accept)
    /** @param protocols list of protocol strings the server supports
        @since Qore 3.0
    */
    DLLLOCAL void setServerAlpnProtocols(const std::vector<std::string>& protocols);

    //! Returns the negotiated ALPN protocol after connection
    /** @return the selected protocol string, or empty string if ALPN was not negotiated
        @since Qore 3.0
    */
    DLLLOCAL std::string getAlpnProtocol() const;

    //! Returns true if HTTP/2 ("h2") was negotiated via ALPN
    /** Answers from the value recorded when the handshake completed (see recordedHttp2()), and otherwise reads the
        TLS state, which must then be done on the thread that owns the connection

        @since Qore 3.0
    */
    DLLLOCAL bool isHttp2() const;

    //! Returns the result of the ALPN negotiation recorded when the handshake completed
    /** The negotiated protocol does not change once the handshake has completed, so the value can be read from any
        thread without the TLS state (qore#7223)

        @return 1 if HTTP/2 ("h2") was negotiated, 0 if not, -1 if the handshake has not completed
    */
    DLLLOCAL int recordedHttp2() const {
        return h2_negotiated.load(std::memory_order_acquire);
    }

    //! Returns the number of bytes already decrypted and buffered in the SSL layer
    /** This is a lightweight check (no I/O) that reads an internal counter.
        Must be called while the caller holds appropriate locking to prevent
        concurrent SSL operations (SSL objects are not thread-safe).

        @return number of readable bytes buffered in the SSL object, 0 if none

        @since Qore 3.0
    */
    DLLLOCAL int pending() const;

private:
    qore_socket_private& qs;
    const SSL_METHOD* meth = nullptr;
    SSL_CTX* ctx = nullptr;
    SSL* ssl = nullptr;
    //! the references to this object: the socket's own and those of the calls using it; see qore_socket_private::getSsl()
    std::atomic<unsigned> refs{1};
#ifdef DEBUG
    //! Debug-only: the number of SSLSocketReferenceHelper objects for this object; see sslError()
    std::atomic<int> dbg_call_refs{0};
#endif
    //! the TLS connection that carries this connection, if any; see setLayeredClient()
    SSLSocketHelper* outer = nullptr;

    // Installed only when a nonblocking TLS operation actually encounters write backpressure.
    struct StagedOutput {
        BIO* transport;
        BIO* network;
    };
    static constexpr size_t MAX_STAGED_CIPHERTEXT = 64 * 1024;
    StagedOutput* staged = nullptr;
    //! the ciphertext in the staging BIO after the last attempt to send it, for describeIoState()
    std::atomic<size_t> staged_bytes{0};
    //! the readiness that the TLS operation to retry waits for, or 0 without one, and the operation
    /** Used by the thread that drives the connection only; atomic for describeIoState(), without any ordering
    */
    std::atomic<int> retry_events{0};
    std::atomic<SslAction> retry_action{READ};
    DLLLOCAL SSLSocketHelper* wireTls();
    DLLLOCAL bool startStaging(ExceptionSink* xsink);
    DLLLOCAL int drainStaged(ExceptionSink* xsink);
    DLLLOCAL int resumePendingIo(ExceptionSink* xsink, const char* mname, SslAction action, size_t& real_io,
        size_t* awaiting_drain);
    DLLLOCAL void stopStaging();

    //! True once a write failed because the peer closed or reset the connection
    /** The socket stays open after such a write, so that what the peer sent before it closed or reset the connection
        can still be read; later writes fail at once with the same error, and sendCloseNotify() sends no close_notify
        alert, as the alert cannot reach the peer.

        @since %Qore 3.0
    */
    std::atomic<bool> write_failed{false};

    //! The error number of a write of the transport that failed because the peer closed or reset the connection, or 0
    /** Set by the transport BIO (see getTransportBioMethod()) of the connection that owns the socket (wireTls()); once
        set, no more data is written to the socket.

        @since %Qore 3.0
    */
    std::atomic<int> transport_write_error{0};
    //! The error of the socket call of @ref transport_write_error as the system reported it (see sock_set_raw_error())
    std::atomic<int> transport_write_raw_error{0};
    //! True once the first handshake of the connection completed (startConnect(), startAccept()): until then the
    //! transport BIO passes every error of the socket to OpenSSL, which handles the peer's close in a handshake itself
    std::atomic<bool> handshake_done{false};

    //! Returns the error number of a failed write of the transport recorded by the transport BIO, or 0
    DLLLOCAL int recordedWriteError() {
        return wireTls()->transport_write_error.load(std::memory_order_relaxed);
    }

    //! Raises the error of a write of the transport that failed because the peer closed or reset the connection
    /** Marks this connection and the connection that owns the socket as failed (@ref write_failed); the socket stays
        open, so that what the peer sent before can still be read, unless @p close is true.

        @param xsink the exception sink
        @param mname the name of the Socket method
        @param func the name of the OpenSSL function that wrote
        @param err the error number (recordedWriteError())
        @param close true to close the socket, as when a handshake cannot be completed

        @return QSE_SSL_ERR
    */
    DLLLOCAL int raiseWriteFailure(ExceptionSink* xsink, const char* mname, const char* func, int err, bool close);

#ifdef DEBUG
    //! Debug-only: the next drain of the staged ciphertext fails as when the peer reset the connection; set with the
    //! staging that dbg_force_staged_write_failure() forces
    bool dbg_fail_next_drain = false;
#endif

    //! True if the most recent setVerifyMode() call failed to apply the host name or CA configuration (qore#8538)
    std::atomic<bool> verify_setup_failed{false};

    //! The error with which a verification callback refused the certificate of the peer; X509_V_OK = none (qore#10219)
    /** Written and read by the thread that runs the TLS operation: the callback is called in the operation whose
        failure is reported afterwards.  SSL_get_verify_result() cannot be used instead, as it also has the error of a
        certificate that was accepted in spite of it.
    */
    long verify_error = X509_V_OK;
    //! The depth of @ref verify_error in the certificate chain: 0 = the certificate of the peer
    int verify_error_depth = 0;

    //! The result of the ALPN negotiation, recorded when the handshake completed: 1 for "h2", 0 for another or no
    //! protocol, -1 before the handshake completed (qore#7223)
    std::atomic<int> h2_negotiated{-1};

    //! Records the result of the ALPN negotiation once the handshake has completed
    DLLLOCAL void recordAlpn();

    //! ALPN protocols for client-side negotiation (wire format)
    std::vector<unsigned char> alpn_wire_format;
    //! ALPN protocols for server-side selection
    std::vector<std::string> server_alpn_protocols;

    //! Sets up the TLS connection
    /** @param verify_mode the verification mode of the connection
        @param verify_host the host name that the certificate of the peer is verified for
    */
    DLLLOCAL int setIntern(ExceptionSink* xsink, const char* meth, int sd, QoreSSLCertificate* cert,
            QoreSSLPrivateKey* pkey, int verify_mode, const std::string& verify_host);

    //! Returns the verification mode of a client connection, or -1 if the connection is refused
    /** The process-wide TLS verification mode applies if the socket does not set verification itself (qore#8721);
        a certificate pinned on the socket takes precedence (qore#8723)

        @param xsink the exception is raised here when the connection is refused, if non-null
        @param use_pin false for a connection that a pinned certificate does not apply to
    */
    DLLLOCAL int getClientVerifyMode(ExceptionSink* xsink, const char* mname, bool use_pin) const;

    //! The DER bytes of the certificate pinned for this client connection; empty = no pin (qore#8723)
    /** Set before the connection is set up and not changed afterwards; the certificate verification callback of the
        connection's SSL_CTX (pinnedCertVerifyCallback()) reads it
    */
    std::string pinned_cert_der;

    //! The certificate verification callback of a client connection with a pinned certificate (qore#8723)
    /** @param arg the SSLSocketHelper of the connection
    */
    DLLLOCAL static int pinnedCertVerifyCallback(X509_STORE_CTX* x509_ctx, void* arg);

    //! Gives the TLS connection the socket as its transport, through a filter BIO of the transport BIO method
    /** @return 0 for success, -1 if the BIOs could not be allocated (no exception raised)
    */
    DLLLOCAL int setTransport(int sd);

    //! Returns the filter BIO method between OpenSSL and the socket BIO of a TLS connection
    /** A write of the socket that fails because the peer closed or reset the connection (EPIPE, ECONNRESET or
        ECONNABORTED) is recorded in @ref transport_write_error and reported to OpenSSL as a write to retry, so that
        OpenSSL does not take it for a fatal error of the connection: OpenSSL 4 refuses every later operation on a
        connection after a fatal error, which would make the data that the peer sent before it closed or reset the
        connection unreadable (openssl/openssl#29991; qore#8477).  Every other error of the socket is passed to OpenSSL
        unchanged.  The callers of OpenSSL that would wait for the socket to be writable check recordedWriteError()
        first.  After such a failure, a write of data, or of an alert outside a handshake, fails at once, and a
        handshake message that OpenSSL still has to send before it reads is dropped (see
        design/tls-transport-bio.md).
    */
    DLLLOCAL static BIO_METHOD* getTransportBioMethod();
    DLLLOCAL static int transportBioWrite(BIO* bio, const char* data, size_t len, size_t* written);
    DLLLOCAL static int transportBioRead(BIO* bio, char* data, size_t len, size_t* read);
    DLLLOCAL static long transportBioCtrl(BIO* bio, int cmd, long num, void* ptr);
    DLLLOCAL static long transportBioCallbackCtrl(BIO* bio, int cmd, BIO_info_cb* fp);
    DLLLOCAL static int transportBioCreate(BIO* bio);

    //! Records the error of the certificate that a verification callback refuses (qore#10219)
    /** @param x509_ctx the store context of the callback, with the error set
    */
    DLLLOCAL static void recordVerifyError(X509_STORE_CTX* x509_ctx);

    //! The verification callback of a connection that verifies the certificate of the peer
    DLLLOCAL static int verifyCallback(int preverify_ok, X509_STORE_CTX* x509_ctx);

    //! The verification callback of a connection whose verification could not be set up: refuses every certificate
    DLLLOCAL static int rejectSetupErrorCallback(int preverify_ok, X509_STORE_CTX* x509_ctx);

    //! Returns the BIO method that reads and writes through the outer connection of a layered connection
    DLLLOCAL static BIO_METHOD* getLayeredBioMethod();
    DLLLOCAL static int layeredBioWrite(BIO* bio, const char* data, size_t len, size_t* written);
    DLLLOCAL static int layeredBioRead(BIO* bio, char* data, size_t len, size_t* read);
    DLLLOCAL static long layeredBioCtrl(BIO* bio, int cmd, long num, void* ptr);
    DLLLOCAL static int layeredBioCreate(BIO* bio);
    //! Sets the retry flags of a layered BIO after an I/O call on the outer connection did not complete
    /** @return true if the call can be retried
    */
    DLLLOCAL static bool setLayeredBioRetry(BIO* bio, SSL* outer_ssl, int rc);

    //! Advances the TLS state generation of the socket when a handshake starts or completes
    /** A handshake can change the cipher of the connection; see qore_socket_private::tls_state_gen.
    */
    DLLLOCAL static void infoCallback(const SSL* ssl, int where, int ret);

    //! Static callback for server-side ALPN protocol selection
    static int alpnSelectCallback(SSL* ssl, const unsigned char** out, unsigned char* outlen,
        const unsigned char* in, unsigned int inlen, void* arg);

    DLLLOCAL ~SSLSocketHelper();

    //! Reports the errors of a failed SSL call
    /** Must be called with an SSLSocketReferenceHelper for this object: it can close the socket, which releases the
        socket's reference, and a thread closing the socket can have released it already.
    */
    DLLLOCAL bool sslError(ExceptionSink* xsink, const char* meth, const char* msg, bool always_error = true,
            SslCall call = SslCall::Transport);

    //! Returns the errno of the transport failure that made the last SSL call fail
    /** The system error that OpenSSL queued for the failed call (OpenSSL 3 queues an \c ERR_LIB_SYS entry with the
        errno as its reason), or else the socket's errno.  The queue is only peeked, so sslError() still reports it.

        @since %Qore 3.0
    */
    DLLLOCAL static int transportErrno();

    //! Reports a failed SSL call that returned SSL_ERROR_SYSCALL; must be called as sslError()
    DLLLOCAL int sysCallError(ExceptionSink* xsink, int rc, const char* mname, const char* ssl_func);

    //! Returns the argument of an exception of a connection whose certificate was refused (see @ref verify_error)
    /** @return a new hash; the caller owns the reference
    */
    DLLLOCAL QoreHashNode* getVerifyErrorArg(ExceptionSink* xsink) const;

    //! Reports one OpenSSL error-queue entry, or the failure of a call that queued nothing
    /** @param e a packed @c ERR_get_error() code, or 0 when the OpenSSL error queue was empty; what
        that means depends on \a call
        @param sockerr the socket errno captured before the OpenSSL calls that can clobber it
        @param call whether the failing call touches the socket; with an empty error queue a
        @ref SslCall::Transport "Transport" call means the connection went away, while a
        @ref SslCall::Setup "Setup" call means only that the TLS library gave no reason
    */
    DLLLOCAL void handleErrorIntern(ExceptionSink* xsink, unsigned long e, int sockerr, const char* mname,
            const char* func, bool always_error, SslCall call);
};

//! Holds a reference to an SSLSocketHelper for the duration of a call of one of its methods
/** The caller must already hold a reference; see SSLSocketHelper::ref()
*/
class SSLSocketReferenceHelper {
public:
    DLLLOCAL SSLSocketReferenceHelper(SSLSocketHelper* s, bool set_thread_context = false);

    DLLLOCAL ~SSLSocketReferenceHelper();

protected:
    SSLSocketHelper* s;
    bool context_saved = false;
};

#endif
