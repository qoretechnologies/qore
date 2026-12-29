# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file ConnectClient.qc Connect protocol client

/*  ConnectClient.qc Copyright 2026 Qore Technologies, s.r.o.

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

public namespace Connect {

#! Connect client options hashdecl
public hashdecl ConnectClientOptions {
    #! TLS options for the connection manager
    /** The TLS client options of @ref HttpClientIo::HttpClientTlsOptions "HttpClientTlsOptions", by the names of
        @ref Qore::HTTPClient "HTTPClient" (such as \c ssl_verify_cert, \c ssl_pinned_cert, \c ssl_ca_file,
        \c ssl_trust_store, \c ssl_cert_path and \c ssl_key_path), and \c client_cert and \c client_pk
        (@ref Qore::SSLCertificate "SSLCertificate" and @ref Qore::SSLPrivateKey "SSLPrivateKey" objects); its
        \c accept_all_certs option is used if the \c accept_all_certs option of the client is not given (qore#9124);
        an opt-out in it (\c ssl_verify_cert @ref False "False", or an \c ssl_verify_mode without
        \c SSL_VERIFY_PEER) with the \c accept_all_certs option of the client set to @ref False "False", which asks
        for the verification of the server, is refused with \c CONNECT-ERROR for a URL that is requested with TLS
        (an \c https URL, or one without a scheme), also with a pinned certificate; it does not apply to an \c http
        URL
    */
    *hash<auto> ssl;
    #! Maximum message size in bytes (0 = no limit)
    *int max_message_size;
    #! Maximum cumulative decompressed bytes of compressed frames across a client stream; default \c 0 (no limit)
    /** Client streams read one message at a time without accumulating messages in memory, so no
        cumulative limit is enforced by default.  Set to a positive byte count to bound total
        decompressed bytes over a stream's lifetime.  Uncompressed frames are not counted toward
        this limit.

        @since Connect 1.14
    */
    *int max_decompressed_body_size;
    #! Accept all server certificates without verifying them; default @ref False "False" (qore#9131)
    /** see @ref Connect::ConnectClient "ConnectClient" for the verification of the server
    */
    *bool accept_all_certs;
    #! HTTP protocol: "auto" (default, try HTTP/3 first then HTTP/2), "h2", or "h3"
    *string protocol;
}

} # namespace Connect

public namespace Connect {

#! Connect RPC client
/** Makes Connect RPC calls to a remote server using HTTP/2 and HTTP/3 via
    HttpClientIo connection pooling.

    Supports all four RPC patterns: unary, server-streaming, client-streaming,
    and bidirectional streaming.

    @par TLS Verification of the Server
    A client of an \c https URL (or of a URL without a scheme, which is requested over \c https) verifies the
    server's TLS certificate by default: the server's certificate chain and
    host name are verified according to the process-wide TLS verification mode (with the default
    @ref Qore::TlsVerifyMode "TlsVerifyMode::Strict", with the system's CA certificates; see
    set_global_tls_verify_mode()), or always when the \c ssl option is given, unless it turns verification off itself
    (with \c ssl_verify_cert @ref False "False", for example).  The \c ssl option gives the CA certificates, a trust
    store or a pinned certificate of a server whose certificate a public CA did not issue (see
    @ref Connect::ConnectClientOptions "ConnectClientOptions").  The
    @ref Connect::ConnectClientOptions "accept_all_certs" option @ref True "True" (of the client, or else of the
    \c ssl option) turns verification off, for the self-signed certificates of development servers; a pinned
    certificate is still checked.  The ping of a Connect connection (the \c connect scheme of the ConnectDataProvider
    module) verifies the server as its client does.  Before qore#9131 the default of \c accept_all_certs was
    @ref True "True", and a client verified the server only when it was given \c accept_all_certs
    @ref False "False" or an \c ssl option that asked for verification.

    @par Example (a client of a server with a certificate of a private CA):
    @code{.py}
ConnectClient client("https://connect.example.com", NOTHING, <ConnectClientOptions>{
    "ssl": {"ssl_ca_file": "/etc/connect/ca.pem"},
});
    @endcode

    @par Example (a client of a development server with a self-signed certificate, which is not verified):
    @code{.py}
ConnectClient client("https://localhost:8443", NOTHING, <ConnectClientOptions>{"accept_all_certs": True});
    @endcode

    @par Example (unary call):
    @code{.py}
ConnectClient client("http://localhost:8080");
auto response = client.call("Greeter", "SayHello", {"name": "World"});
printf("Response: %y\n", response);
client.shutdown();
    @endcode

    @par Example (server-streaming):
    @code{.py}
ConnectClientStream stream = client.serverStream("Events", "Subscribe",
    {"topic": "news"});
while (exists (*auto msg = stream.read())) {
    printf("Event: %y\n", msg);
}
    @endcode
*/
public class ConnectClient {
    private {
        #! Base URL
        string m_url;
        #! Codec for serialization
        AbstractConnectCodec m_codec;
        #! HTTP/2 connection manager
        HttpClientIo::HttpClientConnectionManager m_mgr;
        #! Maximum message size in bytes (0 = no limit)
        int m_max_message_size;
    }

