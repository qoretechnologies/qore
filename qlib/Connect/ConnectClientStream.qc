# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file ConnectClientStream.qc Connect client-side stream handle

/*  ConnectClientStream.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Connect call result hashdecl
public hashdecl ConnectCallResult {
    #! Response body (for unary and client-streaming final responses)
    *auto body;
    #! Trailing metadata from the server
    *hash<auto> trailing_metadata;
    #! Error info (if the call failed)
    *hash<ConnectErrorInfo> error;
}

} # namespace Connect

public namespace Connect {

#! Client-side Connect stream handle for streaming RPC calls
/** Wraps an HTTP/2 or HTTP/3 stream handle for Connect streaming
    (server-streaming, client-streaming, and bidirectional).

    @par Server-streaming example:
    @code{.py}
ConnectClientStream stream = client.serverStream("Events", "Subscribe",
    {"topic": "news"});
while (exists (*auto msg = stream.read())) {
    printf("Event: %y\n", msg);
}
hash<ConnectCallResult> result = stream.finish();
    @endcode

    @par Client-streaming example:
    @code{.py}
ConnectClientStream stream = client.clientStream("Upload", "Send");
stream.write({"chunk": "data1"});
stream.write({"chunk": "data2"});
stream.writesDone();
hash<ConnectCallResult> result = stream.finish();
    @endcode

    If not all messages can be sent, for example because their source fails, call @ref cancel(): @ref finish() ends the
    client's messages, so that the server takes those sent until then as the complete request
    @code{.py}
ConnectClientStream stream = client.clientStream("Upload", "Send");
{
    on_error {
        stream.cancel();
    }
    map stream.write($1), source;
}
hash<ConnectCallResult> result = stream.finish();
    @endcode

    @note the position of the unread data in the read buffer is not available to subclasses: a subclass reads messages
    with @ref read(), not from the buffer
*/
public class ConnectClientStream {
    private {
        #! The HTTP stream handle (HTTP/2 or HTTP/3)
        HttpClientIo::HttpClientStreamHandle m_stream;
        #! The codec for serialization/deserialization
        AbstractConnectCodec m_codec;
        #! Read buffer: the data received that is not read yet, after the first \c m_read_pos bytes
        binary m_read_buf = binary();
        #! Whether reads are done (END_STREAM received or end-stream frame parsed)
        bool m_reads_done = False;
        #! Whether writesDone() has been called
        bool m_writes_done = False;
        #! Whether the HTTP status of the response has been checked
        bool m_status_checked = False;
        #! Trailing metadata from EndStreamResponse
        *hash<auto> m_trailing_metadata;
        #! Error from EndStreamResponse
        *hash<ConnectErrorInfo> m_error;
        #! The error of the last write(), if its message was not sent although the stream had not ended
        *hash<ConnectErrorInfo> m_write_error;
        #! Whether cancel() has been called before the call finished
        bool m_cancelled = False;
        #! Last response body decoded
        *auto m_last_body;
        #! Maximum message size in bytes (0 = no limit)
        int m_max_message_size;

        #! Compression encoding for outgoing messages (client→server)
        *string m_send_encoding;
        #! Compression encoding for incoming messages (server→client)
        *string m_recv_encoding;
    }

    private:internal {
        #! The position of the next frame in the read buffer; 0 if the buffer is empty
        int m_read_pos = 0;

        #! Maximum cumulative decompressed bytes of compressed frames in this stream (0 = no limit)
        int m_max_decompressed_body_size;

        #! Cumulative decompressed bytes of compressed frames read on this stream
        int m_decompressed_total = 0;

        #! The error of a message that was refused: the messages after it are not read
        *hash<ExceptionInfo> m_message_error;

        #! Whether the server refused the call with an HTTP status; the error is in m_error then
        bool m_refused = False;
    }

