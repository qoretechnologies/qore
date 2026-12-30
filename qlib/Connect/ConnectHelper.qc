# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file ConnectHelper.qc Connect protocol framing and utilities

/*  ConnectHelper.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Connect datagram frame info hashdecl
public hashdecl ConnectDatagramFrameInfo {
    #! Frame flags (combination of CONNECT_FLAG_* constants)
    int flags;
    #! Sequence number (0-255, wrapping application-level ordering hint)
    int seq;
    #! Frame payload data
    binary data;
}

#! Connect frame info hashdecl
public hashdecl ConnectFrameInfo {
    #! Frame flags (combination of CONNECT_FLAG_* constants)
    int flags;
    #! Frame payload data
    binary data;
}

#! Connect end-of-stream info hashdecl
public hashdecl ConnectEndStreamInfo {
    #! Optional trailing metadata
    *hash<auto> metadata;
    #! Optional error (present if the stream ended with an error)
    *hash<ConnectErrorInfo> error;
}

#! Connect call options hashdecl
public hashdecl ConnectCallOptions {
    #! Request timeout in milliseconds
    *int timeout_ms;
    #! Request metadata (sent as HTTP headers)
    *hash<string, string> metadata;
    #! Content encoding (e.g., \c "gzip")
    *string encoding;
}

#! RPC type constants
public const CONNECT_RPC_UNARY = 0;

#! Server-streaming RPC type
public const CONNECT_RPC_SERVER_STREAM = 1;

#! Client-streaming RPC type
public const CONNECT_RPC_CLIENT_STREAM = 2;

#! Bidirectional streaming RPC type
public const CONNECT_RPC_BIDI = 3;

#! Datagram fire-and-forget RPC type (client→server, no response)
public const CONNECT_RPC_DATAGRAM_FIRE_AND_FORGET = 4;

#! Datagram bidirectional RPC type (unreliable both directions)
public const CONNECT_RPC_DATAGRAM_BIDI = 5;

#! Content-Type prefix for unary requests: application/{codec}
public const ConnectContentTypePrefix = "application/";

#! Content-Type prefix for streaming requests: application/connect+{codec}
public const ConnectStreamContentTypePrefix = "application/connect+";

#! Content-Type prefix for datagram requests: application/connect+datagram+{codec}
public const ConnectDatagramContentTypePrefix = "application/connect+datagram+";

#! Connect protocol version header name
public const ConnectProtocolVersionHeader = "connect-protocol-version";

#! Connect protocol version value
public const ConnectProtocolVersion = "1";

#! Connect timeout header name
public const ConnectTimeoutHeader = "connect-timeout-ms";

#! Connect content encoding header for streaming
public const ConnectContentEncodingHeader = "connect-content-encoding";

#! Connect accept encoding header for streaming
public const ConnectAcceptEncodingHeader = "connect-accept-encoding";

#! Envelope flag: payload is compressed (bit 0)
public const CONNECT_FLAG_COMPRESSED = 0x01;

#! Envelope flag: end-of-stream marker (bit 1)
public const CONNECT_FLAG_END_STREAM = 0x02;

#! Datagram envelope flag: request application-level ACK (bit 2)
public const CONNECT_FLAG_DATAGRAM_ACK_REQ = 0x04;

#! Datagram envelope flag: payload is an error (bit 3)
public const CONNECT_FLAG_DATAGRAM_ERROR = 0x08;

#! Capsule-Protocol header name (RFC 9297)
public const ConnectCapsuleProtocolHeader = "capsule-protocol";

#! Default maximum message size: 4 MB (matches gRPC default)
/** Used to prevent unbounded memory allocation from malicious or malformed
    frames that declare very large payload sizes.
*/
public const CONNECT_DEFAULT_MAX_MESSAGE_SIZE = 4 * 1024 * 1024;

#! Default server limit for the sum of decompressed bytes of compressed frames in a streaming request body: 64 MiB
/** Applies to @ref ConnectHandler (client streams default to 0 / unlimited) and counts only compressed frames;
    uncompressed frames are not counted toward this limit.

    @since Connect 1.14
*/
public const CONNECT_DEFAULT_MAX_DECOMPRESSED_BODY_SIZE = 64 * 1024 * 1024;

#! Default time that a server send on an HTTP/3 stream may make no progress: 30 seconds
/** A send waits while the stream's send buffer is full; it fails when the peer acknowledges no data of the stream
    for this time (see ConnectHelper::sendQuicStreamData(), qoretechnologies/qore#7282)
*/
public const CONNECT_DEFAULT_SEND_TIMEOUT = 30s;

#! Default window of the minimum rate of a server's sends on an HTTP/2 or HTTP/3 stream: 60 seconds
/** See @ref connect_send_min_rate and ConnectHelper::sendQuicStreamData() (qoretechnologies/qore#7280)

    @since Connect 1.6
*/
public const CONNECT_DEFAULT_SEND_MIN_RATE_WINDOW = 60s;

#! Connect protocol framing and header utility class
/** Provides static methods for Connect message framing, header construction,
    and EndStreamResponse serialization.

    Connect message framing format (same 5-byte envelope as gRPC):
    - 1 byte: flags (bit 0 = compressed, bit 1 = end-of-stream)
    - 4 bytes: big-endian payload length
    - N bytes: payload data
*/
public class ConnectHelper {
    #! Frame a binary message with the Connect 5-byte envelope header
    /** @param payload the message payload
        @param flags envelope flags (combination of \c CONNECT_FLAG_* constants)
        @return the framed message (5-byte header + payload)
    */
    static binary frameMessage(binary payload, int flags = 0) {
        int len = payload.size();
        string header_str = chr(flags & 0xFF);
        header_str += chr((len >> 24) & 0xFF);
        header_str += chr((len >> 16) & 0xFF);
        header_str += chr((len >> 8) & 0xFF);
        header_str += chr(len & 0xFF);
        return binary(header_str) + payload;
    }

    #! Parse a Connect-framed message
    /** @param data the framed message data (must be >= 5 bytes)
        @param max_message_size optional maximum payload size in bytes; 0 means no limit;
        if not provided, no size validation is performed (caller is responsible)

        @return the frame info with flags and payload

        @throw CONNECT-FRAMING-ERROR if the data is too short or declares more bytes
        than available
        @throw CONNECT-MESSAGE-SIZE-ERROR if the declared payload exceeds max_message_size
    */
    static hash<ConnectFrameInfo> unframeMessage(binary data, *int max_message_size) {
        if (data.size() < 5) {
            throw "CONNECT-FRAMING-ERROR",
                sprintf("Connect frame too short: %d bytes (minimum 5)", data.size());
        }
        int flags = data[0];
        int len = (data[1] << 24) | (data[2] << 16) | (data[3] << 8) | data[4];
        if (max_message_size > 0 && len > max_message_size) {
            throw "CONNECT-MESSAGE-SIZE-ERROR",
                sprintf("Connect frame payload size %d exceeds maximum %d bytes",
                    len, max_message_size);
        }
        if (data.size() < 5 + len) {
            throw "CONNECT-FRAMING-ERROR",
                sprintf("Connect frame declares %d bytes but only %d available",
                    len, data.size() - 5);
        }
        return <ConnectFrameInfo>{
            "flags": flags,
            "data": data.substr(5, len),
        };
    }

