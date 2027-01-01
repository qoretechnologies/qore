/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    Http2Session.h

    HTTP/2 Session wrapper using nghttp2

    Qore Programming Language

    Copyright (C) 2025 - 2026 Qore Technologies, s.r.o.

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

#ifndef _QORE_HTTP2_SESSION_H
#define _QORE_HTTP2_SESSION_H

#include <nghttp2/nghttp2.h>

#include <qore/Qore.h>
#include <qore/InputStream.h>
#include "qore/intern/HttpClientEventSink.h"
#include "qore/intern/HttpClientProgress.h"
#include "qore/intern/QoreHttpHeaderPairs.h"
#include "qore/intern/QorePollOperationValues.h"

#include <atomic>
#include <cctype>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <queue>
#include <string>
#include <sys/stat.h>
#include <unordered_map>
#include <unordered_set>

#if defined(__linux__) && defined(HAVE_IO_URING)
class QoreIoUring;
#endif
#include <vector>

#include "qore/intern/WebSocketCloseRecord.h"
#include "qore/intern/SendRateWindow.h"
#include "qore/intern/QoreForkHandlers.h"

// Forward declarations
class SocketRecvSomePollState;
struct qore_socket_private;

//! HTTP/2 stream state
enum class Http2StreamState {
    Idle,
    Open,
    HalfClosedLocal,
    HalfClosedRemote,
    Closed
};

//! HTTP/2 stream type for protocol upgrades (RFC 8441, SSE)
enum class Http2StreamType {
    Normal,         //!< Regular HTTP/2 request/response
    WebSocket,      //!< WebSocket over HTTP/2 (RFC 8441)
    Sse             //!< Server-Sent Events stream
};

//! The maximum number of HTTP/2 error messages logged for a connection (qore#7770)
constexpr unsigned QORE_H2_MAX_ERROR_FRAME_LOGS = 16;

//! HTTP/2 stream information
struct Http2StreamInfo {
    int32_t stream_id = 0;
    //! true once the dispatch of a server CONNECT stream has returned (cleanupStream()); the tunnel is still served
    //! while the stream is open, so the stream's data is still received: its record is released once the stream has
    //! closed and its received data has been taken (qore#7770)
    bool tunnel_released = false;
    //! true once the server's poll operation has ended the consumer of a CONNECT tunnel (its Queue or frame state):
    //! the data received on the tunnel then is discarded, as nothing takes it (qore#7770)
    bool tunnel_unconsumed = false;
    Http2StreamState state = Http2StreamState::Idle;
    Http2StreamType stream_type = Http2StreamType::Normal;

    // Request data (for server) / Response data (for client)
    std::string method;
    std::string path;
    std::string authority;
    std::string scheme;
    int status_code = 0;

    // RFC 8441: Extended CONNECT protocol (for WebSocket over HTTP/2)
    std::string connect_protocol;  //!< Value of :protocol pseudo-header (e.g., "websocket")
    bool is_connect = false;       //!< True if this is a CONNECT request
    //! server: the monotonic time (microseconds) of the last data received on a CONNECT stream (qore#10351)
    int64_t last_data_us = 0;
    //! client: the record of the data of the request, if a thread can wait for its response
    std::shared_ptr<HttpClientProgress> http_progress;

    // Headers (values stored as vectors to support duplicate header names per RFC 7540 Section 8.1.2.5)
    std::map<std::string, std::vector<std::string>> headers;

    //! Trailer headers (received after body in a trailing HEADERS frame)
    std::map<std::string, std::vector<std::string>> trailers;

    //! True when receiving trailer headers (after initial headers + body)
    bool receiving_trailers = false;

    //! client: the number of interim (1xx) responses received; none of them is returned (qore#9803)
    int interim_response_count = 0;

    //! The size of the header list received so far in the current header block (RFC 9113 section 6.5.2: the length
    //! of each name and value plus 32 bytes) (qore#6867)
    size_t header_list_size = 0;

    //! True if the header list received exceeded the maximum header size of the socket and the stream was rejected
    bool header_list_too_large = false;

    // Body data
    std::vector<char> body;

    //! Maximum body size in bytes (0 = unlimited)
    int64 max_body_size = 0;

    //! True once a body on this stream exceeded its maximum size
    /** - server: the undelivered request body in @ref body exceeded @ref max_body_size; the body bytes buffered
          when the limit was exceeded are kept, so every consumer sees more than the limit, and all DATA received
          afterwards is discarded.  The stream is not reset: the server answers the request (with 413), and resets
          the stream with @c NO_ERROR once that response is sent (RFC 9113 section 8.1).
        - client: the body of a response that is returned whole exceeded the maximum response body size; the
          stream has been canceled, its body discarded, and the rest of its DATA is discarded as it arrives.
    */
    bool body_too_large = false;

    //! client: the error that the stream failed with (see Http2Session::failStream()); the stream's response is
    //! this error, and its data is discarded as it arrives, as for @ref body_too_large
    std::string fail_err;
    //! client: the description of @ref fail_err
    std::string fail_desc;

    // Stream priority
    int32_t weight = 16;
    int32_t dependency = 0;
    bool exclusive = false;

    // Completion flags
    bool headers_complete = false;
    bool body_complete = false;
    bool reset = false;
    //! True once the application has released the stream (Http2Session::releaseStream()) while it was open
    /** A reset by the peer after that is not recorded in Http2Session::peer_reset_streams, as nothing will send on
        the stream
    */
    bool released = false;
    //! True once the handler that the stream was dispatched to is done with it (Http2Session::cleanupStream())
    /** The stream can outlive its handler: a response body sent from an InputStream or by a dedicated sender (such as
        a Server-Sent Events connection) is sent after the handler returns, a request body can be delivered to a
        Queue that the handler registered (@ref body_consumer), and a reset by the peer is reported to the server's
        poll operation only for a stream that has a record when it closes.  The record is erased once the stream is
        closed and no consumer still has to receive the end of its request body.
    */
    bool handler_done = false;
    //! True while a Queue registered for the request body has not yet received the end of the body
    /** Set by Http2Session::setStreamBodyConsumer() when the handler registers the Queue, and cleared by
        Http2Session::releaseStreamBodyConsumer() when the server's poll operation has delivered the end of the body;
        the rest of the request body of a stream whose handler is done is discarded unless it is set.
    */
    bool body_consumer = false;
    //! True once the application has reset the stream (Http2Session::submitRstStream())
    /** cleanupStream() removes such a stream at once, as nothing is sent or received on it any more, so that its
        close is not taken for a reset by the peer
    */
    bool rst_submitted = false;
    bool marked_complete = false;  //!< True if already added to completed_streams (prevents duplicates)
    //! server: true once a response has been submitted on the stream; trailers are refused before it, as they would
    //! be a header block without :status (qoretechnologies/qore#7212)
    bool response_submitted = false;
    bool dispatched = false;       //!< True after headers-only dispatch (stream stays in map for DATA accumulation)
    bool headers_end_stream = false; //!< True if END_STREAM was on the initial HEADERS frame (no body expected)
    //! True if a fast route answered the request on the I/O thread (see Http2Session::serveFastRoute()): the stream is
    //! never dispatched, and nghttp2 closes it when the response has been sent
    bool fast_served = false;
    //! True once the peer ended the stream with END_STREAM (on HEADERS, trailing HEADERS, or DATA)
    /** Unlike @ref body_complete, which is also set when the stream is closed by RST_STREAM or otherwise, this flag
        tells whether the peer sent its complete message body.
    */
    bool end_stream_received = false;
    //! True if a client's response is delivered in parts as it arrives; false if it is returned whole
    bool streaming = false;
    //! The stream credit of the stream's data is granted when the data is consumed, not when it is received
    /** Set by setStreamCreditOnConsume(): on a client once a consume hook reports the stream's consumption (issue
        #5820), or once a stream queue is registered for it; on a server once a bounded stream queue is registered
        for it, the data being consumed when the queue's drain takes it (issue #5859).  Data received before is
        credited when it is received.
    */
    bool credit_on_consume = false;
    //! The deferred stream credit is granted by the consume hook of a frame state that the data is fed to, not when
    //! the data is taken from the stream (setStreamCreditByHook())
    bool credit_by_hook = false;
    bool headers_streamed = false; //!< True after a headers-only event has been pushed for a non-CONNECT streaming
                                   //!< response.  Separate from @c dispatched because we do NOT want to inhibit
                                   //!< markStreamComplete's callback (which still needs to fire on END_STREAM to
                                   //!< deliver the terminal event with trailers).
    bool end_stream_emitted = false; //!< True after the multiplex client poll op has surfaced an
                                   //!< `end_stream=true` output for this stream.  Used to surface peer END_STREAM
                                   //!< on dispatched CONNECT / streaming streams where markStreamComplete() returns
                                   //!< early without invoking the per-stream completion callback.
    bool send_progress_consumed = false; //!< Client: true once send progress was consumed and erased
    int64_t client_recv_header_bytes = 0; //!< Client: estimated uncompressed response header + trailer bytes received
    int64_t client_recv_body_bytes = 0;   //!< Client: cumulative response DATA payload bytes received (non-CONNECT)
    uint32_t error_code = 0;

    //! Returns cumulative received response bytes (headers + trailers + non-CONNECT DATA) matching measureHttpResponseBytes()
    DLLLOCAL int64_t getClientRecvBytes() const {
        int64_t live_hdr = (status_code >= 200
            ? HttpClientEventSink::estimateHttpHeaderMapBytes(headers) : 0)
            + HttpClientEventSink::estimateHttpHeaderMapBytes(trailers);
        int64_t hdr_bytes = client_recv_header_bytes > live_hdr ? client_recv_header_bytes : live_hdr;
        return hdr_bytes + client_recv_body_bytes;
    }

    //! Returns true if this is a WebSocket over HTTP/2 stream (RFC 8441)
    DLLLOCAL bool isWebSocket() const {
        return stream_type == Http2StreamType::WebSocket ||
               (is_connect && connect_protocol == "websocket");
    }

    //! Returns true if this is an SSE stream
    DLLLOCAL bool isSse() const { return stream_type == Http2StreamType::Sse; }

    //! Returns true if this stream uses a streaming protocol (WebSocket or SSE)
    DLLLOCAL bool isStreaming() const { return isWebSocket() || isSse(); }

    DLLLOCAL Http2StreamInfo() = default;
    DLLLOCAL Http2StreamInfo(int32_t id) : stream_id(id), state(Http2StreamState::Open) {}
};

//! The response header of a stream, reported once to the client that issued the request
/** @see Http2Session::takeResponseHeaderEvents()

    @since %Qore 3.0
*/
struct Http2ResponseHeaderEvent {
    //! The stream the response belongs to
    int32_t stream_id = 0;
    //! The status code of the response
    int status_code = 0;
    //! The header of the response; header names are lower case, as HTTP/2 sends them
    std::map<std::string, std::vector<std::string>> headers;
};

//! HTTP/2 Settings
struct Http2Settings {
    uint32_t header_table_size = 4096;
    uint32_t enable_push = 1;
    uint32_t max_concurrent_streams = 100;
    uint32_t initial_window_size = 65535;
    uint32_t max_frame_size = 16384;
    uint32_t max_header_list_size = UINT32_MAX;
    //! RFC 8441: Extended CONNECT for WebSocket over HTTP/2.
    /** Default is 0 per the HTTP/2 spec.  Servers that want to advertise support must
        call Http2Session::setEnableConnectProtocol(true) before the connection preface
        is sent; this is handled automatically by SocketHttp2ServerPollOperation::initSession()
        based on qore_socket_private::h2_enable_connect_protocol.
    */
    uint32_t enable_connect_protocol = 0;
};

//! The records of the close frames of the WebSocket streams of an HTTP/2 session (#6077, qore#8476)
/** The session adds a stream's record when the stream's WebSocket frame state is registered, and removes it when the
    stream has closed and its dispatch, which creates the stream context, has returned: the context has its own
    reference to the record then, and nothing looks the record up any more.  The object is therefore bounded by the
    streams that the session may have open and the dispatches that are running; a client can open and close any number
    of WebSocket streams on one connection.  The socket that the session leaves keeps a reference to the object (see
    H2SessionHolder), so that a stream context created after the session ended still gets its stream's record, also when
    the session leaves the socket while the context is created; the records that are left then go with the socket, or
    when its next session leaves it.

    The lock is a leaf: nothing else is acquired while it is held, and nothing that it guards calls out.
*/
class Http2WebSocketCloseRecords {
public:
    //! Returns the record of a stream, or an empty reference if the stream has none
    DLLLOCAL WebSocketCloseRecordRef get(int32_t stream_id) const {
        std::lock_guard<std::mutex> lg(m);
        auto it = records.find(stream_id);
        return it == records.end() ? WebSocketCloseRecordRef() : it->second;
    }

    //! Returns the record of a stream, which is added if the stream has none
    /** @param stream_id the stream ID
        @param close_sent sets a record that is added: a close frame was buffered on the stream before

        @throw std::bad_alloc if the record cannot be added; nothing is changed then
    */
    DLLLOCAL WebSocketCloseRecordRef getOrAdd(int32_t stream_id, bool close_sent) {
        std::lock_guard<std::mutex> lg(m);
        auto it = records.find(stream_id);
        if (it != records.end()) {
            return it->second;
        }
        WebSocketCloseRecordRef rec = WebSocketCloseRecordRef::create();
        if (close_sent) {
            rec->setCloseSent();
        }
        records.emplace(stream_id, rec);
        return rec;
    }

    //! Records that a close frame was sent on a stream, if the stream has a record
    DLLLOCAL void setCloseSent(int32_t stream_id) {
        std::lock_guard<std::mutex> lg(m);
        auto it = records.find(stream_id);
        if (it != records.end()) {
            it->second->setCloseSent();
        }
    }

    //! Removes the record of a stream that has closed and whose dispatch has returned, if it has one
    DLLLOCAL void remove(int32_t stream_id) {
        // released after the lock
        WebSocketCloseRecordRef rec;
        {
            std::lock_guard<std::mutex> lg(m);
            auto it = records.find(stream_id);
            if (it != records.end()) {
                rec = std::move(it->second);
                records.erase(it);
            }
        }
    }

    //! Returns the number of records
    DLLLOCAL size_t size() const {
        std::lock_guard<std::mutex> lg(m);
        return records.size();
    }

private:
    mutable std::mutex m;
    // an ordered map, as the peer chooses the stream IDs (qore#7750)
    std::map<int32_t, WebSocketCloseRecordRef> records;
};

//! HTTP/2 Session wrapper using nghttp2
class HttpStreamAdvanceBudget;

//! The watched responses of a server connection that have been sent and whose results have not been delivered yet
/** Shared by the session, which records a response when the frame with its END_STREAM flag has been written, and the
    poll operation, which also reads it after the session has ended: a worker thread delivers the result of a response,
    and the client can read the response and close the connection before that.
*/
class Http2SentResponses {
public:
    //! Adds a watched response as not sent
    DLLLOCAL void add(int32_t stream_id) {
        std::lock_guard<std::mutex> lg(m);
        streams[stream_id] = false;
    }

    //! Records that the response has been sent; allocates nothing
    DLLLOCAL void setSent(int32_t stream_id) {
        std::lock_guard<std::mutex> lg(m);
        auto i = streams.find(stream_id);
        if (i != streams.end()) {
            i->second = true;
        }
    }