    #! Create a client stream
    /** @param stream the HTTP stream handle (already in streaming mode)
        @param codec the codec for message serialization
        @param writes_done if True, writes are already complete (server-streaming)
        @param max_message_size maximum message size in bytes (0 = no limit);
        defaults to @ref CONNECT_DEFAULT_MAX_MESSAGE_SIZE
        @param send_encoding optional compression encoding for outgoing messages
        (client→server); when set, all written messages are compressed
        @param recv_encoding optional compression encoding for incoming messages
        (server→client); when set, compressed frames from the server are decompressed
        @param max_decompressed_body_size maximum cumulative decompressed bytes of compressed frames on this stream
        (0 = no limit, the default for client streams)

        @since Connect 1.14 the argument \a max_decompressed_body_size
    */
    constructor(HttpClientIo::HttpClientStreamHandle stream,
            AbstractConnectCodec codec, bool writes_done = False,
            int max_message_size = CONNECT_DEFAULT_MAX_MESSAGE_SIZE,
            *string send_encoding, *string recv_encoding,
            int max_decompressed_body_size = 0) {
        m_stream = stream;
        m_codec = codec;
        m_writes_done = writes_done;
        m_max_message_size = max_message_size;
        m_send_encoding = send_encoding;
        m_recv_encoding = recv_encoding;
        m_max_decompressed_body_size = max_decompressed_body_size;
    }

    #! Read the next message from the stream
    /** @param timeout_ms optional read timeout
        @return a deserialized message, or NOTHING if the stream has ended or
        the read timed out (call @ref readsDone() to distinguish end-of-stream
        from a timeout).  Note that a valid message can be a falsy value in
        Qore (such as an empty hash `{}`, `0`, `""`, `False`, or `()`);
        callers must test the return value with `exists` (e.g.
        `while (exists (*auto msg = stream.read()))`) rather than truthiness

        @throw CONNECT-STREAM-ERROR if a stream error occurs
        @throw CONNECT-ERROR the server answered the request with an HTTP status other than 200 (\c arg is the
        @ref ConnectErrorInfo); later calls raise the same error
        @throw CONNECT-MESSAGE-SIZE-ERROR a message exceeds a size limit

        @note
        - a message that cannot be read, for example if it exceeds a size limit, ends the messages: each later call of
          this method raises the same error until @ref finish() is called, which returns the error and cancels the
          stream; without this call, @ref cancel() ends the stream
        - the body of an answer with an HTTP status other than 200 is read only in the time left of the read that got
          the status: a Connect error that arrives later is not used, and the error of the status is raised instead
        - after the timeout, only items already available are taken while reading an error body, including
          items without data
        - an empty message (a message without a value, such as \c null) is not returned: the next message is read
          instead
    */
    *auto read(*timeout timeout_ms) {
        return readIntern(timeout_ms ? timeout_ms : 30s);
    }

    #! Reads the next message; see @ref read()
    /** @param timeout_ms the read timeout; 0 reads only what has arrived already
    */
    private *auto readIntern(timeout timeout_ms) {
        if (m_refused) {
            throwRefused();
        }
        if (m_reads_done) {
            return NOTHING;
        }
        if (m_message_error) {
            throw m_message_error.err, m_message_error.desc, m_message_error.arg;
        }

        # the body of a refused call is read in the time left of this read
        int start = m_status_checked ? 0 : clock_get_monotonic_us();
        while (True) {
            # take the complete frames in the buffer up to the next message or the end-of-stream record; an empty
            # message has no value and is skipped
            auto msg;
            while (tryParseFrame(\msg)) {
                if (m_reads_done) {
                    return NOTHING;
                }
                if (exists msg) {
                    m_last_body = msg;
                    return msg;
                }
            }

            # Need more data
            auto data = m_stream.readData(timeout_ms);
            if (!exists data) {
                # Timeout
                return NOTHING;
            }
            if (data.typeCode() == NT_HASH) {
                if (exists data.status_code && !m_status_checked) {
                    # the response headers precede the response body
                    m_status_checked = True;
                    # an answer to a streaming call has the status 200, also if the call fails after its start
                    if (data.status_code != 200) {
                        m_reads_done = True;
                        throwHttpError(data.status_code, data.headers, start, timeout_ms, NOTHING,
                            data.end_stream ?? False);
                    }
                }
                if (data.end_stream) {
                    m_reads_done = True;
                    # the buffer has no complete frame here (see above), and an end record would have ended the reads:
                    # only it tells that the server sent all messages, so the stream broke off (qore#10016)
                    if (!m_error && !m_cancelled) {
                        m_error = <ConnectErrorInfo>{
                            "code": CONNECT_ERROR_INTERNAL,
                            "message": m_read_buf
                                ? "the stream ended within a message"
                                : "the stream ended without an end-of-stream record",
                        };
                    }
                    return NOTHING;
                }
                if (data.error) {
                    throw "CONNECT-STREAM-ERROR", sprintf("stream error: %y", data.error);
                }
                if (exists data.status_code) {
                    continue;
                }
                return NOTHING;
            }

            # Our HTTP handles publish the status before a complete frame can be read. A partial
            # frame may arrive first, so check again on each item until the status is known.
            if (!m_status_checked) {
                # the response hash of the stream has the status, whichever item it was returned with
                *hash<auto> response = m_stream.getResponse();
                *int status = response.status_code;
                # An earlier data item can precede the status item.
                m_status_checked = exists status;
                if (exists status && status != 200) {
                    m_reads_done = True;
                    throwHttpError(status, response.headers, start, timeout_ms, data, False);
                }
            }

            # Append data to buffer, which has at most the start of one message here; the size of each message is
            # checked when its header is complete (see parseFrame()), however many messages arrive together
            if (m_read_pos) {
                m_read_buf = m_read_buf.substr(m_read_pos);
                m_read_pos = 0;
            }
            if (data.typeCode() == NT_BINARY) {
                m_read_buf += data;
            } else {
                m_read_buf += binary(data);
            }
        }
    }

