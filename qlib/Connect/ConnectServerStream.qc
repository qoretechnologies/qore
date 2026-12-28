# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file ConnectServerStream.qc Connect server-side stream handle

/*  ConnectServerStream.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Server-side Connect stream handle for streaming RPC patterns
/** Provides framed message reading and writing on the server side.
    Used for server-streaming, client-streaming, and bidirectional-streaming
    handler implementations.

    Pre-parsed client messages are returned by @ref read() in the order they
    were received; the stream is constructed only after the request body has
    been drained, so @ref read() never blocks.

    @par Example (server-streaming handler):
    @code{.py}
handler.registerServerStream("MyService", "ServerStream",
    sub(auto request, ConnectServerStream stream, hash<auto> metadata) {
        for (int i = 0; i < 5; ++i) {
            stream.write({"message": sprintf("msg %d", i)});
        }
    });
    @endcode

    @par Example (client-streaming handler):
    @code{.py}
handler.registerClientStream("MyService", "ClientStream",
    auto sub(ConnectServerStream stream, hash<auto> metadata) {
        list<string> names;
        while (exists (*auto msg = stream.read())) {
            names += msg.name;
        }
        return {"names": names};
    });
    @endcode
*/
public class ConnectServerStream {
    private {
        #! The underlying Socket
        Socket m_socket;
        #! The codec for serialization/deserialization
        AbstractConnectCodec m_codec;
        #! The HTTP/2 stream ID
        int m_stream_id;
        #! Whether this is an HTTP/3 connection
        bool m_http3;
        #! HTTP/3 session ID (HTTP/3 only)
        *int m_session_id;
        #! The time that an HTTP/2 or HTTP/3 send may make no progress (see ConnectHelper::sendHttp2StreamData(),
        #! ConnectHelper::sendQuicStreamData())
        timeout m_send_timeout = CONNECT_DEFAULT_SEND_TIMEOUT;
        #! The minimum rate of a send that waits for the client, in bytes per second; 0: no check
        int m_send_min_rate = 0;
        #! The window of the minimum rate
        timeout m_send_min_rate_window = CONNECT_DEFAULT_SEND_MIN_RATE_WINDOW;
        #! Whether response headers have been sent
        bool m_headers_sent = False;
        #! Pre-parsed messages
        list<auto> m_messages = ();
        #! Current read position in pre-parsed messages
        int m_read_pos = 0;
        #! Custom trailing metadata set by the handler
        hash<auto> m_trailing_metadata();
        #! Maximum message size in bytes (0 = no limit)
        int m_max_message_size;
        #! Compression encoding for outgoing messages (server→client)
        *string m_send_encoding;
        #! Compression encoding for incoming messages (client→server)
        *string m_recv_encoding;

        #! Optional I/O-controller wake closure
        /** Forwarded by @ref ConnectHandler from @c cx."header-info".io_wake.
            When set, @ref sendStreamData() / @ref ensureHeadersSent() call
            the @c *Async Socket methods and then invoke this closure so the
            I/O thread flushes pending frames promptly.  The only HTTP/2
            code path on the server side once the sync H2 APIs are removed.
        */
        *code<nothing()> m_io_wake;
    }

    private:internal {
        #! True once the sends of the stream are bounded for restricted code (qore#9253)
        bool m_sends_restricted = False;

        #! The sender of an HTTP/2 stream, which bounds its data by the minimum rate (qoretechnologies/qore#7280); not
        #! visible to subclasses, which cannot change the checks of the rate
        *ConnectPriv::ConnectHttp2StreamSender m_h2_sender;

        #! The sender of an HTTP/3 stream, which bounds its data by the minimum rate also after the handler has
        #! returned (qoretechnologies/qore#7280); not visible to subclasses
        *ConnectPriv::ConnectHttp3StreamSender m_h3_sender;
    }