    //! Returns true if the response has been sent, and forgets the stream
    DLLLOCAL bool take(int32_t stream_id) {
        std::lock_guard<std::mutex> lg(m);
        auto i = streams.find(stream_id);
        if (i == streams.end()) {
            return false;
        }
        bool rv = i->second;
        streams.erase(i);
        return rv;
    }

private:
    //! Protects the map; no other lock is taken while it is held
    std::mutex m;
    //! True for each response that has been sent
    // keyed by stream ID (std::hash): bounded by the streams that the session may have open (qore#7750)
    std::unordered_map<int32_t, bool> streams;
};

class Http2Session : public std::enable_shared_from_this<Http2Session> {
public:
    //! Compaction threshold for the send buffer (bytes consumed before erasing)
    /** When send_offset exceeds this value, the consumed prefix is erased.
        O(remaining_data) but amortized: only fires after this many bytes consumed.
    */
    static constexpr size_t SEND_BUFFER_COMPACTION_THRESHOLD = 65536;
    //! The unwritten output above which sendPendingData() takes no more output from nghttp2 until the socket takes it
    /** Bounds the output held for a peer that does not read, whatever flow-control window it grants: the data of
        the streams then stays in their pending data, where the per-stream limits apply (issue #5819).  The buffer can
        exceed it by the last chunk that nghttp2 returned.
    */
    static constexpr size_t SEND_BUFFER_HIGH_WATER = 256 * 1024;

    //! Create a client-side HTTP/2 session
    /** @param sock Socket for the connection
        @param xsink Exception sink for error reporting
        @param scheme URL scheme - "https" for h2 (default), "http" for h2c
        @return New Http2Session or nullptr on error
    */
    DLLLOCAL static std::shared_ptr<Http2Session> createClient(qore_socket_private* sock, ExceptionSink* xsink,
        const char* scheme = "https");

    //! Create a server-side HTTP/2 session
    /** @param sock Socket for the connection
        @param xsink Exception sink for error reporting
        @param scheme URL scheme - "https" for h2 (default), "http" for h2c
        @return New Http2Session or nullptr on error
    */
    DLLLOCAL static std::shared_ptr<Http2Session> createServer(qore_socket_private* sock, ExceptionSink* xsink,
        const char* scheme = "https");

    DLLLOCAL ~Http2Session();

    //! Returns true if this is a server-side session
    DLLLOCAL bool isServer() const { return is_server; }

    //! Sets the maximum request body size for new streams (0 = unlimited)
    DLLLOCAL void setMaxRequestBodySize(int64 size) { max_request_body_size.store(size, std::memory_order_relaxed); }

    //! Returns the maximum request body size
    DLLLOCAL int64 getMaxRequestBodySize() const { return max_request_body_size.load(std::memory_order_relaxed); }

    //! Queue and flush the connection preface using non-blocking I/O
    /** Idempotently queues the initial SETTINGS frame and then flushes pending
        output with @ref sendPendingData().

        @return 0 on success, @ref SOCK_POLLIN or @ref SOCK_POLLOUT when the
        caller must poll and retry, -1 on error
    */
    DLLLOCAL int sendConnectionPrefaceNonBlocking(ExceptionSink* xsink);

    //! Submit a SETTINGS frame
    DLLLOCAL int submitSettings(const Http2Settings& settings, ExceptionSink* xsink);

    //! Submit a request (client-side)
    /** @param method HTTP method
        @param path Request path
        @param headers Request headers
        @param body Request body (can be nullptr)
        @param body_len Length of request body
        @param xsink Exception sink for error reporting
        @param streaming if true, the request body will be sent in streaming mode
        @param whole_response if true, the response to a request with \a streaming set is returned whole, as that of
        a request without it, and not delivered in parts as it arrives (qore#9779)
        @param http_progress the record of the data of the request, if any; the stream has it before any of its data
        can be sent
        @return stream ID on success, -1 on error
    */
    DLLLOCAL int32_t submitRequest(const char* method, const char* path,
        const strcase_str_map_t& headers,
        const void* body, size_t body_len, ExceptionSink* xsink,
        bool streaming = false, bool whole_response = false,
        std::shared_ptr<HttpClientProgress> http_progress = nullptr);

    //! Submit a request with support for duplicate header names (client-side)
    /** Uses a vector of pairs to allow multiple entries with the same header name,
        which is required for HTTP/2 cookie headers per RFC 7540 Section 8.1.2.5.
        @param method HTTP method
        @param path Request path
        @param headers Request headers as name/value pairs (may contain duplicate names)
        @param body Request body (can be nullptr)
        @param body_len Length of request body
        @param xsink Exception sink for error reporting
        @param streaming If true, keep the stream open for subsequent sendStreamData() calls
        @param whole_response if true, the response to a request with \a streaming set is returned whole, as that of
        a request without it, and not delivered in parts as it arrives (qore#9779)
        @param http_progress the record of the data of the request, if any; the stream has it before any of its data
        can be sent
        @return stream ID on success, -1 on error
    */
    DLLLOCAL int32_t submitRequest(const char* method, const char* path,
        const std::vector<std::pair<std::string, std::string>>& headers,
        const void* body, size_t body_len, ExceptionSink* xsink,
        bool streaming = false, bool whole_response = false,
        std::shared_ptr<HttpClientProgress> http_progress = nullptr);

    //! Submit a response (server-side)
    /** @param stream_id Stream ID for the response
        @param status_code HTTP status code
        @param headers Response headers
        @param body Response body (can be nullptr)
        @param body_len Length of response body
        @param xsink Exception sink for error reporting
        @return 0 on success, -1 on error
    */
    DLLLOCAL int submitResponse(int32_t stream_id, int status_code,
        const strcase_str_map_t& headers,
        const void* body, size_t body_len, ExceptionSink* xsink);

    //! Submit a response with support for duplicate header names (server-side)
    /** Uses a vector of pairs to allow multiple entries with the same header name,
        which is needed for headers like Set-Cookie that must not be combined.
        @param stream_id Stream ID for the response
        @param status_code HTTP status code
        @param headers Response headers as name/value pairs (may contain duplicate names)
        @param body Response body (can be nullptr)
        @param body_len Length of response body
        @param xsink Exception sink for error reporting
        @return 0 on success, -1 on error
    */
    DLLLOCAL int submitResponse(int32_t stream_id, int status_code,
        const std::vector<std::pair<std::string, std::string>>& headers,
        const void* body, size_t body_len, ExceptionSink* xsink);

    //! Submit a streaming response (server-side, headers only, deferred body)
    /** Submits response HEADERS without END_STREAM. Body data is sent incrementally
        via sendStreamData() calls.
        @param stream_id Stream ID for the response
        @param status_code HTTP status code
        @param headers Response headers
        @param xsink Exception sink for error reporting
        @return 0 on success, -1 on error

        @since Qore 3.0
    */
    DLLLOCAL int submitResponseStreaming(int32_t stream_id, int status_code,
        const qore_http_header_pairs_t& headers, ExceptionSink* xsink);

    //! Submit a PUSH_PROMISE (server-side)
    /** @param stream_id Stream ID of the associated request
        @param path Path of the pushed resource
        @param headers Headers for the pushed resource
        @param xsink Exception sink for error reporting
        @return promised stream ID on success, -1 on error
    */
    DLLLOCAL int32_t submitPushPromise(int32_t stream_id, const char* path,
        const qore_http_header_pairs_t& headers, ExceptionSink* xsink);

    //! Submit a RST_STREAM frame to cancel a stream
    DLLLOCAL int submitRstStream(int32_t stream_id, uint32_t error_code, ExceptionSink* xsink);

    //! Releases the send state of a stream that the application has reset, before its RST_STREAM is sent
    /** Called after submitRstStream() by Socket::resetHttp2Stream(), whose reset is only queued until the I/O thread
        next writes the session's frames: nghttp2 keeps the stream until then, and onStreamCloseCallback() released
        its buffered data only then.  The data not yet sent, the stream's pong, send limit and progress count are
        released at once, and until nghttp2 closes the stream, the stream counts as gone: streamTakenBytes() and
        waitForStreamDrain() return -1, streamSendFlushed() 0, sendStreamData() raises an exception as on a closed
        stream, and the stream's data provider defers (qore#7532).  Nothing is done if nghttp2 has no such stream.
        The other resets (client cancels, resetFailedInputStream()) do not call it: their stream's state is released
        when nghttp2 closes the stream.

        @param stream_id the stream
        @param error_code the error code of the RST_STREAM, reported by a send on the stream
    */
    DLLLOCAL void releaseResetStream(int32_t stream_id, uint32_t error_code);

    //! Submit a GOAWAY frame for graceful shutdown
    DLLLOCAL int submitGoaway(uint32_t error_code, const char* opaque_data = nullptr,
        size_t len = 0, ExceptionSink* xsink = nullptr);

    //! Submits a GOAWAY with NO_ERROR and the last stream processed, unless one was submitted already (qore#5899)
    /** Used when the server closes the connection because it stops (RFC 9113 section 6.8): the client learns which
        of its requests were processed and that it must not send more.  Does nothing before the connection preface
        was submitted, nor in a child process that inherited the session from the process that called fork(), which can
        still use it.  Performs no socket I/O: the frame is written by the next flush of the session's pending data.

        @return 0 for success, -1 if the frame could not be submitted (an exception is raised)
    */
    DLLLOCAL int submitShutdownGoaway(ExceptionSink* xsink);

    //! Returns true if the session was made by a parent process, before fork()
    /** The parent goes on using its connection: a child process that ends the session sends nothing on it, also not
        the frames that wait to be sent (qore#10143)
    */
    DLLLOCAL bool isInherited() const {
        return fork_generation != qore_fork_get_generation();
    }

    //! Submits a GOAWAY with submitShutdownGoaway() and writes it without blocking (qore#5899)
    /** If the socket cannot take the frame, or if the peer has closed the connection, it is not sent and no error is
        raised (the connection is closed anyway).  Writes nothing in a child process that inherited the session from
        the process that called fork().  Called on the I/O thread of the socket only.

        @return 0 for success, -1 if the frame could not be submitted (an exception is raised)
    */
    DLLLOCAL int sendShutdownGoaway(ExceptionSink* xsink);

    //! Starts a graceful drain of a server session: submits the GOAWAY with submitShutdownGoaway() (qore#5899)
    /** The streams open at that point are served to their end; the client opens no new ones (nghttp2 refuses
        streams above the last stream ID in the GOAWAY).  The connection's poll operation closes the connection once
        isDrainComplete() returns true.  Performs no socket I/O.

        @return 0 for success, -1 if the frame could not be submitted (an exception is raised)
    */
    DLLLOCAL int startDrain(ExceptionSink* xsink);

    //! Returns true if a drain was started and the session has no open streams and nothing left to write
    DLLLOCAL bool isDrainComplete() const;

    //! Returns true if the session wants to neither read nor write and has nothing left to send
    /** nghttp2 wants neither once it has sent the GOAWAY of a connection error (RFC 9113 section 5.4.1), or once a
        GOAWAY has been sent or received and no stream is active; the connection is closed then
    */
    DLLLOCAL bool isSessionDone() const;

    //! Returns the error code of the GOAWAY frame of a connection error that the session sent, or -1 if it sent none
    DLLLOCAL int64_t getGoawayErrorSent() const {
        std::lock_guard<std::recursive_mutex> lg(m);
        return goaway_error_sent;
    }

    //! Returns a human-readable description (e.g. "PROTOCOL_ERROR (1)") of the connection-error GOAWAY sent, or ""
    DLLLOCAL std::string getGoawayErrorSentDescription() const;

    //! Returns true if startDrain() was called; lock-free, so that the paths that end a stream pay for the
    //! completion check only while draining
    DLLLOCAL bool isDraining() const {
        return draining.load(std::memory_order_acquire);
    }

    //! Submit a PING frame
    DLLLOCAL int submitPing(const uint8_t* opaque_data = nullptr, ExceptionSink* xsink = nullptr);

    //! Credits received DATA to the flow control windows of a server session (manual window update mode)
    /** Uses nghttp2_session_consume(), which also accounts for DATA that nghttp2 consumes itself, such as DATA
        received on a stream this side has closed or reset, and padding; nghttp2 sends WINDOW_UPDATE frames when the
        consumed bytes reach half the window.  Crediting with WINDOW_UPDATE frames submitted directly would reset that
        accounting and lose the credit for those bytes, shrinking the peer's connection window for good.

        @param stream_id the stream the data was received on, or 0 to credit the connection window only
        @param len the number of bytes received

        @return 0 on success, or an nghttp2 error code
    */
    DLLLOCAL int consumeReceivedData(int32_t stream_id, size_t len);

    //! Grants the stream flow-control credit of data that the application of a client has consumed (issue #5820)
    /** The client grants the connection credit of a streaming response's data when it is received, and the stream
        credit only when the application takes the data from the Channel or Queue that delivers it (see
        QoreConsumeHook), so that the data held for an application that does not read is bounded by the stream's
        window.  The credit is capped at the stream credit that was deferred for the stream, so that a value reported
        twice, or data that was credited when it was received, is never credited twice; a stream that has closed
        takes no credit (its connection credit was granted when the data was received).

        Thread-safe; the caller wakes the I/O controller so that the WINDOW_UPDATE is sent.

        @param stream_id the stream
        @param len the number of bytes consumed

        @return the number of bytes credited if a WINDOW_UPDATE is now pending (the caller wakes the I/O thread), else 0
    */
    DLLLOCAL size_t creditConsumedStreamData(int32_t stream_id, size_t len);

    //! Defers the stream credit of the stream's data until the data is consumed
    /** Called on a client once a consume hook that reports the stream's consumption has been installed (see
        HttpStreamConsumeHook), or once a stream queue is registered for the stream; on a server once a bounded
        stream queue is registered for it (issue #5859).  The stream credit of data received from then on is
        deferred; the connection credit is granted as the data is received.
    */
    DLLLOCAL void setStreamCreditOnConsume(int32_t stream_id);

    //! Defers the stream credit of a server stream's data until the consume hook of its WebSocket frame state
    //! reports it
    /** The frame state's hook (HttpStreamConsumeHook) grants the credit as the handler takes the messages made from the
        data, and in advance for a message in progress, within the connection's budget
        (getWebSocketAdvanceBudget()); data taken from the stream (takeStreamData()) is not credited then.

        @return the bytes of the stream's data that are buffered and were credited when they arrived; the caller feeds
        them to the frame state before installing the hook
    */
    DLLLOCAL size_t setStreamCreditByHook(int32_t stream_id);

    //! Returns the advance budget of the WebSocket messages in progress of the session's streams
    DLLLOCAL std::shared_ptr<HttpStreamAdvanceBudget> getWebSocketAdvanceBudget();

    //! Fails a client stream: its response is the error given, and the stream is canceled (issue #5859)
    /** The data already received and the data still arriving are discarded and credited; the stream ends with the
        error as its response.  Does nothing if the stream has ended.

        @return true if the stream was failed
    */
    DLLLOCAL bool failStream(int32_t stream_id, const char* err, const std::string& desc);

    //! Submit a PRIORITY frame to set stream priority
    /** @param stream_id Stream ID to prioritize
        @param dependency Stream ID this depends on (0 for root)
        @param weight Priority weight (1-256, default 16)
        @param exclusive If true, becomes exclusive dependency
        @param xsink Exception sink for error reporting
        @return 0 on success, -1 on error

        @since Qore 3.0
    */
    DLLLOCAL int submitPriority(int32_t stream_id, int32_t dependency, int32_t weight,
        bool exclusive, ExceptionSink* xsink);

