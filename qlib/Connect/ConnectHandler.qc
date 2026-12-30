# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file ConnectHandler.qc Connect protocol server handler

/*  ConnectHandler.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Connect server method info hashdecl
public hashdecl ConnectServerMethodInfo {
    #! Service name
    string service;
    #! Method name
    string method;
    #! Full path: /{service}/{method}
    string path;
    #! Handler callback
    code handler;
    #! RPC type (one of CONNECT_RPC_* constants)
    int rpc_type;
    #! Optional request type descriptor for reflection
    *AbstractDataProviderType request_type;
    #! Optional response type descriptor for reflection
    *AbstractDataProviderType response_type;
    #! @ref True if the code that registered the method was restricted by a sandbox (qore#7303)
    /** Its handler gets the request metadata without the credentials of the request (see
        @ref ConnectHandler::methodIsRestricted())
    */
    bool registered_restricted = False;
}

#! Connect RPC server handler for HttpServer
/** Integrates with HttpServer as an @ref HttpServer::AbstractHttpRequestHandler.
    Routes requests by URL path (<tt>/{service}/{method}</tt>) and dispatches
    to registered handler closures.

    Supports multiple codecs simultaneously via a codec registry keyed by name.
    The \c Content-Type header determines which codec is used for each request;
    requests with a missing or unsupported \c Content-Type (including
    \c application/grpc* and \c application/grpc-web*) are answered with HTTP 415.

    To serve gRPC or gRPC-Web clients alongside Connect clients on the same
    endpoint, override @ref handleRequest() in a subclass to detect gRPC /
    gRPC-Web requests with @ref GrpcDetection and dispatch them to
    @ref GrpcProtocolAdapter::handleGrpcRequest() (see @ref connect_grpc_interop).

    @par Example:
    @code{.py}
ConnectHandler handler();
handler.registerUnary("Greeter", "SayHello",
    auto sub (auto request, hash<auto> metadata) {
        return {"message": "Hello, " + request.name};
    });

# Add to HttpServer
http.setHandler("connect", "", NOTHING, handler);
    @endcode
*/
public class ConnectHandler inherits HttpServer::AbstractHttpRequestHandler {
    private:internal {
        #! the access of this class's trusted code to the server's values of a request of a handler of restricted
        #! code, claimed when the module is initialized (qore#9161); a subclass cannot read it
        static *HttpServer::HttpServerValueAccess server_values = ConnectHandler::claimServerValues();
    }

    private {
        #! Codec registry: codec name -> codec instance
        hash<string, AbstractConnectCodec> m_codecs;
        #! Initial codec registered by the constructor or setDefaultCodec()
        AbstractConnectCodec m_default_codec;
        #! Method registry: "service/method" -> method info
        hash<string, hash<ConnectServerMethodInfo>> m_methods;
        #! Enable debug logging
        bool m_debug = False;
        #! Maximum message size in bytes (0 = no limit)
        int m_max_message_size = CONNECT_DEFAULT_MAX_MESSAGE_SIZE;
        #! The time that an HTTP/3 send may make no progress (see ConnectHelper::sendQuicStreamData())
        timeout m_send_timeout = CONNECT_DEFAULT_SEND_TIMEOUT;
    }

    private:internal {
        #! Maximum cumulative decompressed bytes of compressed frames per streaming body (0 = no limit)
        int m_max_decompressed_body_size = CONNECT_DEFAULT_MAX_DECOMPRESSED_BODY_SIZE;
    }

    #! Create a Connect handler
    /** @param auth optional authenticator (use new AbstractAuthenticator() for no auth)
        @param codec optional initial codec registered in the codec registry (defaults to
        @ref YamlConnectCodec); requests must carry a matching Connect \c Content-Type header
        (requests with a missing or unsupported \c Content-Type are answered with HTTP 415)
    */
    constructor(*HttpServer::AbstractAuthenticator auth, *AbstractConnectCodec codec)
            : HttpServer::AbstractHttpRequestHandler(auth) {
        if (!codec) {
            codec = new YamlConnectCodec();
        }
        m_default_codec = codec;
        m_codecs{codec.name()} = codec;
        registerReflectionService();
    }

    #! Register a unary RPC handler
    /** Handler signature: \c auto \c sub(auto \c request, hash<auto> \c metadata)

        If the handler returns NOTHING, the response is an empty message encoded with the request codec.

        @param service the service name (e.g., \c "Greeter")
        @param method the method name (e.g., \c "SayHello")
        @param handler the handler callback
    */
    registerUnary(string service, string method, code handler) {
        string key = service + "/" + method;
        m_methods{key} = <ConnectServerMethodInfo>{
            "service": service,
            "method": method,
            "path": "/" + service + "/" + method,
            "handler": handler,
            "registered_restricted": SandboxManager::isRestricted(),
            "rpc_type": CONNECT_RPC_UNARY,
        };
    }

    #! Register a server-streaming RPC handler
    /** Handler signature: \c nothing \c sub(auto \c request,
        ConnectServerStream \c stream, hash<auto> \c metadata)

        @param service the service name
        @param method the method name
        @param handler the handler callback
    */
    registerServerStream(string service, string method, code handler) {
        string key = service + "/" + method;
        m_methods{key} = <ConnectServerMethodInfo>{
            "service": service,
            "method": method,
            "path": "/" + service + "/" + method,
            "handler": handler,
            "registered_restricted": SandboxManager::isRestricted(),
            "rpc_type": CONNECT_RPC_SERVER_STREAM,
        };
    }

    #! Register a client-streaming RPC handler
    /** Handler signature: \c auto \c sub(ConnectServerStream \c stream,
        hash<auto> \c metadata)

        @param service the service name
        @param method the method name
        @param handler the handler callback
    */
    registerClientStream(string service, string method, code handler) {
        string key = service + "/" + method;
        m_methods{key} = <ConnectServerMethodInfo>{
            "service": service,
            "method": method,
            "path": "/" + service + "/" + method,
            "handler": handler,
            "registered_restricted": SandboxManager::isRestricted(),
            "rpc_type": CONNECT_RPC_CLIENT_STREAM,
        };
    }

    #! Register a bidirectional streaming RPC handler
    /** Handler signature: \c nothing \c sub(ConnectServerStream \c stream,
        hash<auto> \c metadata)

        @param service the service name
        @param method the method name
        @param handler the handler callback
    */
    registerBidiStream(string service, string method, code handler) {
        string key = service + "/" + method;
        m_methods{key} = <ConnectServerMethodInfo>{
            "service": service,
            "method": method,
            "path": "/" + service + "/" + method,
            "handler": handler,
            "registered_restricted": SandboxManager::isRestricted(),
            "rpc_type": CONNECT_RPC_BIDI,
        };
    }

    #! Register a unary RPC handler with type information
    /** Handler signature: \c auto \c sub(auto \c request, hash<auto> \c metadata)

        @param service the service name (e.g., \c "Greeter")
        @param method the method name (e.g., \c "SayHello")
        @param handler the handler callback
        @param request_type optional request type for reflection
        @param response_type optional response type for reflection
    */
    registerUnary(string service, string method, code handler,
            *AbstractDataProviderType request_type, *AbstractDataProviderType response_type) {
        string key = service + "/" + method;
        m_methods{key} = <ConnectServerMethodInfo>{
            "service": service,
            "method": method,
            "path": "/" + service + "/" + method,
            "handler": handler,
            "registered_restricted": SandboxManager::isRestricted(),
            "rpc_type": CONNECT_RPC_UNARY,
            "request_type": request_type,
            "response_type": response_type,
        };
    }