    #! Parse multiple concatenated Connect-framed messages
    /** @param data the buffer containing one or more framed messages
        @param max_message_size optional maximum payload size in bytes per frame; 0 means no limit

        @return a list of frame info hashes

        @throw CONNECT-FRAMING-ERROR if any frame is malformed
        @throw CONNECT-MESSAGE-SIZE-ERROR if any frame payload exceeds max_message_size
    */
    static list<hash<ConnectFrameInfo>> unframeMessages(binary data, *int max_message_size) {
        list<hash<ConnectFrameInfo>> messages = ();
        int offset = 0;
        while (offset < data.size()) {
            if (data.size() - offset < 5) {
                throw "CONNECT-FRAMING-ERROR",
                    sprintf("incomplete Connect frame header at offset %d: %d bytes remaining",
                        offset, data.size() - offset);
            }
            int flags = data[offset];
            int len = (data[offset + 1] << 24) | (data[offset + 2] << 16)
                | (data[offset + 3] << 8) | data[offset + 4];
            if (max_message_size > 0 && len > max_message_size) {
                throw "CONNECT-MESSAGE-SIZE-ERROR",
                    sprintf("Connect frame payload size %d at offset %d exceeds maximum %d bytes",
                        len, offset, max_message_size);
            }
            if (data.size() - offset - 5 < len) {
                throw "CONNECT-FRAMING-ERROR",
                    sprintf("incomplete Connect frame at offset %d: declares %d bytes but only "
                        "%d available", offset, len, data.size() - offset - 5);
            }
            messages += <ConnectFrameInfo>{
                "flags": flags,
                "data": data.substr(offset + 5, len),
            };
            offset += 5 + len;
        }
        return messages;
    }

    #! Get the size of the next complete Connect frame in a buffer
    /** @param buf the buffer to check
        @return the total frame size (5 + payload), or -1 if the buffer does not
        contain a complete frame
    */
    static int nextFrameSize(binary buf) {
        if (buf.size() < 5) {
            return -1;
        }
        int len = (buf[1] << 24) | (buf[2] << 16) | (buf[3] << 8) | buf[4];
        int total = 5 + len;
        if (buf.size() < total) {
            return -1;
        }
        return total;
    }