    //! Send data on a stream without closing it (for SSE/WebSocket streaming)
    /** @param stream_id Stream ID to send data on
        @param data Data to send
        @param len Length of data
        @param end_stream If true, sends END_STREAM flag (closes the stream for sending)
        @param xsink Exception sink for error reporting
        @return 0 on success, -1 on error (exception set), 1 = buffer full (non-fatal, data not appended)

        A stream that is closed without an error, for example a stream the peer closed with RST_STREAM(NO_ERROR)
        after sending its complete response (RFC 9113 section 8.1), has nothing left to half-close: an empty send
        with \a end_stream set is a no-op, and any other send raises \c HTTP2-STREAM-CLOSED.  A stream the peer
        reset with an error code raises \c HTTP2-STREAM-RESET.
    */
    DLLLOCAL int sendStreamData(int32_t stream_id, const void* data, size_t len,
        bool end_stream, ExceptionSink* xsink, bool ignore_limit = false);

    //! Sends a WebSocket control frame that the frame state of a WebSocket stream answers with (issue #5900)
    /** The frame state answers a ping with a pong and a close frame with its echo on the async I/O thread, which
        cannot wait for the stream's send buffer to drain, so these frames are never refused for a full buffer:
        - a close frame is buffered past the stream's send limit, once per stream (a later one is sent as data);
        - a pong is buffered when there is room; otherwise it is kept, replacing a pong kept before it (a pong
          answers the most recent ping, RFC 6455 section 5.5.3), and buffered when the buffered data falls under
          the limit, so that a ping flood from a peer that does not read keeps at most one pong.

        The opcode is taken from the frame's first byte; any other frame is sent as data.

        @return 0 if the frame was buffered or kept, 1 if it was refused (not a control frame, buffer full), -1 on
        error (exception raised)
    */
    DLLLOCAL int sendStreamControlFrame(int32_t stream_id, const void* data, size_t len, ExceptionSink* xsink);

    //! Sends the application's WebSocket close frame on a stream, unless a close frame was sent on it before
    /** The close frame is recorded under the session's lock, as the close frame of the stream's WebSocket frame
        state (see sendStreamControlFrame()), so that the stream has one close frame (RFC 6455 section 5.5.1): a close
        frame sent before, by the frame state or by the application, makes this one not sent, and data sent after
        it is refused (issue #6077).  The frame is buffered past the stream's send limit, as a close frame is never
        dropped.

        @param stream_id the stream
        @param data the encoded close frame
        @param len the size of the frame
        @param end_stream also ends the stream (also if the frame is not sent)
        @param xsink exception sink

        @return 0 if the frame was buffered, 2 if a close frame was sent on the stream before (only the end of the
        stream is sent, if requested), -1 on error (exception raised)
    */
    DLLLOCAL int sendStreamCloseFrame(int32_t stream_id, const void* data, size_t len, bool end_stream,
            ExceptionSink* xsink);

    //! Returns the record of the close frame of a WebSocket stream (#6077)
    /** The record is created when the stream's WebSocket frame state is registered, before the stream can carry a
        close frame, and set when a close frame is buffered on the stream (sendStreamCloseFrame()).  The session keeps
        it until the stream has closed and its dispatch has returned (cleanupStream()), and the socket keeps the
        records of its session after the session has ended (see getWebSocketCloseRecords()), so a stream context
        created after the stream ended still gets it.

        @param stream_id the stream ID
        @param create true to create the record if the stream has none (when the frame state is registered)

        @return a reference to the stream's record, or an empty reference if it has none and \a create is false
    */
    DLLLOCAL WebSocketCloseRecordRef getWebSocketCloseRecord(int32_t stream_id, bool create = false);

    //! Returns true if no send waits for room in the send buffer of a WebSocket stream any more
    //! (WebSocketCloseRecord::areDrainWaitsEnded())
    DLLLOCAL bool areWebSocketDrainWaitsEnded(int32_t stream_id) const {
        WebSocketCloseRecordRef rec = ws_close_records->get(stream_id);
        return rec && rec->areDrainWaitsEnded();
    }

    //! Returns the records of the close frames of the session's WebSocket streams
    /** The socket keeps them when the session leaves it (H2SessionHolder); the object is the same for the session's
        life, so this takes no lock and cannot fail.
    */
    DLLLOCAL const std::shared_ptr<Http2WebSocketCloseRecords>& getWebSocketCloseRecords() const noexcept {
        return ws_close_records;
    }

    //! Sets the limit of the data of a stream that is buffered for sending (for example an SSE response stream)
    /** Without a limit, a send returns 1 (buffer full) once more than the default limit (@ref MAX_STREAM_BUFFER)
        is buffered.  With a limit, a send that would make the buffered data exceed it returns 1 instead, unless
        nothing is buffered, so that one send larger than the limit can still be made.  Data that the peer's
        flow-control window has accepted is no longer buffered here.  The limit ends with the stream.

        @param stream_id the stream
        @param limit the limit in bytes; must be > 0
        @param xsink Exception sink for error reporting
        @return 0 on success, -1 on error (exception set: \c HTTP2-ERROR if the limit is not positive or the stream
        is not open)
    */
    DLLLOCAL int setStreamSendLimit(int32_t stream_id, int64_t limit, ExceptionSink* xsink);

    //! The default limit of the data of a stream that is buffered for sending
    static constexpr size_t MAX_STREAM_BUFFER = 1024 * 1024;

    //! the connection's receive window, in stream windows (SETTINGS_INITIAL_WINDOW_SIZE): the RFC 9113 default of
    //! 65535 bytes made every 64 KiB received wait for a WINDOW_UPDATE round trip
    static constexpr uint32_t ConnectionWindowStreams = 16;

    //! Submit HTTP/2 trailer headers on a stream (server-side)
    /** Sends a HEADERS frame with END_STREAM flag containing trailer fields.
        The data provider for this stream is configured to signal EOF without
        END_STREAM on the last DATA frame, so that the trailer HEADERS carries
        the END_STREAM flag.

        @param stream_id Stream ID to send trailers on
        @param trailers Trailer header name/value pairs
        @param xsink Exception sink for error reporting
        @return 0 on success, -1 on error
    */
    DLLLOCAL int submitTrailers(int32_t stream_id,
        const qore_http_header_pairs_t& trailers, ExceptionSink* xsink);

    //! Set the stream type (for protocol upgrades like WebSocket/SSE)
    DLLLOCAL void setStreamType(int32_t stream_id, Http2StreamType type);

    //! Submit a response for an extended CONNECT request (RFC 8441)
    /** Used to accept WebSocket over HTTP/2 connections
        @param stream_id Stream ID for the CONNECT request
        @param status_code HTTP status code (200 to accept, 4xx to reject)
        @param headers Response headers
        @param xsink Exception sink for error reporting
        @return 0 on success, -1 on error
    */
    DLLLOCAL int submitConnectResponse(int32_t stream_id, int status_code,
        const qore_http_header_pairs_t& headers, ExceptionSink* xsink);

    //! Returns true if RFC 8441 extended CONNECT protocol is enabled locally
    DLLLOCAL bool isConnectProtocolEnabled() const {
        return local_settings.enable_connect_protocol != 0;
    }

    //! Returns true once the first SETTINGS frame of the peer has been processed
    /** The peer's connection preface starts with this frame (RFC 9113 section 3.4)
    */
    DLLLOCAL bool isRemoteSettingsReceived() const {
        return remote_settings_received;
    }

    //! Returns true if the remote peer has advertised ENABLE_CONNECT_PROTOCOL
    DLLLOCAL bool isRemoteConnectProtocolEnabled() const {
        return remote_settings_received && remote_settings.enable_connect_protocol != 0;
    }

    //! Returns true if remote SETTINGS have been received and ENABLE_CONNECT_PROTOCOL was not set
    /** Used by the client to detect servers that don't support extended CONNECT (RFC 8441)
        before sending a CONNECT request with :protocol.  On some nghttp2 versions, the
        server silently drops :protocol when ENABLE_CONNECT_PROTOCOL is not advertised.
    */
    DLLLOCAL bool isExtendedConnectRejected() const {
        return remote_settings_received && !remote_settings.enable_connect_protocol;
    }

    //! Sets whether to advertise ENABLE_CONNECT_PROTOCOL in SETTINGS
    /** Must be called before sendConnectionPrefaceNonBlocking() to take effect.
    */
    DLLLOCAL void setEnableConnectProtocol(bool enable) {
        local_settings.enable_connect_protocol = enable ? 1 : 0;
    }

    //! Send all pending data (async, non-blocking)
    /** @param timeout_ms Timeout in milliseconds (ignored, always non-blocking)
        @param xsink Exception sink for error reporting
        @return 0 on success, -1 if need to poll for POLLOUT
    */
    DLLLOCAL int sendPendingData(int timeout_ms, ExceptionSink* xsink);

    //! Receive and process data
    /** @param timeout_ms Timeout in milliseconds (-1 for infinite)
        @param xsink Exception sink for error reporting
        @param poll_events returns the transport readiness mask on a wait, zero on progress
        @return 0 on success/timeout (data may have been received), 1 if connection was closed by peer, -1 on error
    */
    DLLLOCAL int receiveData(int timeout_ms, ExceptionSink* xsink, int* poll_events = nullptr);

    //! Returns true if there is pending request/response body data for stream_id
    DLLLOCAL bool hasPendingBodyData(int32_t stream_id) const;

    //! Returns true if there is already-buffered data in the socket read buffer or SSL layer
    /** This is a lightweight check (no I/O, no SSL operations) that checks internal counters.
        Used by isHttp2DataAvailable() to detect buffered data without holding the socket lock.
        @return true if there is buffered data available for reading
        @since Qore 3.0
    */
    DLLLOCAL bool hasSocketBufferedData() const;

    //! Get a stream by ID
    DLLLOCAL Http2StreamInfo* getStream(int32_t stream_id);

    //! Take available stream data without blocking
    /** @param stream_id stream ID
        @param max_bytes maximum bytes to return; 0 means all available
        @param xsink Exception sink for error reporting
        @param credit_deferred true if the caller hands the data to its consumer directly: the stream credit deferred
        for it is granted now; false if it is delivered through a Channel or Queue that reports its consumption
        @param credit_due if not null, set to true if credit was granted and the session has a frame to send (the
        WINDOW_UPDATE, or any other frame queued meanwhile); the caller then calls
        sendStreamCredit() (on any thread)

        Raises no exception.
    */
    DLLLOCAL BinaryNode* takeStreamData(int32_t stream_id, size_t max_bytes, ExceptionSink* xsink,
        bool credit_deferred = true, bool* credit_due = nullptr);

    //! Sends the stream credit that a take queued (issue #5820)
    /** The socket's I/O thread is woken to send it, as only the thread that owns the socket writes to it; this is
        also correct on that thread, as the wake-up runs its poll operation again.

        @param route_key the socket's I/O identity hash, to wake the I/O thread with
    */
    DLLLOCAL void sendStreamCredit(const std::string& route_key);

    //! Take a completed stream (removes it from the session)
    DLLLOCAL std::unique_ptr<Http2StreamInfo> takeCompletedStream();

    //! Returns true if there are completed streams waiting
    DLLLOCAL bool hasCompletedStreams() const { return !completed_streams.empty(); }

    //! Enable/disable headers-only mode
    /** When enabled, markStreamComplete() keeps streams with headers_complete in the
        map instead of moving them to completed_streams. This allows
        takeHeadersReadyStreamCopy() to find them even when END_STREAM arrives in the
        same batch as HEADERS.

        @param v True to enable headers-only mode
        @since %Qore 3.0
    */
    DLLLOCAL void setHeadersOnlyMode(bool v);

    //! Atomically find a headers-ready stream, copy it, and mark dispatched
    /** Finds the first stream with headers_complete && !dispatched, copies it, clears the
        body on the copy, and marks the original as dispatched — all under a single lock to
        prevent TOCTOU races.

        The body is cleared on the copy (not the original) so that DATA frames that arrived
        with HEADERS remain in the original for the per-stream read queue to drain.
        getOutput() skips the body field for H2S_HEADERS_READY mode to prevent duplication.

        @return a copy of the stream info (with empty body), or nullptr if no headers-ready
        stream exists
        @since %Qore 3.0
    */
    DLLLOCAL std::unique_ptr<Http2StreamInfo> takeHeadersReadyStreamCopy();

    //! Check if stream's body is complete (END_STREAM received)
    //! Marks the session closed; wakes/unblocks concurrent sync consumers.
    /** Idempotent, one-shot: flips @ref session_closed_ from false to true.
        Subsequent calls are no-ops.  Called by @c qore_socket_private's
        pre-close interruption path BEFORE any outer mutex is taken, so
        that a thread currently inside @ref receiveData (holding @ref m)
        observes the flag on its next check and returns promptly,
        releasing @ref m.  The thread calling
        @c Socket::close() can then acquire @c priv->m and perform the
        actual teardown without waiting on the stuck sync consumer.

        @since %Qore 3.0
    */
    DLLLOCAL void markClosed() {
        session_closed_.store(true, std::memory_order_release);
        // nothing more is sent: waiters for a stream's data to be sent are done (see streamSendFlushed())
        notifyStreamDrain();
    }

#ifdef DEBUG
    //! Resumes the streams deferred while dbg_http2_hold_stream_data() held them
    /** A deferred stream is otherwise resumed only by its next send, which a connection that has stopped sending never
        makes: its data and its end stayed unsent, and the peer's close waited for its timeout
    */
    DLLLOCAL static void dbgResumeHeldStreams();

    //! Returns true if dbg_http2_hold_stream_reset() holds the RST_STREAM of a stream of this session
    /** That is a stream with an RST_STREAM submitted by submitRstStream() that nghttp2 has not sent yet
    */
    DLLLOCAL bool dbgStreamResetHeld() const;
#endif

    //! Returns true once @ref markClosed has been called.
    DLLLOCAL bool isSessionClosed() const {
        return session_closed_.load(std::memory_order_acquire);
    }

    //! Check if stream has been closed (stream state is Closed)
    /** @param stream_id the stream to check
        @return True if the stream state is Closed (via END_STREAM + response, RST_STREAM,
        or GOAWAY), or if the stream is not found
        @since %Qore 3.0
    */
    DLLLOCAL bool isStreamClosed(int32_t stream_id) const;

    //! Returns true if the client opened the stream and it is closed, so that nothing can be sent on it any more
    /** Unlike isStreamClosed(), false for a request that the application has taken while its response can be sent.

        @param stream_id the stream to check

        @return false for a client session, for a stream that the client has not opened, and if there is no session
    */
    DLLLOCAL bool isRequestStreamGone(int32_t stream_id) const;

    //! Returns true if the stream has been reset by the peer or ended by a server send bound
    /** Unlike the one-shot report (takePendingPeerResetReports()), the record is kept until the application releases
        the stream (cleanupStream(), releaseStream()), and that of a server's tunnel after that (@ref tunnel_resets);
        see @ref QuicSession::isStreamPeerReset().
    */
    DLLLOCAL bool isStreamPeerReset(int32_t stream_id) const {
        std::lock_guard<std::recursive_mutex> lg(m);
        auto it = streams.find(stream_id);
        return (it != streams.end() && it->second->reset)
            || peer_reset_streams.count(stream_id)
            || bound_ended_streams.count(stream_id);
    }

