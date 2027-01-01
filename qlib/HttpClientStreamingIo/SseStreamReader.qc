# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file SseStreamReader.qc SSE event reader over HttpClientStreamHandle

/* SseStreamReader.qc Copyright 2026 Qore Technologies, s.r.o.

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
public namespace HttpClientStreamingIo {

#! Reads Server-Sent Events (SSE) from an HttpClientStreamHandle streaming connection
/** Works transparently across HTTP/1.1, HTTP/2, and HTTP/3.  Accumulates binary data
    chunks from \c readData(), applies optional decompression, and parses SSE events
    at \c "\\n\\n" boundaries using \c Socket::parseServerSentEvent().

    @note This class is \b not thread-safe.  Use from a single reader thread.

    @par Example: Reading SSE events over any HTTP version
    @code{.py}
%requires HttpClientIo
HttpClientConnectionManager mgr();
HttpClientStreamHandle stream = mgr.acquireStream("https://api.example.com");
stream.startStreaming("POST", "/events",
    {"Accept": "text/event-stream", "Content-Type": "application/json"},
);

SseStreamReader reader(stream);
while (*hash<SseMessageInfo> evt = reader.readEvent(30s)) {
    printf("Event: %y  Data: %y\n", evt.event, evt.data);
}
    @endcode

    @par Example: With content encoding
    @code{.py}
%requires HttpClientIo
HttpClientConnectionManager mgr();
HttpClientStreamHandle stream = mgr.acquireStream("https://api.example.com");
stream.startStreaming("GET", "/stream", {"Accept-Encoding": "gzip"});

# Pass content encoding from response headers
SseStreamReader reader(stream, "gzip");
while (*hash<SseMessageInfo> evt = reader.readEvent(30s)) {
    printf("Event: %y  Data: %y\n", evt.event, evt.data);
}
    @endcode
*/
public class SseStreamReader {
    private {
        #! The UTF-8 byte order mark, which the event stream format ignores at the start of a stream
        const ByteOrderMark = <efbbbf>;

        #! The blank lines that end an event: two line endings in a row, where a line ends with CRLF, LF or CR
        /** A CR followed by LF is one line ending (CRLF), so CR LF is not a blank line
        */
        const BlankLines = (<0d0a0d0a>, <0d0a0a>, <0d0a0d>, <0a0d0a>, <0a0a>, <0a0d>, <0d0d0a>, <0d0d>);


        #! The underlying stream handle
        HttpClientIo::HttpClientStreamHandle stream;

        #! Decompressor for Content-Encoding support
        StreamDecompressor decompressor;

        #! Received SSE data (UTF-8) awaiting event boundary parsing
        /** Kept as bytes, so that a boundary is found with byte offsets and a character split across chunks is only
            decoded once the event is complete
        */
        binary sse_buffer = binary();

        #! The size of @ref sse_buffer that has been searched for an event boundary
        /** Only the data received since is searched, so that an event received in many chunks is not searched from
            the start for each chunk
        */
        int scanned = 0;

        #! Data chunks consumed by a caller before constructing this reader
        list<auto> pending_data = ();

        #! Current offset in @ref pending_data
        int pending_data_offset = 0;

        #! True when the stream has ended (end_stream received or error)
        bool done = False;
        #! True once the start of the stream has been checked for a byte order mark
        bool bom_checked = False;

        #! The maximum size of an event in bytes; <= 0 means no limit
        int max_event_size;
    }

