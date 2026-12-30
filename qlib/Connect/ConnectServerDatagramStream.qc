# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file ConnectServerDatagramStream.qc Connect server-side datagram stream

/*  ConnectServerDatagramStream.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Server-side datagram stream for unreliable message exchange over QUIC datagrams
/** Provides the server-side API for datagram-based RPC communication.
    Used by ConnectHandler to service datagram fire-and-forget and bidirectional
    datagram RPC methods.

    The underlying HTTP/3 anchor stream stays open for the lifetime of the
    datagram channel. All payloads flow as QUIC datagrams via the quarter-stream-ID.

    @par Example (bidi datagram handler):
    @code{.py}
handler.registerDatagramBidi("Sensor", "Exchange",
    sub (ConnectServerDatagramStream stream, hash<auto> metadata) {
        while (exists (*auto msg = stream.read(30s))) {
            stream.send({"echo": msg});
        }
    });
    @endcode

    @note Datagram support requires HTTP/3 (QUIC).
*/
public class ConnectServerDatagramStream {
    private {
        #! The underlying Socket
        Socket m_socket;
        #! The codec for serialization/deserialization
        AbstractConnectCodec m_codec;
        #! The HTTP/3 stream ID (anchor stream)
        int m_stream_id;
        #! The HTTP/3 session ID
        *int m_session_id;
        #! Maximum datagram message size in bytes
        int m_max_message_size;
        #! Wrapping sequence number (0-255)
        int m_seq = 0;
        #! Optional I/O wake callback (wakes the I/O controller to flush writes)
        *code<nothing()> m_io_wake;
        #! Optional check of each message before it is deserialized
        *code<nothing(binary, string)> m_check;
        #! Cached max payload size (negotiated at connection setup, doesn't change)
        int m_cached_max_payload_size;
    }

    private:internal {
        #! True once the sends of the stream are bounded for restricted code (qore#9253)
        bool m_sends_restricted = False;

        #! The most bytes of an error in an error datagram
        /** Every QUIC path carries packets of 1200 bytes; this leaves room for the headers of the packet, the frames and
            the message
        */
        const MaxErrorPayloadSize = 1100;
    }

    #! Create a server-side datagram stream
    /** @param socket the client Socket
        @param codec the codec for serialization
        @param stream_id the HTTP/3 anchor stream ID
        @param session_id the HTTP/3 session ID
        @param max_message_size maximum message size in bytes (0 = no limit);
        defaults to @ref CONNECT_DEFAULT_MAX_MESSAGE_SIZE
        @param io_wake optional callback to wake the I/O controller after writes
        @param check optional callback that gets each message after any decompression and the name of the codec before
        the message is deserialized; an exception refuses the message; without this argument no message is checked
        (@ref ConnectHandler passes @ref ConnectHandler::checkMessage() "its own check"; since Connect 1.14)
    */
    constructor(Socket socket, AbstractConnectCodec codec, int stream_id,
            *int session_id,
            int max_message_size = CONNECT_DEFAULT_MAX_MESSAGE_SIZE,
            *code<nothing()> io_wake, *code<nothing(binary, string)> check) {
        m_socket = socket;
        m_codec = codec;
        m_stream_id = stream_id;
        m_session_id = session_id;
        m_max_message_size = max_message_size;
        m_io_wake = io_wake;
        m_check = check;
        # Cache max payload size — it's negotiated at connection setup and won't change
        m_cached_max_payload_size = m_socket.isQuicDatagramSupported(m_session_id)
            ? m_socket.getQuicMaxDatagramSize(m_session_id, m_stream_id) : 0;
    }

    #! Send an unreliable datagram message
    /** @param message the message data to send

        @throw CONNECT-DATAGRAM-SIZE-ERROR if the serialized message exceeds
        the maximum datagram size
        @throw QUIC-DATAGRAM-BUFFER-FULL if too many datagrams wait to be sent on the connection (see
        @ref Qore::Socket::submitQuicDatagram() "Socket::submitQuicDatagram()"); the message is not sent, and the
        sender leaves it out (see @ref connecttransport_datagram)
        @throw QUIC-STREAM-CLOSED if the client's connection is closed; the sender ends
    */
    nothing send(auto message) {
        checkRestrictedSend();
        binary encoded = m_codec.serialize(message);
        binary framed = ConnectHelper::frameDatagramMessage(encoded, 0, m_seq);
        m_seq = (m_seq + 1) & 0xFF;

        # Check size against cached max datagram size
        if (m_cached_max_payload_size > 0 && framed.size() > m_cached_max_payload_size) {
            throw "CONNECT-DATAGRAM-SIZE-ERROR",
                sprintf("datagram size %d exceeds maximum %d bytes",
                    framed.size(), m_cached_max_payload_size);
        }

        m_socket.submitQuicDatagram(m_session_id, m_stream_id, framed);
        if (m_io_wake) {
            m_io_wake();
        }
    }

    #! Send an error datagram
    /** An error that does not fit into a datagram that every network path carries (about 1100 bytes), or into a smaller
        one if the peer takes less, is sent with the start of its message and \c "...", or without a message if there is
        only room for the code

        @param error the error info to send

        @throw CONNECT-DATAGRAM-SIZE-ERROR if the error does not fit without its message either
        @throw QUIC-DATAGRAM-BUFFER-FULL if too many datagrams wait to be sent on the connection; the error is not sent
        @throw QUIC-STREAM-CLOSED if the client's connection is closed
    */
    nothing sendError(hash<ConnectErrorInfo> error) {
        checkRestrictedSend();
        binary err_payload = serializeError(error);
        binary framed = ConnectHelper::frameDatagramMessage(err_payload,
            CONNECT_FLAG_DATAGRAM_ERROR, m_seq);
        m_seq = (m_seq + 1) & 0xFF;
        m_socket.submitQuicDatagram(m_session_id, m_stream_id, framed);
        if (m_io_wake) {
            m_io_wake();
        }
    }