    #! Create a server stream
    /** @param socket the client Socket
        @param codec the codec for message serialization
        @param stream_id the HTTP/2 stream ID
        @param http3 whether this is an HTTP/3 connection
        @param session_id the HTTP/3 session ID (only used for HTTP/3)
        @param messages pre-parsed list of client messages
        @param max_message_size maximum message size in bytes (0 = no limit);
        defaults to @ref CONNECT_DEFAULT_MAX_MESSAGE_SIZE
        @param send_encoding optional compression encoding for outgoing messages
        (server→client); when set, all written messages are compressed
        @param recv_encoding optional compression encoding for incoming messages
        (client→server); when set, compressed frames from the client are decompressed
        @param io_wake optional async I/O-thread wake closure; when set, write
        paths invoke it after enqueuing HTTP/2 frames so the I/O thread flushes
        promptly
        @param send_timeout the maximum time that an HTTP/2 or HTTP/3 send may wait with the peer taking no data of
        the stream (see ConnectHelper::sendHttp2StreamData() and ConnectHelper::sendQuicStreamData()); a value less
        than or equal to zero removes the send-timeout bound (with \a send_min_rate set to 0, a blocked send can wait
        indefinitely)
        @param send_min_rate the minimum rate in bytes per second of the connection while the data of the stream waits
        for the client: while data that was handed to the stream at least one check interval before has not been taken
        by the client, and on HTTP/2 and HTTP/3 also while a send waits for the stream's full send buffer (see
        @ref connect_send_min_rate, ConnectHelper::sendHttp2StreamData() and ConnectHelper::sendQuicStreamData();
        since Connect 1.6); 0 (the default) disables the check
        @param send_min_rate_window the window of the minimum rate (since Connect 1.6)
        @param warning_callback logs a warning of the checks of the minimum rate, such as an error adding the timer of
        a check, after which the stream goes on without the checks until a later send arms them; if not set, the
        warning is not logged (since Connect 1.6)

        @throw SEND-RATE-ERROR \a send_min_rate is negative, or \a send_min_rate_window is not positive with a
        non-zero \a send_min_rate
        @throw CONNECT-ERROR \a http3 is set without a \a session_id
    */
    constructor(Socket socket, AbstractConnectCodec codec, int stream_id,
            bool http3, *int session_id, list<auto> messages = (),
            int max_message_size = CONNECT_DEFAULT_MAX_MESSAGE_SIZE,
            *string send_encoding, *string recv_encoding,
            *code<nothing()> io_wake, timeout send_timeout = CONNECT_DEFAULT_SEND_TIMEOUT, int send_min_rate = 0,
            timeout send_min_rate_window = CONNECT_DEFAULT_SEND_MIN_RATE_WINDOW,
            *code<nothing(string)> warning_callback) {
        if (http3 && !exists session_id) {
            throw "CONNECT-ERROR", sprintf("HTTP/3 stream %d: no session ID was given", stream_id);
        }
        if (send_min_rate) {
            # validates the settings
            SendRateMonitor rate(send_min_rate, send_min_rate_window);
        }
        m_socket = socket;
        m_codec = codec;
        m_stream_id = stream_id;
        m_http3 = http3;
        m_session_id = session_id;
        m_messages = messages;
        m_max_message_size = max_message_size;
        m_send_encoding = send_encoding;
        m_recv_encoding = recv_encoding;
        m_io_wake = io_wake;
        m_send_timeout = send_timeout;
        m_send_min_rate = send_min_rate;
        m_send_min_rate_window = send_min_rate_window;
        if (!http3) {
            m_h2_sender = new ConnectPriv::ConnectHttp2StreamSender(socket, stream_id, io_wake, send_min_rate,
                send_min_rate_window, warning_callback);
        } else {
            # the session ID is set: checked above
            m_h3_sender = new ConnectPriv::ConnectHttp3StreamSender(socket, session_id ?? 0, stream_id, send_min_rate,
                send_min_rate_window, warning_callback);
        }
    }

    #! Returns the minimum rate in bytes per second of the sends of the stream while their data waits for the client
    /** The rate of the listener of the request, which the handler gives the stream (see
        ConnectHandler::getSendMinRate() and @ref connect_send_min_rate); 0 if there is none

        @since Connect 1.6
    */
    int getSendMinRate() {
        return m_send_min_rate;
    }

    #! Returns the window of the minimum rate of the sends of the stream
    /** @since Connect 1.6
    */
    timeout getSendMinRateWindow() {
        return m_send_min_rate_window;
    }

    #! Returns the HTTP/2 or HTTP/3 stream ID of the request
    /** @since Connect 1.3
    */
    int getStreamId() {
        return m_stream_id;
    }

    #! Returns the HTTP/3 session ID of the request, or @ref nothing for HTTP/2
    /** @since Connect 1.3
    */
    *int getSessionId() {
        return m_session_id;
    }

    #! Read the next client message
    /** Returns pre-parsed messages one at a time.

        @param timeout_ms ignored; retained for API compatibility

        @return the next deserialized message (@ref NULL for an empty message whose deserialized value is
        @ref nothing, such as JSON \c null), or @ref nothing when all messages have been read.  Note that a valid
        message can be a falsy value in Qore (such as @ref NULL, an empty hash `{}`, `0`, `""`, `False`, or `()`);
        callers must read into an \c auto (or \c *auto) variable and test with \c exists (e.g.
        `while (exists (*auto msg = stream.read()))`), or use @ref readsDone(), rather than testing truthiness or
        assigning to a typed nullable variable such as `*hash<auto> msg = stream.read()` (which converts @ref NULL
        to @ref nothing and stops at an empty message)
    */
    *auto read(*timeout timeout_ms) {
        # a method's response after restricted code read the messages is bounded (checkRestrictedSend())
        checkRestrictedSend();
        if (m_read_pos >= m_messages.size()) {
            return NOTHING;
        }
        auto msg = m_messages[m_read_pos++];
        return exists msg ? msg : NULL;
    }