    private:internal {
        #! Maximum cumulative decompressed bytes of compressed frames per stream (0 = no limit)
        int m_max_decompressed_body_size;

        #! the identity of the object that the connections belong to
        /** A copy has the members of the original, also this one, but another identity, whichever class's \c copy()
            method refuses it or fails: its destructor leaves the connections of the original open (qore#10009)
        */
        *string holder_id;
    }

    #! Create a Connect client
    /** @param url base URL (e.g., \c "https://example.com:8080"); a login in it is sent with every call as HTTP basic
        authentication, unless the \c metadata option of the call has an \c Authorization field, in any case (since
        Connect 1.14)
        @param codec serialization codec (default: @ref YamlConnectCodec)
        @param opts connection options
        @note The client creates its @ref HttpClientIo::HttpClientConnectionManager "connection manager" when it is
        constructed, so the code that constructs it must be allowed to create one: code restricted from the \c NETWORK
        functional domain is refused.  The client is caller-scoped: it has no @ref
        HttpClientIo::HttpClientCreatorProof "creator proof" (qore#7262, qore#7295), so trusted code that lends it to
        restricted code lends the connections of its manager to any target, as it created them.  To lend a client of a
        fixed target to restricted code, lend a connection object of the ConnectionProvider module, or a RestClientIo (that
        is not given a shared connection manager), WebSocketClient, JsonRpcClientIo, YamlRpcClientIo, McpClient or A2aClient client, whose managers stay bound to
        the target of the client for the borrower
    */
    constructor(string url, *AbstractConnectCodec codec, *hash<ConnectClientOptions> opts) {
        holder_id = get_object_unique_hash(self);
        m_url = url;
        if (!codec) {
            codec = new YamlConnectCodec();
        }
        m_codec = codec;
        m_max_message_size = opts.max_message_size ?? CONNECT_DEFAULT_MAX_MESSAGE_SIZE;
        m_max_decompressed_body_size = opts.max_decompressed_body_size ?? 0;

        hash<HttpClientIo::HttpClientConnectionManagerOptions> mgr_opts();
        # the TLS options of the ssl option, which were ignored (qore#9124)
        hash<auto> ssl_mgr_opts = ConnectClient::getSslManagerOptions(opts.ssl);
        # the client connects with TLS when the manager requests the URL over https: an https URL, of any case, or
        # a URL without a scheme (qore#9007); a URL that cannot be parsed is taken as one with TLS, and fails with
        # the request
        bool tls = True;
        try {
            tls = HttpClientIo::HttpClientConnectionManager::getRequestScheme(parse_url(url)) == "https";
        } catch (hash<ExceptionInfo> ex) {
        }
        # an explicit accept_all_certs False asks for the verification of the server, which an opt-out of the ssl
        # option (ssl_verify_cert False, or an ssl_verify_mode without SSL_VERIFY_PEER) turns off: the conflict is
        # refused for a TLS URL, rather than the server connected without verification (qore#9124); TLS does not
        # apply to an http URL; a pin with the opt-out is refused too, although the pin would still be checked, as
        # the options contradict each other
        if (tls && exists opts.accept_all_certs && !opts.accept_all_certs
                && exists ssl_mgr_opts.ssl_verify_mode && !(ssl_mgr_opts.ssl_verify_mode.toInt() & SSL_VERIFY_PEER)) {
            throw "CONNECT-ERROR", "option \"accept_all_certs\" is False, which asks for the verification of the "
                "server, but option \"ssl\" turns the verification off with \"ssl_verify_cert\" or "
                "\"ssl_verify_mode\"; give only one of them";
        }
        if (tls) {
            # the accept_all_certs option, else the one of the ssl option, else the default (False: the server is
            # verified, qore#9131)
            *bool ssl_accept_all = exists opts.ssl.accept_all_certs
                ? HttpClientIo::http_client_bool_option("accept_all_certs", opts.ssl.accept_all_certs)
                : NOTHING;
            if (opts.accept_all_certs ?? ssl_accept_all ?? False) {
                mgr_opts.accept_all_certs = True;
            } else if (opts.ssl && !exists ssl_mgr_opts.ssl_verify_mode) {
                mgr_opts.ssl_verify_mode = SSL_VERIFY_PEER;
            }
        }
        # the accept_all_certs option of the ssl option is applied above
        mgr_opts += ssl_mgr_opts - "accept_all_certs";
        if (opts.protocol) {
            mgr_opts.protocol = opts.protocol;
        }
        # a response body returned whole (a unary response) is a single message: limit it while it is received
        # and as decoded instead of checking its size only after the whole body is in memory; streamed responses
        # are not affected by this limit, their messages are checked individually
        if (m_max_message_size > 0) {
            mgr_opts.max_response_body_size = m_max_message_size;
        }

        m_mgr = new HttpClientIo::HttpClientConnectionManager(mgr_opts);
    }

