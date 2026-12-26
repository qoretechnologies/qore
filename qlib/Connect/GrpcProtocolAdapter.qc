# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file GrpcProtocolAdapter.qc gRPC wire protocol adapter for Connect handler

/*  GrpcProtocolAdapter.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! @see GrpcProtocolAdapter
#! @see GrpcDetection
public namespace Connect {

#! gRPC protocol detection utilities (always available, no grpc module dependency)
/** Provides static methods for detecting gRPC and gRPC-Web requests from HTTP
    headers and parsing the \c grpc-timeout header format.

    These methods are pure string/regex operations with zero dependency on the
    \c grpc binary module.  They are extracted here so that tests and application
    code can use them even when protobuf support is not compiled in.
*/
public class GrpcDetection {
    #! Detect if request uses gRPC wire protocol
    /** @param hdr the HTTP request headers
        @return True if the Content-Type indicates gRPC (but not gRPC-Web)
    */
    static bool isGrpcRequest(hash<auto> hdr) {
        string ct = http_get_field(hdr, "content-type") ?? "";
        return ct =~ /^application\/grpc/ && ct !~ /^application\/grpc-web/;
    }

    #! Detect if request uses gRPC-Web wire protocol
    /** @param hdr the HTTP request headers
        @return True if the Content-Type indicates gRPC-Web
    */
    static bool isGrpcWebRequest(hash<auto> hdr) {
        string ct = http_get_field(hdr, "content-type") ?? "";
        return ct =~ /^application\/grpc-web/;
    }

    #! Parse a gRPC timeout header value
    /** @param value the timeout string (e.g., \c "5000m", \c "5S", \c "100u")
        @return the timeout in milliseconds, or NOTHING if the format is invalid
    */
    static *int parseGrpcTimeout(string value) {
        if (value.empty()) {
            return NOTHING;
        }
        string unit = value[-1];
        *string num_str = value.substr(0, value.size() - 1);
        if (!num_str.val()) {
            return NOTHING;
        }
        int num = int(num_str);
        switch (unit) {
            case "H": return num * 3600000;
            case "M": return num * 60000;
            case "S": return num * 1000;
            case "m": return num;
            case "u": return num / 1000;
            case "n": return num / 1000000;
            default: return NOTHING;
        }
    }
}

} # namespace Connect

%ifndef NoGrpc

public namespace Connect {

#! gRPC wire protocol adapter
/** Handles gRPC and gRPC-Web wire format differences when a ConnectHandler
    receives requests with gRPC Content-Types.

    gRPC wire protocol differences from Connect:
    - <b>Always envelope-framed</b> (even unary — 5-byte header + payload)
    - <b>HTTP/2 trailers</b> carry \c grpc-status and \c grpc-message (not JSON error body)
    - <b>No HTTP error status codes</b> — always HTTP 200, errors in trailers
    - <b>grpc-timeout</b> header format: \c "5S", \c "100m", \c "200u" (not milliseconds)
    - <b>gRPC-Web</b>: trailers are base64-encoded and appended to response body
*/
public class GrpcProtocolAdapter {
    private:internal {
        #! the access of this class's trusted code to the server's values of a request of a handler of restricted
        #! code, claimed when the module is initialized (qore#9161); no other code can read it
        static *HttpServer::HttpServerValueAccess server_values = GrpcProtocolAdapter::claimServerValues();
    }

