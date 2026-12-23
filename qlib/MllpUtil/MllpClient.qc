# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file MllpClient.qc MLLP client support

/*  MllpClient.qc Copyright 2026 Qore Technologies, s.r.o.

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

public namespace MllpUtil {
    #! Thread-safe MLLP client
    /** This class serializes access to the underlying socket with a Mutex, so
        concurrent callers cannot interleave frames on the connection.
    */
    public class MllpClient {
        private {
            Socket sock();
            Mutex m();
            string host = "localhost";
            int port = DefaultMllpPort;
            bool tls = False;
            timeout connect_timeout = DefaultTimeout;
            timeout io_timeout = DefaultTimeout;
            int max_frame_size = DefaultMaxFrameSize;
            string encoding = "UTF-8";
            *auto cert;
            *auto key;
            # the TLS verification setting; NOTHING = the process-wide TLS verification mode applies (qore#8721)
            *bool ssl_verify_cert;
            # the trust store of the CA certificates that verify the server; NOTHING = the system's CA certificates
            # (qore#8969)
            *SSLTrustStore ca_trust_store;
        }

        #! Creates a client from an options hash
        /** Supported options:
            - \c url: \c mllp://host[:port] or \c mllps://host[:port]
            - \c host: host name or IP address; default \c "localhost"
            - \c port: TCP port; default \c 2575
            - \c tls: use TLS; implied by \c mllps://
            - \c cert: optional client certificate
            - \c key: optional client private key
            - \c ssl_verify_cert: @ref True "True": verify the certificate chain and the host name of the server in
              TLS connections; @ref False "False": do not verify the server; if not given, the process-wide TLS
              verification mode applies (see set_global_tls_verify_mode()), which verifies the server by default, and
              the CA certificates of \c ssl_ca_file or \c ssl_ca_cert_data turn the verification on
            - \c ssl_ca_cert_data: (string or binary) CA certificates in PEM format, or one in DER format, that the
              server is verified against instead of the CA certificates of the system; an empty value counts as not
              set (see @ref ConnectionProvider::AbstractConnection::getCaTrustStore()
              "AbstractConnection::getCaTrustStore()")
            - \c ssl_ca_file: a location of a file with CA certificates in PEM format, read when the client is
              created, that the server is verified against instead of the CA certificates of the system; an empty
              value counts as not set; with \c ssl_ca_cert_data, the server is verified against the certificates of
              both
            - \c connect_timeout: connect timeout; default 30 seconds
            - \c timeout: read/write timeout; default 30 seconds
            - \c max_frame_size: maximum inbound frame size in bytes
            - \c encoding: HL7 payload encoding; default \c "UTF-8"
            - \c no_connect: when True, do not connect in the constructor

            @note The constructor is in the @ref Qore::DOM_NETWORK "NETWORK" functional domain: code restricted from
                the network cannot create the client; a client that the host created and lent connects for the code that
                it is lent to (see @ref sandbox_caller_domains,
                <a href="https://github.com/qoretechnologies/qore/issues/6943">issue 6943</a>)
        */
        constructor(*hash<auto> opts) [dom=NETWORK] {
            if (opts.url) {
                parseUrl(opts.url);
            }
            applyOptions(opts);
            if (!opts.no_connect) {
                connect();
            }
        }

        #! Creates a client from a URL
        /** @param url \c mllp://host[:port] or \c mllps://host[:port]
            @param do_connect if True, connect in the constructor
            @param opts optional client options

            @note The constructor is in the @ref Qore::DOM_NETWORK "NETWORK" functional domain: code restricted from
                the network cannot create the client; a client that the host created and lent connects for the code that
                it is lent to (see @ref sandbox_caller_domains,
                <a href="https://github.com/qoretechnologies/qore/issues/6943">issue 6943</a>)
        */
        constructor(string url, bool do_connect = True, *hash<auto> opts = NOTHING) [dom=NETWORK] {
            parseUrl(url);
            applyOptions(opts);
            if (do_connect) {
                connect();
            }
        }

        #! Creates a client from a host and port
        /** @param host server host
            @param port server port
            @param opts optional client options

            @note The constructor is in the @ref Qore::DOM_NETWORK "NETWORK" functional domain: code restricted from
                the network cannot create the client; a client that the host created and lent connects for the code that
                it is lent to (see @ref sandbox_caller_domains,
                <a href="https://github.com/qoretechnologies/qore/issues/6943">issue 6943</a>)
        */
        constructor(string host, int port, *hash<auto> opts = NOTHING) [dom=NETWORK] {
            setHostAndPort(host, port);
            applyOptions(opts);
            if (!opts.no_connect) {
                connect();
            }
        }

        #! Disconnects from the server when the object is deleted
        destructor() {
            disconnect();
        }

        #! Connects to the configured endpoint
        /** @throw MLLP-CONNECT-ERROR the client is already connected or connection setup fails
        */
        connect() {
            AutoLock al(m);
            if (sock.isOpen()) {
                throw "MLLP-CONNECT-ERROR", "MLLP client is already connected";
            }

            string target = sprintf("%s:%d", host, port);
            try {
                if (cert) {
                    sock.setCertificate(cert);
                }
                if (key) {
                    sock.setPrivateKey(key);
                }
                if (tls) {
                    sock.connectSSL(target, connect_timeout);
                } else {
                    sock.connect(target, connect_timeout);
                }
            } catch (hash<ExceptionInfo> ex) {
                # a host that can hold credentials is masked: the compatibility reading of a URL can take text of
                # its user information for the host (qore#8827)
                throw "MLLP-CONNECT-ERROR", sprintf("could not connect to MLLP endpoint %s:%d: %s",
                    get_masked_host(host) ?? "", port, ex.desc);
            }
        }

        #! Disconnects from the endpoint if connected
        disconnect() {
            AutoLock al(m);
            disconnectIntern();
        }

        #! Returns True if the client socket is open
        bool isConnected() {
            AutoLock al(m);
            return sock.isOpen();
        }

        #! Sends one HL7 v2 message as an MLLP frame
        sendMessage(string message, *timeout to = NOTHING) {
            AutoLock al(m);
            checkConnected();
            mllp_send_message(sock, message, to ?? io_timeout, encoding);
        }

        #! Reads one HL7 v2 message from the server
        string receiveMessage(*timeout to = NOTHING) {
            AutoLock al(m);
            checkConnected();
            return mllp_read_message(sock, to ?? io_timeout, max_frame_size, encoding);
        }

        #! Sends one message and returns the raw response message
        string sendAndReceiveMessage(string message, *timeout to = NOTHING) {
            AutoLock al(m);
            checkConnected();
            timeout effective_timeout = to ?? io_timeout;
            mllp_send_message(sock, message, effective_timeout, encoding);
            return mllp_read_message(sock, effective_timeout, max_frame_size, encoding);
        }

        #! Sends one message and returns parsed ACK metadata
        hash<MllpAckInfo> sendAndReceiveAck(string message, *timeout to = NOTHING) {
            return mllp_parse_ack(sendAndReceiveMessage(message, to));
        }

        #! Returns the configured host
        string getHost() {
            return host;
        }

        #! Returns the configured port
        int getPort() {
            return port;
        }

        #! Returns True if TLS is enabled
        bool isTls() {
            return tls;
        }

        #! Returns the configured payload encoding
        string getEncoding() {
            return encoding;
        }

        private parseUrl(string url) {
            hash<UrlInfo> url_info = parse_url(url);
            if (url_info.protocol) {
                string protocol = url_info.protocol.lwr();
                if (protocol == "mllps") {
                    tls = True;
                } else if (protocol == "mllp") {
                    tls = False;
                } else {
                    # the scheme is given only if it is one: it can hold the password of a URL without one
                    # (qore#8912)
                    throw "MLLP-URL-ERROR", sprintf("invalid MLLP URL protocol %y; expected \"mllp\" or \"mllps\"",
                        get_masked_url_scheme(url_info.protocol));
                }
            }

            foreach string key in (("username", "password", "path", "query")) {
                if (url_info{key}) {
                    throw "MLLP-URL-ERROR", sprintf("MLLP URL component %s is not supported", key);
                }
            }

            if (!url_info.host) {
                throw "MLLP-URL-ERROR", "MLLP URL must include a host";
            }
            host = url_info.host;
            port = url_info.port ?? DefaultMllpPort;
            validatePort(port);
        }

        private applyOptions(*hash<auto> opts) {
            if (exists opts.host) {
                validateHost(opts.host);
                host = opts.host;
            }
            if (exists opts.port) {
                validatePort(opts.port);
                port = opts.port;
            }
            if (exists opts.tls) {
                tls = opts.tls;
            }
            if (opts.connect_timeout) {
                connect_timeout = opts.connect_timeout;
            }
            if (opts.timeout) {
                io_timeout = opts.timeout;
            }
            if (exists opts.max_frame_size) {
                validateMaxFrameSize(opts.max_frame_size);
                max_frame_size = opts.max_frame_size;
            }
            if (exists opts.encoding) {
                validateEncoding(opts.encoding);
                encoding = opts.encoding;
            }
            if (opts.cert) {
                cert = opts.cert;
            }
            if (opts.key) {
                key = opts.key;
            }
            if (exists opts.ssl_verify_cert) {
                if (opts.ssl_verify_cert.typeCode() != NT_BOOLEAN) {
                    throw "MLLP-OPTION-ERROR", sprintf("the ssl_verify_cert option must be a boolean; got type %y",
                        opts.ssl_verify_cert.type());
                }
                ssl_verify_cert = opts.ssl_verify_cert;
            }
            # the CA certificates that verify the server, the only trust of the client (qore#8969); a trust store
            # turns the verification on unless ssl_verify_cert is False, as for the HTTP clients
            ca_trust_store = ConnectionProvider::AbstractConnection::getCaTrustStore(opts, "MLLP-OPTION-ERROR");
            if (ca_trust_store && !exists ssl_verify_cert) {
                ssl_verify_cert = True;
            }
            if (exists ssl_verify_cert) {
                sock.setSslVerifyMode(ssl_verify_cert ? SSL_VERIFY_PEER : SSL_VERIFY_NONE);
            }
            if (ca_trust_store) {
                sock.setSslTrustStore(ca_trust_store);
            }
            validateHost(host);
        }

        private setHostAndPort(string host, int port) {
            validateHost(host);
            validatePort(port);
            self.host = host;
            self.port = port;
        }

        private checkConnected() {
            if (!sock.isOpen()) {
                throw "MLLP-NOT-CONNECTED", "MLLP client is not connected";
            }
        }

        private disconnectIntern() {
            if (sock.isOpen()) {
                try {
                    sock.close();
                } catch () {
                }
            }
        }

        private validateHost(string host) {
            if (host.empty()) {
                throw "MLLP-OPTION-ERROR", "MLLP host cannot be empty";
            }
        }

        private validateEncoding(string encoding) {
            if (encoding.empty()) {
                throw "MLLP-OPTION-ERROR", "MLLP payload encoding cannot be empty";
            }
        }

        private validatePort(int port) {
            if (port <= 0 || port > 65535) {
                throw "MLLP-OPTION-ERROR", sprintf("invalid MLLP port: %d", port);
            }
        }
    }
}