    //! Check if the remote peer has closed their side of the stream (sent END_STREAM)
    /** Uses nghttp2_session_get_stream_remote_close() to check if the remote peer
        has sent END_STREAM on the stream. This is distinct from isStreamComplete() which
        is set early for CONNECT streams during initial dispatch.

        @param stream_id the stream to check
        @return True if the remote peer has sent END_STREAM, or if the stream is not found
        @since %Qore 3.0
    */
    DLLLOCAL bool isStreamRemoteClosed(int32_t stream_id) const;

    //! Returns True if this endpoint has not ended its side of the stream (it has not sent END_STREAM or RST_STREAM)
    /** A client stream whose response ended while its request side is still open (an extended CONNECT tunnel or a
        streamed request that the server answered whole) stays half-closed until the client ends it: it then counts
        against the peer's limit of concurrent streams for the life of the connection (qore#7443)

        @param stream_id the stream to check
        @return True if the stream exists and its local side is open
    */
    DLLLOCAL bool isStreamLocalOpen(int32_t stream_id) const;

    //! Returns True if the request body received on the stream exceeded the maximum request body size
    /** @param stream_id the stream to check
        @return True if the stream exists and its request body exceeded the limit; see
        Http2StreamInfo::body_too_large
    */
    DLLLOCAL bool isStreamBodyTooLarge(int32_t stream_id) const;

    //! Returns True if the peer ended the stream with END_STREAM, so the message body it sent is complete
    /** @param stream_id the stream to check
        @return True if the stream exists and the peer sent END_STREAM on it; False if the stream is not found, or if
        it was closed without END_STREAM (for example, by RST_STREAM); see Http2StreamInfo::end_stream_received
    */
    DLLLOCAL bool isStreamEndStreamReceived(int32_t stream_id) const;

    //! Returns true if the stream is known and was reset (RST_STREAM sent or received) (issue #5859)
    DLLLOCAL bool isStreamReset(int32_t stream_id) const;

    //! Returns the trailers received for a stream, or nullptr if none were received
    /** Server streams keep the trailers of the request until the stream is cleaned up, so that a handler can read
        them once the request body is complete

        @since %Qore 3.0
    */
    DLLLOCAL QoreHashNode* getStreamTrailers(int32_t stream_id) const;

    //! Asks the client to stop sending its request after the server sent the complete response (server)
    /** Called when the frame that carries the response's END_STREAM flag has been sent; submits
        RST_STREAM(NO_ERROR) if the client has not yet sent its complete request (RFC 9113 section 8.1).  Extended
        CONNECT streams are excluded.

        @param stream_id the stream whose response was sent
    */
    DLLLOCAL void stopRequestAfterResponse(int32_t stream_id);

#ifdef DEBUG
    //! Debug-only: the number of records that the session keeps for its streams, by kind
    /** Tests use it to show that the records of a long-lived session do not grow with the number of streams it has
        finished; see QoreSocketObject::dbgGetStreamRecordCounts()
    */
    DLLLOCAL QoreHashNode* dbgGetStreamRecordCounts() const;

    //! Debug-only: holds the session's writes to the socket, as when its client stops reading (qore#7653)
    /** The output stays in the send buffer, which the session reports as nothing to write, so that its operation
        waits for other events; tests use it to keep the end of a response in the send buffer.  A release does not
        wake the session's operation: the held output is written with its next event
    */
    DLLLOCAL void dbgHoldWrites(bool hold) {
        dbg_write_budget.store(0, std::memory_order_release);
        dbg_hold_writes.store(hold, std::memory_order_release);
    }

    //! Debug-only: lets the held output (dbgHoldWrites()) be written up to the given number of bytes more (qore#9520)
    /** The session then waits for the socket to be writable as without the hold until the bytes are written, so that a
        test makes the connection's writes progress one step at a time
    */
    DLLLOCAL void dbgAllowHeldWrites(int64_t bytes) {
        if (bytes > 0) {
            dbg_write_budget.fetch_add(bytes, std::memory_order_acq_rel);
        }
    }

    //! Debug-only: true if the session's writes are held with no bytes allowed (dbgHoldWrites(), dbgAllowHeldWrites())
    DLLLOCAL bool dbgWritesHeld() const {
        return dbg_hold_writes.load(std::memory_order_acquire)
            && dbg_write_budget.load(std::memory_order_acquire) <= 0;
    }
#endif

    //! The time of the send-rate and stall checks of the bounds, in milliseconds on a monotonic clock
    /** In a DEBUG build it includes the offset set with dbg_http2_send_rate_clock_offset(), so that a test lets the
        bounds' time pass instead of waiting for it (qore#9520)
    */
    DLLLOCAL static int64_t sendRateNowMs();

    //! Drains the stream IDs reset by the peer since the last call (one-shot)
    /** Lets the H2 server poll operation surface peer RST_STREAMs to the
        controller so a persistent dedicated handler thread bound to the
        connection is released when the client abandons a stream (rather than
        only on full connection close).  Mirrors
        @ref QuicSession::takePendingPeerResetReports().
    */
    DLLLOCAL std::vector<int32_t> takePendingPeerResetReports() {
        std::lock_guard<std::recursive_mutex> lg(m);
        std::vector<int32_t> rv;
        rv.swap(pending_peer_reset_reports);
        return rv;
    }

    //! Watches the response on a server stream so that the result of its transmission is reported (server)
    /** Must be called before the response is submitted.  One result is reported per watched stream by
        takeResponseSendResults(): @c true once the frame carrying the response's END_STREAM flag has been written
        to the socket, or @c false if the stream is closed first (peer reset) or is already closed when this is
        called.

        @param stream_id the stream whose response is watched
    */
    DLLLOCAL void watchResponseSend(int32_t stream_id);

    //! Returns the record of the watched responses that have been sent, which outlives the session
    /** Taken by the poll operation before it registers a watch, see watchResponseSend()
    */
    DLLLOCAL std::shared_ptr<Http2SentResponses> getSentResponses() {
        std::lock_guard<std::recursive_mutex> lg(m);
        if (!sent_responses) {
            sent_responses = std::make_shared<Http2SentResponses>();
        }
        return sent_responses;
    }

    //! Drains the transmission results of watched responses (one-shot)
    /** @return (stream ID, sent) pairs; see watchResponseSend()
    */
    DLLLOCAL std::vector<std::pair<int32_t, bool>> takeResponseSendResults() {
        std::lock_guard<std::recursive_mutex> lg(m);
        std::vector<std::pair<int32_t, bool>> rv;
        rv.swap(response_send_results);
        return rv;
    }

    //! Releases the records that the session keeps for a stream once the application is done with it
    /** The record of a reset by the peer outlives the stream so that a send reports it (sendStreamData()); once the
        application cannot send on the stream any more, the record is not needed, and a long-lived session must not
        keep one for every stream the peer reset.  A no-op for a stream without records.

        @param stream_id the HTTP/2 stream ID
    */
    DLLLOCAL void releaseStream(int32_t stream_id);

    //! Returns a description of the state of a stream, for the error of a request whose wait timed out (qore#7826)
    /** Built only when it is called (no state is kept for it): the stream's state in nghttp2 and whether each side
        has ended it, the request body handed to nghttp2, the response received, a reset and its error code, the
        flow-control windows of the stream and of the connection, and the output that the socket has not taken.

        @param stream_id the HTTP/2 stream ID

        @return the description, on one line
    */
    DLLLOCAL std::string describeStream(int32_t stream_id) const;

    //! Returns a description of the state of the session and of each of its streams, on one line each (qore#7826)
    DLLLOCAL std::string describeState() const;

    //! Remove stream from map (cleanup after handler finishes)
    /** Also releases the records of the stream; see releaseStream()

        A stream that is still in use when its handler is done is not removed now: one that is not closed yet (its
        response or the rest of its request body may still be on the way, and a reset by the peer must still be
        reported), and one whose request body a registered Queue has not received the end of yet
        (setStreamBodyConsumer()).  It is marked (Http2StreamInfo::handler_done) and removed when it closes or when its
        body consumer is released, whichever is last; meanwhile the rest of a request body that no Queue receives is
        discarded.  A stream that the application has reset (submitRstStream()) is removed at once.  An active CONNECT
        tunnel is kept until the session ends.

        @param stream_id the stream to remove
        @since %Qore 3.0
    */
    DLLLOCAL void cleanupStream(int32_t stream_id);

    //! Marks a server stream whose request body is delivered to a Queue that the handler registered
    /** Called when the handler registers the Queue, before it is done with the stream, so that cleanupStream() keeps
        the stream until the Queue has received the end of the body; see releaseStreamBodyConsumer().  A no-op for a
        stream without a record.

        @param stream_id the HTTP/2 stream ID
    */
    DLLLOCAL void setStreamBodyConsumer(int32_t stream_id);

    //! Releases the body consumer of a server stream once its Queue has received the end of the request body
    /** Removes the stream if its handler is done and the stream is closed; see cleanupStream()

        @param stream_id the HTTP/2 stream ID
    */
    DLLLOCAL void releaseStreamBodyConsumer(int32_t stream_id);

    //! Called by the server's poll operation when it has ended the consumer of a CONNECT tunnel (qore#7770)
    /** The data of the tunnel that no consumer takes is discarded, now and when it arrives later, and the record of
        the tunnel is removed once its dispatch has returned and it is closed; a no-op for other streams
    */
    DLLLOCAL void releaseTunnelConsumer(int32_t stream_id);

    //! Marks a stream as streaming for subsequent data delivery
    /** Used by client multiplex to mark a CONNECT stream as streaming after
        the response headers are received, so that subsequent DATA frames are
        delivered as intermediate body data via hasStreamingData()/takeStreamData().

        @param stream_id the HTTP/2 stream ID
        @since %Qore 3.0
    */
    DLLLOCAL void setStreamStreaming(int32_t stream_id);

    //! Atomically finds a CONNECT stream whose headers are ready and not yet dispatched, copies it, and marks it
    //! dispatched
    /** As takeHeadersReadyStreamCopy(), but only for a CONNECT stream (an RFC 8441 tunnel of a client): another
        stream marked dispatched would no longer be completed by markStreamComplete(), so that its response would never
        be delivered (issue #8105)

        @return a copy of the stream info (with empty body), or nullptr if no such stream exists
        @since %Qore 3.0
    */
    DLLLOCAL std::unique_ptr<Http2StreamInfo> takeHeadersReadyConnectStreamCopy();

    //! Check if any streaming client streams have body data available
    /** Used by client multiplex to deliver intermediate body data for streaming streams.
        @param stream_id [out] set to the stream ID with data, if found
        @return true if a streaming stream with body data was found
        @since %Qore 3.0
    */
    DLLLOCAL bool hasStreamingData(int32_t& stream_id);

#ifdef DEBUG
    //! Returns the number of streaming streams whose data is buffered, as hasStreamingData() finds them
    DLLLOCAL size_t dbgStreamingDataCount();
#endif

    //! Take an end-of-stream notification for a dispatched streaming stream
    /** Used by the client multiplex poll op to surface peer END_STREAM for streams that
        markStreamComplete() returns early for (i.e. @c dispatched=true streams — RFC 8441
        extended-CONNECT tunnels and other dispatched streaming streams).  Without this,
        the multiplex op never produces an `end_stream=true` output hash for those streams,
        and the async-API consumer (ChannelAction → readHttp2StreamData) waits on its
        deadline instead of detecting closure.

        Caller invariant: drain pending body data via takeStreamData()/hasStreamingData()
        first; this method only signals end-of-stream once @c body is empty so the body /
        end-marker order is preserved on the wire to the consumer.
        A stream that the peer reset (RST_STREAM, also with NO_ERROR before END_STREAM) or that a GOAWAY excluded
        ends with the error that getStreamEndError() gives (issue #8105).

        @param stream_id [out] set to the stream ID whose end-of-stream is pending, if found
        @param trailers_out [out] set to a heap-allocated copy of the trailers hash, or nullptr
            if no trailers were sent
        @param err [out] set to the error code of a stream that did not end with END_STREAM, cleared otherwise
        @param desc [out] set to the description of the error, if any
        @return true if a stream with pending end-of-stream was found and marked
        @since %Qore 3.0
    */
    DLLLOCAL bool takeStreamingEndStream(int32_t& stream_id, QoreHashNode** trailers_out, std::string& err,
            std::string& desc);

    //! Returns the error of a stream that ended without its END_STREAM: reset by the peer, or excluded by a GOAWAY
    /** A stream closed with RST_STREAM(NO_ERROR) before its END_STREAM is reset as well: RST_STREAM(NO_ERROR) leaves
        a response complete only after END_STREAM (RFC 9113 section 8.1).

        @param stream the stream, whose end (END_STREAM or its close) has been received
        @param err [out] \c HTTP2-STREAM-REFUSED for a stream that the peer did not process (REFUSED_STREAM, also as
        given by a GOAWAY), \c HTTP2-STREAM-RESET for a stream that the peer reset
        @param desc [out] the description of the error

        @return true if the stream ended with an error, false if it ended with END_STREAM (or is still open)

        @since %Qore 3.0
    */
    DLLLOCAL static bool getStreamEndError(const Http2StreamInfo& stream, std::string& err, std::string& desc);

    //! Take a copy of a non-CONNECT streaming stream whose headers are ready but have not yet
    //! been dispatched via a headers-only event.  Marks the original stream
    //! @c headers_streamed=true atomically so the next call skips it.
    /** The CONNECT path dispatches headers separately via takeHeadersReadyConnectStreamCopy() (which
        sets @c dispatched=true); non-CONNECT streaming streams need the same headers-first
        ordering so callers that rely on the header callback (e.g. ds_get_recv, per-chunk
        body decoders in send_internal_conn_mgr) see status_code + content-type before the
        first body fragment.  Using a separate flag (@c headers_streamed) preserves the
        semantics of @c dispatched — markStreamComplete() still fires the completion callback
        on END_STREAM so the terminal event + trailers are delivered.

        @return a copy of the stream info (headers, status_code, empty body, trailers) or
        nullptr if no such stream exists
        @since %Qore 3.0
    */
    DLLLOCAL std::unique_ptr<Http2StreamInfo> takeStreamingHeadersReadyCopy();

    //! Takes what a streaming stream or an extended CONNECT tunnel that is closing has received and not delivered yet
    /** Called by the client's stream completion callback for a stream that the peer reset (or that a GOAWAY excluded):
        the close of the stream in the read that received it comes before the read pass delivers the header
        (takeStreamingHeadersReadyCopy(), takeHeadersReadyConnectStreamCopy()) and the data (takeStreamData())
        received with it.  The record of a non-CONNECT stream is removed then (qore#8130); that of a client's CONNECT
        tunnel is kept, but the read pass would deliver its header and data after its error, which ends the tunnel's
        action, so that they were lost, and its end a second time (qore#8139).

        The header of a CONNECT tunnel is marked dispatched when it is taken, as by
        takeHeadersReadyConnectStreamCopy(), and its end emitted, as by takeStreamingEndStream(): the caller queues
        the error that ends the tunnel after what is taken here, so the read pass delivers nothing more for it.

        Serialized with the other uses of the stream's record by the session mutex @c m.

        @param stream_id the stream
        @param headers set to a copy of the stream's record (status code and headers, without the body) if its
        header has not been delivered (the record is marked @c headers_streamed, or @c dispatched for a CONNECT
        tunnel), else left empty
        @param body receives the data that has not been delivered; the record's body is left empty

        @return true if a streaming stream or a CONNECT tunnel with that ID was found
    */
    DLLLOCAL bool takeStreamingUndelivered(int32_t stream_id, std::unique_ptr<Http2StreamInfo>& headers,
            std::vector<char>& body);