    #! Sends data on a server's HTTP/3 stream, waiting while the stream's send buffer is full
    /** @ref Qore::Socket::submitQuicStreamData() "submitQuicStreamData()" refuses data while the stream's send buffer
        is full; the send then waits for the buffer to drain and tries again.  The wait is bounded by the time without
        progress: it starts again whenever the peer has acknowledged more of the stream's data (see
        @ref Qore::Socket::getQuicStreamAckedBytes() "getQuicStreamAckedBytes()"), so that a peer that takes a large
        response slowly is not cut off, while a peer that takes nothing cannot hold the sending thread for as long as
        its connection lasts (qoretechnologies/qore#7282).  A stream that has ended with the send still refused (for
        example on a closed session) ends the wait at once, instead of retrying without end.

        With a minimum rate, a send that waits is also bounded by the minimum rate of the stream's connection, which
        is measured across all the streams of the connection while one of them waits for the client (see
        @ref Qore::Socket::checkQuicStreamSendRate() "Socket::checkQuicStreamSendRate()"), so that a client that
        keeps taking very little data cannot hold the sending thread either (qoretechnologies/qore#7280).

        When the send fails, the stream is cancelled, so that the client sees the stream end with an error.

        @param s the socket of the request (the handler socket)
        @param session_id the HTTP/3 session ID
        @param stream_id the HTTP/3 stream ID
        @param data the data to send
        @param end_stream if @ref True, the stream is ended after the data
        @param send_timeout the maximum time that the peer may acknowledge no data of the stream; a value less than or
        equal to zero waits without a limit
        @param io_wake an optional closure that wakes the async I/O controller, so that the data already queued is
        sent
        @param min_rate the minimum rate in bytes per second at which the client must take the data while the send
        waits for it; it applies to the connection: a listener rate that is not set or is 0 means that the connection
        has no rate and this rate applies; when both exist, the connection's rate (set when it was accepted, from the
        \c stream_send_min_rate listener option of the HTTP server) governs, also with 0, as the listener's rate is
        a floor; 0 (the default) exempts this send from the check only on a connection without a rate
        @param min_rate_window the window of the minimum rate

        @throw STREAM-SEND-TIMEOUT the peer acknowledged no data for \a send_timeout, its connection took less than
        the minimum rate while the send waited, or the stream ended with its send buffer full; the data was not sent,
        and the stream was cancelled
        @throw SEND-RATE-ERROR \a min_rate is negative, or \a min_rate_window is not positive with a non-zero
        \a min_rate
        @throw QUIC-STREAM-CLOSED the connection is closed while the stream's send buffer is full (the description
        names the cause of the close; see @ref Qore::Socket::submitQuicStreamData() "submitQuicStreamData()"); the
        data was not sent

        @since Connect 1.3
    */
    static sendQuicStreamData(Socket s, int session_id, int stream_id, binary data, bool end_stream,
            timeout send_timeout = CONNECT_DEFAULT_SEND_TIMEOUT, *code<nothing()> io_wake, int min_rate = 0,
            timeout min_rate_window = CONNECT_DEFAULT_SEND_MIN_RATE_WINDOW) {
        # the longest time between two checks of the minimum rate while the send waits, in milliseconds
        # 0 while the rate is disabled, as the member that keeps it
        int check_ms = 0;
        if (min_rate) {
            # validates the settings, and gives the check interval that the connection's measurement uses
            SendRateMonitor rate(min_rate, min_rate_window);
            check_ms = rate.getCheckInterval();
        }
        # the deadline moves only when the acknowledged count grows, so an unknown count (-1: the stream or the
        # session is gone) never extends it (as qore#7252 does for the stream contexts)
        *int stall_deadline;
        int last_acked = -1;
        # the waits in a row that found the stream ended, with the send still refused
        int ended_waits = 0;
        # True once this send has waited with a minimum rate: the connection counts the wait until it is ended
        bool rate_wait;
        # True once the check interval of the connection's rate, which governs, was read at the first wait
        bool conn_check_read;
        on_error if (rate_wait) {
            try {
                s.checkQuicStreamSendRate(session_id, stream_id, False, min_rate, min_rate_window);
            } catch () {
                # the stream or its session is gone, which ends the wait
            }
        }
        while (s.submitQuicStreamData(session_id, stream_id, data, end_stream) == 1) {
            # the data already queued must be sent before the stream can drain
            if (io_wake) {
                io_wake();
            }
            int wait_ms = -1;
            if (send_timeout > 0) {
                int now = clock_get_monotonic_us() / 1000;
                int acked = s.getQuicStreamAckedBytes(session_id, stream_id);
                if (!stall_deadline || acked > last_acked) {
                    last_acked = acked;
                    stall_deadline = now + send_timeout;
                }
                wait_ms = stall_deadline - now;
                if (wait_ms <= 0) {
                    ConnectHelper::cancelQuicStream(s, session_id, stream_id);
                    throw "STREAM-SEND-TIMEOUT", sprintf("HTTP/3 stream %d: the send buffer did not drain within %d "
                        "ms and the peer acknowledged no data meanwhile; %d bytes were not sent", stream_id,
                        send_timeout, data.size());
                }
            }
            # the minimum rate of the connection, across its streams, while this send waits for the client
            # (qoretechnologies/qore#7280); the wait is then capped at the rate's check interval
            if (min_rate) {
                if (!conn_check_read) {
                    conn_check_read = True;
                    int conn_ms = ConnectHelper::getConnectionCheckInterval(s, session_id);
                    if (conn_ms > 0) {
                        check_ms = conn_ms;
                    }
                }
                rate_wait = True;
                bool below;
                try {
                    below = s.checkQuicStreamSendRate(session_id, stream_id, True, min_rate, min_rate_window);
                } catch (hash<ExceptionInfo> ex) {
                    # the stream or its session is gone: the next send reports the state of the stream
                }
                if (below) {
                    ConnectHelper::cancelQuicStream(s, session_id, stream_id);
                    throw "STREAM-SEND-TIMEOUT", sprintf("HTTP/3 stream %d: the peer took less than the minimum "
                        "rate of %d bytes/s on its connection; %d bytes were not sent", stream_id,
                        ConnectHelper::getDecidingRate(s, session_id, min_rate), data.size());
                }
                wait_ms = wait_ms < 0 ? check_ms : min(wait_ms, check_ms);
            }
            # 0: drained, 1: timed out, -1: the stream has no data staged any more (sent or closed); the send is made
            # again in each case; a stream that has ended and still refuses it will never take it
            if (s.waitForQuicStreamDrain(session_id, stream_id, wait_ms) >= 0) {
                ended_waits = 0;
            } else if (++ended_waits > 1) {
                ConnectHelper::cancelQuicStream(s, session_id, stream_id);
                throw "STREAM-SEND-TIMEOUT", sprintf("HTTP/3 stream %d: the stream ended with its send buffer full; "
                    "%d bytes were not sent", stream_id, data.size());
            }
        }
        # the wait ends; one that used up the connection's credit between two checks is decided here, so that no
        # verdict is left for a later send; the end of the stream has nothing more to bound
        if (rate_wait) {
            bool below;
            try {
                below = s.checkQuicStreamSendRate(session_id, stream_id, False, min_rate, min_rate_window);
            } catch (hash<ExceptionInfo> ex) {
                # the stream or its session is gone: nothing more is measured
            }
            if (below && !end_stream) {
                ConnectHelper::cancelQuicStream(s, session_id, stream_id);
                throw "STREAM-SEND-TIMEOUT", sprintf("HTTP/3 stream %d: the peer took less than the minimum rate of "
                    "%d bytes/s on its connection", stream_id, ConnectHelper::getDecidingRate(s, session_id, min_rate));
            }
        }
    }

    #! Returns the rate that a verdict of a connection was reached with: the connection's, else the send's
    private static int getDecidingRate(Socket s, int session_id, int min_rate) {
        try {
            int rate = s.getQuicSendMinRate(session_id);
            if (rate > 0) {
                return rate;
            }
        } catch (hash<ExceptionInfo> ex) {
            # the session is gone
        }
        return min_rate;
    }

    #! Returns the check interval of the connection's minimum rate in milliseconds, or -1 if it has none or is gone
    private static int getConnectionCheckInterval(Socket s, int session_id) {
        try {
            return s.getQuicSendRateCheckInterval(session_id);
        } catch (hash<ExceptionInfo> ex) {
            # the session is gone: the send reports the state of the stream
            return -1;
        }
    }