    #! Register a server-streaming RPC handler with type information
    /** Handler signature: \c nothing \c sub(auto \c request,
        ConnectServerStream \c stream, hash<auto> \c metadata)

        @param service the service name
        @param method the method name
        @param handler the handler callback
        @param request_type optional request type for reflection
        @param response_type optional response type for reflection
    */
    registerServerStream(string service, string method, code handler,
            *AbstractDataProviderType request_type, *AbstractDataProviderType response_type) {
        string key = service + "/" + method;
        m_methods{key} = <ConnectServerMethodInfo>{
            "service": service,
            "method": method,
            "path": "/" + service + "/" + method,
            "handler": handler,
            "registered_restricted": SandboxManager::isRestricted(),
            "rpc_type": CONNECT_RPC_SERVER_STREAM,
            "request_type": request_type,
            "response_type": response_type,
        };
    }

    #! Register a client-streaming RPC handler with type information
    /** Handler signature: \c auto \c sub(ConnectServerStream \c stream,
        hash<auto> \c metadata)

        @param service the service name
        @param method the method name
        @param handler the handler callback
        @param request_type optional request type for reflection
        @param response_type optional response type for reflection
    */
    registerClientStream(string service, string method, code handler,
            *AbstractDataProviderType request_type, *AbstractDataProviderType response_type) {
        string key = service + "/" + method;
        m_methods{key} = <ConnectServerMethodInfo>{
            "service": service,
            "method": method,
            "path": "/" + service + "/" + method,
            "handler": handler,
            "registered_restricted": SandboxManager::isRestricted(),
            "rpc_type": CONNECT_RPC_CLIENT_STREAM,
            "request_type": request_type,
            "response_type": response_type,
        };
    }

    #! Register a bidirectional streaming RPC handler with type information
    /** Handler signature: \c nothing \c sub(ConnectServerStream \c stream,
        hash<auto> \c metadata)

        @param service the service name
        @param method the method name
        @param handler the handler callback
        @param request_type optional request type for reflection
        @param response_type optional response type for reflection
    */
    registerBidiStream(string service, string method, code handler,
            *AbstractDataProviderType request_type, *AbstractDataProviderType response_type) {
        string key = service + "/" + method;
        m_methods{key} = <ConnectServerMethodInfo>{
            "service": service,
            "method": method,
            "path": "/" + service + "/" + method,
            "handler": handler,
            "registered_restricted": SandboxManager::isRestricted(),
            "rpc_type": CONNECT_RPC_BIDI,
            "request_type": request_type,
            "response_type": response_type,
        };
    }

    #! Register a datagram fire-and-forget RPC handler
    /** Handler signature: \c nothing \c sub(auto \c message, hash<auto> \c metadata)

        Fire-and-forget: client sends a single unreliable datagram message;
        no response is expected.

        @par Example:
        @code{.py}
handler.registerDatagramFireAndForget("Telemetry", "Report",
    sub (auto message, hash<auto> metadata) {
        logger.info("received telemetry: cpu=%y mem=%y",
            message.cpu, message.mem);
    });
        @endcode

        @param service the service name
        @param method the method name
        @param handler the handler callback
    */
    registerDatagramFireAndForget(string service, string method, code handler) {
        string key = service + "/" + method;
        m_methods{key} = <ConnectServerMethodInfo>{
            "service": service,
            "method": method,
            "path": "/" + service + "/" + method,
            "handler": handler,
            "registered_restricted": SandboxManager::isRestricted(),
            "rpc_type": CONNECT_RPC_DATAGRAM_FIRE_AND_FORGET,
        };
    }

    #! Register a datagram fire-and-forget RPC handler with type information
    /** Handler signature: \c nothing \c sub(auto \c message, hash<auto> \c metadata)

        @param service the service name
        @param method the method name
        @param handler the handler callback
        @param request_type optional request type for reflection
    */
    registerDatagramFireAndForget(string service, string method, code handler,
            *AbstractDataProviderType request_type) {
        string key = service + "/" + method;
        m_methods{key} = <ConnectServerMethodInfo>{
            "service": service,
            "method": method,
            "path": "/" + service + "/" + method,
            "handler": handler,
            "registered_restricted": SandboxManager::isRestricted(),
            "rpc_type": CONNECT_RPC_DATAGRAM_FIRE_AND_FORGET,
            "request_type": request_type,
        };
    }

    #! Register a bidirectional datagram RPC handler
    /** Handler signature: \c nothing \c sub(ConnectServerDatagramStream \c stream,
        hash<auto> \c metadata)

        Bidirectional datagrams: both client and server exchange unreliable
        messages until the anchor stream is closed.

        @par Example:
        @code{.py}
handler.registerDatagramBidi("Sensor", "Exchange",
    sub (ConnectServerDatagramStream stream, hash<auto> metadata) {
        while (exists (*auto msg = stream.read(30s))) {
            # Echo each message back to the client
            stream.send({"echo": msg});
        }
    });
        @endcode

        @param service the service name
        @param method the method name
        @param handler the handler callback
    */
    registerDatagramBidi(string service, string method, code handler) {
        string key = service + "/" + method;
        m_methods{key} = <ConnectServerMethodInfo>{
            "service": service,
            "method": method,
            "path": "/" + service + "/" + method,
            "handler": handler,
            "registered_restricted": SandboxManager::isRestricted(),
            "rpc_type": CONNECT_RPC_DATAGRAM_BIDI,
        };
    }

    #! Register a bidirectional datagram RPC handler with type information
    /** Handler signature: \c nothing \c sub(ConnectServerDatagramStream \c stream,
        hash<auto> \c metadata)

        @param service the service name
        @param method the method name
        @param handler the handler callback
        @param request_type optional request type for reflection
        @param response_type optional response type for reflection
    */
    registerDatagramBidi(string service, string method, code handler,
            *AbstractDataProviderType request_type, *AbstractDataProviderType response_type) {
        string key = service + "/" + method;
        m_methods{key} = <ConnectServerMethodInfo>{
            "service": service,
            "method": method,
            "path": "/" + service + "/" + method,
            "handler": handler,
            "registered_restricted": SandboxManager::isRestricted(),
            "rpc_type": CONNECT_RPC_DATAGRAM_BIDI,
            "request_type": request_type,
            "response_type": response_type,
        };
    }

    #! Returns the method registry (for reflection service access)
    /** @return the method registry hash
    */
    hash<string, hash<ConnectServerMethodInfo>> getMethodRegistry() {
        return m_methods;
    }

    #! Add a codec to the registry
    /** @param codec the codec to add
    */
    addCodec(AbstractConnectCodec codec) {
        m_codecs{codec.name()} = codec;
    }

    #! Register a codec and record it as the handler's default codec
    /** Registers \a codec in the handler's codec registry if not already present.

        @note Since %Connect 1.26, @ref handleRequest() selects the codec solely from the request's
        \c Content-Type header and answers requests with a missing or unsupported \c Content-Type
        with HTTP 415 rather than falling back to the default codec; this method is retained for API
        compatibility and ensures \a codec is registered.

        @param codec the codec to register
    */
    setDefaultCodec(AbstractConnectCodec codec) {
        m_default_codec = codec;
        if (!m_codecs{codec.name()}) {
            m_codecs{codec.name()} = codec;
        }
    }

    #! Enable or disable debug logging
    /** @param dbg True to enable debug logging
    */
    setDebug(bool dbg = True) {
        m_debug = dbg;
    }

    #! Set the maximum message size
    /** @param size maximum message size in bytes; 0 means no limit
    */
    setMaxMessageSize(int size) {
        m_max_message_size = size;
    }

    #! Checks a message of a client as this handler does before it deserializes one
    /** This method only calls @ref checkMessage(), which is the one to reimplement.  Code that receives messages for
        this handler in another protocol, such as @ref GrpcProtocolAdapter, calls this method before it deserializes
        them.

        @param data the message after any decompression
        @param codec the name of the codec

        @throw any exception of @ref checkMessage() for a message that the handler refuses

        @since Connect 1.14
    */
    nothing checkClientMessage(binary data, string codec) {
        checkMessage(data, codec);
    }