    //! Callback type for stream completion notification (HTTP/2 client multiplexing)
    /** Callback arguments:
        - \c stream_id: the completed stream ID
        - \c stream: the stream info (may be nullptr if stream was reset before completion)
        - \c xsink: exception sink for error reporting
    */
    using StreamCompleteCallback = std::function<void(int32_t stream_id, Http2StreamInfo* stream,
        ExceptionSink* xsink)>;

    //! Records the response header of each client stream, for the event sink of the client
    /** Enabled while a request that reports events is in flight on this connection; the header of a
        response is recorded when it arrives, because a stream is erased from the session as soon as its
        response completes, which can happen in the read cycle that received its header.

        @param v @ref True to record response headers

        @since %Qore 3.0
    */
    DLLLOCAL void setRecordResponseHeaderEvents(bool v);

    //! Takes the recorded response headers of the named streams
    /** Only the streams named by @a stream_ids are taken, so a header that arrived before its caller
        finished registering the request is taken by a later call instead of being dropped; a header
        recorded for a stream that no longer exists and is not named is discarded, so an unclaimed
        record cannot accumulate.

        @param stream_ids the streams to take
        @param out receives one entry per stream, in the order the headers arrived

        @since %Qore 3.0
    */
    DLLLOCAL void takeResponseHeaderEvents(const std::unordered_set<int32_t>& stream_ids,
        std::vector<Http2ResponseHeaderEvent>& out);

    //! Enables tracking of socket-flushed client request send progress for HTTP client accounting
    DLLLOCAL void setTrackClientSendProgress(bool v) {
        std::lock_guard<std::recursive_mutex> lg(m);
        track_client_send_progress = v;
    }

    //! Returns actual socket-flushed send progress (and optional received byte progress) for a client stream
    /** @param stream_id the client stream ID
        @param headers_sent_out true once a HEADERS frame for the stream has been written to the socket
        @param body_bytes_sent_out DATA frame payload bytes actually written to the socket
        @param end_stream_sent_out true once an END_STREAM frame for the stream has been written to the socket
        @param end_stream_us_out monotonic timestamp (us) when the END_STREAM frame finished writing
        @param erase if true, removes the stream's progress record after reading it
        @param rx_bytes_out optional output for cumulative received response bytes (headers + trailers + body)
        @return true if a send progress record existed for the stream
    */
    DLLLOCAL bool getClientStreamSendProgress(int32_t stream_id, bool& headers_sent_out,
        int64_t& body_bytes_sent_out, bool& end_stream_sent_out, int64_t& end_stream_us_out,
        bool erase = false, int64_t* rx_bytes_out = nullptr);

    //! Records the response header of a stream if recording is enabled; called on the I/O thread
    DLLLOCAL void recordResponseHeaderEvent(const Http2StreamInfo& stream);

    //! Returns true if a HEADERS frame carries the trailers of its stream
    /** nghttp2 gives the category \c NGHTTP2_HCAT_RESPONSE to the first header block of a response, also when it is an
        interim (1xx) response, and \c NGHTTP2_HCAT_HEADERS to every later one: on a client, such a block is the
        trailers only once the header of the final response has been received (qore#9803)

        @param frame a HEADERS frame
        @param stream the stream of the frame
    */
    DLLLOCAL bool isTrailerBlock(const nghttp2_frame& frame, const Http2StreamInfo& stream) const;

    //! Client: skips an interim (1xx) response, whose header block has been received
    /** An interim response (RFC 9110 section 15.2) is not the response to the request: its header is reported to the
        event sink only, and the stream waits for the header of the final response.  The stream is failed with
        \c HTTP2-RECV-ERROR when more than @ref QORE_HTTP_MAX_INTERIM_RESPONSES of them are received (qore#9803).

        @param stream the stream, whose status code and headers are those of the interim response
    */
    DLLLOCAL void skipInterimResponse(Http2StreamInfo& stream);

    //! Sets the stream completion callback for HTTP/2 client multiplexing
    /** When set, this callback is invoked each time a stream completes (response received,
        stream reset, or error). This enables multiplexed response routing in client scenarios.

        @param callback the callback to invoke on stream completion
    */
    DLLLOCAL void setStreamCompleteCallback(StreamCompleteCallback callback) {
        std::lock_guard<std::recursive_mutex> lg(m);
        stream_complete_callback = std::move(callback);
    }

    //! Clears the stream completion callback
    DLLLOCAL void clearStreamCompleteCallback() {
        printd(5, "clearStreamCompleteCallback() session=%p about to lock\n", this);
        if (q_env_is_set("QORE_HTTP2_DEBUG")) {
            fprintf(stderr, "HTTP2 DEBUG: clearStreamCompleteCallback() session=%p isServer=%d tid=%d about to lock\n",
                this, is_server ? 1 : 0, q_gettid());
            fflush(stderr);
        }
        std::lock_guard<std::recursive_mutex> lg(m);
        printd(5, "clearStreamCompleteCallback() locked, clearing callback\n");
        if (q_env_is_set("QORE_HTTP2_DEBUG")) {
            fprintf(stderr, "HTTP2 DEBUG: clearStreamCompleteCallback() session=%p tid=%d locked, clearing callback\n",
                this, q_gettid());
            fflush(stderr);
        }
        stream_complete_callback = nullptr;
        printd(5, "clearStreamCompleteCallback() done\n");
        if (q_env_is_set("QORE_HTTP2_DEBUG")) {
            fprintf(stderr, "HTTP2 DEBUG: clearStreamCompleteCallback() session=%p tid=%d done\n", this, q_gettid());
            fflush(stderr);
        }
    }

    //! Returns true if a stream completion callback is set
    DLLLOCAL bool hasStreamCompleteCallback() const {
        std::lock_guard<std::recursive_mutex> lg(m);
        return static_cast<bool>(stream_complete_callback);
    }

    //! Returns the number of active streams
    DLLLOCAL size_t getActiveStreamCount() const { return streams.size(); }

    //! Returns true if session is in GOAWAY state
    DLLLOCAL bool isGoawayReceived() const { return goaway_received; }

    //! Returns the last stream ID from GOAWAY
    DLLLOCAL int32_t getLastStreamId() const { return last_stream_id; }

    //! Temporarily enables keep_open_on_eof on a socket and restores its previous value on scope exit (qore#9967)
    class KeepOpenOnPeerEofGuard {
    public:
        DLLLOCAL explicit KeepOpenOnPeerEofGuard(qore_socket_private* s, bool enable = true);
        DLLLOCAL ~KeepOpenOnPeerEofGuard();
        KeepOpenOnPeerEofGuard(const KeepOpenOnPeerEofGuard&) = delete;
        KeepOpenOnPeerEofGuard& operator=(const KeepOpenOnPeerEofGuard&) = delete;

    private:
        qore_socket_private* sock;
        bool prev;
    };

    //! Returns the underlying qore_socket_private pointer
    DLLLOCAL qore_socket_private* getSocketPriv() const { return sock; }

    //! Records a fatal I/O or protocol error seen by a background flush helper so the owning poll operation reports it
    DLLLOCAL void recordDeferredIoError(ExceptionSink* xsink);

    //! Records peer EOF seen by a background flush helper so the owning poll operation reports closure without hanging
    DLLLOCAL void recordDeferredPeerEof();

    //! Returns true if the session wants to read
    DLLLOCAL bool wantRead() const;

    //! Returns true if the session wants to write
    DLLLOCAL bool wantWrite() const;

    //! Returns true if there is data in the send buffer waiting to be sent
    /** This is separate from wantWrite() because nghttp2_session_want_write()
        only accounts for data inside nghttp2's internal buffers, not our send_buffer.
    */
    DLLLOCAL bool hasPendingData() const {
#ifdef DEBUG
        // held output waits for no event (dbgHoldWrites()), unless some of it may be written (dbgAllowHeldWrites())
        if (dbgWritesHeld()) {
            return false;
        }
#endif
        return send_offset < send_buffer.size();
    }

    //! Returns true if nghttp2 has frames to produce and no earlier output waits for the socket
    /** Output in the send buffer that the socket refused can only progress once the socket becomes writable, which
        the operations wait for (@ref SOCK_POLLOUT); only new frames are work that a pass can do at once
        (qoretechnologies/qore#7641)
    */
    DLLLOCAL bool wantWriteNow() const;

    //! Returns true if any stream has outgoing DATA still to be sent: buffered data, or the end of its data
    /** Used by @ref SocketHttp2FlushPollOperation to tell the difference
        between "everything nghttp2 is willing to emit has been drained"
        (@c !wantWrite() && !hasPendingData()) and "a streaming response has
        more bytes queued but the connection window is empty so nghttp2
        hasn't generated the DATA frame yet".

        In the second case @c session_want_write returns 0 because there
        is no frame in nghttp2's send queue — the caller must drive the
        read side so peer WINDOW_UPDATE frames can re-open the window
        and let the next @c session_mem_send pull from the data provider.

        An open stream without buffered data has nothing to send now, whether or not it has a data provider: that of an
        open tunnel (extended CONNECT) or of a streaming response waits for more data of the application
        (qoretechnologies/qore#10124).  The InputStream of a response is not looked at.  Nor is a request that nghttp2
        holds back while the peer allows no more streams: the operation of the client's connection, which exists as long
        as its session, sends it

        @since %Qore 3.0
    */
    DLLLOCAL bool hasUnsentStreamData() const;

    //! Returns true if a streaming stream has buffered body data waiting to be drained
    /** Used by QoreSocketObject::hasPendingData() to trigger re-polling of H2
        operations when incrementally deliverable stream data was received in a
        previous TCP read but not yet drained by the poll operation (analogous to
        the SSL pending check).

        A normal non-streaming response is deliberately excluded.  Its body is
        accumulated until END_STREAM and cannot be consumed while the request is
        still pending; treating an ordinary partial body as actionable makes the
        async controller poll with a zero timeout until the peer finishes the
        response.

        Always false while an operation that reads no stream data has the socket (@ref Http2StreamDataHold).
    */
    DLLLOCAL bool hasStreamData() const {
        if (stream_data_holds.load(std::memory_order_acquire)) {
            return false;
        }
        std::lock_guard<std::recursive_mutex> lg(m);
        for (auto& [sid, info] : streams) {
            if ((info->streaming || info->is_connect) && !info->body.empty()) {
                return true;
            }
        }
        return false;
    }

    //! Returns the remote flow control window size for a given stream
    /** Returns the number of bytes the server can send on this stream before
        a WINDOW_UPDATE is needed from the client.
        @param stream_id the stream ID to check (0 for connection-level window)
        @return the remote window size in bytes, or -1 on error
    */
    DLLLOCAL int32_t getStreamRemoteWindowSize(int32_t stream_id) const {
        std::lock_guard<std::recursive_mutex> lg(m);
        if (stream_id == 0) {
            return nghttp2_session_get_remote_window_size(session);
        }
        return nghttp2_session_get_stream_remote_window_size(session, stream_id);
    }

    //! Get current settings
    DLLLOCAL Http2Settings getSettings() const { return local_settings; }

    //! Get remote peer settings
    DLLLOCAL Http2Settings getRemoteSettings() const { return remote_settings; }

    //! Returns the maximum size of the header list of a received header block: the maximum header size of the socket
    //! (see Socket::setMaxHeaderSize(); qore#6867)
    DLLLOCAL uint32_t getMaxHeaderListSize() const;

    //! Get the underlying nghttp2 session handle
    DLLLOCAL nghttp2_session* getSession() const { return session; }

private:
    // NOTE: recursive mutex is required because nghttp2 callbacks can re-enter
    // Http2Session methods that also lock the session state.
    mutable std::recursive_mutex m;
    //! When true, markStreamComplete() keeps undispatched headers-complete streams in the map
    bool headers_only_mode = false;
    DLLLOCAL Http2Session(qore_socket_private* sock, bool is_server, const char* scheme);
    DLLLOCAL int init(ExceptionSink* xsink);

    // nghttp2 callbacks
    static ssize_t sendCallback(nghttp2_session* session, const uint8_t* data,
        size_t length, int flags, void* user_data);
    static int onFrameRecvCallback(nghttp2_session* session,
        const nghttp2_frame* frame, void* user_data);
    //! Logs an HTTP/2 error frame that the session sent or received (RST_STREAM, GOAWAY) at warning level
    /** Frames with the error codes NO_ERROR and CANCEL are not logged (qore#7770); called with the mutex held
    */
    DLLLOCAL void logErrorFrame(const nghttp2_frame* frame, bool sent) const;

    //! Returns true if another HTTP/2 error message may be logged for the connection; called with the mutex held
    /** At most @ref QORE_H2_MAX_ERROR_FRAME_LOGS messages are logged for a connection; when the limit is reached, a
        last message says that further ones are not logged
    */
    DLLLOCAL bool takeErrorLogSlot() const;

    //! Returns the address and port of the peer, for log messages
    DLLLOCAL std::string getPeerDesc() const;

    static int onFrameSendCallback(nghttp2_session* session,
        const nghttp2_frame* frame, void* user_data);
    static int onDataChunkRecvCallback(nghttp2_session* session, uint8_t flags,
        int32_t stream_id, const uint8_t* data, size_t len, void* user_data);
    static int onStreamCloseCallback(nghttp2_session* session, int32_t stream_id,
        uint32_t error_code, void* user_data);

    //! Raises the error for a stream that the peer closed with an error code
    /** @c HTTP2-STREAM-REFUSED for REFUSED_STREAM, which means that the request was not processed, otherwise
        @c HTTP2-STREAM-RESET
    */
    static void raiseStreamReset(int32_t stream_id, uint32_t error_code, ExceptionSink* xsink);

    static int onHeaderCallback(nghttp2_session* session, const nghttp2_frame* frame,
        const uint8_t* name, size_t namelen, const uint8_t* value, size_t valuelen,
        uint8_t flags, void* user_data);
    static int onBeginHeadersCallback(nghttp2_session* session,
        const nghttp2_frame* frame, void* user_data);
    static int onInvalidFrameRecvCallback(nghttp2_session* session,
        const nghttp2_frame* frame, int lib_error_code, void* user_data);
    static int onInvalidHeaderCallback(nghttp2_session* session,
        const nghttp2_frame* frame, const uint8_t* name, size_t namelen,
        const uint8_t* value, size_t valuelen, uint8_t flags, void* user_data);

    // Helper to convert headers to nghttp2 format
    DLLLOCAL std::vector<nghttp2_nv> makeNv(const qore_http_header_pairs_t& headers);

    // Template implementations for submit methods to avoid map→vector<pair> copy
    template<typename HeaderRange>
    DLLLOCAL int32_t submitRequestImpl(const char* method, const char* path,
        const HeaderRange& headers, const void* body, size_t body_len,
        ExceptionSink* xsink, bool streaming, bool whole_response,
        std::shared_ptr<HttpClientProgress> http_progress);
    //! Answers a request with a fast route of the socket, if one qualifies (see design/http-server-fast-routes.md)
    /** Called from onFrameRecvCallback() for a server session when the HEADERS frame of a request without a body has
        been received, on the thread that is reading the connection, with the session lock held.  Nothing here runs
        Qore code or blocks: the decision is made by the interpreter-free core and the response is submitted to
        nghttp2, which sends it when the session is next flushed.

        @param stream the stream of the request
        @return true if the request was answered (the stream must not be dispatched)
    */
    DLLLOCAL bool serveFastRoute(Http2StreamInfo& stream);