    #! Write a message to the stream
    /** @param message the message to send

        @throw CONNECT-STREAM-ERROR if the stream is not writable

        @note a message is not sent if it cannot be encoded, or if the server does not take the data in time (this
        method raises \c HTTP2-FLOW-CONTROL or \c HTTP3-FLOW-CONTROL then); after another error on a stream that has
        not ended, for example if the thread is cancelled, it is not known whether the message was sent.  In all these
        cases, unless another message is sent or @ref writesDone() is called after that, @ref finish() cancels the call
        instead of ending the client's messages
    */
    write(auto message) {
        if (m_writes_done) {
            throw "CONNECT-STREAM-ERROR", "writes already done";
        }
        try {
            binary encoded = m_codec.serialize(message);
            int flags = 0;
            if (m_send_encoding) {
                encoded = ConnectCompression::compress(encoded, m_send_encoding);
                flags = CONNECT_FLAG_COMPRESSED;
            }
            binary framed = ConnectHelper::frameMessage(encoded, flags);
            m_stream.sendData(framed, False);
        } catch (hash<ExceptionInfo> ex) {
            # the answer or the error of the server tells why a stream has ended
            if (!HttpClientIo::HttpClientStreamHandle::isStreamEndError(ex.err)) {
                m_write_error = <ConnectErrorInfo>{
                    "code": CONNECT_ERROR_INTERNAL,
                    "message": sprintf("%s: %s", ex.err, ex.desc),
                };
            }
            rethrow;
        }
        remove m_write_error;
    }

    #! Signal that no more messages will be written
    /** Sends END_STREAM on the client side. Required before the server
        can send its response for client-streaming calls.

        Safe to call multiple times; subsequent calls are no-ops.
    */
    writesDone() {
        if (!m_writes_done) {
            m_writes_done = True;
            if (!m_stream.isDone()) {
                m_stream.sendData(binary(), True);
            }
        }
    }

    #! Get the final call result
    /** Automatically calls writesDone() if not already called.
        Reads any remaining messages and extracts the result from the
        EndStreamResponse.

        The server takes the messages sent until then as the complete request: call @ref cancel() instead of or before
        this method if not all messages were sent.  If a @ref write() failed although the stream had not ended, this
        method cancels the call and returns the error of that write, also if the stream has ended with an error of its
        own after that, unless a later message was sent or @ref writesDone() was called after it.  If the server had
        finished the call already, its answer is returned instead.

        @return a ConnectCallResult with response body, metadata, and error info; the error is
        @ref CONNECT_ERROR_CANCELED for a call cancelled with @ref cancel() before it finished
    */
    hash<ConnectCallResult> finish() {
        if (m_write_error && !m_writes_done) {
            # the request is not complete, and must not look so to the server (qoretechnologies/qore#9738), also if
            # this thread is cancelled
            on_exit {
                m_writes_done = True;
                cancel();
            }
            # an answer of the server that has arrived tells more than the error of the write
            readAll(True);
            if (!m_reads_done) {
                m_error = m_error ?? m_write_error;
            }
        }
        # nothing may end the messages of a cancelled or refused call
        if (!m_cancelled && !m_refused) {
            writesDone();
        }

        # Drain remaining messages
        readAll();
        if (m_message_error) {
            # nothing more is read of the answer
            m_stream.cancel();
        }

        if (m_cancelled && !m_error) {
            m_error = <ConnectErrorInfo>{
                "code": CONNECT_ERROR_CANCELED,
                "message": "stream cancelled by client",
            };
        }

        return <ConnectCallResult>{
            "body": m_last_body,
            "trailing_metadata": m_trailing_metadata,
            "error": m_error,
        };
    }