    #! Called with each message of a client before it is deserialized
    /** Reimplement this method to refuse a message for its content.  An exception is answered like a message that
        cannot be deserialized.  This method accepts every message.

        It is called for the messages of all types of calls:
        - a message of a unary or streaming call in the Connect protocol
        - a message in a datagram: if the call has no answer, a refused one is ignored, and the client is not told; in a
          bidirectional exchange the exception is raised in @ref ConnectServerDatagramStream::read(), and the exchange
          can go on
        - the message of a gRPC or gRPC-Web call that @ref GrpcProtocolAdapter answers for this handler, which gives an
          exception as \c grpc-status 3 (\c INVALID_ARGUMENT)

        The size of a message is checked before; see @ref setMaxMessageSize().  Records that end a stream, and error
        datagrams, are not given to this method.

        @param data the message after any decompression
        @param codec the name of the codec (\c "yaml", \c "json", \c "cbor" or \c "proto", or that of another codec)

        @since Connect 1.14
    */
    private nothing checkMessage(binary data, string codec) {
    }

    #! Get the maximum message size
    /** @return the maximum message size in bytes; 0 means no limit
    */
    int getMaxMessageSize() {
        return m_max_message_size;
    }

    #! Set the maximum cumulative decompressed bytes of compressed frames in a streaming request body
    /** Uncompressed frames are not counted toward this limit.

        @param size maximum cumulative decompressed bytes; 0 means no limit; default is
        @ref CONNECT_DEFAULT_MAX_DECOMPRESSED_BODY_SIZE (64 MiB)

        @since Connect 1.14
    */
    setMaxDecompressedBodySize(int size) {
        m_max_decompressed_body_size = size;
    }

    #! Get the maximum cumulative decompressed bytes of compressed frames in a streaming request body
    /** @return the limit in bytes; 0 means no limit

        @since Connect 1.14
    */
    int getMaxDecompressedBodySize() {
        return m_max_decompressed_body_size;
    }

    #! Sets the maximum time that a send on an HTTP/2 or HTTP/3 stream may wait with the client taking no data
    /** A server-streaming response whose send buffer fills up waits for the peer's flow-control window (HTTP/2) or
        stream send buffer (HTTP/3); if the send makes no progress for this time, it fails with
        \c STREAM-SEND-TIMEOUT and its stream is reset (HTTP/2) or cancelled (HTTP/3), so that a client that takes no
        data cannot hold the handler's thread (see ConnectHelper::sendHttp2StreamData(),
        ConnectHelper::sendQuicStreamData(), qoretechnologies/qore#7282, qoretechnologies/qore#9504).

        @param send_timeout the time; a value less than or equal to zero removes the send-timeout bound — on a
        listener whose \c stream_send_min_rate is also 0, a blocked HTTP/2 or HTTP/3 send can wait indefinitely if the
        client stops granting flow-control credit or acknowledging data; the default is
        @ref CONNECT_DEFAULT_SEND_TIMEOUT

        @since Connect 1.3
    */
    setSendTimeout(timeout send_timeout) {
        m_send_timeout = send_timeout;
    }

    #! Returns the maximum time that a send on an HTTP/2 or HTTP/3 stream may wait with the client taking no data
    /** @since Connect 1.3
    */
    timeout getSendTimeout() {
        return m_send_timeout;
    }

    #! Returns the minimum rate in bytes per second of the sends of a request while their data waits for the client
    /** The rate of the listener of the request (its \c stream_send_min_rate option; see
        @ref HttpServer::HttpListenerOptionInfo::stream_send_min_rate "HttpListenerOptionInfo::stream_send_min_rate"),
        which applies to the connection, across all its streams, on HTTP/2 and HTTP/3 (see @ref connect_send_min_rate,
        qoretechnologies/qore#7280)

        The streams of the handler's responses get the rate of the server's context of the request, which the trusted
        code of this class reads with @ref HttpServer::HttpServerValueAccess "HttpServerValueAccess": a change that the
        code of a handler of restricted code makes in its own context does not change it.

        @param cx the context of the request

        @return the minimum rate in bytes per second; 0 if there is none

        @since Connect 1.6
    */
    static int getSendMinRate(hash<auto> cx) {
        return cx."header-info".stream_send_min_rate ?? HttpServer::DefaultStreamSendMinRate;
    }

    #! Returns the window of the minimum rate of the sends of a request
    /** @param cx the context of the request

        @return the window of the listener of the request (its \c stream_send_min_rate_window option)

        @since Connect 1.6
    */
    static date getSendMinRateWindow(hash<auto> cx) {
        return cx."header-info".stream_send_min_rate_window ?? CONNECT_DEFAULT_SEND_MIN_RATE_WINDOW;
    }

    #! returns the access to the server's values of the requests of handlers of restricted code; none if it cannot be
    #! claimed (fails closed: such a handler then gets no code of the server's I/O)
    private:internal static *HttpServer::HttpServerValueAccess claimServerValues() {
        try {
            return HttpServer::HttpServerValueAccess::claim();
        } catch (hash<ExceptionInfo> ex) {
        }
    }

    #! Returns the server's header information of the request, with the code of its I/O (\c io_wake,
    #! \c send_stream_data)
    /** The context of a handler of restricted code has none of the server's code (see
        @ref HttpServer::HttpServerValueAccess "HttpServerValueAccess"; qore#9161): this class's trusted code gets it
    */
    private:internal hash<auto> getServerInfo(hash<auto> cx) {
        return getServerContext(cx)."header-info" ?? {};
    }

    #! Returns the server's context of the request: the context of a handler of restricted code has none of the
    #! server's objects and code, and its values may have been changed by the handler's code (qore#9161)
    private:internal hash<auto> getServerContext(hash<auto> cx) {
        return server_values ? server_values.getContext(self, cx) : cx;
    }