    #! Sends data on an HTTP/2 stream, waiting for flow-control window credit when the stream's send buffer is full
    /** When @ref Qore::Socket::sendHttp2StreamData() "Socket::sendHttp2StreamData()" raises \c HTTP2-FLOW-CONTROL
        because the stream's send buffer is full, this method wakes the async I/O controller (if \a io_wake is set)
        and waits via @ref Qore::Socket::waitForHttp2StreamDrain() "Socket::waitForHttp2StreamDrain()" for the peer to
        grant flow-control window credit (\c WINDOW_UPDATE).

        The wait is bounded by \a send_timeout (maximum time with no progress in
        @ref Qore::Socket::getHttp2StreamTakenBytes() "Socket::getHttp2StreamTakenBytes()") and, when \a min_rate is
        non-zero, by the connection's minimum send rate via
        @ref Qore::Socket::checkHttp2StreamSendRate() "Socket::checkHttp2StreamSendRate()".  If either bound is
        exceeded, the stream is reset (@ref Qore::Socket::resetHttp2Stream() "Socket::resetHttp2Stream()") and
        \c STREAM-SEND-TIMEOUT is thrown.

        @param s the Socket of the HTTP/2 connection
        @param stream_id the HTTP/2 stream ID
        @param data the data to send
        @param end_stream whether to set \c END_STREAM on the frame
        @param send_timeout maximum time to wait with the peer taking no data; a value <= 0 disables the stall timeout
        @param io_wake optional async I/O-thread wake closure
        @param min_rate minimum send rate in bytes per second on the connection while waiting; 0 disables the rate check
        @param min_rate_window window for \a min_rate

        @throw SEND-RATE-ERROR \a min_rate is negative, or \a min_rate_window is not positive with a non-zero
        \a min_rate
        @throw STREAM-SEND-TIMEOUT the peer took no data for \a send_timeout, took less than the minimum rate on its
        connection, or the stream ended with its send buffer full

        @since Connect 1.5
    */
    static sendHttp2StreamData(Socket s, int stream_id, binary data, bool end_stream,
            timeout send_timeout = CONNECT_DEFAULT_SEND_TIMEOUT, *code<nothing()> io_wake, int min_rate = 0,
            timeout min_rate_window = CONNECT_DEFAULT_SEND_MIN_RATE_WINDOW) {
        int check_ms = 0;
        if (min_rate) {
            SendRateMonitor rate(min_rate, min_rate_window);
            check_ms = rate.getCheckInterval();
        }
        *int stall_deadline;
        int last_taken = -1;
        int ended_waits = 0;
        bool rate_wait;
        bool conn_check_read;
        on_error if (rate_wait) {
            try {
                s.checkHttp2StreamSendRate(stream_id, False, min_rate, min_rate_window);
            } catch () {
                # the stream or its session is gone, which ends the wait
            }
        }
        while (True) {
            try {
                s.sendHttp2StreamData(stream_id, data, end_stream);
                break;
            } catch (hash<ExceptionInfo> ex) {
                if (ex.err != "HTTP2-FLOW-CONTROL") {
                    rethrow;
                }
            }
            # the data already queued must be flushed before the peer can send WINDOW_UPDATE
            if (io_wake) {
                io_wake();
            }
            int wait_ms = -1;
            if (send_timeout > 0) {
                int now = clock_get_monotonic_us() / 1000;
                int taken = -1;
                try {
                    taken = s.getHttp2StreamTakenBytes(stream_id);
                } catch (hash<ExceptionInfo> ex) {
                    # the session is gone; taken stays -1 so the deadline is not extended
                }
                if (!stall_deadline || taken > last_taken) {
                    last_taken = taken;
                    stall_deadline = now + send_timeout;
                }
                wait_ms = stall_deadline - now;
                if (wait_ms <= 0) {
                    ConnectHelper::resetHttp2Stream(s, stream_id);
                    throw "STREAM-SEND-TIMEOUT", sprintf("HTTP/2 stream %d: the send buffer did not drain within %d "
                        "ms and the peer took no data meanwhile; %d bytes were not sent", stream_id,
                        send_timeout, data.size());
                }
            }
            # the minimum rate of the connection, across its streams, while this send waits for window credit
            # (qoretechnologies/qore#7280, qoretechnologies/qore#9504); the wait is capped at the rate's check interval
            if (min_rate) {
                if (!conn_check_read) {
                    conn_check_read = True;
                    int conn_ms = ConnectHelper::getHttp2ConnectionCheckInterval(s);
                    if (conn_ms > 0) {
                        check_ms = conn_ms;
                    }
                }
                rate_wait = True;
                bool below;
                try {
                    below = s.checkHttp2StreamSendRate(stream_id, True, min_rate, min_rate_window);
                } catch (hash<ExceptionInfo> ex) {
                    # the stream or its session is gone: the next send reports the state of the stream
                }
                if (below) {
                    ConnectHelper::resetHttp2Stream(s, stream_id);
                    throw "STREAM-SEND-TIMEOUT", sprintf("HTTP/2 stream %d: the peer took less than the minimum "
                        "rate of %d bytes/s on its connection; %d bytes were not sent", stream_id,
                        ConnectHelper::getHttp2DecidingRate(s, min_rate), data.size());
                }
                wait_ms = wait_ms < 0 ? check_ms : min(wait_ms, check_ms);
            }
            # 0: drained, 1: timed out, -1: stream not found or closed; retry in each case;
            # a stream that has ended and still refuses it will never take it
            if (s.waitForHttp2StreamDrain(stream_id, wait_ms) >= 0) {
                ended_waits = 0;
            } else if (++ended_waits > 1) {
                ConnectHelper::resetHttp2Stream(s, stream_id);
                throw "STREAM-SEND-TIMEOUT", sprintf("HTTP/2 stream %d: the stream ended with its send buffer full; "
                    "%d bytes were not sent", stream_id, data.size());
            }
        }
        if (io_wake) {
            io_wake();
        }
        # end the rate wait; if the connection's credit ran out between checks, decide here
        if (rate_wait) {
            bool below;
            try {
                below = s.checkHttp2StreamSendRate(stream_id, False, min_rate, min_rate_window);
            } catch (hash<ExceptionInfo> ex) {
                # the stream or its session is gone: nothing more is measured
            }
            if (below && !end_stream) {
                ConnectHelper::resetHttp2Stream(s, stream_id);
                throw "STREAM-SEND-TIMEOUT", sprintf("HTTP/2 stream %d: the peer took less than the minimum rate of "
                    "%d bytes/s on its connection", stream_id, ConnectHelper::getHttp2DecidingRate(s, min_rate));
            }
        }
    }

    #! Resets an HTTP/2 stream; ignores errors if the stream or session is already gone
    private:internal static resetHttp2Stream(Socket s, int stream_id) {
        try {
            s.resetHttp2Stream(stream_id);
        } catch (hash<ExceptionInfo> ex) {
            # the stream or its session is gone already
        }
    }

    #! Returns the deciding minimum rate for an HTTP/2 connection: the connection's, else \a min_rate
    private:internal static int getHttp2DecidingRate(Socket s, int min_rate) {
        try {
            int rate = s.getHttp2SendMinRate();
            if (rate > 0) {
                return rate;
            }
        } catch (hash<ExceptionInfo> ex) {
            # the session is gone
        }
        return min_rate;
    }

    #! Returns the check interval of the HTTP/2 connection's minimum rate in milliseconds, or -1 if none or gone
    private:internal static int getHttp2ConnectionCheckInterval(Socket s) {
        try {
            return s.getHttp2SendRateCheckInterval();
        } catch (hash<ExceptionInfo> ex) {
            # the session is gone
            return -1;
        }
    }

    #! Cancels a server's HTTP/3 stream after a failed send; an error (the stream or the session is gone) is ignored
    private static cancelQuicStream(Socket s, int session_id, int stream_id) {
        try {
            s.cancelQuicStream(session_id, stream_id);
        } catch (hash<ExceptionInfo> ex) {
        }
    }

    #! Frame an EndStreamResponse message
    /** The EndStreamResponse is always JSON per the Connect spec, regardless of
        the codec used for messages. It is sent as the final frame in a streaming
        response with the \c CONNECT_FLAG_END_STREAM flag set.

        @param metadata optional trailing metadata
        @param error optional error info

        @return the framed EndStreamResponse (5-byte header + JSON payload)
    */
    static binary frameEndStream(*hash<auto> metadata, *hash<ConnectErrorInfo> error) {
        hash<auto> obj();
        if (metadata) {
            obj.metadata = metadata;
        }
        if (error) {
            hash<auto> err_obj = {"code": error.code};
            if (error.message.val()) {
                err_obj.message = error.message;
            }
            obj.error = err_obj;
        }
        string json = make_json(obj);
        return ConnectHelper::frameMessage(binary(json), CONNECT_FLAG_END_STREAM);
    }