    #! Returns the options of the connection manager that the \c ssl option gives
    /** @param ssl the value of the @ref Connect::ConnectClientOptions "ssl" option: the TLS client options of
        @ref HttpClientIo::HttpClientTlsOptions "HttpClientTlsOptions" (by the names of @ref Qore::HTTPClient
        "HTTPClient"), and the \c client_cert and \c client_pk options of the connection manager

        @return the options of the connection manager

        @throw HTTPCLIENT-OPTION-ERROR a TLS client option is invalid; the exception names the option but not its
        value
        @throw CONNECT-ERROR the loaded ConnectionProvider module is too old to load the TLS client options
    */
    private static hash<auto> getSslManagerOptions(*hash<auto> ssl) {
        if (!ssl) {
            return {};
        }
        hash<auto> rv;
        # the client certificate and key as objects, by the names of the connection manager
        foreach string key in (("client_cert", "client_pk")) {
            if (exists ssl{key}) {
                rv{key} = ssl{key};
            }
        }
        # the client certificate and key by the names of HTTPClient are loaded with ConnectionProvider, which reads
        # a location with FileLocationHandler (qore#9124); it is loaded here so that the module does not depend on
        # it when the option is not used
        load_module("ConnectionProvider");
        Class c = Class::forName("ConnectionProvider::HttpConnection");
        # the version of ConnectionProvider is checked by what it provides: one that does not load the TLS client
        # options (HttpConnection::getAsyncTlsManagerOptions(), new in this release) is refused, and no client is
        # created (fail closed)
        StaticMethod m;
        try {
            m = c.getStaticMethod("getAsyncTlsManagerOptions");
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != "UNKNOWN-METHOD") {
                rethrow;
            }
            throw "CONNECT-ERROR", "option \"ssl\" needs a version of the ConnectionProvider module that loads TLS "
                "client options (HttpConnection::getAsyncTlsManagerOptions()); the loaded version does not";
        }
        rv += m.call(ssl - ("client_cert", "client_pk"));
        return rv;
    }

    #! Unary RPC: single request, single response
    /** @param service the service name (e.g., \c "Greeter")
        @param method the method name (e.g., \c "SayHello")
        @param request the request data
        @param opts optional call options (timeout, metadata)

        @return the deserialized response (HTTP 200 only). An empty protobuf message has zero bytes.

        For any other status the error code comes from a valid Connect error body, or from
        @ref Connect::ConnectError::errorForHttpStatus if none is available.

        @throw CONNECT-ERROR if the server returns an error
        @throw CONNECT-MESSAGE-SIZE-ERROR the response exceeds the maximum message size (\c max_message_size)
    */
    auto call(string service, string method, auto request, *hash<ConnectCallOptions> opts) {
        # Serialize request
        binary payload = m_codec.serialize(request);

        # Build headers
        hash<auto> headers = addLogin(ConnectHelper::buildUnaryRequestHeaders(m_codec.name(),
            opts));

        # Make request
        string path = "/" + service + "/" + method;
        HttpClientIo::HttpClientStreamHandle stream = m_mgr.acquireStream(m_url);
        hash<auto> response;
        try {
            response = stream.request("POST", path, headers, payload);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "THREAD-CANCELLED" || ex.err == "PROGRAM-INTERRUPTED") {
                rethrow;
            }
            if (ex.err == "HTTP-CLIENT-RESPONSE-BODY-TOO-LARGE") {
                throw "CONNECT-MESSAGE-SIZE-ERROR",
                    sprintf("unary response exceeds maximum %d bytes: %s", m_max_message_size, ex.desc);
            }
            throw "CONNECT-ERROR",
                sprintf("Connect call to %s failed: %s: %s", path, ex.err, ex.desc);
        }