    #! HttpServer handler entry point
    /** Routes the request based on URL path and Content-Type, then dispatches
        to the appropriate registered handler.

        @param listener the HTTP listener interface
        @param s the client socket
        @param cx the connection context hash
        @param hdr the HTTP request headers
        @param body the request body

        @return an HttpResponseInfo hash
    */
    hash<HttpResponseInfo> handleRequest(HttpListenerInterface listener, Socket s,
            hash<auto> cx, hash<auto> hdr, *data body) {
        @debug {
            if (m_debug && SandboxManager::isTerminalIoAllowed()) {
                # the query of the request target can carry a credential (qore#9180)
                stdout.printf("ConnectHandler::handleRequest() method=%y path=%y ct=%y body_size=%d\n",
                    hdr.method, cx.masked_path ?? http_mask_url(hdr.path ?? ""), http_get_field(hdr, "content-type"),
                    body.size());
            }
        }

        # Only POST is valid for Connect RPC
        if (hdr.method != "POST") {
            hash<HttpResponseInfo> response = makeErrorResponse(405, CONNECT_ERROR_UNIMPLEMENTED,
                sprintf("method %y not allowed; POST required", hdr.method));
            response.hdr.Allow = "POST";
            return response;
        }

        # Extract service/method from path
        string path = hdr.path;
        # Remove query string if present
        int qpos = path.find("?");
        if (qpos >= 0) {
            path = path.substr(0, qpos);
        }
        # The path as given in the request, for the text of an error
        string request_path = path;
        # Remove leading slash
        if (path[0] == "/") {
            path = path.substr(1);
        }
        # Split into service/method
        int slash = path.find("/");
        if (slash < 0) {
            return makeErrorResponse(404, CONNECT_ERROR_UNIMPLEMENTED,
                sprintf("invalid path: %y; expected /{service}/{method}", mask_diagnostic_url(request_path)));
        }
        string service = path.substr(0, slash);
        string method_name = path.substr(slash + 1);
        # Remove any trailing slashes or path components after the method
        int slash2 = method_name.find("/");
        if (slash2 >= 0) {
            method_name = method_name.substr(0, slash2);
        }

        string handler_key = service + "/" + method_name;
        *hash<ConnectServerMethodInfo> method_info = m_methods{handler_key};
        if (!method_info) {
            return makeErrorResponse(404, CONNECT_ERROR_UNIMPLEMENTED,
                sprintf("unknown method: %s/%s", service, method_name));
        }

        # Parse Content-Type to determine codec and streaming mode
        string content_type = http_get_field(hdr, "content-type") ?? "";
        *hash<auto> ct_info = ConnectHelper::parseContentType(content_type);
        if (!ct_info) {
            return <HttpResponseInfo>{
                "code": 415,
                "body": content_type.val()
                    ? sprintf("unsupported content type: %y", content_type)
                    : "missing Content-Type header",
                "hdr": {"Content-Type": "text/plain"},
            };
        }

        # Resolve codec
        *AbstractConnectCodec codec = m_codecs{ct_info.codec_name};
        if (!codec) {
            return <HttpResponseInfo>{
                "code": 415,
                "body": sprintf("unsupported codec: %y", ct_info.codec_name),
                "hdr": {"Content-Type": "text/plain"},
            };
        }

        # Determine if request is streaming or datagram based on content type
        bool streaming = ct_info.streaming;
        bool datagram = ct_info.datagram ?? False;

        bool restricted = ConnectHandler::methodIsRestricted(method_info);
        # the socket of the request of a method of restricted code starts or sends no response while the server has a
        # response filter, as for a handler of restricted code: a unary call returns its response, which the filter
        # sees; a streaming or datagram call, whose response the method sends itself, is refused then with an error
        # response, which the filter sees (qore#9253)
        if (restricted && ConnectHandler::restrictResponseSends(s, cx) && (streaming || datagram)) {
            return makeErrorResponse(503, CONNECT_ERROR_UNAVAILABLE, sprintf("method %s/%s: the server has a "
                "response filter, which a streaming or datagram call of a method of restricted code cannot pass",
                method_info.service, method_info.method));
        }

        # Extract metadata from request headers: restricted code gets them without the credentials of the request
        # (qore#7303)
        hash<auto> metadata = extractMetadata(
            (restricted || filtersRequestsFor())
                ? withholdCredentialsForDispatch(cx, hdr).hdr
                : hdr);

        # Parse deadline from Connect-Timeout-Ms
        *date deadline;
        *string timeout_str = http_get_field(hdr, ConnectTimeoutHeader);
        if (timeout_str.val()) {
            deadline = now_us() + milliseconds(int(timeout_str));
        }

        # Dispatch based on RPC type and streaming/datagram mode
        try {
            if (datagram) {
                # Datagram request — requires HTTP/3
                bool http3 = cx."header-info".http3 ?? False;
                if (!http3) {
                    return makeErrorResponse(400, CONNECT_ERROR_INVALID_ARGUMENT,
                        "datagram RPC requires HTTP/3 (QUIC)");
                }
                switch (method_info.rpc_type) {
                    case CONNECT_RPC_DATAGRAM_FIRE_AND_FORGET:
                        return handleDatagramFireAndForget(s, cx, hdr, body, method_info,
                            codec, metadata);
                    case CONNECT_RPC_DATAGRAM_BIDI:
                        return handleDatagramBidi(s, cx, hdr, body, method_info,
                            codec, metadata);
                    default:
                        return makeErrorResponse(400, CONNECT_ERROR_INVALID_ARGUMENT,
                            sprintf("method %s/%s does not support datagram RPC",
                                method_info.service, method_info.method));
                }
            }
            if (!streaming) {
                # Unary request (plain HTTP POST)
                return handleUnary(s, cx, hdr, body, method_info, codec, metadata, deadline);
            }
            # Streaming request: only a stream of HTTP/2 or HTTP/3 can carry the answer of a streaming method, so the
            # method does not run for a request over another protocol
            if ((method_info.rpc_type == CONNECT_RPC_SERVER_STREAM || method_info.rpc_type == CONNECT_RPC_CLIENT_STREAM
                    || method_info.rpc_type == CONNECT_RPC_BIDI)
                    && !cx."header-info".http2 && !cx."header-info".http3) {
                return makeErrorResponse(400, CONNECT_ERROR_INVALID_ARGUMENT,
                    "streaming RPC requires HTTP/2 or HTTP/3");
            }
            switch (method_info.rpc_type) {
                case CONNECT_RPC_SERVER_STREAM:
                    return handleServerStream(s, cx, hdr, body, method_info, codec, metadata,
                        deadline);
                case CONNECT_RPC_CLIENT_STREAM:
                    return handleClientStream(s, cx, hdr, body, method_info, codec, metadata,
                        deadline);
                case CONNECT_RPC_BIDI:
                    return handleBidiStream(s, cx, hdr, body, method_info, codec, metadata,
                        deadline);
                default:
                    # Unary via streaming content type is allowed
                    return handleUnary(s, cx, hdr, body, method_info, codec, metadata, deadline);
            }
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "THREAD-CANCELLED" || ex.err == "PROGRAM-INTERRUPTED") {
                rethrow;
            }
            return makeErrorResponse(500, CONNECT_ERROR_INTERNAL,
                sprintf("%s: %s", ex.err, ex.desc));
        }
    }

    #! Handle a unary RPC request
    private hash<HttpResponseInfo> handleUnary(Socket s, hash<auto> cx, hash<auto> hdr,
            *data body, hash<ConnectServerMethodInfo> method_info,
            AbstractConnectCodec codec, hash<auto> metadata, *date deadline) {
        # Deserialize request body
        auto request;
        if (body) {
            binary body_bin;
            if (body.typeCode() == NT_BINARY) {
                body_bin = body;
            } else {
                body_bin = binary(body);
            }
            if (body_bin.size() > 0) {
                if (m_max_message_size > 0 && body_bin.size() > m_max_message_size) {
                    return makeErrorResponse(413, CONNECT_ERROR_RESOURCE_EXHAUSTED,
                        sprintf("request body size %d exceeds maximum %d bytes",
                            body_bin.size(), m_max_message_size));
                }
                try {
                    checkMessage(body_bin, codec.name());
                    request = codec.deserialize(body_bin);
                } catch (hash<ExceptionInfo> ex) {
                    if (ex.err == "THREAD-CANCELLED" || ex.err == "PROGRAM-INTERRUPTED") {
                        rethrow;
                    }
                    return makeErrorResponse(400, CONNECT_ERROR_INVALID_ARGUMENT,
                        sprintf("%s: %s", ex.err, ex.desc));
                }
            }
        }

        # Call handler
        auto response;
        try {
            response = method_info.handler(request, metadata);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "THREAD-CANCELLED" || ex.err == "PROGRAM-INTERRUPTED") {
                rethrow;
            }
            return makeErrorResponse(500, CONNECT_ERROR_INTERNAL,
                sprintf("%s: %s", ex.err, ex.desc));
        }

        # Check deadline after handler returns
        if (deadline && now_us() > deadline) {
            return makeErrorResponse(ConnectError::httpStatusForError(CONNECT_ERROR_DEADLINE_EXCEEDED),
                CONNECT_ERROR_DEADLINE_EXCEEDED, "deadline exceeded");
        }

        # Serialize response
        binary response_body = codec.serialize(response ?? {});
        return <HttpResponseInfo>{
            "code": 200,
            # HttpServer changes an empty binary body to 204. Keep 200 for a zero-byte protobuf message.
            "body": response_body.size() ? response_body : new BinaryInputStream(response_body),
            "hdr": {
                "Content-Type": ConnectContentTypePrefix + codec.name(),
            },
        };
    }

    #! Handle a server-streaming RPC request
    private hash<HttpResponseInfo> handleServerStream(Socket s, hash<auto> cx,
            hash<auto> hdr, *data body, hash<ConnectServerMethodInfo> method_info,
            AbstractConnectCodec codec, hash<auto> metadata, *date deadline) {
        # Determine transport
        bool http3 = cx."header-info".http3 ?? False;
        int stream_id = cx."header-info".stream_id ?? 0;
        *int session_id = cx."header-info".session_id;

        # Negotiate compression
        # list fields: the values of several field lines are joined (RFC 9110 section 5.3)
        *string recv_encoding = http_get_list_field(hdr, ConnectContentEncodingHeader);
        if (recv_encoding && !ConnectCompression::isSupported(recv_encoding)) {
            return makeErrorResponse(400, CONNECT_ERROR_INVALID_ARGUMENT,
                sprintf("unsupported connect-content-encoding: %y", recv_encoding));
        }
        *string send_encoding =
            ConnectCompression::negotiateEncoding(http_get_list_field(hdr, ConnectAcceptEncodingHeader));

        # Deserialize request from streaming frames
        auto request;
        if (body) {
            binary body_bin;
            if (body.typeCode() == NT_BINARY) {
                body_bin = body;
            } else {
                body_bin = binary(body);
            }
            if (body_bin) {
                try {
                    hash<ConnectFrameInfo> frame = unframeServerStreamRequest(method_info, body_bin);
                    if (!(frame.flags & CONNECT_FLAG_END_STREAM)) {
                        binary frame_data = frame.data;
                        if ((frame.flags & CONNECT_FLAG_COMPRESSED) && recv_encoding) {
                            int frame_limit = m_max_message_size;
                            if (m_max_decompressed_body_size > 0
                                    && (frame_limit <= 0 || m_max_decompressed_body_size < frame_limit)) {
                                frame_limit = m_max_decompressed_body_size;
                            }
                            frame_data = ConnectCompression::decompress(frame_data,
                                recv_encoding, frame_limit);
                        }
                        checkMessage(frame_data, codec.name());
                        request = codec.deserialize(frame_data);
                    }
                } catch (hash<ExceptionInfo> ex) {
                    if (ex.err == "THREAD-CANCELLED" || ex.err == "PROGRAM-INTERRUPTED") {
                        rethrow;
                    }
                    if (ex.err == "CONNECT-MESSAGE-SIZE-ERROR") {
                        return makeErrorResponse(413, CONNECT_ERROR_RESOURCE_EXHAUSTED,
                            sprintf("%s: %s", ex.err, ex.desc));
                    }
                    return makeErrorResponse(400, CONNECT_ERROR_INVALID_ARGUMENT,
                        sprintf("%s: %s", ex.err, ex.desc));
                }
            }
        }

        # Create server stream for handler to write responses.  Forward
        # io_wake (from HttpServer's async-controller bridge) so the stream
        # can use the *Async Socket methods without a handler-thread flush.
        # the server's values of the request: the code of its I/O, the minimum rate of its listener and its logger,
        # which the context of a handler of restricted code does not have, or may have changed (qore#9161,
        # qoretechnologies/qore#7280)
        hash<auto> server_cx = getServerContext(cx);
        *code<nothing()> io_wake = server_cx."header-info".io_wake;
        ConnectServerStream stream(s, codec, stream_id, http3, session_id, (),
            m_max_message_size, send_encoding, recv_encoding, io_wake, m_send_timeout,
            ConnectHandler::getSendMinRate(server_cx), ConnectHandler::getSendMinRateWindow(server_cx),
            ConnectPriv::ConnectStreamRateSender::getWarningCallback(server_cx.logger));

        *hash<ConnectErrorInfo> error;
        # set if the stream of the response failed: nothing more can be sent on it (qoretechnologies/qore#7282)
        bool stream_failed;
        try {
            method_info.handler(request, stream, metadata);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "THREAD-CANCELLED" || ex.err == "PROGRAM-INTERRUPTED") {
                rethrow;
            }
            stream_failed = isStreamFailure(ex);
            error = <ConnectErrorInfo>{
                "code": CONNECT_ERROR_INTERNAL,
                "message": sprintf("%s: %s", ex.err, ex.desc),
            };
        }

        # Check deadline
        if (!error && deadline && now_us() > deadline) {
            error = <ConnectErrorInfo>{
                "code": CONNECT_ERROR_DEADLINE_EXCEEDED,
                "message": "deadline exceeded",
            };
        }

        bool is_multiplexed = http3 || (cx."header-info".http2 ?? False);
        # a stream that failed (the client took no data within the send timeout, or reset or closed it) is not
        # answered again: the server would try to send an error response on it (qoretechnologies/qore#7282)
        if (stream_failed) {
            return <HttpResponseInfo>{
                "reply_sent": True,
                "streaming": is_multiplexed,
            };
        }
        try {
            # Ensure response headers are sent
            stream.ensureHeadersSent();

            # Send EndStreamResponse frame
            binary end_frame = ConnectHelper::frameEndStream(
                stream.getTrailingMetadata().size() > 0 ? stream.getTrailingMetadata() : NOTHING,
                error);
            # bounded on HTTP/3 by the time without progress (qoretechnologies/qore#7282), and on both by the minimum
            # rate of the connection, on HTTP/2 also after the handler has returned (qoretechnologies/qore#7280)
            stream.sendFrame(end_frame, True);
        } catch (hash<ExceptionInfo> ex) {
            # the stream failed while the end of the response was sent: see above
            if (!isStreamFailure(ex)) {
                rethrow;
            }
        }
        return <HttpResponseInfo>{
            "reply_sent": True,
            "streaming": is_multiplexed,
        };
    }

    #! Returns the first record of the body of a request of a server-streaming method, which has one message
    /** @param method_info the method, for the text of an error
        @param body the body of the request, not empty

        @return the record with the message, or the record that ends the stream if there is no message

        @throw CONNECT-FRAMING-ERROR a record is not complete, or the body has more data after the message than the
        record that ends the stream
        @throw CONNECT-MESSAGE-SIZE-ERROR a record is larger than the maximum message size
    */
    private:internal hash<ConnectFrameInfo> unframeServerStreamRequest(hash<ConnectServerMethodInfo> method_info,
            binary body) {
        hash<ConnectFrameInfo> rv = ConnectHelper::unframeMessage(body, m_max_message_size);
        hash<ConnectFrameInfo> last = rv;
        int size = 5 + rv.data.size();
        if (!(rv.flags & CONNECT_FLAG_END_STREAM) && size < body.size()) {
            last = ConnectHelper::unframeMessage(body.substr(size), m_max_message_size);
            size += 5 + last.data.size();
            if (!(last.flags & CONNECT_FLAG_END_STREAM)) {
                throw "CONNECT-FRAMING-ERROR", sprintf("method %s/%s: the request of a server-streaming method has "
                    "more than one message", method_info.service, method_info.method);
            }
        }
        if (size < body.size()) {
            throw "CONNECT-FRAMING-ERROR", sprintf("method %s/%s: the request has %d bytes after the end of its "
                "stream", method_info.service, method_info.method, body.size() - size);
        }
        return rv;
    }

    #! Returns @ref True "True" if the exception means that the stream of the response failed, so that nothing more can
    #! be sent on it (qoretechnologies/qore#7282)
    private static bool isStreamFailure(hash<ExceptionInfo> ex) {
        return ex.err == "STREAM-SEND-TIMEOUT" || AsyncSocketIo::AbstractStreamContext::isStreamEndError(ex);
    }

    #! Handle a client-streaming RPC request
    private hash<HttpResponseInfo> handleClientStream(Socket s, hash<auto> cx,
            hash<auto> hdr, *data body, hash<ConnectServerMethodInfo> method_info,
            AbstractConnectCodec codec, hash<auto> metadata, *date deadline) {
        # Determine transport
        bool http3 = cx."header-info".http3 ?? False;
        int stream_id = cx."header-info".stream_id ?? 0;
        *int session_id = cx."header-info".session_id;

        # Negotiate compression
        # list fields: the values of several field lines are joined (RFC 9110 section 5.3)
        *string recv_encoding = http_get_list_field(hdr, ConnectContentEncodingHeader);
        if (recv_encoding && !ConnectCompression::isSupported(recv_encoding)) {
            return makeErrorResponse(400, CONNECT_ERROR_INVALID_ARGUMENT,
                sprintf("unsupported connect-content-encoding: %y", recv_encoding));
        }
        *string send_encoding =
            ConnectCompression::negotiateEncoding(http_get_list_field(hdr, ConnectAcceptEncodingHeader));

        # Parse all client messages from the buffered body
        list<auto> messages;
        try {
            messages = getStreamMessages(method_info, body, codec, recv_encoding);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "THREAD-CANCELLED" || ex.err == "PROGRAM-INTERRUPTED") {
                rethrow;
            }
            if (ex.err == "CONNECT-MESSAGE-SIZE-ERROR") {
                return makeErrorResponse(413, CONNECT_ERROR_RESOURCE_EXHAUSTED,
                    sprintf("%s: %s", ex.err, ex.desc));
            }
            return makeErrorResponse(400, CONNECT_ERROR_INVALID_ARGUMENT,
                sprintf("%s: %s", ex.err, ex.desc));
        }

        # Create server stream with pre-parsed messages
        # the server's values of the request: the code of its I/O, the minimum rate of its listener and its logger,
        # which the context of a handler of restricted code does not have, or may have changed (qore#9161,
        # qoretechnologies/qore#7280)
        hash<auto> server_cx = getServerContext(cx);
        *code<nothing()> io_wake = server_cx."header-info".io_wake;
        ConnectServerStream stream(s, codec, stream_id, http3, session_id, messages,
            m_max_message_size, send_encoding, recv_encoding, io_wake, m_send_timeout,
            ConnectHandler::getSendMinRate(server_cx), ConnectHandler::getSendMinRateWindow(server_cx),
            ConnectPriv::ConnectStreamRateSender::getWarningCallback(server_cx.logger));

        auto response;
        *hash<ConnectErrorInfo> error;
        # set if the stream of the response failed: nothing more can be sent on it (qoretechnologies/qore#7282)
        bool stream_failed;
        try {
            response = method_info.handler(stream, metadata);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "THREAD-CANCELLED" || ex.err == "PROGRAM-INTERRUPTED") {
                rethrow;
            }
            stream_failed = isStreamFailure(ex);
            error = <ConnectErrorInfo>{
                "code": CONNECT_ERROR_INTERNAL,
                "message": sprintf("%s: %s", ex.err, ex.desc),
            };
        }

        # Check deadline
        if (!error && deadline && now_us() > deadline) {
            error = <ConnectErrorInfo>{
                "code": CONNECT_ERROR_DEADLINE_EXCEEDED,
                "message": "deadline exceeded",
            };
        }

        bool is_multiplexed = http3 || (cx."header-info".http2 ?? False);
        # a stream that failed (the client took no data within the send timeout, or reset or closed it) is not
        # answered again: the server would try to send an error response on it (qoretechnologies/qore#7282)
        if (stream_failed) {
            return <HttpResponseInfo>{
                "reply_sent": True,
                "streaming": is_multiplexed,
            };
        }
        try {
            # Ensure headers sent
            stream.ensureHeadersSent();

            if (!error && exists response) {
                # Send the response as a framed message
                binary encoded = codec.serialize(response);
                binary framed = ConnectHelper::frameMessage(encoded);
                stream.sendFrame(framed);
            }

            # Send EndStreamResponse
            binary end_frame = ConnectHelper::frameEndStream(
                stream.getTrailingMetadata().size() > 0 ? stream.getTrailingMetadata() : NOTHING,
                error);
            # bounded on HTTP/3 by the time without progress (qoretechnologies/qore#7282), and on both by the minimum
            # rate of the connection, on HTTP/2 also after the handler has returned (qoretechnologies/qore#7280)
            stream.sendFrame(end_frame, True);
        } catch (hash<ExceptionInfo> ex) {
            # the stream failed while the end of the response was sent: see above
            if (!isStreamFailure(ex)) {
                rethrow;
            }
        }
        return <HttpResponseInfo>{
            "reply_sent": True,
            "streaming": is_multiplexed,
        };
    }

    #! Handle a bidirectional-streaming RPC request
    private hash<HttpResponseInfo> handleBidiStream(Socket s, hash<auto> cx,
            hash<auto> hdr, *data body, hash<ConnectServerMethodInfo> method_info,
            AbstractConnectCodec codec, hash<auto> metadata, *date deadline) {
        # Determine transport
        bool http3 = cx."header-info".http3 ?? False;
        int stream_id = cx."header-info".stream_id ?? 0;
        *int session_id = cx."header-info".session_id;

        # Negotiate compression
        # list fields: the values of several field lines are joined (RFC 9110 section 5.3)
        *string recv_encoding = http_get_list_field(hdr, ConnectContentEncodingHeader);
        if (recv_encoding && !ConnectCompression::isSupported(recv_encoding)) {
            return makeErrorResponse(400, CONNECT_ERROR_INVALID_ARGUMENT,
                sprintf("unsupported connect-content-encoding: %y", recv_encoding));
        }
        *string send_encoding =
            ConnectCompression::negotiateEncoding(http_get_list_field(hdr, ConnectAcceptEncodingHeader));

        # Parse all client messages from the buffered body
        list<auto> messages;
        try {
            messages = getStreamMessages(method_info, body, codec, recv_encoding);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "THREAD-CANCELLED" || ex.err == "PROGRAM-INTERRUPTED") {
                rethrow;
            }
            if (ex.err == "CONNECT-MESSAGE-SIZE-ERROR") {
                return makeErrorResponse(413, CONNECT_ERROR_RESOURCE_EXHAUSTED,
                    sprintf("%s: %s", ex.err, ex.desc));
            }
            return makeErrorResponse(400, CONNECT_ERROR_INVALID_ARGUMENT,
                sprintf("%s: %s", ex.err, ex.desc));
        }

        # Create server stream with pre-parsed messages
        # the server's values of the request: the code of its I/O, the minimum rate of its listener and its logger,
        # which the context of a handler of restricted code does not have, or may have changed (qore#9161,
        # qoretechnologies/qore#7280)
        hash<auto> server_cx = getServerContext(cx);
        *code<nothing()> io_wake = server_cx."header-info".io_wake;
        ConnectServerStream stream(s, codec, stream_id, http3, session_id, messages,
            m_max_message_size, send_encoding, recv_encoding, io_wake, m_send_timeout,
            ConnectHandler::getSendMinRate(server_cx), ConnectHandler::getSendMinRateWindow(server_cx),
            ConnectPriv::ConnectStreamRateSender::getWarningCallback(server_cx.logger));

        *hash<ConnectErrorInfo> error;
        # set if the stream of the response failed: nothing more can be sent on it (qoretechnologies/qore#7282)
        bool stream_failed;
        try {
            method_info.handler(stream, metadata);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "THREAD-CANCELLED" || ex.err == "PROGRAM-INTERRUPTED") {
                rethrow;
            }
            stream_failed = isStreamFailure(ex);
            error = <ConnectErrorInfo>{
                "code": CONNECT_ERROR_INTERNAL,
                "message": sprintf("%s: %s", ex.err, ex.desc),
            };
        }

        # Check deadline
        if (!error && deadline && now_us() > deadline) {
            error = <ConnectErrorInfo>{
                "code": CONNECT_ERROR_DEADLINE_EXCEEDED,
                "message": "deadline exceeded",
            };
        }

        bool is_multiplexed = http3 || (cx."header-info".http2 ?? False);
        # a stream that failed (the client took no data within the send timeout, or reset or closed it) is not
        # answered again: the server would try to send an error response on it (qoretechnologies/qore#7282)
        if (stream_failed) {
            return <HttpResponseInfo>{
                "reply_sent": True,
                "streaming": is_multiplexed,
            };
        }
        try {
            # Ensure headers sent
            stream.ensureHeadersSent();

            # Send EndStreamResponse
            binary end_frame = ConnectHelper::frameEndStream(
                stream.getTrailingMetadata().size() > 0 ? stream.getTrailingMetadata() : NOTHING,
                error);
            # bounded on HTTP/3 by the time without progress (qoretechnologies/qore#7282), and on both by the minimum
            # rate of the connection, on HTTP/2 also after the handler has returned (qoretechnologies/qore#7280)
            stream.sendFrame(end_frame, True);
        } catch (hash<ExceptionInfo> ex) {
            # the stream failed while the end of the response was sent: see above
            if (!isStreamFailure(ex)) {
                rethrow;
            }
        }
        return <HttpResponseInfo>{
            "reply_sent": True,
            "streaming": is_multiplexed,
        };
    }

    #! Handle a datagram fire-and-forget RPC request
    /** The client sends a single datagram and expects no response.
        The anchor stream stays open for datagram delivery, then closes.
    */
    private hash<HttpResponseInfo> handleDatagramFireAndForget(Socket s, hash<auto> cx,
            hash<auto> hdr, *data body, hash<ConnectServerMethodInfo> method_info,
            AbstractConnectCodec codec, hash<auto> metadata) {
        int stream_id = cx."header-info".stream_id ?? 0;
        *int session_id = cx."header-info".session_id;
        code<nothing(*binary, bool)> send_stream_data = getServerInfo(cx).send_stream_data;
        code<nothing()> io_wake = getServerInfo(cx).io_wake;

        # Send 200 OK with Capsule-Protocol: ?1 to establish datagram channel
        hash<auto> resp_headers = {
            "content-type": ConnectDatagramContentTypePrefix + codec.name(),
            ConnectCapsuleProtocolHeader: "?1",
        };
        s.submitQuicResponseStreaming(session_id, stream_id, 200, resp_headers);
        io_wake();

        # Create server datagram stream for reading the client's datagram
        ConnectServerDatagramStream dg_stream(s, codec, stream_id, session_id,
            m_max_message_size, NOTHING, \checkMessage());

        # Read one datagram from the client
        *auto message;
        try {
            message = dg_stream.read(30s);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "THREAD-CANCELLED" || ex.err == "PROGRAM-INTERRUPTED") {
                rethrow;
            }
        }

        # Dispatch to handler if we got a message
        if (exists message) {
            try {
                method_info.handler(message, metadata);
            } catch (hash<ExceptionInfo> ex) {
                if (ex.err == "THREAD-CANCELLED" || ex.err == "PROGRAM-INTERRUPTED") {
                    rethrow;
                }
                @debug {
                    if (m_debug && SandboxManager::isTerminalIoAllowed()) {
                        stdout.printf("ConnectHandler: fire-and-forget handler error: %s\n",
                            log_get_masked_exception_summary(ex));
                    }
                }
            }
        }

        # Close the anchor stream (uses send_stream_data for proper I/O wake)
        send_stream_data(binary(), True);

        return <HttpResponseInfo>{
            "reply_sent": True,
            "streaming": True,
        };
    }

    #! Handle a bidirectional datagram RPC request
    /** Both sides exchange unreliable datagrams until the anchor stream closes.
    */
    private hash<HttpResponseInfo> handleDatagramBidi(Socket s, hash<auto> cx,
            hash<auto> hdr, *data body, hash<ConnectServerMethodInfo> method_info,
            AbstractConnectCodec codec, hash<auto> metadata) {
        int stream_id = cx."header-info".stream_id ?? 0;
        *int session_id = cx."header-info".session_id;
        code<nothing(*binary, bool)> send_stream_data = getServerInfo(cx).send_stream_data;
        code<nothing()> io_wake = getServerInfo(cx).io_wake;

        # Send 200 OK with Capsule-Protocol: ?1 to establish datagram channel
        hash<auto> resp_headers = {
            "content-type": ConnectDatagramContentTypePrefix + codec.name(),
            ConnectCapsuleProtocolHeader: "?1",
        };
        s.submitQuicResponseStreaming(session_id, stream_id, 200, resp_headers);
        io_wake();

        # Create server datagram stream with I/O wake callback for flushing datagrams
        ConnectServerDatagramStream dg_stream(s, codec, stream_id, session_id,
            m_max_message_size, io_wake, \checkMessage());

        # Dispatch to handler — handler is responsible for the read/write loop
        try {
            method_info.handler(dg_stream, metadata);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "THREAD-CANCELLED" || ex.err == "PROGRAM-INTERRUPTED") {
                rethrow;
            }
            # Send error datagram before closing
            try {
                dg_stream.sendError(<ConnectErrorInfo>{
                    "code": CONNECT_ERROR_INTERNAL,
                    "message": sprintf("%s: %s", ex.err, ex.desc),
                });
            } catch (hash<ExceptionInfo> ex2) {
                if (ex2.err == "THREAD-CANCELLED" || ex2.err == "PROGRAM-INTERRUPTED") {
                    rethrow;
                }
                # Ignore send errors during cleanup
            }
        }

        # Close the anchor stream (uses send_stream_data for proper I/O wake)
        send_stream_data(binary(), True);

        return <HttpResponseInfo>{
            "reply_sent": True,
            "streaming": True,
        };
    }

    #! Create an error response for unary requests
    private hash<HttpResponseInfo> makeErrorResponse(int http_status, string error_code,
            string message) {
        string error_json = ConnectError::serializeError(<ConnectErrorInfo>{
            "code": error_code,
            "message": message,
        });
        return <HttpResponseInfo>{
            "code": http_status,
            "body": error_json,
            "hdr": {"Content-Type": "application/json"},
        };
    }

    #! Returns @ref True if the handler of a method is restricted code, which gets the request without its credentials
    /** The handler gets the request metadata without the credentials of the request (see
        @ref HttpServer::AbstractStreamRequest::filterRequest() "AbstractStreamRequest::filterRequest()") when the
        calling code is restricted by a sandbox (@ref Qore::SandboxManager::isRestricted()
        "SandboxManager::isRestricted()"), the code that registered the method was, or the code of the handler is
        (@ref Qore::SandboxManager::isCodeFromRestrictedProgram() "SandboxManager::isCodeFromRestrictedProgram()");
        fails closed: @ref True if it cannot be decided (qore#7303)

        @param method_info the method

        @return @ref True if the handler of the method is restricted code

        @since Connect 1.3
    */
    static bool methodIsRestricted(hash<ConnectServerMethodInfo> method_info) {
        try {
            return method_info.registered_restricted || SandboxManager::isRestricted()
                || SandboxManager::isCodeFromRestrictedProgram(method_info.handler);
        } catch (hash<ExceptionInfo> ex) {
            return True;
        }
    }

    #! Makes the socket of a request refuse to start or send a response while the server has a response filter, for a
    #! method of restricted code (qore#9253)
    /** The socket that the server gives the handler of a request has \c restrictResponseSends() (see
        @ref HttpServer::HttpServer::setResponseFilter() "HttpServer::setResponseFilter()"): from then on, for the
        request, every send of a response through it raises an exception while the server has a filter, also one that
        is set later.  Fails closed: @ref True if the call fails, and for a socket of an HTTP/2 or HTTP/3 request
        without the method.  For a socket of an HTTP/1.x request without the method (the server gives a trusted
        handler of an HTTP/1.x request the request's plain socket) it returns @ref False and bounds nothing: there a
        Connect streaming or datagram call cannot send through the socket (it needs HTTP/2 or HTTP/3) and fails with
        an error response, which the filter sees, and a unary call returns its response, which the filter sees.

        The result tells the caller whether the server has a response filter now (not the filter itself); the
        methods that restricted code registered do not get it, but they learn the same from the refusal of a send.

        A method that trusted code registered may run code of restricted code with its stream (a closure of a
        sandboxed Program): @ref ConnectServerStream calls this for the socket once restricted code reads the
        stream's messages (\c read(), \c readsDone()), writes to it or gives it trailing metadata, and
        @ref ConnectServerDatagramStream once restricted code sends a datagram through it; the response that this
        handler sends for the method afterwards (also what a client-streaming method returns) is then bounded too.
        Nothing else is: data that trusted code obtains from restricted code in another way (a callback that does not
        use the stream) and returns, writes or sends itself is the output of trusted code, which the handler sends as
        such.  A gRPC call (@ref GrpcProtocolAdapter::handleGrpcRequest()) gives a method no stream: the adapter
        sends what the method returns through the socket itself, which the filter does not see, also when it comes
        from restricted code that a method of trusted code called.  Trusted code that runs restricted code for a
        request and wants the response bounded calls this for the socket first (a gRPC call of a method that
        restricted code registered is refused while the server has a filter).

        @param s the socket of the request
        @param cx the request context

        @return @ref True if the server has a response filter now: the method's response must then be returned, which
        the filter sees, not sent through the socket

        @since Connect 1.4
    */
    static bool restrictResponseSends(Socket s, hash<auto> cx) {
        try {
            if (s.hasCallableMethod("restrictResponseSends")) {
                return call_object_method(s, "restrictResponseSends");
            }
        } catch (hash<ExceptionInfo> ex) {
            return True;
        }
        return (cx."header-info".http2 ?? False) || (cx."header-info".http3 ?? False);
    }

    #! Extract metadata from request headers
    /** Extracts custom headers (non-standard, non-protocol headers) as metadata
        to pass to handlers.
    */
    private hash<auto> extractMetadata(hash<auto> hdr) {
        hash<auto> metadata();
        map metadata{$1.key} = $1.value,
            http_get_fields(hdr).pairIterator(),
            $1.key != "content-type"
                && $1.key != "content-length"
                && $1.key != "host"
                && $1.key != "method"
                && $1.key != "path"
                && $1.key != "http_version"
                && $1.key != "user-agent"
                && $1.key != "accept"
                && $1.key != "accept-encoding"
                && $1.key != "connection"
                && $1.key !~ /^:/
                && $1.key != ConnectProtocolVersionHeader
                && $1.key != ConnectTimeoutHeader;
        return metadata;
    }

    #! Registers the built-in reflection service (qore.connect.reflection)
    /** Registers three unary methods for service discovery:
        - \c ListServices: returns all registered services
        - \c GetServiceDescriptor: returns full descriptor for a named service
        - \c GetMethodDescriptor: returns descriptor for a named method

        Handlers read \c m_methods at call time (late binding) so methods registered
        after handler construction are discoverable.
    */
    private registerReflectionService() {
        # ListServices — returns {"services": [{"name": "Greeter"}, ...]}
        registerUnary("qore.connect.reflection", "ListServices",
            auto sub (auto request, hash<auto> metadata) {
                hash<string, bool> seen;
                list<hash<auto>> services = ();
                map (seen{$1.value.service} = True), m_methods.pairIterator(),
                    !seen{$1.value.service} && $1.value.service != "qore.connect.reflection";
                map services += {"name": $1}, keys seen;
                return {"services": services};
            });

        # GetServiceDescriptor — takes {"service": "Greeter"}, returns full info
        registerUnary("qore.connect.reflection", "GetServiceDescriptor",
            auto sub (auto request, hash<auto> metadata) {
                string svc_name = request.service;
                if (!svc_name.val()) {
                    throw "CONNECT-ERROR", "missing 'service' field in request";
                }
                list<hash<auto>> methods = ();
                map methods += ConnectTypeHelper::methodInfoToDescriptor($1.value),
                    m_methods.pairIterator(),
                    $1.value.service == svc_name;
                if (!methods) {
                    throw "CONNECT-ERROR", sprintf("unknown service: %y", svc_name);
                }
                return {
                    "service": svc_name,
                    "methods": methods,
                };
            });

        # GetMethodDescriptor — takes {"service": "Greeter", "method": "SayHello"}
        registerUnary("qore.connect.reflection", "GetMethodDescriptor",
            auto sub (auto request, hash<auto> metadata) {
                string svc_name = request.service;
                string meth_name = request.method;
                if (!svc_name.val() || !meth_name.val()) {
                    throw "CONNECT-ERROR",
                        "missing 'service' and/or 'method' fields in request";
                }
                string key = svc_name + "/" + meth_name;
                *hash<ConnectServerMethodInfo> info = m_methods{key};
                if (!info) {
                    throw "CONNECT-ERROR",
                        sprintf("unknown method: %y/%y", svc_name, meth_name);
                }
                return ConnectTypeHelper::methodInfoToDescriptor(info);
            });
    }

    #! Returns the messages of a streaming request (see @ref parseStreamMessages(), which a subclass can reimplement)
    /** The error for a record after the one that ends the stream gives the method
    */
    private:internal list<auto> getStreamMessages(hash<ConnectServerMethodInfo> method_info, *data body,
            AbstractConnectCodec codec, *string recv_encoding) {
        try {
            return parseStreamMessages(body, codec, recv_encoding);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "CONNECT-FRAMING-ERROR" && ex.arg.typeCode() == NT_HASH && ex.arg.hasKey("after_end")) {
                throw ex.err, sprintf("method %s/%s: %s", method_info.service, method_info.method, ex.desc), ex.arg;
            }
            rethrow;
        }
    }

    #! Parse streaming messages from a request body
    /** @param body the raw request body
        @param codec the codec for deserialization
        @param recv_encoding optional compression encoding for decompressing
        compressed frames

        @throw CONNECT-FRAMING-ERROR a record is not complete, or the body has a record after the one that ends the
        stream
    */
    private list<auto> parseStreamMessages(*data body, AbstractConnectCodec codec,
            *string recv_encoding) {
        list<auto> messages = ();
        if (!body) {
            return messages;
        }
        binary body_bin;
        if (body.typeCode() == NT_BINARY) {
            body_bin = body;
        } else {
            body_bin = binary(body);
        }
        list<hash<ConnectFrameInfo>> frames = ConnectHelper::unframeMessages(body_bin,
            m_max_message_size);
        # nothing is decoded if a record follows the one that ends the stream
        for (int i = 0; i < frames.size() - 1; ++i) {
            if (frames[i].flags & CONNECT_FLAG_END_STREAM) {
                throw "CONNECT-FRAMING-ERROR", "the request has more records after the end of its stream",
                    {"after_end": True};
            }
        }
        int decompressed_total = 0;
        hash<auto> decode_budget = {
            "cbor_nodes_left": 500000,
            "cbor_bytes_left": 64 * 1024 * 1024,
        };
        for (int i = 0; i < frames.size(); ++i) {
            if (frames[i].flags & CONNECT_FLAG_END_STREAM) {
                # End-of-stream frame — skip (it's the client's end marker)
                continue;
            }
            binary frame_data = frames[i].data;
            if ((frames[i].flags & CONNECT_FLAG_COMPRESSED) && recv_encoding) {
                int frame_limit = m_max_message_size;
                if (m_max_decompressed_body_size > 0) {
                    int remaining = m_max_decompressed_body_size - decompressed_total;
                    if (remaining <= 0) {
                        throw "CONNECT-MESSAGE-SIZE-ERROR",
                            sprintf("cumulative decompressed body size exceeds maximum %d bytes",
                                m_max_decompressed_body_size);
                    }
                    if (frame_limit <= 0 || remaining < frame_limit) {
                        frame_limit = remaining;
                    }
                }
                frame_data = ConnectCompression::decompress(frame_data, recv_encoding, frame_limit);
                decompressed_total += frame_data.size();
            }
            checkMessage(frame_data, codec.name());
            push messages, codec.deserializeStreamFrame(frame_data, \decode_budget);
        }
        return messages;
    }
}

} # namespace Connect