    #! Parse an EndStreamResponse message from a frame payload
    /** @param data the frame payload (JSON-encoded EndStreamResponse)
        @return the parsed end-of-stream info
    */
    static hash<ConnectEndStreamInfo> parseEndStream(binary data) {
        string json = data.toString("utf-8");
        hash<auto> obj;
        obj = parse_json(json, json_peer_parse_options());
        hash<ConnectEndStreamInfo> result();
        if (obj.metadata) {
            result.metadata = obj.metadata;
        }
        # an error without a code is still an error (qore#10016)
        if (exists obj.error) {
            result.error = <ConnectErrorInfo>{
                "code": obj.error.code ?? CONNECT_ERROR_UNKNOWN,
                "message": obj.error.message,
            };
        }
        return result;
    }

    #! Frame a datagram message with the 2-byte envelope (flags + seq)
    /** Datagram envelope format (minimal for low-latency):
        - Byte 0: flags (\c CONNECT_FLAG_COMPRESSED, \c CONNECT_FLAG_DATAGRAM_ACK_REQ,
          \c CONNECT_FLAG_DATAGRAM_ERROR)
        - Byte 1: sequence number (0-255, wrapping)
        - Bytes 2+: codec-encoded payload

        No length field — QUIC datagrams are self-delimiting.

        @param payload the message payload
        @param flags envelope flags (combination of \c CONNECT_FLAG_* constants)
        @param seq application-level sequence number (0-255)
        @return the framed datagram (2-byte header + payload)
    */
    static binary frameDatagramMessage(binary payload, int flags = 0, int seq = 0) {
        string header_str = chr(flags & 0xFF);
        header_str += chr(seq & 0xFF);
        return binary(header_str) + payload;
    }

    #! Parse a datagram-framed message
    /** @param data the framed datagram data (must be >= 2 bytes)
        @return the datagram frame info with flags, sequence number, and payload

        @throw CONNECT-FRAMING-ERROR if the data is too short
    */
    static hash<ConnectDatagramFrameInfo> unframeDatagramMessage(binary data) {
        if (data.size() < 2) {
            throw "CONNECT-FRAMING-ERROR",
                sprintf("Connect datagram frame too short: %d bytes (minimum 2)", data.size());
        }
        return <ConnectDatagramFrameInfo>{
            "flags": data[0],
            "seq": data[1],
            "data": data.size() > 2 ? data.substr(2) : binary(),
        };
    }

    #! Build HTTP headers for a datagram channel setup request
    /** @param codec_name the codec name (e.g., \c "yaml")
        @param opts optional call options
        @return the HTTP headers hash
    */
    static hash<string, string> buildDatagramRequestHeaders(string codec_name,
            *hash<ConnectCallOptions> opts) {
        hash<string, string> headers = {
            "content-type": ConnectDatagramContentTypePrefix + codec_name,
            ConnectProtocolVersionHeader: ConnectProtocolVersion,
            ConnectCapsuleProtocolHeader: "?1",
        };
        if (opts.timeout_ms) {
            headers{ConnectTimeoutHeader} = string(opts.timeout_ms);
        }
        if (opts.metadata) {
            map headers{$1.key} = $1.value, opts.metadata.pairIterator();
        }
        return headers;
    }

    #! Build HTTP headers for a unary Connect request
    /** @param codec_name the codec name (e.g., \c "yaml")
        @param opts optional call options

        @return the HTTP headers hash
    */
    static hash<string, string> buildUnaryRequestHeaders(string codec_name,
            *hash<ConnectCallOptions> opts) {
        hash<string, string> headers = {
            "content-type": ConnectContentTypePrefix + codec_name,
            ConnectProtocolVersionHeader: ConnectProtocolVersion,
        };
        if (opts.timeout_ms) {
            headers{ConnectTimeoutHeader} = string(opts.timeout_ms);
        }
        if (opts.encoding) {
            headers."content-encoding" = opts.encoding;
        }
        if (opts.metadata) {
            map headers{$1.key} = $1.value, opts.metadata.pairIterator();
        }
        return headers;
    }

    #! Build HTTP headers for a streaming Connect request
    /** @param codec_name the codec name (e.g., \c "yaml")
        @param opts optional call options

        @return the HTTP headers hash
    */
    static hash<string, string> buildStreamRequestHeaders(string codec_name,
            *hash<ConnectCallOptions> opts) {
        hash<string, string> headers = {
            "content-type": ConnectStreamContentTypePrefix + codec_name,
            ConnectProtocolVersionHeader: ConnectProtocolVersion,
        };
        if (opts.timeout_ms) {
            headers{ConnectTimeoutHeader} = string(opts.timeout_ms);
        }
        if (opts.encoding) {
            headers{ConnectContentEncodingHeader} = opts.encoding;
            # Also advertise that we accept compressed responses
            headers{ConnectAcceptEncodingHeader} = ConnectCompression::acceptEncodingValue();
        }
        if (opts.metadata) {
            map headers{$1.key} = $1.value, opts.metadata.pairIterator();
        }
        return headers;
    }

    #! Extract the codec name from a Content-Type header value
    /** @param content_type the Content-Type header value
        @return a hash with \c codec_name and \c streaming keys, or NOTHING
        if the content type is not a valid Connect content type

        @since %Connect 1.26 all YAML types (@ref Mime::YamlMimeTypes "YamlMimeTypes") are read as
        \c application/yaml
    */
    static *hash<auto> parseContentType(string content_type) {
        # Strip parameters (;charset=... etc)
        int semi = content_type.find(";");
        if (semi >= 0) {
            content_type = trim(content_type.substr(0, semi));
        }
        content_type = content_type.lwr();

        # the data stream and REST clients of Qore send unary requests with "text/x-yaml"
        if (YamlMimeTypes{content_type}) {
            return {
                "codec_name": "yaml",
                "streaming": False,
            };
        }
        # Check datagram prefix first (longest match)
        if (content_type =~ /^application\/connect\+datagram\+/) {
            string codec_name = content_type.substr(ConnectDatagramContentTypePrefix.size());
            if (codec_name.val()) {
                return {
                    "codec_name": codec_name,
                    "streaming": False,
                    "datagram": True,
                };
            }
        }
        # Check streaming prefix (longer match than unary)
        if (content_type =~ /^application\/connect\+/) {
            string codec_name = content_type.substr(ConnectStreamContentTypePrefix.size());
            if (codec_name.val()) {
                return {
                    "codec_name": codec_name,
                    "streaming": True,
                };
            }
        }
        # Check unary prefix
        if (content_type =~ /^application\//) {
            string codec_name = content_type.substr(ConnectContentTypePrefix.size());
            # Filter out non-codec content types
            if (codec_name.val() && codec_name != "octet-stream"
                    && codec_name !~ /^grpc/) {
                return {
                    "codec_name": codec_name,
                    "streaming": False,
                };
            }
        }
        return NOTHING;
    }
}

} # namespace Connect