    #! Creates an SSE reader for the given stream handle
    /** The stream handle must have already called \c startStreaming() before
        constructing the reader.

        @param stream an HttpClientStreamHandle in streaming mode
        @param content_encoding optional Content-Encoding for decompression
        (e.g., \c "gzip", \c "br"); pass \c NOTHING for uncompressed streams
        @param initial_data optional stream data already read by the caller
        while validating response metadata
        @param max_event_size the maximum size in bytes of an event and of the data decompressed from one received
        chunk; an event that grows beyond it before it ends raises \c SSE-EVENT-TOO-LARGE and cancels the stream, so
        that a stream that never ends an event, or a small compressed stream that expands to a huge one, cannot
        exhaust memory; \c 0 (the default) means
        @ref HttpClientStreamingIo::DefaultMaxEventSize "DefaultMaxEventSize"; a negative value means no limit

        @throw ENCODING-ERROR if the content encoding is not supported

        @since %HttpClientStreamingIo 1.0 added the \a max_event_size parameter
    */
    constructor(HttpClientIo::HttpClientStreamHandle stream, *string content_encoding,
            *list<auto> initial_data, int max_event_size = 0) {
        self.stream = stream;
        self.max_event_size = max_event_size ?: DefaultMaxEventSize;
        decompressor = new StreamDecompressor(content_encoding, self.max_event_size);
        if (initial_data) {
            pending_data = initial_data;
        }
    }

    #! Reads the next SSE event from the stream
    /** Blocks until an SSE event is available, the stream ends, or the timeout
        expires.  Comment-only SSE frames are consumed internally as
        keep-alives and do not get returned to callers; the timeout applies
        to idle reads, so keep-alive frames reset the timeout while this
        method continues waiting for a dispatchable event.  Returns
        \c NOTHING on timeout or when the stream is complete.

        @param timeout_ms timeout for this event wait; comments and incomplete frames
            do not restart it; blocks indefinitely if not specified

        @return the parsed SSE event, or \c NOTHING on timeout or stream end

        @throw SSE-STREAM-ERROR if the stream reported an error
        @throw SSE-EVENT-TOO-LARGE an event, or the data decompressed from one received chunk, exceeds the maximum
        event size; the stream is canceled

        @par SSE Event Format
        Each event is delimited by \c "\\n\\n" and parsed into a
        \c hash<SseMessageInfo> with fields:
        - \c event: event type string (from \c "event:" line)
        - \c data: event data (from \c "data:" line(s))
        - \c id: event ID (from \c "id:" line)
        - \c retry: reconnection interval in ms (from \c "retry:" line)
    */
    *hash<SseMessageInfo> readEvent(*timeout timeout_ms) {
        # on the monotonic clock, so that a change of the system clock does not end the wait early or late (#6455)
        *int read_deadline = timeout_ms > 0
            ? clock_get_monotonic_us() + timeout_ms * 1000 : NOTHING;
        while (!done) {
            # Check buffer for a complete SSE event.  Events are delimited by a
            # blank line, which is "\n\n" (LF framing) or "\r\n\r\n" (CRLF
            # framing).  Detecting only "\n\n" silently merges every event of a
            # CRLF-framed stream (e.g. Google Gemini's streamGenerateContent)
            # because "\r\n\r\n" does not contain "\n\n": the buffer is only
            # flushed at end-of-stream, concatenating multiple JSON payloads
            # into one data field that then fails to parse.  Detect both forms
            # and consume up to whichever blank-line boundary appears first.
            # A line may also end with a CR alone, and a blank line can follow a line with another ending (for
            # example LF, then CRLF), as the event stream format allows, so a blank line is any two line endings in a
            # row.  A boundary can end in the data received last, so the search starts before its first byte.
            if (!bom_checked) {
                checkByteOrderMark();
            }
            int start = scanned > 3 ? scanned - 3 : 0;
            int sep = -1;
            int sep_len = 0;
            foreach binary sep_bin in (BlankLines) {
                int pos = sse_buffer.find(sep_bin, start);
                # the longest blank line at the first position, so that a CRLF is not taken as a CR
                if (pos >= 0 && (sep < 0 || pos < sep || (pos == sep && sep_bin.size() > sep_len))) {
                    sep = pos;
                    sep_len = sep_bin.size();
                }
            }
            if (sep >= 0) {
                # an event is limited even when it is complete
                if (max_event_size > 0 && sep > max_event_size) {
                    eventTooLarge();
                }
                string event_text = sse_buffer.substr(0, sep + sep_len).toString("UTF-8");
                sse_buffer = sse_buffer.substr(sep + sep_len);
                scanned = 0;
                *hash<SseMessageInfo> evt =
                    Socket::parseServerSentEvent(event_text);
                # a block without a field is not an event, as no field of it was kept
                if (!evt || isCommentOnlyEvent(evt)) {
                    continue;
                }
                return evt;
            }
            scanned = sse_buffer.size();
            # an event that has not ended is limited
            if (max_event_size > 0 && sse_buffer.size() > max_event_size) {
                eventTooLarge();
            }

            # Read more data from the stream.  RestClientIo may have
            # consumed the first body/end-stream item while validating the
            # response status, so replay those items before reading the
            # underlying stream handle again.
            auto data;
            if (pending_data_offset < pending_data.size()) {
                data = pending_data[pending_data_offset++];
                if (pending_data_offset >= pending_data.size()) {
                    pending_data = ();
                    pending_data_offset = 0;
                }
            } else {
                try {
                    *timeout remaining = timeout_ms;
                    if (read_deadline) {
                        int remaining_us = read_deadline - clock_get_monotonic_us();
                        if (remaining_us <= 0) { return NOTHING; }
                        # rounded up, so that the wait does not end before the deadline
                        remaining = (remaining_us + 999) / 1000;
                    }
                    data = stream.readData(remaining);
                } catch (hash<ExceptionInfo> ex) {
                    if (ex.err == "HTTPCLIENT-STREAM-CLOSED") {
                        return finishStream();
                    }
                    rethrow;
                }
            }
            if (!exists data) {
                # Timeout — return NOTHING without marking done
                return NOTHING;
            }

            if (data.typeCode() == NT_HASH) {
                if (data.end_stream) {
                    return finishStream();
                }
                if (data.error) {
                    done = True;
                    throw "SSE-STREAM-ERROR", sprintf("stream error: %y", data.error);
                }
                # Other hash data (e.g., headers) — skip
                continue;
            }

            # Decompress and buffer the raw data
            if (data.typeCode() == NT_BINARY) {
                try {
                    sse_buffer += decompressor.decompressToBinary(data);
                } catch (hash<ExceptionInfo> ex) {
                    if (ex.err == "DECOMPRESSION-LIMIT-EXCEEDED") {
                        eventTooLarge();
                    }
                    rethrow;
                }
            } else {
                sse_buffer += binary(string(data));
            }
        }
        return NOTHING;
    }