        # Check HTTP status
        int status = response.status_code ?? 200;
        if (status != 200) {
            # Try to parse JSON error body
            *hash<ConnectErrorInfo> err;
            try {
                if (response.body) {
                    string body_str;
                    if (response.body.typeCode() == NT_BINARY) {
                        body_str = response.body.toString("utf-8");
                    } else {
                        body_str = response.body;
                    }
                    err = ConnectError::parseError(body_str);
                    if (!ConnectErrorToHttpStatus.hasKey(err.code)) {
                        err = NOTHING;
                    }
                }
            } catch (hash<ExceptionInfo> ex) {
                if (ex.err == "THREAD-CANCELLED" || ex.err == "PROGRAM-INTERRUPTED") {
                    rethrow;
                }
                # Ignore parse errors — construct error from HTTP status
            }
            if (!err) {
                err = <ConnectErrorInfo>{
                    "code": ConnectError::errorForHttpStatus(status),
                    "message": sprintf("HTTP %d", status),
                };
            }
            throw "CONNECT-ERROR", err.message ?? err.code, err;
        }

        # Deserialize response body
        if (response.body) {
            binary body_bin;
            if (response.body.typeCode() == NT_BINARY) {
                body_bin = response.body;
            } else {
                body_bin = binary(response.body);
            }
            if (body_bin.size() > 0) {
                if (m_max_message_size > 0 && body_bin.size() > m_max_message_size) {
                    throw "CONNECT-MESSAGE-SIZE-ERROR",
                        sprintf("unary response size %d exceeds maximum %d bytes",
                            body_bin.size(), m_max_message_size);
                }
                return m_codec.deserialize(body_bin);
            }
        }
        # A protobuf message with no fields has a valid zero-byte encoding.
        return m_codec.name() == "proto" ? m_codec.deserialize(binary()) : NOTHING;
    }

    #! Server streaming: single request, stream of responses
    /** @param service the service name
        @param method the method name
        @param request the request data
        @param opts optional call options

        @return a @ref ConnectClientStream for reading responses
    */
    ConnectClientStream serverStream(string service, string method, auto request,
            *hash<ConnectCallOptions> opts) {
        # Serialize and frame the request (compress if encoding specified)
        binary encoded = m_codec.serialize(request);
        int flags = 0;
        if (opts.encoding) {
            encoded = ConnectCompression::compress(encoded, opts.encoding);
            flags = CONNECT_FLAG_COMPRESSED;
        }
        binary framed = ConnectHelper::frameMessage(encoded, flags);

        # Build streaming headers
        hash<auto> headers = addLogin(ConnectHelper::buildStreamRequestHeaders(
            m_codec.name(), opts));

        # Start streaming
        string path = "/" + service + "/" + method;
        HttpClientIo::HttpClientStreamHandle stream = m_mgr.acquireStream(m_url);
        ensureStreamReady(stream);
        # the client has one message: send it as the one-shot request body, which ends the request (END_STREAM)
        stream.startStreaming("POST", path, headers, False, framed);

        # Writes are done; recv_encoding is the same encoding we advertised
        return new ConnectClientStream(stream, m_codec, True, m_max_message_size,
            NOTHING, opts.encoding, m_max_decompressed_body_size);
    }

    #! Client streaming: stream of requests, single response
    /** @param service the service name
        @param method the method name
        @param opts optional call options

        @return a @ref ConnectClientStream for writing requests and reading the response
    */
    ConnectClientStream clientStream(string service, string method,
            *hash<ConnectCallOptions> opts) {
        # Build streaming headers
        hash<auto> headers = addLogin(ConnectHelper::buildStreamRequestHeaders(
            m_codec.name(), opts));

        # Start streaming with the request body stream open (no request body yet); messages are sent with
        # ConnectClientStream::write(), and ConnectClientStream::writesDone() ends the request
        string path = "/" + service + "/" + method;
        HttpClientIo::HttpClientStreamHandle stream = m_mgr.acquireStream(m_url);
        ensureStreamReady(stream);
        stream.startStreaming("POST", path, headers, True);

        return new ConnectClientStream(stream, m_codec, False, m_max_message_size,
            opts.encoding, opts.encoding, m_max_decompressed_body_size);
    }

    #! Set the maximum cumulative decompressed bytes of compressed frames per stream
    /** Uncompressed frames are not counted toward this limit.

        @param size maximum cumulative decompressed bytes; 0 means no limit (the default for client streams)

        @since Connect 1.14
    */
    setMaxDecompressedBodySize(int size) {
        m_max_decompressed_body_size = size;
    }

    #! Get the maximum cumulative decompressed bytes of compressed frames per stream
    /** @return the limit in bytes; 0 means no limit

        @since Connect 1.14
    */
    int getMaxDecompressedBodySize() {
        return m_max_decompressed_body_size;
    }

    #! Bidirectional streaming: stream of requests and responses
    /** @param service the service name
        @param method the method name
        @param opts optional call options

        @return a @ref ConnectClientStream for reading and writing
    */
    ConnectClientStream bidiStream(string service, string method,
            *hash<ConnectCallOptions> opts) {
        return clientStream(service, method, opts);
    }

    #! Fire-and-forget: send an unreliable datagram with no response
    /** Sends a single datagram message to the server. The server handler
        receives the message but sends no response. Delivery is not guaranteed.

        @par Example:
        @code{.py}
ConnectClient client("https://host:8443", NOTHING,
    <ConnectClientOptions>{"protocol": "h3"});
# Send a telemetry report — fire-and-forget, no response expected
client.sendDatagram("Telemetry", "Report", {"cpu": 42.5, "mem": 1024});
        @endcode

        @param service the service name
        @param method the method name
        @param message the message data
        @param opts optional call options (metadata)

        @throw CONNECT-DATAGRAM-NOT-SUPPORTED if the connection does not support
        QUIC datagrams (HTTP/2 or HTTP/1.1)
        @throw CONNECT-DATAGRAM-SIZE-ERROR if the message exceeds max datagram size
        @throw CONNECT-TIMEOUT if the server does not acknowledge within the timeout
        (default 30s; override with \c opts.timeout_ms)
        @throw CONNECT-DATAGRAM-ERROR if the server returned an error
    */
    nothing sendDatagram(string service, string method, auto message,
            *hash<ConnectCallOptions> opts) {
        # Build headers for datagram channel setup
        hash<auto> headers = addLogin(ConnectHelper::buildDatagramRequestHeaders(
            m_codec.name(), opts));

        # Acquire a stream and establish the datagram anchor
        string path = "/" + service + "/" + method;
        HttpClientIo::HttpClientStreamHandle stream = m_mgr.acquireStream(m_url);
        ensureStreamReady(stream);

        # Verify datagram support
        if (!stream.isDatagramSupported()) {
            throw "CONNECT-DATAGRAM-NOT-SUPPORTED",
                "QUIC datagrams require HTTP/3; current connection does not support datagrams";
        }

        # Serialize and frame the datagram
        binary encoded = m_codec.serialize(message);
        int flags = 0;
        if (opts.encoding) {
            encoded = ConnectCompression::compress(encoded, opts.encoding);
            flags = CONNECT_FLAG_COMPRESSED;
        }
        binary framed = ConnectHelper::frameDatagramMessage(encoded, flags, 0);

        # Check size
        int max_size = stream.getMaxDatagramSize();
        if (max_size > 0 && framed.size() > max_size) {
            throw "CONNECT-DATAGRAM-SIZE-ERROR",
                sprintf("datagram size %d exceeds maximum %d bytes",
                    framed.size(), max_size);
        }

        # Submit async POST and datagram atomically; both are queued before
        # the I/O controller is woken, ensuring the HEADERS and DATAGRAM are
        # written in the same QUIC packet batch (avoids a race where the
        # server processes the HEADERS before the datagram is sent).
        hash<auto> result = stream.submitAsyncWithDatagram("POST", path, headers,
            binary(), framed);

        # Wait for the server to close the anchor stream (fire-and-forget)
        timeout wait_ms = opts.timeout_ms ?? 30s;
        try {
            result.future.get(wait_ms);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "FUTURE-TIMEOUT") {
                stream.cancel();
                throw "CONNECT-TIMEOUT",
                    sprintf("datagram fire-and-forget timed out after %d ms", wait_ms);
            }
            rethrow;
        }
    }

    #! Open a bidirectional datagram channel
    /** Establishes a datagram channel for unreliable bidirectional message
        exchange. The returned stream allows sending and receiving datagrams
        until close() is called.

        @par Example:
        @code{.py}
ConnectClient client("https://host:8443", NOTHING,
    <ConnectClientOptions>{"protocol": "h3"});
ConnectDatagramStream dg = client.datagramBidi("Sensor", "Exchange");
on_exit dg.close();

# Send a reading and wait for the server's response
dg.send({"reading": 99.1});
*auto reply = dg.read(10s);
if (exists reply) {
    printf("server replied: %y\n", reply);
}
        @endcode

        @param service the service name
        @param method the method name
        @param opts optional call options (metadata)

        @return a @ref ConnectDatagramStream for sending and receiving datagrams

        @throw CONNECT-DATAGRAM-NOT-SUPPORTED if the connection does not support
        QUIC datagrams
    */
    ConnectDatagramStream datagramBidi(string service, string method,
            *hash<ConnectCallOptions> opts) {
        # Build headers for datagram channel setup
        hash<auto> headers = addLogin(ConnectHelper::buildDatagramRequestHeaders(
            m_codec.name(), opts));

        # Acquire a stream and establish the datagram anchor
        string path = "/" + service + "/" + method;
        HttpClientIo::HttpClientStreamHandle stream = m_mgr.acquireStream(m_url);
        ensureStreamReady(stream);

        # Verify datagram support
        if (!stream.isDatagramSupported()) {
            throw "CONNECT-DATAGRAM-NOT-SUPPORTED",
                "QUIC datagrams require HTTP/3; current connection does not support datagrams";
        }

        # Submit async POST to establish the anchor stream (RFC 9297).
        # The request body is empty — all payload flows as QUIC datagrams.
        # The Future resolves when the server closes the anchor stream.
        stream.submitAsync("POST", path, headers, binary());

        return new ConnectDatagramStream(stream, m_codec, m_max_message_size,
            opts.encoding);
    }

    #! Shut down the client and release resources
    shutdown() {
        m_mgr.closeAll();
    }

    #! A client cannot be copied: its connections belong to it alone (qore#10009)
    /** To get another client with connections of its own, create one with the same arguments

        @throw COPY-ERROR always

        @note The destructor of a subclass also runs for the refused copy, which has the members of the original

        @since Connect 1.22
    */
    copy() {
        throw "COPY-ERROR", sprintf("a %s cannot be copied, as its connections belong to it alone: create another one",
            self.className());
    }

    #! Destructor — ensures resources are released
    destructor() {
        # not for a copy that was refused
        if (holder_id != get_object_unique_hash(self)) {
            return;
        }
        try {
            m_mgr.closeAll();
        } catch (hash<ExceptionInfo> ex) {
            # a client that restricted code which does not own its connection manager deletes does not close the
            # manager's connections (qore#7828): the manager closes them when it is deleted
            if (ex.err != "PERMISSION-DENIED") {
                rethrow;
            }
        }
    }

    #! Returns the headers of a call with the login of the URL, if any (qore#9841)
    private hash<auto> addLogin(hash<string, string> headers) {
        return HttpClientIo::HttpClientConnectionManager::addUrlLogin(m_url, headers);
    }

    #! Ensure the HTTP connection is ready for streaming
    private ensureStreamReady(HttpClientIo::HttpClientStreamHandle stream,
            timeout timeout_ms = 30s) {
        HttpClientIo::HttpClientConnectionView conn = stream.getConnectionView();
        if (!conn.isReady() && !conn.waitForReady(timeout_ms)) {
            throw "CONNECT-ERROR", "HTTP connection establishment timed out";
        }
    }
}

} # namespace Connect