    template<typename HeaderRange>
    DLLLOCAL int submitResponseImpl(int32_t stream_id, int status_code,
        const HeaderRange& headers, const void* body, size_t body_len,
        ExceptionSink* xsink);

    // Internal stream management
    DLLLOCAL Http2StreamInfo* getOrCreateStream(int32_t stream_id);
    DLLLOCAL void markStreamComplete(int32_t stream_id);

    qore_socket_private* sock;
    nghttp2_session* session = nullptr;
    bool is_server;
    std::string scheme;  //!< "https" for h2, "http" for h2c

    // Stream management (unordered_map: O(1) lookup by stream_id, no ordered iteration needed)
    // keyed by stream ID (std::hash): bounded by the streams that the session may have open (qore#7750)
    std::unordered_map<int32_t, std::unique_ptr<Http2StreamInfo>> streams;
    std::queue<std::unique_ptr<Http2StreamInfo>> completed_streams;

    // Stream completion callback for client multiplexing
    StreamCompleteCallback stream_complete_callback;

    //! True while the response headers of client streams are recorded for event reporting
    bool record_response_header_events = false;

    //! The response headers recorded and not yet taken; see takeResponseHeaderEvents()
    std::vector<Http2ResponseHeaderEvent> pending_header_events;

    // Send buffer
    std::vector<char> send_buffer;
    size_t send_offset = 0;
    //! An incomplete SSL write is retried with its original data and length.
    size_t tls_awaiting_drain = 0;
    // The I/O thread owns this read across retries, including its TLS buffer.
    std::unique_ptr<SocketRecvSomePollState> io_read;
    //! The absolute position in the outgoing byte stream of send_buffer[0]; advanced when consumed data is removed
    uint64_t send_buffer_base = 0;

    //! The transmission state of a response watched with watchResponseSend()
    struct ResponseSendWatch {
        //! True once the frame carrying END_STREAM has been serialized by nghttp2
        bool end_stream_serialized = false;
        //! True once end_pos has been set
        bool end_pos_set = false;
        //! The absolute position in the outgoing byte stream after the END_STREAM frame
        uint64_t end_pos = 0;
    };

    //! Watched responses by stream ID; accessed under m
    // keyed by stream ID (std::hash): bounded by the streams that the session may have open (qore#7750)
    std::unordered_map<int32_t, ResponseSendWatch> response_send_watches;

    //! Watched streams whose END_STREAM frame was serialized in the current sendPendingData() collection pass
    std::vector<int32_t> response_end_streams_serialized;

    //! Handler-pushed bounded streams whose DATA frame was serialized in the current sendPendingData() pass (qore#9520)
    std::vector<int32_t> bound_data_frames_serialized;

    //! Transmission results awaiting takeResponseSendResults(); accessed under m
    std::vector<std::pair<int32_t, bool>> response_send_results;

    //! The watched responses that have been sent, shared with the poll operation; created by getSentResponses()
    std::shared_ptr<Http2SentResponses> sent_responses;

    //! Reports the watched responses whose END_STREAM frame has been written to the socket; called under m
    DLLLOCAL void updateResponseSendWatches();

    //! Reports a watched response as not sent, if it is watched; called under m
    DLLLOCAL void failResponseSendWatch(int32_t stream_id);

    //! Per-frame send progress entry for client request upload accounting; accessed under m
    struct ClientSendFrame {
        int32_t stream_id;
        int64_t payload_bytes;
        bool is_headers;
        bool end_stream;
        uint64_t end_pos = 0;
    };

    //! Socket-flushed client send progress (and snapshotted received bytes) for one HTTP/2 stream; accessed under m
    struct ClientSendProgress {
        int64_t body_bytes_sent = 0;
        int64_t end_stream_us = 0;
        int64_t rx_bytes = 0;
        bool has_send_progress = false;
        bool headers_sent = false;
        bool end_stream_sent = false;
        std::deque<ClientSendFrame> pending_frames;
    };

    //! Snapshots received response bytes for a client stream before it is erased from streams; called under m
    DLLLOCAL void saveClientRecvProgressLocked(const Http2StreamInfo& s) {
        if (!is_server && track_client_send_progress && !s.send_progress_consumed) {
            int64_t rx = s.getClientRecvBytes();
            if (rx > 0) {
                auto& prog = client_send_progress[s.stream_id];
                if (rx > prog.rx_bytes) {
                    prog.rx_bytes = rx;
                }
            }
        }
    }

    //! True when client request send progress tracking is enabled; accessed under m
    bool track_client_send_progress = false;
    //! Client stream send progress records by stream ID; accessed under m
    std::unordered_map<int32_t, ClientSendProgress> client_send_progress;
    //! Client frames serialized during the current nghttp2_session_mem_send call; accessed under m
    std::vector<ClientSendFrame> client_frames_serialized;

    //! Advances client_send_progress for frames written to the socket; called under m
    DLLLOCAL void updateClientSendProgress();

    //! A DATA frame of a client's request in the send buffer; accessed under m
    struct HttpProgressFrame {
        std::shared_ptr<HttpClientProgress> progress;
        uint64_t start_pos;
        uint64_t end_pos;
    };

    //! The DATA frames of requests with a record that are not completely written, in the order of the send buffer
    std::deque<HttpProgressFrame> http_progress_frames;
    //! The records of the DATA frames serialized during the current nghttp2_session_mem_send call
    std::vector<std::shared_ptr<HttpClientProgress>> http_progress_serialized;
    //! The position in the send buffer up to which updateHttpProgress() has recorded the data
    uint64_t http_progress_pos = 0;

    //! Records the time for the requests whose DATA was written to the socket since the last call; called under m
    DLLLOCAL void updateHttpProgress();

    // Settings
    Http2Settings local_settings;
    Http2Settings remote_settings;
    bool remote_settings_received = false;  //!< True after first SETTINGS frame from peer
    bool connection_preface_submitted = false;

    //! Maximum request body size in bytes (0 = unlimited), propagated to new streams
    std::atomic<int64> max_request_body_size {0};

    // GOAWAY state
    bool goaway_received = false;
    bool goaway_sent = false;
    //! The fork generation of the process that made the session (see qore_fork_get_generation())
    const unsigned fork_generation = qore_fork_get_generation();
    //! the error code of the GOAWAY frame of a connection error that the session sent, or -1 if it sent none
    int64_t goaway_error_sent = -1;
    //! the number of HTTP/2 error messages logged for the connection (see takeErrorLogSlot()); changed with m held
    mutable unsigned error_frames_logged = 0;
    //! true once a GOAWAY frame was sent or received: before it, nghttp2 always wants to read, so isSessionDone()
    //! reads only this flag
    std::atomic<bool> goaway_exchanged{false};
    //! true once startDrain() was called; set under m, read without it by isDraining()
    std::atomic<bool> draining{false};
    int32_t last_stream_id = 0;

    //! Deferred error or peer EOF observed by QoreSocketObjectHttp2SessionFlushPollOperation while the owning
    //! Http2PollOperationPriv was paused at REQUEST_READY; protected by m (qore#9967)
    std::string deferred_io_err;
    std::string deferred_io_desc;
    QoreValue deferred_io_arg;
    bool deferred_peer_eof = false;

    // Request body data for callbacks - owns the data
    struct BodyData {
        std::vector<uint8_t> data;
        size_t offset = 0;
        bool end_stream = false;  //!< if true, signal EOF after this data is consumed

        BodyData() = default;
        BodyData(const void* src, size_t len, bool end_stream = false)
            : data(reinterpret_cast<const uint8_t*>(src),
                   reinterpret_cast<const uint8_t*>(src) + len),
              end_stream(end_stream) {}
    };
    // keyed by stream ID (std::hash): bounded by the streams that the session may have open (qore#7750)
    std::unordered_map<int32_t, BodyData> pending_body_data;

    //! Per-stream limits of the data buffered for sending, set with setStreamSendLimit(); erased with the stream
    // keyed by stream ID (std::hash): bounded by the streams that the session may have open (qore#7750)
    std::unordered_map<int32_t, size_t> stream_send_limits;
    //! the length of the data that a stream's own limit refused last (none once data was taken again): the stream is
    //! drained when that data fits (waitForStreamDrain(); issue #6907)
    // keyed by stream ID (std::hash): bounded by the streams that the session may have open (qore#7750)
    std::unordered_map<int32_t, size_t> stream_refused_len;
    //! the bytes of each stream's buffered data that nghttp2 has taken so far (never decreases; erased with the
    //! stream): the progress that a sender waiting for the buffer to drain measures (issue #6968)
    // keyed by stream ID (std::hash): bounded by the streams that the session may have open (qore#7750)
    std::unordered_map<int32_t, uint64_t> stream_taken_total;
    //! the bytes that the connection has taken on all its streams, which never decreases (qore#7280)
    uint64_t conn_taken_total = 0;
    //! Client: the stream credit deferred until the application consumes the data, per stream (issue #5820)
    // keyed by stream ID (std::hash): bounded by the streams that the session may have open (qore#7750)
    std::unordered_map<int32_t, size_t> deferred_stream_credit;
    //! Server: the advance budget of the WebSocket messages in progress of the streams (getWebSocketAdvanceBudget())
    std::shared_ptr<HttpStreamAdvanceBudget> ws_advance_budget;

    //! The latest pong of a stream whose send buffer was full, buffered when the buffer falls under its limit;
    //! erased with the stream (issue #5900)
    // keyed by stream ID (std::hash): bounded by the streams that the session may have open (qore#7750)
    std::unordered_map<int32_t, std::vector<uint8_t>> pending_pongs;

    //! The streams whose close frame was buffered past the send limit (once per stream); erased with the stream
    // keyed by stream ID (std::hash): bounded by the streams that the session may have open (qore#7750)
    std::unordered_set<int32_t> close_frame_streams;

    //! The records of the close frames of the WebSocket streams (getWebSocketCloseRecord()), each kept until its
    //! stream has closed and its dispatch has returned, and by the socket after the session's end, as a stream context
    //! can be created after its stream ended (#6077, qore#8476); set in the constructor and never replaced
    const std::shared_ptr<Http2WebSocketCloseRecords> ws_close_records;

    //! Returns true if the stream's send buffer, with \a pending bytes buffered, takes \a len more bytes
    /** The condition with which sendStreamData() admits data: with the stream's own limit (setStreamSendLimit()),
        the data must fit under it unless nothing is buffered; otherwise up to MAX_STREAM_BUFFER may be buffered
        before more is taken
    */
    DLLLOCAL bool hasSendRoomUnlocked(int32_t stream_id, size_t pending, size_t len) const;

    //! Peer-initiated stream reset info, persisted beyond streams.erase()
    /** Populated by onStreamCloseCallback() (when error_code!=0) so that
        @ref Http2Session::sendStreamData() can still surface a typed
        \c HTTP2-STREAM-RESET exception after the stream has been erased from
        \c streams by the normal close path.  Without this, a caller racing
        the close callback sees the generic \c HTTP2-ERROR "stream not found".
        An entry is removed by the first send that reports it, or when the
        application is done with its stream (releaseStream(), cleanupStream()),
        so a long-lived session does not keep one for every stream the peer
        reset; those of a server's tunnels stay after cleanupStream(), up to
        @ref MaxTunnelResets.  Mirrors @ref QuicSession::peer_reset_streams_.
    */
    // keyed by stream ID (std::hash): bounded by the streams that the session may have open (qore#7750)
    std::unordered_map<int32_t, uint32_t> peer_reset_streams;

    //! Streams ended by a server send bound (minimum rate or stall timeout), mapped to the STREAM-SEND-TIMEOUT
    //! description; recorded in endBoundBody() in the same locked step as submitRstStream() so onStreamCloseCallback()
    //! does not blame the peer and sendStreamData() raises STREAM-SEND-TIMEOUT instead of HTTP2-STREAM-RESET.
    //! Removed by cleanupStream() or releaseStream(), and bounded to @ref MaxTunnelResets by boundTunnelResetLocked()
    //! for server CONNECT tunnels.
    std::unordered_map<int32_t, std::string> bound_ended_streams;

    //! The most records in @ref peer_reset_streams of a server's tunnels whose dispatch has returned
    static constexpr size_t MaxTunnelResets = 100;

    //! The tunnels of a server that the peer has reset and whose stream records were removed, oldest first
    /** A tunnel is served after its dispatch has returned, and its next send reports the reset and removes the record
        in @ref peer_reset_streams; nothing can be sent on it any more, so only the last ones are kept
        (boundTunnelResetLocked()).  Protected by m.
    */
    std::deque<int32_t> tunnel_resets;

    //! Keeps the record of the reset of a server's tunnel whose stream record is removed, and drops the oldest one
    DLLLOCAL void boundTunnelResetLocked(int32_t stream_id);

    //! the streams that the application has reset whose RST_STREAM nghttp2 has not sent yet: stream ID -> error code
    /** Their send state was released by releaseResetStream(); an entry is removed when nghttp2 closes the stream
        (onStreamCloseCallback()) (qore#7532)
    */
    // keyed by stream ID (std::hash): bounded by the streams that the session may have open (qore#7750)
    std::unordered_map<int32_t, uint32_t> app_reset_unsent_streams;

#ifdef DEBUG
    //! the streams with an RST_STREAM submitted by submitRstStream() that nghttp2 has not closed yet
    /** For dbg_http2_hold_stream_reset(), which holds the RST_STREAM of such a stream (qore#7532)
    */
    std::unordered_set<int32_t> dbg_rst_unsent_streams;
    //! set by onStreamCloseCallback() on a client session so receiveData() notifies ClientStreamClosed after releasing
    //! \c m on every exit
    std::atomic<bool> dbg_stream_closed_in_recv{false};
#endif

    //! Returns true if the stream ID was used on this connection and the stream is no longer open
    /** Stream IDs are allocated in increasing order, so a stream that is not live and whose ID is not above the
        highest ID used by its initiator was opened and has closed (RFC 9113 section 5.1.1); no per-stream record
        is needed.  Must be called with \c m held and only for a stream that is no longer in \c streams.
    */
    DLLLOCAL bool isClosedStreamIdUnlocked(int32_t stream_id);

    //! Handles a send on a stream that closed without an error; see sendStreamData()
    /** Must be called with \c m held.

        @return 0 for an empty half-close (a no-op), otherwise -1 with \c HTTP2-STREAM-CLOSED raised
    */
    DLLLOCAL int sendOnClosedStream(int32_t stream_id, size_t len, bool end_stream, ExceptionSink* xsink);

    //! Stream IDs reset by the peer, awaiting one-shot reporting to the H2 poll
    //! operation for persistent-session teardown.  Pushed in onStreamCloseCallback()
    //! (error_code!=0) on server sessions only, as nothing drains the reports of a
    //! client session; drained by takePendingPeerResetReports().  Accessed under m.
    //! Mirrors @ref QuicSession::pending_peer_reset_reports_.
    std::vector<int32_t> pending_peer_reset_reports;

    struct DataProviderContext {
        nghttp2_data_provider provider{};
        Http2Session* h2 = nullptr;
        bool defer_on_empty = false;
        bool no_end_stream = false;
        bool remove_on_empty = true;
        //! Trailers to submit after body EOF (set by submitTrailers())
        std::vector<std::pair<std::string, std::string>> pending_trailers;
        //! Error from nghttp2_submit_trailer() failure in data provider callback
        int trailer_submit_error = 0;
    };
    // keyed by stream ID (std::hash): bounded by the streams that the session may have open (qore#7750)
    std::unordered_map<int32_t, std::unique_ptr<DataProviderContext>> pending_data_providers;