#! @cond nodoc
namespace ConnectPriv {
#! Bounds the data of a Connect server's stream by the minimum send rate of its connection (qore#7280)
/** The data that the client does not take is charged to it as an SSE stream's is (see
    HttpServerAsyncIo::AbstractSseConnection): data handed to the transport at least one check interval before a
    check, and still not taken by the client (on HTTP/2, by its flow control; on HTTP/3, acknowledged), waits for the
    client; data in flight for less time does not, so that a client that takes the data at once is never charged for
    it, and a stream whose data was all taken is not checked at all.  The checks run every check interval on a timer
    of the async I/O controller while the stream has data in flight, also after the handler has returned (the end of
    the response is such data), and report the waits to the connection, which gives the verdict for the whole
    connection.  A client found below the rate has its stream reset (HTTP/2) or cancelled (HTTP/3), and the next send
    on the stream raises \c STREAM-SEND-TIMEOUT.

    A send never raises an error for data that the transport has taken: if the timer of a check cannot be added (other
    than at the end of the process, when the stream goes on silently), the error is logged through the warning
    callback, if any, and the stream goes on without the checks until a later send arms them, as an SSE stream does.

    The rate is that of the connection (its listener's \c stream_send_min_rate) when it has one, else the send's own;
    a send without a rate (0) is not checked, as in Connect::ConnectHelper::sendQuicStreamData().
*/
class ConnectStreamRateSender {
    private {
        #! the socket of the request
        Socket sock;

        #! the stream ID
        int stream_id;

        #! the minimum rate in bytes per second; 0: no checks
        int min_rate;

        #! the window of the minimum rate in milliseconds; 0 without a rate
        int window_ms = 0;
    }

    private:internal {
        #! logs a warning, such as an error adding the timer of a check; called without the lock held
        *code<nothing(string)> warning_callback;
    }

    private:internal {
        #! the check interval of the send's own rate in milliseconds; 0 without a rate
        int check_ms = 0;

        #! protects the state below; never held while a method of the socket runs, except to add or cancel a timer
        Mutex m();

        #! the payload bytes handed to the transport for the stream
        int submitted = 0;

        #! the payload bytes handed to the transport when the next check was armed: data that the client has not
        #! taken of these at the check, one check interval later, waits for the client
        int mark = 0;

        #! the check interval of the connection's rate in milliseconds, which governs the checks when it is known, or -1
        int conn_check_ms = -1;

        #! the timer of the next check, if any
        *int timer_id;

        #! incremented when the checks end, so that a timer that fires after that does nothing
        int generation = 0;

        #! True while the connection counts a wait of the stream for its client
        bool waiting = False;

        #! True while a send of the stream runs that checks the rate itself (see setSending())
        bool sending = False;

        #! True once the checks have ended: the stream is gone, or the client was found below the rate
        bool ended = False;

        #! the rate that the client was found below, which ended the stream
        *int below_rate;
    }

    #! Creates the sender of a stream
    /** @param sock the socket of the request
        @param stream_id the stream ID
        @param min_rate the minimum rate in bytes per second; 0 disables the checks
        @param window the window of the minimum rate
        @param warning_callback logs a warning, such as an error adding the timer of a check, if set

        @throw SEND-RATE-ERROR \a min_rate is negative, or \a window is not positive with a non-zero \a min_rate
    */
    constructor(Socket sock, int stream_id, int min_rate, timeout window,
            *code<nothing(string)> warning_callback) {
        if (min_rate) {
            # validates the settings, and gives the check interval that the connection's measurement uses
            SendRateMonitor rate(min_rate, window);
            check_ms = rate.getCheckInterval();
            window_ms = window;
        }
        self.sock = sock;
        self.stream_id = stream_id;
        self.min_rate = min_rate;
        self.warning_callback = warning_callback;
    }

    #! Makes one check of the minimum send rate; called on a timer of the async I/O controller
    /** The stream waits for its client while the client has not taken the data handed to the transport before the
        check was armed (one check interval ago); data handed to it since then is in flight.  A stream that waits is
        counted by its connection, and a stream with data that waits or is in flight is checked again after the check
        interval; one with nothing in flight is checked again when data is handed to the transport next.

        @param gen the generation of the timer
    */
    handleTimer(int gen) {
        int sent;
        int mk;
        bool was_waiting;
        # True if a send that checks the rate itself is running
        bool deferred;
        # the error of the timer of the next check, if any, logged after the lock is released
        *string arm_error;
        {
            AutoLock al(m);
            if (ended || gen != generation) {
                return;
            }
            remove timer_id;
            if (sending) {
                # a send that checks the rate itself waits for the client: it reports the stream's wait; the stream
                # is checked again after it
                deferred = True;
                arm_error = armLocked();
            } else {
                sent = submitted;
                mk = mark;
                was_waiting = waiting;
            }
        }
        if (deferred) {
            if (arm_error) {
                warn(arm_error);
            }
            return;
        }
        int taken;
        bool now_waiting;
        bool below;
        # the check interval of the connection's rate, which governs the next check
        int conn_ms = -1;
        try {
            taken = getTakenBytes();
            if (taken < 0) {
                # the stream or its session is gone; the connection ends the wait of a stream that closes or is reset
                stopChecks();
                return;
            }
            now_waiting = taken < mk;
            # a stream that neither waits nor waited has nothing to check: a stream whose data was taken is never
            # charged
            if (now_waiting || was_waiting) {
                below = checkConnectionRate(now_waiting);
            }
            if (!below && taken < sent) {
                conn_ms = getConnectionCheckInterval();
            }
        } catch (hash<ExceptionInfo> ex) {
            # the stream or its session is gone: the next send reports the state of the stream
            stopChecks();
            return;
        }
        if (below) {
            dropClient();
            return;
        }
        {
            AutoLock al(m);
            if (ended) {
                return;
            }
            waiting = now_waiting;
            if (conn_ms > 0) {
                conn_check_ms = conn_ms;
            }
            # data that waits or is in flight is checked again after the check interval
            if (taken < submitted) {
                arm_error = armLocked();
            }
        }
        if (arm_error) {
            warn(arm_error);
        }
    }