    #! Returns the payload of an error datagram, with as much of the message as fits
    private:internal binary serializeError(hash<ConnectErrorInfo> error) {
        # the peer can take less than the path; the message has two bytes in front of its payload
        int max_size = m_cached_max_payload_size > 0
            ? min(MaxErrorPayloadSize, m_cached_max_payload_size - 2)
            : MaxErrorPayloadSize;
        binary rv = binary(ConnectError::serializeError(error));
        if (rv.size() <= max_size) {
            return rv;
        }
        # each character takes at least one byte, and some take more, also as escapes in JSON; so the longest start that
        # fits is searched for
        string message = error.message ?? "";
        int low = -1;
        int high = min(message.length(), max_size);
        while (low < high) {
            int len = (low + high + 1) / 2;
            binary data = binary(ConnectError::serializeError(<ConnectErrorInfo>{
                "code": error.code,
                "message": message.substr(0, len) + "...",
            }));
            if (data.size() <= max_size) {
                rv = data;
                low = len;
            } else {
                high = len - 1;
            }
        }
        if (low < 0) {
            rv = binary(ConnectError::serializeError(<ConnectErrorInfo>{"code": error.code}));
        }
        if (rv.size() > max_size) {
            throw "CONNECT-DATAGRAM-SIZE-ERROR",
                sprintf("the error code with %d bytes does not fit into a datagram", error.code.size());
        }
        return rv;
    }

    #! Bounds the sends of the socket of the request like those of a method of restricted code when restricted code
    #! sends through the stream (qore#9253)
    /** A method that trusted code registered may run code of restricted code with the stream (a closure of a
        sandboxed Program that it calls): once restricted code sends through the stream, the socket of the request
        refuses every send of a response while the server has a response filter, also one that is set later (see
        @ref ConnectHandler::restrictResponseSends()); the sends of trusted code before are not affected.  Data that
        trusted code obtains from restricted code otherwise, and sends itself, is the output of trusted code.
    */
    private:internal checkRestrictedSend() {
        if (!m_sends_restricted && SandboxManager::isRestricted()) {
            # the stream has no request context: a datagram stream is always on HTTP/3, which is all that the call
            # reads of the context (to fail closed for a socket without restrictResponseSends())
            ConnectHandler::restrictResponseSends(m_socket, {"header-info": {"http3": True}});
            m_sends_restricted = True;
        }
    }

    #! Read the next incoming datagram
    /** @param timeout_ms read timeout (default 30s)
        @return the deserialized message (@ref NULL for an empty message whose deserialized value is @ref nothing,
        such as JSON \c null), or @ref nothing on timeout.  Note that a valid message can be a falsy value in Qore
        (such as @ref NULL, an empty hash `{}`, `0`, `""`, `False`, or `()`); callers must read into an \c auto (or
        \c *auto) variable and test with `exists` (e.g. `while (exists (*auto msg = stream.read(30s)))`) rather than
        testing truthiness or assigning to a typed nullable variable such as `*hash<auto> msg = stream.read(30s)`
        (which converts @ref NULL to @ref nothing and stops at an empty message)

        @throw CONNECT-DATAGRAM-ERROR if the remote side sent an error datagram
        @throw CONNECT-DATAGRAM-SIZE-ERROR if the received payload exceeds the
        maximum message size

        @note the exception of @ref ConnectHandler::checkMessage() for a message that the handler refuses is raised here
    */
    *auto read(*timeout timeout_ms) {
        if (!timeout_ms) {
            timeout_ms = 30s;
        }

        *binary raw = m_socket.readQuicDatagram(m_session_id, m_stream_id, timeout_ms);
        if (!exists raw) {
            return NOTHING;
        }

        hash<ConnectDatagramFrameInfo> frame = ConnectHelper::unframeDatagramMessage(raw);

        # Check for error flag
        if (frame.flags & CONNECT_FLAG_DATAGRAM_ERROR) {
            string err_json = frame.data.toString("utf-8");
            *hash<ConnectErrorInfo> err;
            try {
                err = ConnectError::parseError(err_json);
            } catch (hash<ExceptionInfo> ex) {
                if (ex.err == "THREAD-CANCELLED" || ex.err == "PROGRAM-INTERRUPTED") {
                    rethrow;
                }
            }
            if (!err) {
                err = <ConnectErrorInfo>{
                    "code": CONNECT_ERROR_INTERNAL,
                    "message": "unknown datagram error",
                };
            }
            throw "CONNECT-DATAGRAM-ERROR", err.message ?? err.code, err;
        }

        # Decompress if needed
        binary payload = frame.data;
        if (frame.flags & CONNECT_FLAG_COMPRESSED) {
            payload = ConnectCompression::decompress(payload, "gzip", m_max_message_size,
                "CONNECT-DATAGRAM-SIZE-ERROR");
        } else if (m_max_message_size > 0 && payload.size() > m_max_message_size) {
            throw "CONNECT-DATAGRAM-SIZE-ERROR",
                sprintf("datagram payload size %d exceeds maximum %d bytes",
                    payload.size(), m_max_message_size);
        }

        if (m_check) {
            m_check(payload, m_codec.name());
        }
        auto msg = m_codec.deserialize(payload);
        return exists msg ? msg : NULL;
    }

    #! Get the maximum payload size for a single datagram
    /** @return the maximum payload size in bytes, or 0 if unknown
    */
    int getMaxPayloadSize() {
        return m_cached_max_payload_size;
    }
}

} # namespace Connect