    #! Write a response message to the client
    /** For server-streaming and bidirectional-streaming handlers.
        Serializes, frames, and sends a Connect message.

        @param message the message data to send
    */
    write(auto message) {
        # bounds the socket for restricted code first (checkRestrictedSend())
        ensureHeadersSent();
        binary encoded = m_codec.serialize(message);
        int flags = 0;
        if (m_send_encoding) {
            encoded = ConnectCompression::compress(encoded, m_send_encoding);
            flags = CONNECT_FLAG_COMPRESSED;
        }
        binary framed = ConnectHelper::frameMessage(encoded, flags);
        sendStreamData(framed, False);
    }

    #! Sends a message that is already framed on the stream of the response
    /** The handler of the request sends the end of the response with it: a framed message (see
        ConnectHelper::frameMessage()) or the EndStreamResponse (see ConnectHelper::frameEndStream()), with
        \a end_stream set for the last frame.  The response headers are sent first if they have not been.  The send is
        bounded as those of @ref write() are (see @ref connect_send_min_rate).

        @param frame the framed message
        @param end_stream ends the stream after the frame

        @throw STREAM-SEND-TIMEOUT the client took less than the minimum rate of its connection, or took no data for
        the send timeout; the frame was not sent, and the stream was reset (HTTP/2) or cancelled (HTTP/3)

        @since Connect 1.6
    */
    sendFrame(binary frame, bool end_stream = False) {
        ensureHeadersSent();
        sendStreamData(frame, end_stream);
    }

    #! Check if all client messages have been consumed
    /** @return True if all messages have been read
    */
    bool readsDone() {
        checkRestrictedSend();
        return m_read_pos >= m_messages.size();
    }

    #! Set custom trailing metadata to send with the response
    /** @param metadata the trailing metadata key-value pairs
    */
    setTrailingMetadata(hash<auto> metadata) {
        checkRestrictedSend();
        map m_trailing_metadata{$1.key} = $1.value, metadata.pairIterator();
    }

    #! Get the custom trailing metadata set by the handler
    /** @return the custom trailing metadata
    */
    hash<auto> getTrailingMetadata() {
        return m_trailing_metadata;
    }

    #! Ensure response headers have been sent
    /** Called automatically by write(), but also called by the handler
        before sending the EndStreamResponse in case the handler wrote nothing.
    */
    ensureHeadersSent() {
        checkRestrictedSend();
        if (!m_headers_sent) {
            hash<auto> headers = {
                "content-type": ConnectStreamContentTypePrefix + m_codec.name(),
            };
            if (m_send_encoding) {
                headers{ConnectContentEncodingHeader} = m_send_encoding;
            }
            if (m_http3) {
                m_socket.submitQuicResponseStreaming(m_session_id, m_stream_id, 200, headers);
            } else {
                m_socket.submitHttp2StreamingResponseHeaders(m_stream_id, 200, headers);
                if (m_io_wake) {
                    m_io_wake();
                }
            }
            m_headers_sent = True;
        }
    }

    #! Bounds the sends of the socket of the request like those of a method of restricted code when restricted code
    #! sends through the stream (qore#9253)
    /** A method that trusted code registered may run code of restricted code with the stream (a closure of a
        sandboxed Program that it calls): once restricted code reads the stream's messages, sends through the stream
        or gives it metadata, the socket of the request refuses every send of a response while the server has a
        response filter, also one that is set later (see @ref ConnectHandler::restrictResponseSends()), and so also
        the response that the server sends for the method afterwards; the sends of trusted code before are not
        affected.  Data that trusted code obtains from restricted code otherwise, and writes or returns itself, is
        the output of trusted code.
    */
    private:internal checkRestrictedSend() {
        if (!m_sends_restricted && SandboxManager::isRestricted()) {
            ConnectHandler::restrictResponseSends(m_socket, {"header-info": {"http2": !m_http3, "http3": m_http3}});
            m_sends_restricted = True;
        }
    }

    #! Send data on the transport stream
    private sendStreamData(binary data, bool end_stream) {
        if (m_http3) {
            # bounded by the time without progress (qoretechnologies/qore#7282) and by the minimum rate of the
            # connection while the send waits, and the data handed to the stream is charged to the client until the
            # client has acknowledged it, also after the handler has returned (qoretechnologies/qore#7280)
            m_h3_sender.send(data, end_stream, m_send_timeout, m_io_wake);
        } else {
            # Waits for flow-control window credit when the stream's send buffer is full (qoretechnologies/qore#9504),
            # bounded by m_send_timeout and by the minimum rate of the connection; data handed to the stream is
            # charged to the client until the client has taken it, also after the handler has returned
            # (qoretechnologies/qore#7280)
            m_h2_sender.send(data, end_stream, m_send_timeout);
        }
    }
}

} # namespace Connect