    #! Waits for the response of the request and returns its HTTP status code
    /** An error response has no events, so a caller of @ref readEvent() cannot tell it from a stream that ended: check
        the status with this method before reading events.  Data received with the response are kept for
        @ref readEvent().

        @param timeout_ms timeout for the response; blocks indefinitely if not specified

        @return the status code, or @ref nothing on timeout or if the stream ended without a response (see
        @ref isDone())

        @throw SSE-STREAM-ERROR the stream reported an error

        @par Example:
        @code{.py}
*int status = reader.waitForResponse(30s);
if (exists status && status != 200) {
    throw "MY-ERROR", sprintf("the server answered with HTTP status %d", status);
}
        @endcode

        @since %HttpClientStreamingIo 1.6
    */
    *int waitForResponse(*timeout timeout_ms) {
        *int status = stream.getResponse().status_code;
        if (exists status || done) {
            return status;
        }
        auto data;
        try {
            data = stream.readData(timeout_ms);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "HTTPCLIENT-STREAM-CLOSED") {
                done = True;
                return NOTHING;
            }
            rethrow;
        }
        if (!exists data) {
            return NOTHING;
        }
        if (data.typeCode() == NT_HASH && data.error) {
            done = True;
            throw "SSE-STREAM-ERROR", sprintf("stream error: %y", data.error);
        }
        push pending_data, data;
        # the response headers can be delivered with the first body data, so the status is taken from the stream
        return stream.getResponse().status_code;
    }

    #! Reads the body of a response that is not an event stream
    /** Call it after @ref waitForResponse(), if the content type of the response is not that of an event stream, and
        instead of @ref readEvent().

        @param max_size the maximum size of the body in bytes, also after decompression with the content encoding given
        to the constructor
        @param timeout_ms the time limit for the whole body

        @return the body, or @ref nothing if it is larger than \a max_size or did not end in time

        @throw SSE-STREAM-ERROR the stream reported an error

        @since %HttpClientStreamingIo 1.6
    */
    *binary readBody(int max_size, timeout timeout_ms) {
        int deadline = clock_get_monotonic_us() + timeout_ms * 1000;
        binary body = binary();
        while (!done) {
            auto data;
            if (pending_data_offset < pending_data.size()) {
                data = pending_data[pending_data_offset++];
            } else {
                # rounded up, so that the wait does not end before the deadline
                int remaining = (deadline - clock_get_monotonic_us() + 999) / 1000;
                if (remaining <= 0) {
                    return NOTHING;
                }
                try {
                    data = stream.readData(remaining);
                } catch (hash<ExceptionInfo> ex) {
                    if (ex.err != "HTTPCLIENT-STREAM-CLOSED") {
                        rethrow;
                    }
                    data = {"end_stream": True};
                }
            }
            if (!exists data) {
                return NOTHING;
            }
            if (data.typeCode() == NT_HASH) {
                if (data.error) {
                    done = True;
                    throw "SSE-STREAM-ERROR", sprintf("stream error: %y", data.error);
                }
                if (data.end_stream) {
                    done = True;
                }
                continue;
            }
            try {
                body += decompressor.decompressToBinary(binary(data));
            } catch (hash<ExceptionInfo> ex) {
                if (ex.err != "DECOMPRESSION-LIMIT-EXCEEDED") {
                    rethrow;
                }
                return NOTHING;
            }
            if (body.size() > max_size) {
                return NOTHING;
            }
        }
        return body;
    }

    #! Returns True if the stream has ended
    bool isDone() {
        return done;
    }

    #! Cancels the underlying stream
    cancel() {
        stream.cancel();
        done = True;
    }

    #! Cancels the stream and raises SSE-EVENT-TOO-LARGE
    private eventTooLarge() {
        sse_buffer = binary();
        cancel();
        throw "SSE-EVENT-TOO-LARGE", sprintf("the server-sent event exceeds the maximum event size of %d bytes",
            max_event_size);
    }

    #! Marks the stream complete and returns any final buffered SSE event
    private *hash<SseMessageInfo> finishStream() {
        done = True;
        if (sse_buffer.size()) {
            *hash<SseMessageInfo> last_evt = Socket::parseServerSentEvent(sse_buffer.toString("UTF-8"));
            sse_buffer = binary();
            if (last_evt && last_evt.data.val()) {
                return last_evt;
            }
        }
        return NOTHING;
    }

    #! Returns True if the parsed frame is an SSE comment-only keep-alive
    #! drops one byte order mark at the start of the stream, as the event stream format requires
    /** The check is made once enough of the stream has been received
    */
    private checkByteOrderMark() {
        int size = sse_buffer.size();
        if (size >= ByteOrderMark.size()) {
            if (sse_buffer.substr(0, ByteOrderMark.size()) == ByteOrderMark) {
                sse_buffer = sse_buffer.substr(ByteOrderMark.size());
            }
            bom_checked = True;
        } else if (size && ByteOrderMark.substr(0, size) != sse_buffer) {
            bom_checked = True;
        }
    }

    private static bool isCommentOnlyEvent(*hash<SseMessageInfo> evt) {
        return evt && evt.comment.val() && !evt.data.val()
            && !evt.event.val() && !evt.id.val() && !evt.retry.val();
    }
}

} # namespace HttpClientStreamingIo