    #! Handle a gRPC request and produce a gRPC-format response
    /** Translates between gRPC wire conventions and the internal handler
        dispatch.

        @param s the client socket
        @param cx the connection context
        @param hdr the HTTP request headers
        @param body the request body
        @param method_info the registered method info
        @param codec the codec to use for serialization
        @param filter_options the options of the request filter of the handler that dispatches the request, such as
        its \c platform_headers (see @ref HttpServer::AbstractStreamRequest::filterRequest()): the metadata of a
        method of restricted code is filtered with them; none by default (qore#8946)
        @param handler the handler that serves the request: the code of the server's I/O of the request (\c io_wake),
        the minimum send rate of its listener (see @ref connect_send_min_rate) and the server's logger are read with
        @ref HttpServer::HttpServerValueAccess "HttpServerValueAccess", as the context of a handler of restricted code
        has none of the server's code and objects, and the handler's code can change its values (qore#9161); without
        it, from \a cx.  A request message is limited to the handler's maximum message size (see
        @ref ConnectHandler::getMaxMessageSize()), which is @ref CONNECT_DEFAULT_MAX_MESSAGE_SIZE unless the handler
        sets another one, and the handler can refuse it (see @ref ConnectHandler::checkMessage()); without a handler a
        message has no limit of its own and is not checked

        @return an HttpResponseInfo hash

        @note an error in the handler, and a request body that cannot be unframed or decoded (including incomplete or
        malformed trailing data, an invalid flag byte, or compressed flag \c 1 with missing or \c "identity"
        \c grpc-encoding), are answered with \c grpc-status 13 (\c INTERNAL), as the gRPC protocol does for an error
        parsing a request; multiple complete messages in a unary request or a compressed request message with an
        unsupported \c grpc-encoding are answered with \c grpc-status 12 (\c UNIMPLEMENTED, with response header
        \c grpc-accept-encoding: \c identity for unsupported encodings); a message larger than the handler's maximum
        is answered with \c grpc-status 8 (\c RESOURCE_EXHAUSTED); and one that the handler refuses with
        \c grpc-status 3 (\c INVALID_ARGUMENT); the \c grpc-message trailer holds the error, percent-encoded (see
        @ref encodeGrpcMessage())

        @since Connect 1.14 a request message is limited to the maximum message size of the handler
        @since Connect 1.15 unary request framing, cardinality, and compression flag validation per the gRPC
        specification
    */
    static hash<HttpResponseInfo> handleGrpcRequest(Socket s, hash<auto> cx,
            hash<auto> hdr, *data body, hash<ConnectServerMethodInfo> method_info,
            AbstractConnectCodec codec, *hash<HttpRequestFilterOptions> filter_options, *ConnectHandler handler) {
        # Parse gRPC timeout header
        *date deadline;
        if (http_get_field(hdr, "grpc-timeout").val()) {
            *int timeout_ms = GrpcDetection::parseGrpcTimeout(http_get_field(hdr, "grpc-timeout"));
            if (timeout_ms) {
                deadline = now_us() + milliseconds(timeout_ms);
            }
        }

        bool restricted = ConnectHandler::methodIsRestricted(method_info);
        # the response of a method of restricted code is sent through the socket of the request, which starts or
        # sends no response while the server has a response filter: the call is refused then with an error response,
        # which the filter sees (qore#9253)
        if (restricted && ConnectHandler::restrictResponseSends(s, cx)) {
            return <HttpResponseInfo>{
                "code": 503,
                "body": "the server has a response filter, which a gRPC call of a method of restricted code cannot "
                    "pass",
                "hdr": {"Content-Type": "text/plain"},
            };
        }

        # Extract metadata: restricted code gets it without the credentials of the request (qore#7303)
        hash<auto> metadata();
        map metadata{$1.key} = $1.value,
            http_get_fields(restricted
                ? AbstractStreamRequest::filterRequest(cx, hdr, filter_options ?? <HttpRequestFilterOptions>{}).hdr
                : hdr).pairIterator(),
            $1.key !~ /^:/ && $1.key != "content-type" && $1.key != "te"
                && $1.key != "grpc-timeout";

        # Unframe the gRPC request (always envelope-framed), then call the handler; a request that cannot be decoded
        # is answered with a gRPC status, like an error in the handler
        auto response;
        int grpc_status = 0;
        string grpc_message = "OK";
        bool decoded = False;
        # the status for an error
        int error_status = 13;
        bool unsupported_encoding = False;
        *string grpc_encoding = http_get_field(hdr, "grpc-encoding");
        try {
            auto request = GrpcProtocolAdapter::decodeRequest(body, codec, handler, \error_status, grpc_encoding,
                \unsupported_encoding);
            decoded = True;
            response = method_info.handler(request, metadata);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "THREAD-CANCELLED" || ex.err == "PROGRAM-INTERRUPTED") {
                rethrow;
            }
            # RESOURCE_EXHAUSTED for a request message above the maximum size, UNIMPLEMENTED for multiple messages or
            # an unsupported grpc-encoding, INVALID_ARGUMENT for one that the handler refuses, otherwise INTERNAL
            grpc_status = !decoded && ex.err == "CONNECT-MESSAGE-SIZE-ERROR" ? 8 : error_status;
            grpc_message = sprintf("%s: %s", ex.err, ex.desc);
        }

        if (grpc_status == 0 && deadline && now_us() > deadline) {
            grpc_status = 4;  # DEADLINE_EXCEEDED
            grpc_message = "deadline exceeded";
        }