    #! Raises STREAM-SEND-TIMEOUT if the client was found below the minimum rate
    /** @param size the size of the data that was not sent
    */
    private checkBelow(int size) {
        *int rate;
        {
            AutoLock al(m);
            rate = below_rate;
        }
        if (rate) {
            throw "STREAM-SEND-TIMEOUT", sprintf("%s stream %d: the peer took less than the minimum rate of %d "
                "bytes/s on its connection; %d bytes were not sent", getProtocol(), stream_id, rate, size);
        }
    }

    #! Records data handed to the transport, and arms the next check if none is armed
    /** The first check is made one check interval later, so that a client that takes the data at once is not charged
    */
    private noteSubmitted(int len) {
        # the error of the timer of the next check, if any, logged after the lock is released: never raised, as the
        # transport has taken the data
        *string arm_error;
        {
            AutoLock al(m);
            submitted += len;
            if (check_ms) {
                arm_error = armLocked();
            }
        }
        if (arm_error) {
            warn(arm_error);
        }
    }

    #! Logs a warning through the warning callback, if any; an error of the callback is ignored
    /** Called without the lock held
    */
    private warn(string msg) {
        if (warning_callback) {
            try {
                warning_callback(msg);
            } catch (hash<ExceptionInfo> ex) {
                # logging must not change the outcome
            }
        }
    }

    #! Marks a send that checks the rate itself while it waits for the client as running or done
    /** While it runs, the checks of the timer leave the stream's wait to the send, so that one sender at a time
        reports it to the connection
    */
    private setSending(bool sending) {
        AutoLock al(m);
        self.sending = sending;
    }

    #! Returns the payload bytes of the stream that the client has taken, or -1 if the stream or session is gone
    private abstract int getTakenBytes();

    #! Reports the wait of the stream to the connection; returns True if the connection is below its rate
    private abstract bool checkConnectionRate(bool now_waiting);

    #! Returns the minimum rate of the connection in bytes per second, or 0 if it has none
    private abstract int getConnectionMinRate();

    #! Returns the check interval of the connection's rate in milliseconds, or -1 if it has none
    private abstract int getConnectionCheckInterval();

    #! Ends the stream for a client below the rate; an error (the stream or session is gone) is ignored
    private abstract endStream();

    #! Returns the protocol name for messages
    private abstract string getProtocol();

    #! Arms the timer of the next check, unless one is armed or the checks have ended; called with the lock held
    /** The data handed to the transport until now is what the check compares the client's count with: it is at least
        one check interval old when the check runs

        @return an error to log after the lock is released, if the timer could not be added: the stream then goes on
        without the checks of its rate until a later send or check arms them; never raised, as the data has been
        handed to the transport when it is called (as AbstractSseConnection's in HttpServerAsyncIo)
    */
    private:internal *string armLocked() {
        if (timer_id || ended || !check_ms) {
            return;
        }
        mark = submitted;
        # the connection's rate governs, with its check interval, when it has one
        int delay_ms = conn_check_ms > 0 ? conn_check_ms : check_ms;
        try {
            timer_id = Qore::AsyncIoController::addTimerDelay(delay_ms,
                ConnectStreamRateSender::timerCallback(self, generation));
        } catch (hash<ExceptionInfo> ex) {
            # at the end of the process, the work of the module cleanup cannot add timers after its deadline (see
            # @ref Qore::AsyncIoController::submit() "AsyncIoController::submit()"): the stream goes on without the
            # checks of its rate, as an SSE stream does
            if (ex.err != "ASYNC-IO-SHUTDOWN-ERROR") {
                return sprintf("%s stream %d: the check of the minimum send rate could not be scheduled: %s; the "
                    "stream goes on without it", getProtocol(), stream_id, log_get_masked_exception_summary(ex));
            }
        }
    }

    #! Ends the checks, and cancels the timer of the next check, if any
    private:internal stopChecks() {
        AutoLock al(m);
        stopChecksLocked();
    }

    #! Ends the checks, and cancels the timer of the next check, if any; called with the lock held
    private:internal stopChecksLocked() {
        ended = True;
        ++generation;
        if (timer_id) {
            try {
                Qore::AsyncIoController::cancelTimer(timer_id: timer_id);
            } catch (hash<ExceptionInfo> ex) {
                # the timer has fired already: its check finds the checks ended
            }
            remove timer_id;
        }
    }

    #! Ends the stream of a client that took less than the minimum rate of its connection
    /** The rate recorded is the connection's, which decided, or the send's own if the connection's is not known; the
        next send on the stream raises \c STREAM-SEND-TIMEOUT
    */
    private:internal dropClient() {
        int rate = min_rate;
        try {
            int conn_rate = getConnectionMinRate();
            if (conn_rate > 0) {
                rate = conn_rate;
            }
        } catch (hash<ExceptionInfo> ex) {
            # the session is gone
        }
        {
            AutoLock al(m);
            # recorded before the stream ends, so that a send that its end makes fail reports the rate
            below_rate = rate;
            stopChecksLocked();
        }
        endStream();
    }

    #! Returns a warning callback that logs in the given logger of the HTTP server, if it is one
    /** @param logger the logger of the HTTP server of the request (its context's \c logger; see
        @ref HttpServer::HttpServerValueAccess "HttpServerValueAccess" for a handler of restricted code)

        @return a callback that logs a message with the logger's \c warn() method, and ignores its errors; or
        @ref nothing if \a logger is not an object
    */
    static *code<nothing(string)> getWarningCallback(auto logger) {
        if (logger.typeCode() != NT_OBJECT) {
            return;
        }
        object log = logger;
        return sub (string msg) {
            try {
                log.warn("%s", msg);
            } catch (hash<ExceptionInfo> ex) {
                # logging must not change the outcome
            }
        };
    }

    #! Returns the code of the timer of a check; it holds the sender until the timer fires or is cancelled
    private:internal static code<nothing()> timerCallback(ConnectStreamRateSender sender, int gen) {
        return sub () {
            sender.handleTimer(gen);
        };
    }
}

#! Sends a Connect server's data on an HTTP/2 stream, bounded by the minimum send rate (qoretechnologies/qore#7280, qoretechnologies/qore#9504)
/** A send hands the data to the stream's buffer in the HTTP/2 session
    (@ref Qore::Socket::sendHttp2StreamData() "Socket::sendHttp2StreamData()") and, when the stream's send buffer is
    full, waits for the client's flow-control window (see ConnectHelper::sendHttp2StreamData()), bounded by the
    handler's \c send_timeout and the listener's minimum send rate (\c stream_send_min_rate); the client's progress is
    the data that its flow control has taken
    (@ref Qore::Socket::getHttp2StreamTakenBytes() "Socket::getHttp2StreamTakenBytes()"), and a client below the rate
    has its stream reset (see ConnectStreamRateSender)
*/
class ConnectHttp2StreamSender inherits ConnectStreamRateSender {
    private:internal {
        #! wakes the async I/O controller after each send, if set
        *code<nothing()> io_wake;
    }