    //! the number of @ref Http2StreamDataHold objects of the session
    std::atomic<unsigned> stream_data_holds{0};
    friend class Http2StreamDataHold;

    DLLLOCAL static ssize_t dataProviderReadCallback(nghttp2_session* session, int32_t stream_id,
        uint8_t* buf, size_t length, uint32_t* data_flags, nghttp2_data_source* source,
        void* user_data);

    //! Provides the data of a stream's DATA frames; dataProviderReadCallback() applies the stream's body rule to it
    DLLLOCAL static ssize_t dataProviderReadCallbackIntern(nghttp2_session* session, int32_t stream_id,
        uint8_t* buf, size_t length, uint32_t* data_flags, nghttp2_data_source* source,
        void* user_data);

    //! The body rule of a streamed server response (qore#7212; see QoreHttpResponseBodyRule)
    struct StreamedResponseRule {
        //! a response without content (to HEAD, or with status 204 or 304): its data is not sent
        bool no_body = false;
        //! the declared length of the content, -1 if not declared
        int64_t content_length = -1;
        //! the bytes of content provided so far
        uint64_t provided = 0;
    };
    //! The body rules of the streamed responses, by stream; erased when the stream closes
    // keyed by stream ID (std::hash): bounded by the streams that the session may have open (qore#7750)
    std::unordered_map<int32_t, StreamedResponseRule> streamed_response_rules;

    //! The open streams on which the server has submitted a response, also once the record of the request has gone
    // erased when the stream closes; bounded by the streams that the session may have open (qore#7750)
    std::unordered_set<int32_t> answered_streams;

    //! Returns True if nghttp2 has the stream and it is not idle or closed; the caller holds the lock
    DLLLOCAL bool isStreamOpenLocked(int32_t stream_id) const;

    //! Submits a response and records it, so that a second one is refused; the caller holds the lock
    /** @return 0 for OK, or the error code of nghttp2
    */
    DLLLOCAL int submitResponseLocked(int32_t stream_id, const std::vector<nghttp2_nv>& nva,
        const nghttp2_data_provider* data_prd);

    //! Checks a server response's header block against the body rules; returns -1 with an exception if it is refused
    /** The caller holds the lock

        @param stream_id the stream of the response
        @param status_code the status of the response
        @param nva the response's header block, with :status first
        @param body_len the length of the complete body, or -1 for a body that is streamed
        @param rule the rule, for the caller to apply
        @param xsink for the exception
    */
    DLLLOCAL int checkResponseLocked(int32_t stream_id, int status_code, const std::vector<nghttp2_nv>& nva,
        int64 body_len, QoreHttpResponseBodyRule& rule, ExceptionSink* xsink);

    //! Info about an InputStream being streamed on an HTTP/2 response
    /** @since %Qore 3.0
    */
    struct StreamInputStreamInfo {
        //! before input_stream, so that the stream is counted until it has been released
        UnknownStreamValues unknown_values;
        SimpleRefHolder<InputStream> input_stream;
        int stream_fd = -1;
        bool is_pollable = false;
        //! True if the fd can be monitored by epoll/kqueue (not a regular file)
        bool is_epoll_compatible = false;
        //! True for regular files — uses io_uring path on Linux when available
        bool is_regular_file = false;
        //! TID of the I/O thread that claimed input_stream via reassignThread(), or -1 if unassigned (qore#8547)
        int claim_tid = -1;
        bool eof = false;
        //! Current read offset for io_uring async reads
        size_t file_offset = 0;
        //! True when an io_uring async read is in flight
        bool iouring_read_pending = false;
        //! Buffer retained when sendStreamData() returns backpressure (buffer full)
        std::unique_ptr<char[]> pending_iouring_buf;
        //! Length of data in pending_iouring_buf
        size_t pending_iouring_len = 0;
        //! true while the InputStream itself has no data ready (a non-blocking read would block): the body then waits
        //! for its source, not for the client (qore#7280)
        bool source_waiting = false;
        //! A chunk read on the other paths that the stream's send limit refused, sent before anything more is read
        //! (qore#7460)
        SimpleRefHolder<BinaryNode> retained_chunk;
        //! Declared Content-Length from response headers (-1 if not declared)
        //! and cumulative bytes sent.  Used to detect short-stream bugs (the
        //! InputStream EOFs before the declared byte count) so the server
        //! can send RST_STREAM instead of END_STREAM with partial data,
        //! preventing the H2 client from waiting for the promised bytes and
        //! eventually surfacing FUTURE-TIMEOUT.  Matches the H1 behavior
        //! in SocketSendStreamAndReadHeaderPollOperation.
        int64_t content_length = -1;
        int64_t bytes_sent = 0;

        StreamInputStreamInfo() = default;
        //! Takes a reference of its own to the stream
        StreamInputStreamInfo(InputStream* is, std::atomic<int>& unknown_count)
            : unknown_values(is, unknown_count), input_stream((is->ref(), is)),
              stream_fd(is->supportsNonBlockingIo() ? is->getPollableDescriptor() : -1),
              is_pollable(stream_fd >= 0) {
            if (is_pollable) {
                // Regular files are always readable and cannot be monitored by
                // epoll on Linux (EPERM) — only include truly async fds (sockets,
                // pipes, etc.) in the event loop's extra fd set
                struct stat st;
                if (fstat(stream_fd, &st) == 0 && S_ISREG(st.st_mode)) {
                    is_regular_file = true;
                    is_epoll_compatible = false;
                    // Get initial file offset
                    off_t pos = lseek(stream_fd, 0, SEEK_CUR);
                    if (pos >= 0) {
                        file_offset = static_cast<size_t>(pos);
                    }
                } else {
                    is_epoll_compatible = true;
                }
            }
        }
    };
    DLLLOCAL void processStreamInputStream(int32_t stream_id, StreamInputStreamInfo& info, ExceptionSink* xsink);
    DLLLOCAL void resetFailedInputStream(int32_t stream_id, StreamInputStreamInfo& info, ExceptionSink& error,
        ExceptionSink* xsink);

    //! the number of streams that the session sends and whose values are not known; before the map, which lowers it
    std::atomic<int> unknown_stream_values_{0};

    // keyed by stream ID (std::hash): bounded by the streams that the session may have open (qore#7750)
    std::unordered_map<int32_t, StreamInputStreamInfo> stream_input_streams_;

    //! the minimum send rate of the connection's pumped bodies, across its streams (qore#7280)
    SendRateWindow pump_send_rate;
    //! the no-progress bound of a pumped body in milliseconds
    int64_t pump_stall_ms = 30 * 60 * 1000;
    //! true once the bounds of the pumped bodies have been set
    bool pump_bound_set = false;
    //! true once the connection has a minimum rate: that of its bounds, or the rate that a check of a handler thread
    //! brought; bounds or a check without a rate leave it unset (qore#7280)
    bool pump_rate_set = false;
    //! true if the minimum rate of the connection is that of its bounds (its listener's), which covers its bodies and
    //! every send of a handler thread; a rate that a send brought covers only the sends that bring a rate (qore#7280)
    bool pump_rate_bounds = false;
    //! the streams whose sends on handler threads wait for the client, which the connection's minimum rate covers
    std::unordered_set<int32_t> send_rate_waiters;
    //! the streams whose sends on handler threads waited when the connection was found below its minimum rate, and
    //! which have not been told yet
    std::unordered_set<int32_t> send_rate_ended;
    //! the bodies that a check of a handler thread found below the connection's minimum rate, which the I/O thread
    //! ends (ending one can end the connection)
    std::vector<int32_t> rate_ended_bodies;
    //! the error that ends the connection, found when a body could not be ended outside the connection's operation;
    //! raised by the next check of the bounds in the connection's operation (qore#7280)
    std::string deferred_bound_error;
#ifdef DEBUG
    //! Debug-only: true while the session's writes to the socket are held (dbgHoldWrites())
    std::atomic<bool> dbg_hold_writes{false};
    //! Debug-only: the bytes of held output that may still be written (dbgAllowHeldWrites(); qore#9520)
    std::atomic<int64_t> dbg_write_budget{0};
#endif

    //! A response body that the bounds charge to its client until the client has taken it (qore#7653)
    struct BoundBody {
        //! the body's progress when it last advanced and the time of it on the monotonic clock in ms (0: not seen
        //! waiting yet): the bytes of the stream that nghttp2 has taken, or once the body's END_STREAM frame has been
        //! serialized, the bytes that the connection has written to the socket (bound_written)
        uint64_t bound_progress = 0;
        int64_t bound_progress_ms = 0;
        bool bound_written = false;
        //! true once the frame that ends the body (its END_STREAM, or the RST_STREAM of a reset) has been serialized;
        //! end_pos is then set by sendPendingData()
        bool end_serialized = false;
        //! true once the body's stream has been reset before its END_STREAM frame was serialized: it stays bounded on
        //! the connection's writes until the RST_STREAM frame has been written
        bool reset_pending = false;
        bool end_pos_set = false;
        //! true for a stream whose data is pushed directly via sendStreamData() (not a single submitResponse() body
        //! or InputStream): waits for the client only while data is pending in pending_body_data or serialized in
        //! send_buffer, and is idle between chunks once drained (qore#9520)
        bool handler_pushed = false;
        //! the absolute position in the outgoing byte stream after the END_STREAM frame
        uint64_t end_pos = 0;
        //! the absolute position in the outgoing byte stream after the last serialized DATA frame of a
        //! handler_pushed body (0 when drained) (qore#9520)
        uint64_t data_end_pos = 0;
    };
    //! the response bodies charged to their clients by stream ID, registered while the bounds are set; a body is
    //! removed when its END_STREAM frame has been written to the socket, when its stream is reset or closes without
    //! it, and when a bound ends it (qore#7653)
    std::unordered_map<int32_t, BoundBody> bound_bodies;
    //! the body bytes that the client has taken from the connection, which never decreases: the bytes that nghttp2
    //! has taken less those still unwritten in the send buffer (qore#7653)
    uint64_t conn_client_taken = 0;

    //! Sets the minimum rate of the connection once, if \a min_rate is positive; the caller holds the lock
    DLLLOCAL void setSendRateUnlocked(int64_t min_rate, int64_t window_ms);

    //! Updates the count of the body bytes that the client has taken; the caller holds the lock (qore#7653)
    DLLLOCAL void refreshClientTakenUnlocked();

    //! Returns true if a send of a handler thread other than @p except, or a bounded body, waits for the client
    DLLLOCAL bool isConnectionWaitingUnlocked(int32_t except) const;

    //! Updates the connection's minimum rate; the caller holds the lock
    /** When the connection is below the rate while a body waits, every waiting bounded body is added to
        @p ended_bodies, for the I/O thread to end, every waiting send of a handler thread is recorded in
        send_rate_ended, and a new measurement starts

        @param now_ms the time of the update
        @param ended_bodies the bounded bodies that a verdict ends
        @param leaving a waiting send that ends its wait with this update, or -1: the time until now is charged as
        waiting time for it, and the time from now on only if another body waits

        @return true if the connection was found below the rate
    */
    DLLLOCAL bool updateSendRateUnlocked(int64_t now_ms, std::vector<int32_t>& ended_bodies, int32_t leaving = -1);

    //! Ends the wait of a send of a handler thread whose stream closes or is reset; the caller holds the lock
    /** The state of the connection's measurement is recorded without a verdict (which is not reached inside an
        nghttp2 callback): the low credit of a connection that was below the rate is found by the next check
    */
    DLLLOCAL void endSendRateWaitUnlocked(int32_t stream_id);

    //! Registers a response body for the bounds if they are set (qore#7653, qore#9520)
    DLLLOCAL void addBoundBody(int32_t stream_id, bool handler_pushed = false);
    //! Removes a body from the bounds (qore#7653)
    DLLLOCAL void eraseBoundBody(int32_t stream_id);

    //! Records the end of the connection's wait for its client if no body or send waits any more (qorus#1335)
    /** The send rate of the connection is told that the wait has ended, so that the time until the next wait is not
        charged; called with the session's mutex held
    */
    DLLLOCAL void endSendRateWaitIfIdleUnlocked();
    //! Marks a bounded body whose stream is reset: unless its END_STREAM frame has been serialized, it stays bounded
    //! until its RST_STREAM frame has been written (qore#7653)
    DLLLOCAL void resetBoundBody(int32_t stream_id);
    //! Removes the bodies whose END_STREAM frame has been written to the socket; called under m (qore#7653)
    DLLLOCAL void updateBoundBodiesWritten();
    //! Sets has_active_input_streams_ for the pumped and the bounded bodies and for a pending deferred_bound_error,
    //! so that the connection's operation processes its bodies and so raises that error; called under m (qore#7280)
    DLLLOCAL void updateActiveInputStreams();
    //! Ends a body that a bound ended (qore#7653)
    /** A body whose END_STREAM frame has not been serialized has its stream reset and its buffered data released; it
        stays bounded until the RST_STREAM frame has been written.  The frame that ends a body whose END_STREAM or
        RST_STREAM frame has been serialized is in the connection's send buffer, which only ending the connection
        frees: an HTTP2-SEND-BOUND-ERROR exception is raised, which ends the connection's operation; so it is when the
        RST_STREAM frame cannot be submitted, as the body's data is not released without it
    */
    DLLLOCAL void endBoundBody(int32_t stream_id, const char* reason, ExceptionSink* xsink,
        const char* send_timeout_desc = nullptr);

    //! Checks the bounds of the response bodies; the bodies of a client below them are ended (qore#7280, qore#7653)
    DLLLOCAL void checkInputStreamSendBound(ExceptionSink* xsink);

    //! Returns true if a bounded body waits for its client (qore#7653)
    /** A body whose source sends on waits for its client unless its source has no data ready; a body whose data is
        all buffered or sent (its source ended, or a buffered body) waits for its client until its END_STREAM frame
        has been written to the socket
    */
    DLLLOCAL bool isBoundBodyWaiting(int32_t stream_id) const;

    //! Atomic flag for lock-free hasActiveStreamInputStreams() checks in the I/O hot path
    std::atomic<bool> has_active_input_streams_{false};

    //! Sticky atomic flag: true once the owning socket begins shutting down.
    /** Set by @ref markClosed, observed by @ref receiveData and by
        @ref isStreamComplete's lookup so concurrent sync readers on a
        socket whose @c QoreSocketObject::close() is in flight see
        "complete" / "closed" and drop @ref m / @c priv->m promptly —
        letting @c close() proceed instead of blocking indefinitely on
        the poll-vs-close lock inversion described in
        @c grpc-shutdown-deadlock.md.  Set-only; clears never.
    */
    std::atomic<bool> session_closed_{false};

    //! Socket objects to wake when stream drain notifications fire
    std::mutex drain_waiters_mtx_;
    std::unordered_map<QoreObject*, size_t> drain_waiters_;

    DLLLOCAL void wakeStreamDrainWaiters() noexcept;

#if defined(__linux__) && defined(HAVE_IO_URING)
    //! Non-owning pointer to io_uring instance (owned by QoreEventLoop)
    QoreIoUring* io_uring = nullptr;
#endif

public:
    //! Store an InputStream for a stream (I/O thread will read from it)
    /** @since %Qore 3.0
    */
    DLLLOCAL void setStreamInputStream(int32_t stream_id, InputStream* is, ExceptionSink* xsink,
        int64_t content_length = -1);