        # Build gRPC response — route through the *Async Socket methods so
        # this handler thread never holds the socket wrapper lock during
        # HTTP/2 I/O.  io_wake (forwarded by HttpServer.qm from the async
        # controller's conn_info.header_info) nudges the I/O thread to flush
        # the pending frames promptly; without it, frames sit in nghttp2's
        # outbound buffer until the next controller tick.  Replaces the old
        # sync submit/send/trailer + startPollHttp2Flush + Socket::poll loop.
        # the code of the server's I/O is read with the access of this class's trusted code: the context of a handler
        # of restricted code has none of it (qore#9161)
        int stream_id = cx."header-info".stream_id ?? 0;
        # the server's values of the request: the code of its I/O, the minimum rate of its listener and its logger,
        # which the context of a handler of restricted code does not have, or may have changed
        # (qoretechnologies/qore#7280)
        hash<auto> server_cx = GrpcProtocolAdapter::getServerContext(handler, cx);
        *code<nothing()> io_wake = server_cx."header-info".io_wake;

        if (grpc_status == 0) {
            binary encoded = codec.serialize(response);
            binary framed = ConnectHelper::frameMessage(encoded);

            s.submitHttp2StreamingResponseHeaders(stream_id, 200,
                {"content-type": "application/grpc+proto"});
            # the data is charged to the client until the client has taken it, by the minimum rate of its connection,
            # also after this method has returned (qoretechnologies/qore#7280); the I/O thread is woken below, after
            # the trailers
            ConnectPriv::ConnectHttp2StreamSender sender(s, stream_id, NOTHING,
                ConnectHandler::getSendMinRate(server_cx), ConnectHandler::getSendMinRateWindow(server_cx),
                ConnectPriv::ConnectStreamRateSender::getWarningCallback(server_cx.logger));
            sender.send(framed, False);
        } else {
            hash<auto> resp_hdr = {"content-type": "application/grpc+proto"};
            if (unsupported_encoding) {
                resp_hdr."grpc-accept-encoding" = "identity";
            }
            s.submitHttp2StreamingResponseHeaders(stream_id, 200, resp_hdr);
        }

        s.sendHttp2Trailers(stream_id, {
            "grpc-status": string(grpc_status),
            "grpc-message": GrpcProtocolAdapter::encodeGrpcMessage(grpc_message),
        });

        if (io_wake) {
            io_wake();
        }

        return <HttpResponseInfo>{
            "reply_sent": True,
        };
    }

    #! Handle a gRPC-Web request
    /** gRPC-Web encodes trailers as base64 in the response body instead of
        using HTTP/2 trailers.

        @param s the client socket
        @param cx the connection context
        @param hdr the HTTP request headers
        @param body the request body
        @param method_info the registered method info
        @param codec the codec to use for serialization
        @param filter_options the options of the request filter of the handler that dispatches the request, such as
        its \c platform_headers (see @ref HttpServer::AbstractStreamRequest::filterRequest()): the metadata of a
        method of restricted code is filtered with them; none by default (qore#8946)
        @param handler the handler that serves the request: a request message is limited to its maximum message size
        (see @ref ConnectHandler::getMaxMessageSize()), which is @ref CONNECT_DEFAULT_MAX_MESSAGE_SIZE unless the
        handler sets another one; without it, a message has no limit of its own

        @return an HttpResponseInfo hash

        @note an error in the handler, and a request body that cannot be unframed or decoded (including incomplete or
        malformed trailing data, an invalid flag byte, or compressed flag \c 1 with missing or \c "identity"
        \c grpc-encoding), are answered with \c grpc-status 13 (\c INTERNAL) in the trailer frame; multiple complete
        messages in a unary request or a compressed request message with an unsupported \c grpc-encoding are answered
        with \c grpc-status 12 (\c UNIMPLEMENTED, with response header \c grpc-accept-encoding: \c identity for
        unsupported encodings); a message larger than the handler's maximum is answered with \c grpc-status 8
        (\c RESOURCE_EXHAUSTED); and one that the handler refuses with \c grpc-status 3 (\c INVALID_ARGUMENT); the
        \c grpc-message trailer holds the error, percent-encoded (see @ref encodeGrpcMessage())

        @since Connect 1.14 the argument \a handler
        @since Connect 1.15 unary request framing, cardinality, and compression flag validation per the gRPC
        specification
    */
    static hash<HttpResponseInfo> handleGrpcWebRequest(Socket s, hash<auto> cx,
            hash<auto> hdr, *data body, hash<ConnectServerMethodInfo> method_info,
            AbstractConnectCodec codec, *hash<HttpRequestFilterOptions> filter_options, *ConnectHandler handler) {
        # Extract metadata: restricted code gets it without the credentials of the request (qore#7303)
        hash<auto> metadata();
        map metadata{$1.key} = $1.value,
            http_get_fields(ConnectHandler::methodIsRestricted(method_info)
                ? AbstractStreamRequest::filterRequest(cx, hdr, filter_options ?? <HttpRequestFilterOptions>{}).hdr
                : hdr).pairIterator(),
            $1.key !~ /^:/ && $1.key != "content-type" && $1.key != "te";

        # Unframe the gRPC request, then call the handler; a request that cannot be decoded is answered with a gRPC
        # status, like an error in the handler
        auto response;
        int grpc_status = 0;
        string grpc_message = "OK";
        bool decoded = False;
        # the status for an error
        int error_status = 13;
        bool unsupported_encoding = False;
        *string grpc_encoding = http_get_field(hdr, "grpc-encoding");
        try {
            auto request = GrpcProtocolAdapter::decodeRequest(body, codec, handler, \error_status, grpc_encoding,
                \unsupported_encoding);
            decoded = True;
            response = method_info.handler(request, metadata);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "THREAD-CANCELLED" || ex.err == "PROGRAM-INTERRUPTED") {
                rethrow;
            }
            # RESOURCE_EXHAUSTED for a request message above the maximum size, UNIMPLEMENTED for multiple messages or
            # an unsupported grpc-encoding, INVALID_ARGUMENT for one that the handler refuses, otherwise INTERNAL
            grpc_status = !decoded && ex.err == "CONNECT-MESSAGE-SIZE-ERROR" ? 8 : error_status;
            grpc_message = sprintf("%s: %s", ex.err, ex.desc);
        }