    #! Reads the remaining messages of the server; an error is reported by finish()
    /** @param arrived read only what has arrived already; a stream that has ended with an error is no answer of the
        server, so that error is not reported then
    */
    private readAll(bool arrived = False) {
        try {
            while (!m_reads_done) {
                if (!exists readIntern(arrived ? 0s : 30s) && arrived) {
                    break;
                }
            }
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "THREAD-CANCELLED" || ex.err == "PROGRAM-INTERRUPTED") {
                rethrow;
            }
            if (arrived && !m_reads_done
                    && (ex.err == "CONNECT-STREAM-ERROR" || ex.err == "HTTPCLIENT-STREAM-CLOSED")) {
                return;
            }
            m_reads_done = True;
            if (!m_error) {
                m_error = <ConnectErrorInfo>{
                    "code": CONNECT_ERROR_INTERNAL,
                    "message": sprintf("%s: %s", ex.err, ex.desc),
                };
            }
        }
    }

    #! Returns True if the stream has received all server messages
    /** @return True if reads are done
    */
    bool readsDone() {
        return m_reads_done;
    }

    #! Cancel the stream
    /** Sends RST_STREAM to abort. Any unread messages are discarded.

        The server does not take the messages sent until then as the complete request.  If the call had not finished,
        @ref finish() returns the error @ref CONNECT_ERROR_CANCELED after that.
    */
    cancel() {
        if (!m_reads_done) {
            m_cancelled = True;
        }
        m_reads_done = True;
        m_stream.cancel();
    }

    #! Throws the error of a call that was answered with an HTTP status other than 200 and cancels its stream
    /** The server answers a request that it rejects before the stream starts (for example, an unknown method, or a
        request body over its size limit) with an HTTP error status and a JSON Connect error body instead of a
        streaming response. Only a body with the media type \c application/json is read. Otherwise the
        error is inferred from the HTTP status.

        @param status the HTTP status code of the response
        @param headers the headers of the response
        @param start the start of the read that got the response, in microseconds of the monotonic clock
        @param timeout_ms the timeout of the read, which limits the read of the whole body; 0 takes only what has
        arrived, and a negative value sets no limit
        @param initial_body response body data already read, if any
        @param ended @ref True if the end of the response has already been read

        @throw CONNECT-ERROR always, unless the read of the body raises another error; \c arg is the
        @ref ConnectErrorInfo
    */
    private throwHttpError(int status, *hash<auto> headers, int start, timeout timeout_ms, *data initial_body,
            bool ended) {
        # later reads and finish() give this error, also if the body cannot be read
        m_error = <ConnectErrorInfo>{
            "code": ConnectError::errorForHttpStatus(status),
            "message": sprintf("HTTP %d", status),
        };
        m_refused = True;
        # the call is over: the server must not go on with its answer, nor wait for the rest of the request
        on_exit {
            try {
                m_stream.cancel();
            } catch (hash<ExceptionInfo> ex) {
                # the error of the call is reported
            }
        }

        # a header sent more than once arrives as a list; the last value is used, as in HttpClientIo
        auto content_type = http_get_field(headers ?? {}, "content-type");
        if (content_type.typeCode() == NT_LIST) {
            content_type = content_type.last();
        }
        if (trim((content_type ?? "").split(";")[0] ?? "").lwr() == "application/json") {
            *hash<ConnectErrorInfo> err = readErrorBody(start, timeout_ms, initial_body, ended);
            if (err) {
                m_error = err;
            }
        }
        throwRefused();
    }

    #! Throws the error of a refused call
    private throwRefused() {
        throw "CONNECT-ERROR", m_error.message ?? m_error.code, m_error;
    }

    #! Reads the JSON body of a refused call; see throwHttpError()
    /** @return the Connect error in the body, or @ref nothing if it has none
    */
    private *hash<ConnectErrorInfo> readErrorBody(int start, timeout timeout_ms, *data initial_body, bool ended) {
        binary body = exists initial_body ? binary(initial_body) : binary();
        while (!ended) {
            timeout left = timeout_ms;
            if (timeout_ms > 0) {
                # whole milliseconds that have passed are taken off, so that the wait does not end before the limit;
                # after the limit 0 takes what has arrived already
                left = max(timeout_ms - (clock_get_monotonic_us() - start) / 1000, 0);
            }
            auto data;
            try {
                data = m_stream.readData(left);
            } catch (hash<ExceptionInfo> ex) {
                if (ex.err == "HTTPCLIENT-STREAM-CLOSED") {
                    break;
                }
                rethrow;
            }
            if (!exists data || (data.typeCode() == NT_HASH && (data.end_stream || data.error))) {
                break;
            }
            if (data.typeCode() == NT_HASH) {
                continue;
            }
            body += data.typeCode() == NT_BINARY ? data : binary(data);
            # an error body is small; do not accumulate an arbitrarily large one, also when messages have no size
            # limit
            if (body.size() > (m_max_message_size > 0 ? m_max_message_size : CONNECT_DEFAULT_MAX_MESSAGE_SIZE)) {
                return NOTHING;
            }
        }
        if (!body) {
            return NOTHING;
        }
        try {
            hash<ConnectErrorInfo> err = ConnectError::parseError(body.toString("utf-8"));
            return ConnectErrorToHttpStatus.hasKey(err.code) ? err : NOTHING;
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "THREAD-CANCELLED" || ex.err == "PROGRAM-INTERRUPTED") {
                rethrow;
            }
            # not a Connect error body: the error is built from the HTTP status
        }
        return NOTHING;
    }

    #! Try to parse a complete Connect frame from the read buffer
    /** Handles both regular data frames and end-of-stream frames.
        For end-of-stream frames, parses the EndStreamResponse JSON
        and extracts trailing metadata and error.

        @param msg set to the deserialized message of a data frame, which is @ref nothing for an empty message, and to
        @ref nothing for an end-of-stream frame

        @return @ref True if a frame was taken from the buffer, @ref False if the buffer has no complete frame
    */
    private bool tryParseFrame(reference<auto> msg) {
        remove msg;
        try {
            return parseFrame(\msg);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != "THREAD-CANCELLED" && ex.err != "PROGRAM-INTERRUPTED") {
                m_message_error = ex;
            }
            rethrow;
        }
    }

    #! Parses a complete Connect frame from the read buffer; see @ref tryParseFrame()
    private:internal bool parseFrame(reference<auto> msg) {
        int available = m_read_buf.size() - m_read_pos - 5;
        if (available < 0) {
            return False;
        }
        int flags = m_read_buf[m_read_pos];
        int len = (m_read_buf[m_read_pos + 1] << 24) | (m_read_buf[m_read_pos + 2] << 16)
            | (m_read_buf[m_read_pos + 3] << 8) | m_read_buf[m_read_pos + 4];
        if (m_max_message_size > 0 && len > m_max_message_size) {
            throw "CONNECT-MESSAGE-SIZE-ERROR",
                sprintf("Connect frame payload size %d exceeds maximum %d bytes",
                    len, m_max_message_size);
        }
        if (available < len) {
            return False;
        }
        # Extract the frame payload
        binary payload = m_read_buf.substr(m_read_pos + 5, len);
        # Skip the frame; the rest of the buffer is not copied for each frame
        if (available > len) {
            m_read_pos += 5 + len;
        } else {
            m_read_buf = binary();
            m_read_pos = 0;
        }

        # Check for end-of-stream flag
        if (flags & CONNECT_FLAG_END_STREAM) {
            # Parse EndStreamResponse JSON
            hash<ConnectEndStreamInfo> end_info = ConnectHelper::parseEndStream(payload);
            m_trailing_metadata = end_info.metadata;
            m_error = end_info.error;
            m_reads_done = True;
            return True;
        }

        # Decompress if needed
        if ((flags & CONNECT_FLAG_COMPRESSED) && m_recv_encoding) {
            int frame_limit = m_max_message_size;
            if (m_max_decompressed_body_size > 0) {
                int remaining = m_max_decompressed_body_size - m_decompressed_total;
                if (remaining <= 0) {
                    throw "CONNECT-MESSAGE-SIZE-ERROR",
                        sprintf("cumulative decompressed body size exceeds maximum %d bytes",
                            m_max_decompressed_body_size);
                }
                if (frame_limit <= 0 || remaining < frame_limit) {
                    frame_limit = remaining;
                }
            }
            payload = ConnectCompression::decompress(payload, m_recv_encoding, frame_limit);
            m_decompressed_total += payload.size();
        }

        # Regular data frame — deserialize with codec
        msg = m_codec.deserialize(payload);
        return True;
    }
}

} # namespace Connect