    //! Returns true if a stream that the session sends can hold values that are not known (qore#9742)
    /** Such a stream is of a type of a binary module, see qore_input_stream_holds_no_values().  Read without a lock
    */
    DLLLOCAL bool hasUnknownStreamValues() const {
        return unknown_stream_values_.load(std::memory_order_acquire) > 0;
    }

    //! Returns true if there are active InputStreams being processed
    /** @since %Qore 3.0
    */
    DLLLOCAL bool hasActiveStreamInputStreams() const {
        return has_active_input_streams_.load(std::memory_order_acquire);
    }

    //! Sets the bounds of the response bodies that the I/O thread sends from InputStreams (qore#7280)
    /** @param min_rate the minimum rate in bytes per second at which the connection's client must take the data of
        all its streams together while one of them waits for it; 0 disables the check
        @param window_ms the window of the minimum rate in milliseconds
        @param stall_ms the time in milliseconds after which a body that the client takes nothing of is ended

        The bounds of a connection are set once; later calls are ignored.  A rate of the bounds replaces a minimum
        rate that a checkStreamSendRate() set on the connection without them, with a new measurement; bounds without
        a rate leave the connection without one, so that a send that brings a rate sets it.
    */
    DLLLOCAL void setInputStreamSendBound(int64_t min_rate, int64_t window_ms, int64_t stall_ms);

    //! Checks the connection's minimum rate for a send on a handler thread that waits for the client (qore#7280)
    /** The connection's rate is measured across all its streams while one of them waits for the client, the bodies
        that the I/O thread pumps and the sends of handler threads alike, so that many streams that share a fast
        connection are not ended because each takes only a share of it.

        @param stream_id the stream of the send
        @param waiting true while the send waits for the client; false once it is done, which ends its wait
        @param min_rate the minimum rate in bytes per second of the send, which sets the connection's rate if it has
        none; 0 for a send without a rate of its own, which only the rate of the connection's bounds covers
        @param window_ms the window of the minimum rate in milliseconds, if the connection's rate is not set yet
        @param verdict set to true if this call found the connection below the rate, which ends the other waiting
        bodies as well: the caller must then wake the I/O thread, so that their RST_STREAM frames are sent

        @return true if the connection was found below the minimum rate while the send waited: the send must end
    */
    DLLLOCAL bool checkStreamSendRate(int32_t stream_id, bool waiting, int64_t min_rate, int64_t window_ms,
        bool& verdict);

    //! Returns the time in milliseconds after which the bounds of the pumped bodies must be checked, or -1
    /** A connection with a body waiting for its client is checked without a socket event (qore#7280).  While a
        deferred_bound_error is pending, 0 is returned, so that the connection's operation raises it at its next poll.

        A connection operation that polls already when the error is recorded (as when HttpServer runs a streaming poll
        operation on a handler thread while the connection's reader operation is registered) is not woken for it: it
        raises the error at its next pass, which comes at the end of the timeout that it got from here at its last pass
        (at most one check interval of the minimum rate if a bounded body was waiting then; none if no body was bounded
        or waiting then), at the next socket event, or at its own timeout, whichever is first.
    */
    DLLLOCAL int getInputStreamPollTimeoutMs() const;

    //! Returns true if the bounds of the connection's response bodies are set (setInputStreamSendBound())
    /** A response that a streaming poll operation sends is bounded by the connection's minimum rate only then
        (qore#7280)
    */
    DLLLOCAL bool hasInputStreamSendBound() const {
        std::lock_guard<std::recursive_mutex> lg(m);
        return pump_bound_set;
    }

    //! Returns the connection's minimum rate in bytes per second, or 0 if it has none (qore#7280)
    DLLLOCAL int64_t getSendMinRate() const {
        std::lock_guard<std::recursive_mutex> lg(m);
        return pump_send_rate.enabled() ? pump_send_rate.getMinRate() : 0;
    }

    //! Returns the interval in milliseconds at which a send that waits for the client checks the connection's minimum
    //! rate, or -1 if the connection has no minimum rate (qore#7280)
    DLLLOCAL int getSendRateCheckIntervalMs() const {
        std::lock_guard<std::recursive_mutex> lg(m);
        return pump_send_rate.enabled() ? static_cast<int>(pump_send_rate.getCheckIntervalMs()) : -1;
    }

    //! Ends the bodies that a verdict of a send's check ended whose end is not in the connection's send buffer yet
    /** For a streaming poll operation on the I/O thread, whose verdict would otherwise wait for the connection's next
        operation: their streams are reset and their data released.  A body whose end (END_STREAM or RST_STREAM) is
        already in the send buffer can only be ended with the connection; it is left for the connection's operation,
        whose check of the bounds ends the connection with HTTP2-SEND-BOUND-ERROR, as is a body whose RST_STREAM
        cannot be submitted.  No error is raised here (qore#7280)
    */
    DLLLOCAL void endRateEndedBodiesWithoutBufferedEnd();

    //! Ends the wait of a send that waited for the client without a verdict, as when its stream closes (qore#7280)
    /** For a send that ends otherwise than by a check: the low credit of a connection that was below the rate is found
        by the next check of another wait
    */
    DLLLOCAL void endStreamSendRateWait(int32_t stream_id) {
        std::lock_guard<std::recursive_mutex> lg(m);
        endSendRateWaitUnlocked(stream_id);
    }

    //! Returns true if a pass of processStreamInputStreams() can make progress without a socket event (qore#7435)
    /** A stream whose send buffer is full waits for the peer's credit, which arrives as a frame (a read event); one
        whose InputStream is a monitored descriptor, or which has an io_uring read in flight, waits for that.  Asking
        to be woken for writability for such streams only made the connection's operation run again and again while
        the socket was writable.
    */
    DLLLOCAL bool needsInputStreamPass() const;

    //! Process one chunk from each active InputStream (called by I/O thread)
    /** @since %Qore 3.0
    */
    DLLLOCAL void processStreamInputStreams(ExceptionSink* xsink);

    //! Releases thread assignments for all active body InputStreams and clears stream tracking maps and active flag
    /** Thread-safe and idempotent: called on session close/abort so half-read body InputStreams are released
        immediately even if another thread still holds a @c std::shared_ptr<Http2Session> (e.g. a deferred
        poll-operation release, an in-flight io_uring completion, or a transient lookup), and as a backstop from
        @c ~Http2Session() (qore#8547, qore#9115).  Pending io_uring reads expire or observe the empty map under @ref m.

        @since %Qore 3.0
    */
    DLLLOCAL void cleanupStreamInputStreams();

    //! Get extra fds for all active pollable InputStreams
    /** @since %Qore 3.0
    */
    DLLLOCAL void getExtraFds(std::vector<std::pair<int, int>>& extra_fds) const;

    //! Check whether a stream's send buffer has drained below the backpressure threshold
    /** This method is intentionally nonblocking.  Synchronous public APIs use
        an async-controller poll operation that calls this as its readiness
        predicate and blocks in @ref AsyncIoController::exec(), not in the
        HTTP/2 session.

        @param stream_id the HTTP/2 stream ID
        @param timeout_ms ignored; retained for internal call-site compatibility
        @return 0 if buffer drained, 1 if it is still full, -1 if stream not found or closed

        @since %Qore 3.0
    */
    DLLLOCAL int waitForStreamDrain(int32_t stream_id, int timeout_ms);

    //! Returns 0 if the stream has no data buffered to be sent (all of it was handed to the transport, or the stream
    //! is gone), 1 otherwise; waiters are woken by notifyStreamDrain() when data is handed over or the stream closes
    DLLLOCAL int streamSendFlushed(int32_t stream_id);

    //! Returns the bytes of the stream's buffered data that nghttp2 has taken so far (never decreases)
    /** @return the byte count, or -1 if the session is closed or nghttp2 no longer has the stream
    */
    DLLLOCAL int64_t streamTakenBytes(int32_t stream_id);

    //! Returns the monotonic time (microseconds) of the last data received on a CONNECT stream, 0 if there was none
    /** @return the time, or -1 if the session is closed or no more data can come on the stream
    */
    DLLLOCAL int64_t streamLastDataUs(int32_t stream_id);

    //! Returns the number of bytes of the stream's data that wait in its send buffer
    /** The data that nghttp2 has taken is not included, a pong frame kept for a full buffer is.

        @return the byte count, or -1 if the session is closed or nghttp2 no longer has the stream
    */
    DLLLOCAL int64_t streamBufferedBytes(int32_t stream_id);

    //! Wake controller poll operations waiting for stream drain
    /** Called by dataProviderReadCallback, onStreamCloseCallback and sendPendingData with the session mutex m held,
        and by markClosed() without it, which is safe: a waiter checks its condition again after it registered, and
        the closed state is atomic.

        @since %Qore 3.0
    */
    DLLLOCAL void notifyStreamDrain();

    //! Register a controller socket operation waiting for stream drain notifications
    /** @since %Qore 3.0
    */
    DLLLOCAL void registerStreamDrainWaiter(QoreObject* sock_obj, ExceptionSink* xsink);

    //! Unregister a controller socket operation waiting for stream drain notifications
    /** @since %Qore 3.0
    */
    DLLLOCAL void unregisterStreamDrainWaiter(QoreObject* sock_obj, ExceptionSink* xsink);

#if defined(__linux__) && defined(HAVE_IO_URING)
    //! Set the io_uring instance for async file reads
    /** @param u pointer to QoreIoUring (non-owning, owned by QoreEventLoop)
        @since %Qore 3.0
    */
    DLLLOCAL void setIoUring(QoreIoUring* u) { io_uring = u; }

    //! Returns true if io_uring is already set
    DLLLOCAL bool hasIoUring() const { return io_uring != nullptr; }

    //! Handle a completed io_uring read for a stream
    /** Called by the I/O thread after processCompletions() delivers a result.
        @param stream_id the HTTP/2 stream ID
        @param data pointer to the read data (nullptr on EOF/error)
        @param length bytes read
        @param error errno value (0 on success)
        @param xsink exception sink
        @since %Qore 3.0
    */
    DLLLOCAL void handleAsyncReadCompletion(int32_t stream_id, const char* data,
                                            size_t length, int error,
                                            std::unique_ptr<char[]> buffer,
                                            ExceptionSink* xsink);

    //! Returns the underlying socket fd for io_uring socket lookup
    DLLLOCAL int getSocketFd() const;
#endif
};

//! Shared pointer type for Http2Session with thread-safe atomic reference counting
using Http2SessionPtr = std::shared_ptr<Http2Session>;

//! Keeps buffered stream data from being reported by Http2Session::hasStreamData() while the object holds a session
/** For an operation that has the socket for itself and reads no stream data: the data cannot be taken before the
    operation ends, and reporting it would make the I/O controller run the operation again and again without waiting for
    the socket (qoretechnologies/qore#10124).  The object has no lock of its own: if several threads can use it, its
    owner must lock its calls
*/
class Http2StreamDataHold {
public:
    DLLLOCAL Http2StreamDataHold() = default;
    DLLLOCAL Http2StreamDataHold(const Http2StreamDataHold&) = delete;
    DLLLOCAL Http2StreamDataHold& operator=(const Http2StreamDataHold&) = delete;

    DLLLOCAL ~Http2StreamDataHold() {
        release();
    }

    //! Holds the data of the given session; the object must hold none
    DLLLOCAL void hold(const Http2SessionPtr& s) {
        assert(!session);
        assert(s);
        session = s;
        session->stream_data_holds.fetch_add(1, std::memory_order_acq_rel);
    }

    //! Ends the hold; nothing is done if there is none
    DLLLOCAL void release() {
        if (session) {
            [[maybe_unused]] unsigned holds = session->stream_data_holds.fetch_sub(1, std::memory_order_acq_rel);
            assert(holds);
            session.reset();
        }
    }

private:
    Http2SessionPtr session;
};

//! Convert HTTP/2 or HTTP/3 multi-value headers map to a QoreHashNode
// see qore_string_private.h
DLLLOCAL QoreStringNode* qore_http_field_value_string(const char* p, size_t len);

//! Returns true if a lower-case HTTP field name is a key that the readers set in the hash of a message themselves
/** Such a field is given only under the \c "headers" or \c "trailers" key of the message, never at its top level,
    so that a field cannot replace a key of the message (qore#6761, qore#6811): \c body, \c headers, \c trailers,
    \c status_code, \c status_message, \c http_version, \c method and \c path
*/
DLLLOCAL inline bool qore_http_is_reserved_field_name(const char* name) {
    switch (name[0]) {
        case 'b':
            return !strcmp(name, "body");
        case 'h':
            return !strcmp(name, "headers") || !strcmp(name, "http_version");
        case 'm':
            return !strcmp(name, "method");
        case 'p':
            return !strcmp(name, "path");
        case 's':
            return !strcmp(name, "status_code") || !strcmp(name, "status_message");
        case 't':
            return !strcmp(name, "trailers");
        default:
            return false;
    }
}
DLLLOCAL void qore_http_field_value_check(QoreStringNode* str);

/** Template to accept maps with any comparator (e.g. std::less or ltstrcase).

    Handles duplicate header names per RFC 7540 Section 8.1.2.5:
    - cookie: concatenated with "; " into a single string
    - Single-value headers: stored as QoreStringNode
    - Multi-value headers: stored as QoreListNode (matches HTTP/1.1 behavior)

    @param h2_headers HTTP/2 or HTTP/3 headers map (name -> vector of values)
    @param lowercase if true, convert header names to lowercase
    @return new QoreHashNode with the converted headers
*/
template<typename Comparator>
DLLLOCAL inline QoreHashNode* httpMultiHeadersToQoreHash(
    const std::map<std::string, std::vector<std::string>, Comparator>& h2_headers,
    bool lowercase = false) {
    ReferenceHolder<QoreHashNode> headers(new QoreHashNode(autoTypeInfo), nullptr);
    for (const auto& h : h2_headers) {
        std::string name;
        if (lowercase) {
            name.reserve(h.first.size());
            for (unsigned char ch : h.first) {
                name.push_back(qore_ascii_tolower(ch));
            }
        } else {
            name = h.first;
        }

        const std::vector<std::string>& vals = h.second;
        if (vals.empty()) {
            continue;
        }
        if (vals.size() == 1) {
            // Single value: store as plain string
            // a field value that is not valid UTF-8 is obs-text, given in ISO-8859-1 (qore#6554)
            headers->setKeyValue(name.c_str(), qore_http_field_value_string(vals[0].data(), vals[0].size()), nullptr);
        } else if (qore_ascii_strcasecmp(name.c_str(), "cookie") == 0) {
            // RFC 7540 Section 8.1.2.5: concatenate cookie values with "; "
            QoreStringNode* joined = new QoreStringNode;
            for (size_t i = 0; i < vals.size(); ++i) {
                if (i > 0) {
                    joined->concat("; ");
                }
                joined->concat(vals[i].c_str());
            }
            qore_http_field_value_check(joined);
            headers->setKeyValue(name.c_str(), joined, nullptr);
        } else {
            // Multiple values: store as list (matches HTTP/1.1 duplicate header behavior)
            ReferenceHolder<QoreListNode> l(new QoreListNode(autoTypeInfo), nullptr);
            for (const auto& v : vals) {
                l->push(qore_http_field_value_string(v.data(), v.size()), nullptr);
            }
            headers->setKeyValue(name.c_str(), l.release(), nullptr);
        }
    }
    return headers.release();
}

#endif // _QORE_HTTP2_SESSION_H