        # Build gRPC-Web response body
        binary response_body = binary();
        if (grpc_status == 0 && exists response) {
            binary encoded = codec.serialize(response);
            response_body = ConnectHelper::frameMessage(encoded);
        }

        # Append trailers as a base64-encoded trailer frame
        string trailers_str = sprintf("grpc-status: %d\r\ngrpc-message: %s\r\n",
            grpc_status, GrpcProtocolAdapter::encodeGrpcMessage(grpc_message));
        binary trailer_frame = ConnectHelper::frameMessage(binary(trailers_str),
            0x80);  # trailer flag for gRPC-Web

        hash<auto> resp_hdr = {"Content-Type": "application/grpc-web+proto"};
        if (unsupported_encoding) {
            resp_hdr."grpc-accept-encoding" = "identity";
        }

        return <HttpResponseInfo>{
            "code": 200,
            "body": response_body + trailer_frame,
            "hdr": resp_hdr,
        };
    }

    #! returns the access to the server's values of the requests of handlers of restricted code; none if it cannot be
    #! claimed (fails closed: the request of such a handler then gets no code of the server's I/O)
    private:internal static *HttpServer::HttpServerValueAccess claimServerValues() {
        try {
            return HttpServer::HttpServerValueAccess::claim();
        } catch (hash<ExceptionInfo> ex) {
        }
    }

    #! returns the server's context of the request of the handler, with the code of its I/O in its header information;
    #! the context itself without a handler or the access (qore#9161)
    private:internal static hash<auto> getServerContext(*ConnectHandler handler, hash<auto> cx) {
        return (handler && server_values) ? server_values.getContext(handler, cx) : cx;
    }

    #! Returns a status message encoded for the \c grpc-message trailer
    /** The gRPC protocol carries the status message percent-encoded: the UTF-8 bytes of the message other than the
        printable ASCII characters (space to \c "~") and the percent sign itself are written as \c "%XX".  A message
        with a line break, such as an exception description, therefore cannot end the trailer and add another one,
        such as a second \c grpc-status in gRPC-Web, and a NUL character in it is carried as \c "%00".

        @param msg the status message

        @return the message encoded for the \c grpc-message trailer

        @par Example:
        @code{.py}
# "deadline exceeded%0Aafter 5s"
string value = GrpcProtocolAdapter::encodeGrpcMessage("deadline exceeded\nafter 5s");
        @endcode
    */
    static string encodeGrpcMessage(string msg) {
        binary data = binary(convert_encoding(msg, "UTF-8"));
        string rv = "";
        for (int i = 0; i < data.size(); ++i) {
            int c = data[i];
            if (c >= 0x20 && c <= 0x7e && c != 0x25) {
                rv += chr(c);
            } else {
                rv += sprintf("%%%02X", c);
            }
        }
        return rv;
    }

    #! Returns the request message decoded from a unary gRPC request body
    /** @param body the request body: one uncompressed envelope-framed message, or no body for an empty request
        @param codec the codec of the request
        @param handler the handler of the request, which gives the maximum size of the message and checks it; without a
        handler, neither applies
        @param error_status the gRPC status for an exception that this method raises for another reason than the size
        @param grpc_encoding the value of the request's \c grpc-encoding header, if present
        @param unsupported_encoding set to @ref True when the request is rejected for an unsupported \c grpc-encoding
        so the caller can include \c grpc-accept-encoding: \c identity in the response headers

        @return the decoded request, or no value for a request without a message

        @throw CONNECT-FRAMING-ERROR the body is not a single framed message, contains incomplete or malformed
        trailing data, has an invalid flag byte, or sets the compressed flag without a non-identity \c grpc-encoding
        @throw GRPC-UNIMPLEMENTED the request contains multiple complete messages (unary cardinality violation) or a
        compressed message with an unsupported \c grpc-encoding
        @throw CONNECT-MESSAGE-SIZE-ERROR the message is larger than the maximum of the handler
        @throw any exception of ConnectHandler::checkMessage() for a message that the handler refuses
    */
    private static auto decodeRequest(*data body, AbstractConnectCodec codec, *ConnectHandler handler,
            reference<int> error_status, *string grpc_encoding, *reference<bool> unsupported_encoding) {
        if (!body.size()) {
            return;
        }
        # a body that is too short for the header of a message is refused with CONNECT-FRAMING-ERROR
        binary body_bin = body.typeCode() == NT_BINARY ? body : binary(body);
        hash<ConnectFrameInfo> frame = ConnectHelper::unframeMessage(body_bin,
            handler ? handler.getMaxMessageSize() : 0);
        if (frame.flags != 0 && frame.flags != CONNECT_FLAG_COMPRESSED) {
            throw "CONNECT-FRAMING-ERROR", sprintf("invalid gRPC message compressed flag: 0x%02x (expected 0 or 1)",
                frame.flags);
        }
        *string enc = grpc_encoding.val() ? trim(grpc_encoding) : NOTHING;
        bool has_custom_encoding = enc.val() && enc.lwr() != "identity";
        if (frame.flags == CONNECT_FLAG_COMPRESSED && !has_custom_encoding) {
            throw "CONNECT-FRAMING-ERROR", sprintf("invalid gRPC Compressed-Flag (0x01) with %s grpc-encoding",
                enc.val() ? sprintf("%y", enc) : "no");
        }
        int frame_size = 5 + frame.data.size();
        if (body_bin.size() > frame_size) {
            int offset = frame_size;
            int extra_frames = 0;
            bool complete_extra_frames = True;
            while (offset < body_bin.size()) {
                if (body_bin.size() - offset < 5) {
                    complete_extra_frames = False;
                    break;
                }
                int next_flags = body_bin[offset];
                if (next_flags != 0 && next_flags != CONNECT_FLAG_COMPRESSED) {
                    complete_extra_frames = False;
                    break;
                }
                if (next_flags == CONNECT_FLAG_COMPRESSED && !has_custom_encoding) {
                    complete_extra_frames = False;
                    break;
                }
                int next_len = (body_bin[offset + 1] << 24)
                    | (body_bin[offset + 2] << 16)
                    | (body_bin[offset + 3] << 8)
                    | body_bin[offset + 4];
                if (body_bin.size() - offset - 5 < next_len) {
                    complete_extra_frames = False;
                    break;
                }
                offset += 5 + next_len;
                ++extra_frames;
            }
            if (complete_extra_frames) {
                error_status = 12;
                throw "GRPC-UNIMPLEMENTED", sprintf("unary gRPC request contains %d messages (expected 1)",
                    1 + extra_frames);
            }
            int trailing = body_bin.size() - frame_size;
            throw "CONNECT-FRAMING-ERROR", sprintf("unary gRPC request contains %d trailing byte%s after the "
                "%d-byte message", trailing, trailing == 1 ? "" : "s", frame.data.size());
        }
        if (frame.flags == CONNECT_FLAG_COMPRESSED) {
            error_status = 12;
            unsupported_encoding = True;
            throw "GRPC-UNIMPLEMENTED", sprintf("unsupported grpc-encoding %y; supported encodings: identity", enc);
        }
        if (handler) {
            error_status = 3;
            handler.checkClientMessage(frame.data, codec.name());
            error_status = 13;
        }
        return codec.deserialize(frame.data);
    }
}

} # namespace Connect

%endif