    #! Creates the sender of a stream
    /** @param sock the socket of the request
        @param stream_id the HTTP/2 stream ID
        @param io_wake wakes the async I/O controller after each send, if set
        @param min_rate the minimum rate in bytes per second; 0 disables the checks
        @param window the window of the minimum rate
        @param warning_callback logs a warning, such as an error adding the timer of a check, if set

        @throw SEND-RATE-ERROR \a min_rate is negative, or \a window is not positive with a non-zero \a min_rate
    */
    constructor(Socket sock, int stream_id, *code<nothing()> io_wake, int min_rate, timeout window,
            *code<nothing(string)> warning_callback)
            : ConnectStreamRateSender(sock, stream_id, min_rate, window, warning_callback) {
        self.io_wake = io_wake;
    }

    #! Sends data on the stream, waiting for flow-control window credit when the send buffer is full, and charges it
    #! to the client until the client has taken it
    /** @param data the data
        @param end_stream ends the stream after the data
        @param send_timeout the time that the send may wait with the client taking no data

        @throw STREAM-SEND-TIMEOUT the client was found below the minimum rate of its connection, or took no data for
        \a send_timeout, and its stream has been reset; the data was not sent, or it was handed to the stream as the
        stream was reset, which discards it
    */
    send(binary data, bool end_stream, timeout send_timeout = CONNECT_DEFAULT_SEND_TIMEOUT) {
        checkBelow(data.size());
        setSending(True);
        try {
            Connect::ConnectHelper::sendHttp2StreamData(sock, stream_id, data, end_stream, send_timeout, io_wake,
                min_rate, window_ms);
        } catch (hash<ExceptionInfo> ex) {
            setSending(False);
            # the stream was reset for the rate while the data was handed to it
            checkBelow(data.size());
            rethrow;
        }
        setSending(False);
        # a check that found the client below the rate while the data was handed to the stream resets the stream,
        # which discards the data: the send reports it, as the data never reaches the client
        checkBelow(data.size());
        if (!data.empty()) {
            noteSubmitted(data.size());
        }
    }

    private int getTakenBytes() {
        return sock.getHttp2StreamTakenBytes(stream_id);
    }

    private bool checkConnectionRate(bool now_waiting) {
        return sock.checkHttp2StreamSendRate(stream_id, now_waiting, min_rate, window_ms);
    }

    private int getConnectionMinRate() {
        return sock.getHttp2SendMinRate();
    }

    private int getConnectionCheckInterval() {
        return sock.getHttp2SendRateCheckInterval();
    }

    private endStream() {
        # Socket::resetHttp2Stream() wakes the I/O thread itself; the stream's buffered data is released
        try {
            sock.resetHttp2Stream(stream_id);
        } catch (hash<ExceptionInfo> ex) {
            # the stream or its session is gone already
        }
    }

    private string getProtocol() {
        return "HTTP/2";
    }
}

#! Sends a Connect server's data on an HTTP/3 stream, bounded by the minimum send rate (qoretechnologies/qore#7280)
/** A send waits only while the stream's send buffer is full, and checks the rate itself while it waits (see
    Connect::ConnectHelper::sendQuicStreamData()); the data that it hands to the stream within the buffer, and the end
    of the response after the handler has returned, are charged to the client until the client has acknowledged it
    (@ref Qore::Socket::getQuicStreamAckedBytes() "Socket::getQuicStreamAckedBytes()"), and a client below the rate
    has its stream cancelled (see ConnectStreamRateSender)
*/
class ConnectHttp3StreamSender inherits ConnectStreamRateSender {
    private:internal {
        #! the HTTP/3 session ID
        int session_id;
    }

    #! Creates the sender of a stream
    /** @param sock the socket of the request
        @param session_id the HTTP/3 session ID
        @param stream_id the HTTP/3 stream ID
        @param min_rate the minimum rate in bytes per second; 0 disables the checks
        @param window the window of the minimum rate
        @param warning_callback logs a warning, such as an error adding the timer of a check, if set

        @throw SEND-RATE-ERROR \a min_rate is negative, or \a window is not positive with a non-zero \a min_rate
    */
    constructor(Socket sock, int session_id, int stream_id, int min_rate, timeout window,
            *code<nothing(string)> warning_callback)
            : ConnectStreamRateSender(sock, stream_id, min_rate, window, warning_callback) {
        self.session_id = session_id;
    }

    #! Sends data on the stream, and charges it to the client until the client has acknowledged it
    /** @param data the data
        @param end_stream ends the stream after the data
        @param send_timeout the time that the send may wait with the client acknowledging no data
        @param io_wake wakes the async I/O controller, if set

        @throw STREAM-SEND-TIMEOUT the client was found below the minimum rate of its connection, and its stream has
        been cancelled, or the send failed as Connect::ConnectHelper::sendQuicStreamData() does; the data was not sent
    */
    send(binary data, bool end_stream, timeout send_timeout, *code<nothing()> io_wake) {
        checkBelow(data.size());
        setSending(True);
        try {
            Connect::ConnectHelper::sendQuicStreamData(sock, session_id, stream_id, data, end_stream, send_timeout,
                io_wake, min_rate, window_ms);
        } catch (hash<ExceptionInfo> ex) {
            setSending(False);
            # the stream was cancelled for the rate while the data was handed to it
            checkBelow(data.size());
            rethrow;
        }
        setSending(False);
        if (!data.empty()) {
            noteSubmitted(data.size());
        }
    }

    private int getTakenBytes() {
        return sock.getQuicStreamAckedBytes(session_id, stream_id);
    }

    private bool checkConnectionRate(bool now_waiting) {
        return sock.checkQuicStreamSendRate(session_id, stream_id, now_waiting, min_rate, window_ms);
    }

    private int getConnectionMinRate() {
        return sock.getQuicSendMinRate(session_id);
    }

    private int getConnectionCheckInterval() {
        return sock.getQuicSendRateCheckInterval(session_id);
    }

    private endStream() {
        try {
            sock.cancelQuicStream(session_id, stream_id);
        } catch (hash<ExceptionInfo> ex) {
            # the stream or its session is gone already
        }
    }

    private string getProtocol() {
        return "HTTP/3";
    }
}
}
#! @endcond
