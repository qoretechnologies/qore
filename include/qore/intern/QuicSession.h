/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QuicSession.h

    Qore Programming Language

    Copyright (C) 2026 Qore Technologies, s.r.o.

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

#ifndef _QORE_INTERN_QUICSESSION_H
#define _QORE_INTERN_QUICSESSION_H

#include "qore/common.h"
#include "qore/intern/HttpClientEventSink.h"
#include "qore/intern/HttpClientProgress.h"
#include "qore/intern/HttpConnectionLimit.h"
#include "qore/intern/QuicCommon.h"
#include "qore/intern/QoreHttpHeaderPairs.h"
#include "qore/intern/QorePollOperationValues.h"
#include "qore/intern/QorePollStepRelease.h"
#include "qore/intern/SendRateWindow.h"
#include "qore/intern/QoreForkHandlers.h"
#include <qore/InputStream.h>
#include <qore/QoreQueue.h>  // includes Queue class (AbstractPrivateData + QoreQueue)

#include <ngtcp2/ngtcp2.h>
#include <ngtcp2/ngtcp2_crypto.h>
#include <ngtcp2/ngtcp2_crypto_ossl.h>
#include <nghttp3/nghttp3.h>
#include <nghttp3/version.h>

#include <openssl/ssl.h>

#include <sys/socket.h>
#include <sys/stat.h>

#include <algorithm>
#include <atomic>
#include <cassert>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <condition_variable>
#include <queue>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "qore/intern/WebSocketCloseRecord.h"

class QoreDatagramDispatcher;
class QoreEventNotifier;
class QoreQueueRoomListener;
class QuicDatagramQueueWatch;
class QoreSSLCertificate;
class QoreSSLPrivateKey;
struct QoreTlsExporterArgs;

//! QUIC stream state (parallel to Http2StreamState)
enum class QuicStreamState {
    Idle,
    Open,
    HalfClosedLocal,
    HalfClosedRemote,
    Closed,
};

//! Received body bytes of a stream whose flow-control credit has not been given back to the peer yet (issue #9822)
/** Each byte is counted in one object only: a copy of a stream's information owes no credit, and a move takes the count
    with it.
*/
class QuicUncreditedBytes {
public:
    DLLLOCAL QuicUncreditedBytes() = default;

    DLLLOCAL QuicUncreditedBytes(const QuicUncreditedBytes&) noexcept {
    }

    DLLLOCAL QuicUncreditedBytes(QuicUncreditedBytes&& other) noexcept : bytes(other.take()) {
    }

    QuicUncreditedBytes& operator=(const QuicUncreditedBytes&) = delete;
    QuicUncreditedBytes& operator=(QuicUncreditedBytes&&) = delete;

    DLLLOCAL void add(uint64_t n) noexcept {
        bytes += n;
    }

    //! Returns the count and sets it to 0: the caller gives the credit
    DLLLOCAL uint64_t take() noexcept {
        uint64_t rv = bytes;
        bytes = 0;
        return rv;
    }

private:
    uint64_t bytes = 0;
};

//! Per-stream state (parallel to Http2StreamInfo)
struct QuicStreamInfo {
    int64_t stream_id = -1;
    //! When the stream was opened (QuicSession::timestamp()); reported when an unanswered request is cancelled
    uint64_t opened_ts = 0;
    //! Client: bytes of the request written into QUIC packets; reported when an unanswered request is cancelled
    uint64_t tx_bytes = 0;
    //! Client: the record of the data of the request, if a thread can wait for its response
    std::shared_ptr<HttpClientProgress> http_progress;
    //! Client: bytes of the request acknowledged by the peer
    uint64_t acked_bytes = 0;
    //! Client: true once the request's FIN was handed to ngtcp2
    bool fin_written = false;
    //! Client: monotonic timestamp (us) when the request's FIN was handed to ngtcp2
    int64_t fin_written_us = 0;
    //! Client: true once send progress was consumed and erased by the client poll operation
    bool send_progress_consumed = false;
    //! Client: estimated uncompressed response header + trailer bytes received
    int64_t client_recv_header_bytes = 0;
    //! Client: cumulative response DATA payload bytes received (non-CONNECT)
    int64_t client_recv_body_bytes = 0;
    QuicStreamState state = QuicStreamState::Idle;
    std::string method;
    std::string path;
    std::string authority;
    std::string scheme;
    int status_code = 0;
    std::map<std::string, std::vector<std::string>, ltstrcase> headers;
    //! The trailers received after the body (RFC 9114 section 4.1)
    std::map<std::string, std::vector<std::string>, ltstrcase> trailers;

    //! Returns cumulative received response bytes (headers + trailers + non-CONNECT DATA) matching measureHttpResponseBytes()
    DLLLOCAL int64_t getClientRecvBytes() const {
        int64_t live_hdr = (status_code >= 200
            ? HttpClientEventSink::estimateHttpHeaderMapBytes(headers) : 0)
            + HttpClientEventSink::estimateHttpHeaderMapBytes(trailers);
        int64_t hdr_bytes = client_recv_header_bytes > live_hdr ? client_recv_header_bytes : live_hdr;
        return hdr_bytes + client_recv_body_bytes;
    }
    std::vector<char> body;
    //! server: the bytes received after the dispatch, credited when they are read or when the stream is removed
    /** All other body data is credited when it is received, also if it stays in @ref body (issue #9822)
    */
    QuicUncreditedBytes uncredited;
    //! true if the connection gets the credit of the stream's data when it arrives, and only the stream's own credit
    //! waits until it is read: the request waits for a handler (QuicSession::creditWaitingStream())
    bool conn_credit_on_arrival = false;
    bool headers_complete = false;
    bool body_complete = false;
    //! True once the peer ended the stream with FIN (on HEADERS or after the body)
    /** Unlike @ref body_complete, which is also set when the stream is closed or reset, this flag tells whether the
        peer sent its complete message body.
    */
    bool fin_received = false;
    //! true if a fast route answered the request on the I/O thread (see QuicSession::serveFastRoute()): the stream
    //! is never dispatched or reported to Qore, and it is erased when it closes
    bool fast_served = false;
    std::string error_message;  //!< non-empty if stream terminated with error
    //! true if the peer did not process the request on this client stream
    /** The peer reset the stream with H3_REQUEST_REJECTED (RFC 9114 section 4.1.1); the request can be sent again on
        another connection
    */
    bool request_rejected = false;
    //! true once a body on this stream exceeded its maximum size
    /** - server: the request body exceeded the maximum request body size before the request was dispatched; the
          bytes buffered when the limit was exceeded are kept, so every consumer sees more than the limit; the rest
          of the body is not read (STOP_SENDING with H3_NO_ERROR, RFC 9114 section 4.1.2), and a reader of the
          stream's data gets \c HTTP-BODY-TOO-LARGE after the buffered bytes instead of the end of the body.
        - client: the body of a response that is returned whole exceeded the maximum response body size; the body
          is discarded and the rest of the stream is not read.
    */
    bool body_too_large = false;

    //! The size of the header list received so far in the current header block (RFC 9114 section 4.2.2: the length of
    //! each name and value plus 32 bytes) (qore#6867)
    size_t header_list_size = 0;

    //! The header list exceeded the maximum header size of the socket; the stream was rejected and error_message says
    //! so (qore#6867)
    bool header_too_large = false;
    //! client: the number of interim (1xx) responses received; none of them is returned (qore#9803)
    int interim_response_count = 0;
    //! client: more interim responses than accepted were received; the stream was rejected and error_message says so
    bool too_many_interim_responses = false;
    //! true if stream received data in 0-RTT (for server-side logging/auditing)
    bool received_0rtt_data = false;

    //! RFC 9220: Value of :protocol pseudo-header (e.g., "websocket")
    std::string connect_protocol;
    //! RFC 9220: True if this is a CONNECT request with :protocol
    bool is_connect = false;
    //! RFC 9220: True if this stream is a CONNECT tunnel that must stay in streams_
    //! after being dispatched (so h3RecvDataCallback can route tunnel data)
    bool connect_tunnel_active = false;
    //! server: true once the dispatch of a CONNECT tunnel has returned (QuicSession::cleanupStream()): the tunnel is
    //! still served while its stream is open, and the record is released when the stream closes (qore#7786)
    bool tunnel_released = false;
    //! server: true once the stream of a CONNECT tunnel has closed (QuicSession::streamCloseCallback()); its record is
    //! released when its dispatch returns (qore#7786)
    bool tunnel_closed = false;

    //! True after headers-only dispatch (stream stays in map for DATA accumulation)
    bool dispatched = false;
    //! True if FIN was set on the HEADERS frame (no body expected)
    bool headers_end_stream = false;
    //! True for client-side streaming responses (SSE, etc.) — enables incremental
    //! body delivery via completed_streams_ (same pattern as CONNECT tunnels)
    bool streaming = false;
    //! client streaming response: an event with the response headers was taken (QuicSession::takeCompletedStream())
    /** The headers of a streaming response are delivered when they arrive, also when no body data comes with them
        (qore#7285); after that, a queued entry of the stream that has no new data and no end is not delivered
    */
    bool headers_delivered = false;
    //! client: the stream credit of the response data is granted when the application consumes it (issue #5820)
    bool credit_on_consume = false;
    //! True after the peer asked us to stop sending on this stream (STOP_SENDING)
    /** Parallel to Http2StreamInfo::reset.  Subsequent
        @ref QuicSession::sendStreamData() calls must fail with a typed
        \c QUIC-STREAM-RESET exception so producers (e.g. DataStream-v1
        retry-until-error tests) terminate promptly instead of spinning while
        nghttp3 silently drops further writes on a stream the peer has closed.
    */
    bool peer_stop_sending = false;
    //! The peer abandoned the stream: its reset was reported (QuicSession::takePendingPeerResetReports())
    bool peer_reset_reported = false;
    //! Application error code accompanying STOP_SENDING/RESET_STREAM from the peer
    uint64_t peer_close_error_code = 0;
    //! True once the peer has reset its sending side of the stream (RESET_STREAM), with any error code
    /** A client stream whose peer reset it with H3_NO_ERROR before its FIN (fin_received) has an incomplete
        response: it ends with an error, as one reset with an error code does (QuicSession::streamCloseCallback(),
        issue #8105)
    */
    bool peer_reset_received = false;
    //! The error code of the peer's RESET_STREAM, if @ref peer_reset_received
    /** The error with which a client stream whose response the peer reset ends: ngtcp2 reports the first error code
        of a stream when it closes, which can be that of a STOP_SENDING from the peer or of this side's own reset
        (QuicSession::streamCloseCallback(), issue #8113)
    */
    uint64_t peer_reset_error_code = 0;

    //! Local-side shutdown signal for blocked @ref QuicSession::takeStreamData callers
    /** Set by @ref QuicSession::shutdownStreamReads() when the owning
        @c Http3ServerPollOperation is aborted (typically from
        @c HttpAsyncSocketIoController.stop() iterating active stream_ops).
        @c takeStreamData treats this as an EOF — returns any buffered body
        already accumulated, then reports @c complete=true on the next call so
        @c Socket::readQuicStreamDataBlock unblocks with @c NOTHING instead of
        waiting the full caller-side timeout.

        Stream-local rather than session-local because one QUIC session hosts
        many concurrent streams and only the H3 listener-op being aborted
        owns the read side; closing the session would break unrelated
        sessions sharing the listener UDP socket.
    */
    bool stream_data_shutdown = false;
    //! Set with @ref stream_data_shutdown when the reads of all streams are aborted
    /** Set by @ref QuicSession::shutdownStreamReads() (the owning listener operation is aborted, e.g. for a server
        stop), but not by @ref QuicSession::shutdownStreamRead(), whose caller cancels a single read and tells a
        cancel from the end of the body by its own state; a body whose reads were aborted before FIN ends with an
        \c HTTP-BODY-INCOMPLETE error instead of a clean EOF.  Not set for a body of a request that the client's reset
        or the close of the connection has ended before; a reset after it does not change who ended the body.
    */
    bool stream_data_aborted = false;
};

//! The response header of a stream, reported once to the client that issued the request
/** @see QuicSession::takeResponseHeaderEvents()

    @since %Qore 3.0
*/
struct QuicResponseHeaderEvent {
    //! The stream the response belongs to
    int64_t stream_id = -1;
    //! The status code of the response
    int status_code = 0;
    //! The header of the response; header names are lower case, as HTTP/3 sends them
    std::map<std::string, std::vector<std::string>, ltstrcase> headers;
};

//! Per-stream body data for sending via nghttp3 data reader callback
struct QuicBodyData {
    std::vector<uint8_t> data;   //!< owned copy of body data
    size_t offset = 0;
};

//! Per-stream streaming body data for incremental sending via nghttp3 data reader callback
/** Used by submitResponseStreaming()/sendStreamData() for InputStream-based responses.
    The nghttp3 data reader callback returns NGHTTP3_ERR_WOULDBLOCK when no data is
    available, and nghttp3_conn_resume_stream() is called when new data arrives.
*/
struct QuicStreamingBodyData {
    std::vector<uint8_t> data;       //!< buffered chunk data (staging area)
    //! Sent buffers awaiting acknowledgment from the peer.
    /** ngtcp2 retains raw pointers to stream data in frame chain entries for
        retransmission.  These pointers must remain valid until
        acked_stream_data fires or the stream is closed.  Each entry is a
        buffer that was moved from @ref data in h3ReadDataCallback().
    */
    std::deque<std::vector<uint8_t>> sent_bufs;
    size_t front_acked = 0;          //!< bytes of sent_bufs.front() already acknowledged
    uint64_t acked_total = 0;        //!< bytes of the stream acknowledged by the peer so far (never decreases)
    bool eof = false;                //!< InputStream signaled EOF
    bool has_input_stream = false;   //!< the content comes from an InputStream, also once it has ended
    bool deferred = false;           //!< WOULDBLOCK returned, waiting for resume
    bool no_end_stream = false;      //!< Keep stream open after data exhausted (CONNECT tunnels)
    //! the limit of the staged data set with QuicSession::setStreamSendLimit(), 0 for the default
    size_t send_limit = 0;
    //! the length of the data that the stream's own limit refused last, 0 once data was taken again: the stream is
    //! drained when that data fits (waitForStreamDrain(); issue #6907)
    size_t refused_len = 0;
    //! the latest WebSocket pong kept while the staged data was over its limit (issue #5900)
    std::vector<uint8_t> pending_pong;
    //! true once a WebSocket close frame was staged past the limit (once per stream; issue #5900)
    bool close_frame_staged = false;
    //! a response without content (to HEAD, or with status 204 or 304): its data is not sent (qore#7212)
    bool no_body = false;
    //! the declared length of the response's content, -1 if not declared (qore#7212)
    int64_t content_length = -1;
    //! the bytes of the response's content provided to nghttp3 so far
    uint64_t provided = 0;
    //! the bytes of the content provided to nghttp3 that ngtcp2 has written to the network so far (retransmissions
    //! not counted); kept for a handler-pushed body only (see QuicSession::accountBodyWriteLocked(); qore#9520)
    uint64_t written = 0;
    //! true once the content is longer or shorter than declared: the stream is reset instead of ended (qore#7212)
    bool length_error = false;
    //! true once this side reset/cancelled the stream via cancelStream(): further writes and trailers are refused
    //! until streamCloseCallback() erases the entry (qore#9829)
    bool locally_cancelled = false;
    //! true once a send was refused because the send buffer was full: its sender can be waiting for room
    bool send_refused = false;
    //! true once the I/O thread has cancelled the stream (QuicSession::cancelStreamOnIoThreadLocked(); qore#9740)
    bool engine_cancelled = false;
};

class qore_socket_private;
class HttpFastContext;

//! Result from processTimerAndWrite() — coalesces timer check + packet generation
struct QuicTimerWriteResult {
    ngtcp2_tstamp next_expiry = UINT64_MAX;  //!< next timer expiry after processing
    bool error = false;                       //!< true if an error occurred
    //! the datagrams at the front of the batch that earlier sends did not send (see QuicSession::sendPackets())
    int kept = 0;
};

//! A received QUIC packet ready for batch processing
struct QuicReceivedPacket {
    const uint8_t* data;    //!< packet data (not owned)
    size_t len;             //!< packet length
    ngtcp2_path path;       //!< network path (local + remote address)
};

class WebSocketStreamFrameState;

//! What a registration of a stream or a tunnel held that has ended, or a body that was sent; each can be null
struct EndedQuicReferences {
    Queue* queue = nullptr;
    std::shared_ptr<WebSocketStreamFrameState> frame_state;
    //! a stream class of a binary module can hold any value
    InputStream* input_stream = nullptr;

    //! releases the references now, which can run code; in a step for a waiting thread, that thread releases them
    DLLLOCAL void release() {
        ExceptionSink xsink;
        // the frame state can hold the last reference to a Queue
        frame_state.reset();
        if (queue) {
            qore_poll_step_release(queue, &xsink, QorePollStepReleaseErrors::Drop);
            queue = nullptr;
        }
        if (input_stream) {
            qore_poll_step_release(input_stream, &xsink, QorePollStepReleaseErrors::Drop);
            input_stream = nullptr;
        }
        xsink.clear();
    }
};

//! Keeps the references of ended registrations while a step or an abort of a poll operation runs in this thread
/** A poll operation holds the lock of its socket, and can hold locks of its own, while it reads the packet that ends a
    stream.  The outermost scope releases the references when it ends, after the operation has left its locks: code
    that the release runs can wait for a thread that uses the socket (qore#9742)
*/
class QuicReleaseScope {
public:
    DLLLOCAL QuicReleaseScope() : outermost(!current) {
        if (outermost) {
            current = this;
        }
    }

    DLLLOCAL ~QuicReleaseScope() {
        if (!outermost) {
            return;
        }
        // code that the release runs can end other registrations: with no lock of the operation held any more
        current = nullptr;
        for (EndedQuicReferences& e : ended) {
            e.release();
        }
    }

    //! releases the references when the scope of this thread ends, or now if it has none or there is no memory
    /** In a step that the I/O thread makes for a waiting thread, that thread gets the references at once, and releases
        them when it has the result: the outermost scope is the one of the I/O thread, which ends after the step
    */
    DLLLOCAL static void release(EndedQuicReferences& e) {
        if (current && !qore_poll_step_releases) {
            try {
                current->ended.emplace_back();
                std::swap(current->ended.back(), e);
                return;
            } catch (const std::bad_alloc&) {
            }
        }
        e.release();
    }

    QuicReleaseScope(const QuicReleaseScope&) = delete;
    QuicReleaseScope& operator=(const QuicReleaseScope&) = delete;

private:
    DLLLOCAL static thread_local constinit QuicReleaseScope* current;

    std::vector<EndedQuicReferences> ended;
    bool outermost;
};

//! The recursive lock of a QUIC session, which can release references once the thread has left the lock
/** Callbacks of ngtcp2 and nghttp3 end registrations of Queues with the lock held by a caller further up that does not
    know of them.  The values left in a Queue are released with it, which can run the destructors of objects, and code
    that runs under the lock could wait for a thread that waits for it: the outermost unlock() therefore releases what
    the registrations held, or leaves it to the QuicReleaseScope of the thread (qore#9742)
*/
class QuicSessionMutex {
public:
    DLLLOCAL void lock() {
        m.lock();
        if (!depth++) {
            owner.store(std::this_thread::get_id(), std::memory_order_relaxed);
        }
    }

    DLLLOCAL void unlock() {
        assert(depth);
        if (--depth) {
            m.unlock();
            return;
        }
        owner.store(std::thread::id(), std::memory_order_relaxed);
        std::vector<EndedQuicReferences> release;
        release.swap(ended);
        m.unlock();
        // this object can be gone from here on
        for (EndedQuicReferences& e : release) {
            QuicReleaseScope::release(e);
        }
    }

    //! Releases the references: once the calling thread has left the lock, or at once if it does not hold it
    /** Without memory to keep them, they are released at once too
    */
    DLLLOCAL void releaseUnlocked(EndedQuicReferences&& e) {
        // only this thread can have stored its own ID
        if (owner.load(std::memory_order_relaxed) == std::this_thread::get_id()) {
            try {
                ended.emplace_back();
                std::swap(ended.back(), e);
                return;
            } catch (const std::bad_alloc&) {
            }
        }
        QuicReleaseScope::release(e);
    }

private:
    std::recursive_mutex m;
    //! the thread that holds the lock
    std::atomic<std::thread::id> owner{};
    //! how often that thread holds it; protected by m
    unsigned depth = 0;
    //! protected by m
    std::vector<EndedQuicReferences> ended;
};

//! Takes the consumer of a stream whose registration has ended, and releases it when it is destroyed
/** Declare it before the lock of the session's queues (connect_data_mutex_, datagram_mutex_) is locked, so that the
    consumer is released after that lock, and after the lock of the session (QuicSessionMutex::releaseUnlocked()): code
    that runs under one of them could wait for a thread that waits for it, such as a registration check that reads the
    Queues (QuicSession::getValuesForCheck(); qore#9742).

    A Queue is empty when the application deletes it, but if the constructor of a class derived from Queue registers it
    and then fails, its values stay in it: the release of the last reference then runs the destructors of the objects in
    it, which can wait for a thread that uses the session
*/
class EndedQuicConsumer {
public:
    Queue* queue = nullptr;
    std::shared_ptr<WebSocketStreamFrameState> frame_state;

    DLLLOCAL explicit EndedQuicConsumer(QuicSessionMutex& m) : m(m) {
    }

    DLLLOCAL ~EndedQuicConsumer() {
        if (queue || frame_state) {
            m.releaseUnlocked({queue, std::move(frame_state)});
        }
    }

    EndedQuicConsumer(const EndedQuicConsumer&) = delete;
    EndedQuicConsumer& operator=(const EndedQuicConsumer&) = delete;

private:
    QuicSessionMutex& m;
};

//! QUIC session wrapper around ngtcp2 + nghttp3 (parallel to Http2Session)
class HttpStreamAdvanceBudget;

class QuicSession : public std::enable_shared_from_this<QuicSession> {
public:
    //! Named constants for QUIC transport parameters
    static constexpr int QUIC_INITIAL_MAX_STREAMS_UNI = 3;
    static constexpr int QUIC_INITIAL_MAX_STREAMS_BIDI = 100;

    //! Server-side flow control: limits how much data the client can send (request bodies)
    static constexpr size_t QUIC_SERVER_INITIAL_MAX_STREAM_DATA = 256 * 1024;
    static constexpr size_t QUIC_SERVER_INITIAL_MAX_DATA = 1024 * 1024;

    //! Client-side flow control: limits how much data the server can send (response bodies)
    /** Larger windows avoid flow-control round-trips for typical HTTP responses.
        Values match ngtcp2 reference client (16MB per stream, 16MB aggregate).
    */
    static constexpr size_t QUIC_CLIENT_INITIAL_MAX_STREAM_DATA = 16 * 1024 * 1024;
    static constexpr size_t QUIC_CLIENT_INITIAL_MAX_DATA = 16 * 1024 * 1024;

    //! Default idle timeout in nanoseconds (ngtcp2 uses ngtcp2_tstamp units)
    /** 75 seconds matches nginx's default `keepalive_timeout` for HTTP/3
        (which is also what nginx advertises as `MAX_IDLE_TIMEOUT`); see
        nginx 1.29.4 src/http/v3/ngx_http_v3_request.c:73.  The previous
        value of 30s was too aggressive for systems that re-use pooled
        connections across multi-second test gaps — pool entries were being
        silently closed by the peer's idle timer between back-to-back
        requests, surfacing as transient HTTP3-CONNECTION-CLOSED retries.

        Both client and server use this value as the *advertised* upper
        bound; the effective timeout is the minimum of the two endpoints'
        advertised values (RFC 9000 §10.1).
    */
    static constexpr uint64_t QUIC_IDLE_TIMEOUT_NS = 75ULL * NGTCP2_SECONDS;

    //! Maximum active connection IDs (CIDs) advertised to the peer
    /** Each migration consumes one CID; 8 allows 7 migrations before CID
        exhaustion (default ngtcp2 value is 2, which is too low for mobile
        clients that may experience multiple network transitions).
    */
    static constexpr uint64_t QUIC_ACTIVE_CONNECTION_ID_LIMIT = 8;

    //! Maximum bytes per writePacketsLocked() call to prevent UDP receive
    //! buffer overflow.  On Linux, SO_RCVBUF is capped by net.core.rmem_max
    //! (default ~208KB on Alpine/Docker).  Bursts exceeding the peer's buffer
    //! cause silent packet loss, requiring PTO-based recovery that can take
    //! tens of seconds on slow platforms.  128KB stays well within the minimum
    //! common buffer size while maintaining high throughput (~128MB/s at 1ms
    //! per continuePoll cycle).
    static constexpr size_t QUIC_MAX_WRITE_BURST_BYTES = 128 * 1024;

    //! Maximum buffered data before HTTP/3 layer is initialized
    static constexpr size_t QUIC_MAX_PRE_H3_BUFFER = 65536;
    //! Maximum buffered entries before HTTP/3 layer is initialized
    /** Limits per-entry overhead amplification: each entry has ~48 bytes of
        struct/vector overhead beyond the payload bytes counted by
        QUIC_MAX_PRE_H3_BUFFER.
    */
    static constexpr size_t QUIC_MAX_PRE_H3_ENTRIES = 1024;
    //! Maximum streaming buffer threshold for backpressure (1 MB)
    /** Used by sendStreamData() / waitForQuicStreamDrain() to signal "buffer full".
        This is NOT a request body size limit — see setMaxRequestBodySize().
    */
    static constexpr size_t QUIC_MAX_STREAM_BODY = 1048576;

    //! Maximum DATAGRAM frame size (RFC 9221) advertised in transport parameters
    /** 65535 is the maximum value; the actual per-datagram payload size is further
        limited by the path MTU minus QUIC overhead.
    */
    static constexpr uint64_t QUIC_MAX_DATAGRAM_FRAME_SIZE = 65535;

    //! The most received datagrams that a connection keeps for streams without a registered Queue
    /** A datagram above a limit is dropped, as the network may drop it (RFC 9221 section 5): datagrams have no flow
        control, so a peer could otherwise fill the memory.

        Each Socket::readQuicDatagram() is an operation of the I/O thread, so its reader takes about 20,000 datagrams
        per second and falls behind a faster sender.  The limit covers a burst, or a reader that waits, of 0.4 seconds
        at 10,000 datagrams per second: at that rate a reader was up to 1,900 behind on a loaded machine
    */
    static constexpr size_t QUIC_MAX_KEPT_DATAGRAMS = 4096;
    //! The payload bytes of the datagrams of @ref QUIC_MAX_KEPT_DATAGRAMS
    static constexpr size_t QUIC_MAX_KEPT_DATAGRAM_BYTES = 4 * 1024 * 1024;
    //! The most values in a registered Queue without a maximum size, whoever pushed them
    /** Lower than @ref QUIC_MAX_KEPT_DATAGRAMS, as a Queue is read without the I/O thread, about 10 times as fast
    */
    static constexpr size_t QUIC_MAX_QUEUED_DATAGRAMS = 1024;
    //! The payload bytes of the datagrams of @ref QUIC_MAX_QUEUED_DATAGRAMS
    static constexpr size_t QUIC_MAX_QUEUED_DATAGRAM_BYTES = 1024 * 1024;
    //! The payload bytes of all datagrams of a connection that have not been read
    /** Includes those in the Queues that are or were registered for its streams, until they are read or the Queue is
        deleted.  Only the payload counts: the number of the datagrams in a Queue is limited by its maximum size or by
        @ref QUIC_MAX_QUEUED_DATAGRAMS
    */
    static constexpr size_t QUIC_MAX_CONNECTION_DATAGRAM_BYTES = 8 * 1024 * 1024;

    //! The most datagrams that wait in a connection to be sent
    /** A datagram waits while the congestion window is closed, for example because the peer acknowledges nothing.
        Another one is refused with \c QUIC-DATAGRAM-BUFFER-FULL (see submitDatagram()).  The values are those of the
        datagrams received for streams without a registered Queue: 0.4 seconds at 10,000 datagrams per second
    */
    static constexpr size_t QUIC_MAX_PENDING_DATAGRAMS = 4096;
    //! The bytes of the datagrams of @ref QUIC_MAX_PENDING_DATAGRAMS, with the stream ID in front of each payload
    static constexpr size_t QUIC_MAX_PENDING_DATAGRAM_BYTES = 4 * 1024 * 1024;
    //! The most datagrams that are kept because they do not fit into a packet for the present path
    /** Path MTU discovery can find a larger packet size soon after the handshake; each is sent then.  The oldest one is
        dropped for another one, as the path can also keep its size
    */
    static constexpr size_t QUIC_MAX_LARGE_DATAGRAMS = 16;
    //! What a packet needs for a datagram besides its bytes, rounded up: headers, frame type, length and AEAD tag
    static constexpr size_t QUIC_DATAGRAM_PACKET_OVERHEAD = 60;

    //! The limits of a session for the received datagrams that have not been read
    /** Always the constants above, except in a test of a debug build (dbgSetDatagramLimits())
    */
    struct DatagramLimits {
        size_t kept = QUIC_MAX_KEPT_DATAGRAMS;
        size_t kept_bytes = QUIC_MAX_KEPT_DATAGRAM_BYTES;
        size_t queued = QUIC_MAX_QUEUED_DATAGRAMS;
        size_t queued_bytes = QUIC_MAX_QUEUED_DATAGRAM_BYTES;
        size_t connection_bytes = QUIC_MAX_CONNECTION_DATAGRAM_BYTES;
    };

    //! Client source connection ID length (8 bytes is common; server uses NGTCP2_MAX_CIDLEN)
    static constexpr size_t QUIC_CLIENT_SCID_LEN = 8;

    //! Factory: create a client QUIC session
    /** @param sock the underlying socket
        @param xsink exception sink
        @param host remote hostname for TLS SNI
        @param port remote port
        @param local_addr local socket address (from getsockname)
        @param local_addrlen length of local_addr
        @param remote_addr remote socket address (resolved)
        @param remote_addrlen length of remote_addr
        @param ssl_verify_mode SSL verification mode for server certificate
        @param enable_0rtt enable 0-RTT early data
        @param client_cert optional client certificate for mutual TLS (mTLS)
        @param client_pk optional client private key for mutual TLS (mTLS)
    */
    DLLLOCAL static std::shared_ptr<QuicSession> createClient(
        qore_socket_private* sock, ExceptionSink* xsink,
        const char* host, uint16_t port,
        const struct sockaddr* local_addr, socklen_t local_addrlen,
        const struct sockaddr* remote_addr, socklen_t remote_addrlen,
        int ssl_verify_mode = SSL_VERIFY_NONE,
        bool enable_0rtt = false,
        QoreSSLCertificate* client_cert = nullptr,
        QoreSSLPrivateKey* client_pk = nullptr);

    //! Factory: create a server QUIC session
    /** @param sock the underlying socket
        @param xsink exception sink
        @param initial_hdr the parsed initial QUIC packet header
        @param cert the X.509 certificate for TLS 1.3 (required)
        @param pk the private key for TLS 1.3 (required)
        @param local_addr local socket address (from getsockname)
        @param local_addrlen length of local_addr
        @param remote_addr remote socket address (from recvfrom)
        @param remote_addrlen length of remote_addr
        @param dispatcher optional datagram dispatcher for CID-based routing (multi-connection)
        @param shared_ssl_ctx optional shared SSL_CTX for session ticket key continuity (0-RTT);
            ignored when ssl_verify_mode != SSL_VERIFY_NONE (mTLS requires per-session context)
        @param ssl_verify_mode SSL verification mode for client certificates (default: SSL_VERIFY_NONE);
            set to SSL_VERIFY_PEER | SSL_VERIFY_FAIL_IF_NO_PEER_CERT for mutual TLS
        @param ssl_accept_all_certs if true, accept all client certificates including self-signed
    */
    DLLLOCAL static std::shared_ptr<QuicSession> createServer(
        qore_socket_private* sock, ExceptionSink* xsink,
        const ngtcp2_pkt_hd* initial_hdr,
        QoreSSLCertificate* cert, QoreSSLPrivateKey* pk,
        const struct sockaddr* local_addr, socklen_t local_addrlen,
        const struct sockaddr* remote_addr, socklen_t remote_addrlen,
        QoreDatagramDispatcher* dispatcher = nullptr,
        SSL_CTX* shared_ssl_ctx = nullptr,
        int ssl_verify_mode = SSL_VERIFY_NONE,
        bool ssl_accept_all_certs = false,
        const ngtcp2_cid* retry_odcid = nullptr);

    //! Writes a Retry packet answering a client Initial (RFC 9000 section 8.1.2)
    /** The Retry carries an address-validation token bound to the client address and the client's
        original DCID; the client's next Initial returns it, and the server then accepts that Initial
        even when its CRYPTO data does not start the ClientHello (see @ref dropped_).

        @param buf the output buffer
        @param buflen the size of @a buf (at least NGTCP2_MAX_UDP_PAYLOAD_SIZE is enough)
        @param hd the client Initial's header
        @param remote_addr the client address
        @param remote_addrlen the size of @a remote_addr

        @return the length of the Retry packet, or -1 on error
    */
    DLLLOCAL static ssize_t writeRetry(uint8_t* buf, size_t buflen, const ngtcp2_pkt_hd& hd,
        const struct sockaddr* remote_addr, socklen_t remote_addrlen);

    //! Verifies the Retry token of a client Initial
    /** @param hd the client Initial's header, with a token starting with NGTCP2_CRYPTO_TOKEN_MAGIC_RETRY2
        @param remote_addr the client address
        @param remote_addrlen the size of @a remote_addr
        @param odcid set to the client's original DCID when the token is valid

        @return true if the token is valid, was issued by this process, and is less than
            @ref RETRY_TOKEN_TIMEOUT_NS old
    */
    DLLLOCAL static bool verifyRetryToken(const ngtcp2_pkt_hd& hd, const struct sockaddr* remote_addr,
        socklen_t remote_addrlen, ngtcp2_cid& odcid);

    //! Lifetime of a Retry token
    static constexpr uint64_t RETRY_TOKEN_TIMEOUT_NS = 10ULL * 1000000000ULL;

    //! Returns true if ngtcp2 asked for a Retry rather than a silent drop (see @ref dropped_)
    DLLLOCAL bool isRetryRequested() const {
        return retry_requested_.load(std::memory_order_acquire);
    }

    ~QuicSession();

    // non-copyable, non-movable (shared_ptr manages lifetime)
    QuicSession(const QuicSession&) = delete;
    QuicSession& operator=(const QuicSession&) = delete;
    QuicSession(QuicSession&&) = delete;
    QuicSession& operator=(QuicSession&&) = delete;

    //! Process an incoming QUIC packet from the network
    /** @param data packet data
        @param len packet length
        @param path path (local + remote address)
        @param xsink exception sink
        @return 0 on success, -1 on error
    */
    DLLLOCAL int readPacket(const uint8_t* data, size_t len,
                   const ngtcp2_path& path, ExceptionSink* xsink);

    //! Generate outgoing QUIC packets as individual datagrams
    /** Each entry in @a packets is a separate QUIC packet that must be sent
        as its own UDP datagram.  Short header (1-RTT) packets cannot be
        coalesced, so sending multiple concatenated packets in one datagram
        would cause the receiver to silently discard all but the first.
        @param batch output: one vector<uint8_t> per datagram
        @param xsink exception sink
        @return number of packets generated, 0 if nothing to send, -1 on error
    */
    DLLLOCAL int writePackets(QuicPacketBatch& batch, ExceptionSink* xsink);

    //! Get next timer expiry in nanoseconds (UINT64_MAX if none)
    /** For a poll timeout: no later than the time to send again the datagrams kept after a send that failed with
        ENOBUFS (see sendPackets())
    */
    DLLLOCAL ngtcp2_tstamp getExpiry() const;

    //! Handle timer expiry (retransmission, keep-alive, etc.)
    DLLLOCAL int handleExpiry(ExceptionSink* xsink);

    //! Coalesced timer check + packet generation under a single lock acquisition
    /** Replaces the separate getExpiry() → handleExpiry() → writePackets() → getExpiry()
        sequence with a single lock acquisition.
        The datagrams that earlier sends did not send (see sendPackets()) come first in @p packets, before those
        written now.

        @param packets output: generated QUIC packets, after the datagrams of @p packets on entry
        @param xsink exception sink
        @return result containing next_expiry, the number of datagrams kept from earlier sends, and error flag
    */
    DLLLOCAL QuicTimerWriteResult processTimerAndWrite(QuicPacketBatch& packets, ExceptionSink* xsink);

    //! Sends the datagrams that processTimerAndWrite() wrote, and keeps those not sent for the session's next write
    /** ngtcp2 counts a datagram as sent when it writes it, so one that is not sent is lost to the connection, which
        recovers it only with its loss recovery (PTO), with exponential backoff.  The datagrams not sent are kept by
        the session, not by the operation that sent them: the next processTimerAndWrite() puts them first, so that
        whichever operation writes next for the session sends them before any written after them, and in order
        (qore#7414).  A send that failed with ENOBUFS waits with a backoff (QuicSendBackoff; see getSendRetryAt()).

        Called on the I/O thread of the session's socket, as processTimerAndWrite() is.

        @param fd the socket
        @param batch the datagrams to send; empty on return, also on an error
        @param addr destination address of the datagrams without a path of their own (QuicPacketBatch), or nullptr
        for connected UDP sockets
        @param addrlen destination address length, or 0 for connected UDP sockets
        @param local_addr per-session local address for source IP pinning, or nullptr
        @param local_addrlen local address length, or 0

        @return how the datagrams kept are sent again; QuicSendResult::Error with errno set, with the datagrams not
        sent dropped, for an error that is not retried
    */
    DLLLOCAL QuicSendResult sendPackets(int fd, QuicPacketBatch& batch, const struct sockaddr* addr,
            socklen_t addrlen, const struct sockaddr* local_addr = nullptr, socklen_t local_addrlen = 0);

    //! Returns the time to send again the datagrams kept after a send that failed with ENOBUFS, or UINT64_MAX
    DLLLOCAL ngtcp2_tstamp getSendRetryAt() const;

    //! Records that no datagram of a server's session could be sent
    /** A session of which no datagram can be sent for its idle timeout is to be closed, also if its peer still sends,
        as the peer gets no answer; a session that is quiet ends with its idle timer.  A series of errors ends when a
        datagram is sent; each cause is logged at most once in an idle timeout, whatever the number of the series.

        @param err the error of the send
        @param lost true if the datagrams of the send are lost, as on the way (an error for the address): loss recovery
        sends their data again; false if they are kept to be sent later (ENOBUFS)

        @return true if the session is to be closed
    */
    DLLLOCAL bool noteSendError(int err, bool lost);

    //! Closes a session that cannot go on, and wakes the threads that wait for it
    DLLLOCAL void endFailed();

    //! Process a batch of received packets under a single lock acquisition
    /** Replaces N separate readPacket() calls with a single lock acquisition.
        On per-packet error: logs and continues. On DRAINING/CLOSING: breaks early.
        @param packets array of received packets
        @param count number of packets in the array
        @param xsink exception sink
        @return 0 on success, -1 on fatal error
    */
    DLLLOCAL int readPacketBatch(const QuicReceivedPacket* packets, int count, ExceptionSink* xsink);

    //! Submit an HTTP/3 request (client side)
    /** A request is refused on a closed connection, including one that has been idle for longer than its idle
        timeout, which RFC 9000 section 10.1 closes even if its idle timer has not run yet: the request would never
        be sent (see refuseRequestOnClosedLocked()).

        @return stream ID on success, -1 on error
    */
    DLLLOCAL int64_t submitRequest(const char* method, const char* path,
                          const qore_http_header_pairs_t& headers,
                          const void* body, size_t body_len, ExceptionSink* xsink);

    //! Submit an HTTP/3 streaming request (client side, headers only)
    /** Opens a new bidirectional stream with a deferred data reader; body data is
        fed incrementally via sendStreamData().

        A request is refused on a closed connection, as by submitRequest().

        @param method HTTP method (e.g. "POST")
        @param path request path
        @param headers request headers (Host is converted to :authority)
        @param xsink exception sink
        @return stream ID on success, -1 on error
    */
    DLLLOCAL int64_t submitRequestStreaming(const char* method, const char* path,
                          const qore_http_header_pairs_t& headers, ExceptionSink* xsink);

    //! Submit trailers on a streaming HTTP/3 request or response
    /** Must be called after the last sendStreamData() call (with end_stream=false).
        Signals EOF on the stream and sends trailers.

        @param stream_id the HTTP/3 stream ID
        @param trailers trailer header name/value pairs
        @param xsink exception sink
        @return 0 on success, -1 on error
    */
    DLLLOCAL int submitTrailers(int64_t stream_id, const qore_http_header_pairs_t& trailers,
                       ExceptionSink* xsink);

    //! Submit an HTTP/3 response (server side)
    /** A response on a stream that has closed before it, as when the client reset the stream at the deadline of its
        request while the handler still ran, is not sent: the client takes no response on the stream, and nghttp3 no
        longer knows it.  If the peer reset the stream with an error, its watched transmission result is reported as
        not sent (see watchResponseSend()); a stream that the peer only stopped reading (STOP_SENDING with
        H3_NO_ERROR) closes without an error, so a watch registered before the close reports it as sent.  The same as
        with HTTP/2 (Http2Session::submitResponse(); qore#7803).

        @return 0 on success, also if the stream has closed before the response, which is not sent; -1 on error
    */
    DLLLOCAL int submitResponse(int64_t stream_id, int status_code,
                       const qore_http_header_pairs_t& headers,
                       const void* body, size_t body_len, ExceptionSink* xsink);

    //! Submit an HTTP/3 streaming response (server side, headers only)
    /** Sets up a deferred data reader callback that will return NGHTTP3_ERR_WOULDBLOCK
        until data is provided via sendStreamData().

        A stream that has closed before the response (see submitResponse()) raises \c QUIC-STREAM-CLOSED, as a send on
        it does (sendStreamData()), so that nothing is staged for it (qore#7803).

        @param stream_id the HTTP/3 stream ID to respond on
        @param status_code the HTTP status code
        @param headers response headers
        @param xsink exception sink
        @return 0 on success, -1 on error
    */
    DLLLOCAL int submitResponseStreaming(int64_t stream_id, int status_code,
                       const qore_http_header_pairs_t& headers, ExceptionSink* xsink);

    //! Send body data on a streaming HTTP/3 response
    /** Appends data to the stream's buffer and resumes the nghttp3 deferred data
        reader if it was waiting.

        @param stream_id the HTTP/3 stream ID
        @param data body data to send (nullptr with end_stream=true to signal EOF)
        @param len length of data
        @param end_stream true if this is the last chunk
        @param xsink exception sink
        @return 0 on success, 1 if buffer full (backpressure), -1 on error

        A stream the peer reset with an error raises \c QUIC-STREAM-RESET.  A stream that the peer stopped reading
        without an error, such as with STOP_SENDING(H3_NO_ERROR) after a complete early response (RFC 9114 section
        4.1.2), or that has closed, is closed for sending: an empty send with \c end_stream is a no-op, and any other
        send raises \c QUIC-STREAM-CLOSED.  A send on a closed connection whose stream's staged data is over its limit
        also raises \c QUIC-STREAM-CLOSED, naming the cause of the close, instead of returning 1: the stream's data
        record outlives the close and never drains (qore#8432).
    */
    DLLLOCAL int sendStreamData(int64_t stream_id, const void* data, size_t len,
                       bool end_stream, ExceptionSink* xsink, bool ignore_limit = false);

    //! Sends a WebSocket control frame that the frame state of a WebSocket stream answers with (issue #5900)
    /** The frame state answers a ping with a pong and a close frame with its echo on the async I/O thread, which
        cannot wait for the stream's staged data to drain, so these frames are never refused for a full buffer:
        - a close frame is staged past the stream's send limit, once per stream (a later one is sent as data);
        - a pong is staged when there is room; otherwise it is kept, replacing a pong kept before it (a pong
          answers the most recent ping, RFC 6455 section 5.5.3), and staged when the staged data falls under
          the limit, so that a ping flood from a peer that does not read keeps at most one pong.

        The opcode is taken from the frame's first byte; any other frame is sent as data.

        @return 0 if the frame was staged or kept, 1 if it was refused (not a control frame, buffer full), -1 on
        error (exception raised)
    */
    DLLLOCAL int sendStreamControlFrame(int64_t stream_id, const void* data, size_t len, ExceptionSink* xsink);

    //! Sends the application's WebSocket close frame on a stream, unless a close frame was sent on it before
    /** The close frame is recorded under the session's lock, as the close frame of the stream's WebSocket frame
        state (see sendStreamControlFrame()), so that the stream has one close frame (RFC 6455 section 5.5.1): a close
        frame sent before, by the frame state or by the application, makes this one not sent, and data sent after
        it is refused (issue #6077).  The frame is staged past the stream's send limit, as a close frame is never
        dropped.

        @param stream_id the stream
        @param data the encoded close frame
        @param len the size of the frame
        @param end_stream also ends the stream (also if the frame is not sent)
        @param xsink exception sink

        @return 0 if the frame was staged, 2 if a close frame was sent on the stream before (only the end of the
        stream is sent, if requested), -1 on error (exception raised)
    */
    DLLLOCAL int sendStreamCloseFrame(int64_t stream_id, const void* data, size_t len, bool end_stream,
            ExceptionSink* xsink);

    //! Returns the record of the close frame of a WebSocket stream (#6077)
    /** The record is created when the stream's WebSocket frame state is registered
        (registerConnectStreamFrameState()), before the stream can carry a close frame, and set when a close frame is
        staged on the stream (sendStreamCloseFrame()); the session keeps it until it ends, so a stream context created
        after the stream ended still gets it, and the context's reference outlives the session.

        @return a reference to the stream's record, or an empty reference if it has none
    */
    DLLLOCAL WebSocketCloseRecordRef getWebSocketCloseRecord(int64_t stream_id);

#ifdef DEBUG
    //! Resumes the streams whose staged data dbg_quic_hold_stream_data() held back (debug builds only)
    /** Called by dbg_quic_release_stream_data() after it clears the hold: a held stream returned
        \c NGHTTP3_ERR_WOULDBLOCK, so nghttp3 does not read it again until it is resumed; the data is then written
        with the session's next write, for example when a packet of the peer is processed.
    */
    DLLLOCAL static void dbgResumeHeldStreams();

    //! Returns the nanoseconds until the session's earliest ngtcp2 timer (the pacing of its next send, for example),
    //! 0 if it is due, or INT64_MAX if it has none (debug builds only; qore#7638)
    DLLLOCAL int64_t dbgNsUntilExpiry();

    //! Returns the bytes of the content of the handler-pushed response body of a stream that ngtcp2 has written
    //! (QuicStreamingBodyData::written), or -1 if the stream has no such body (debug builds only; qore#9650)
    DLLLOCAL int64_t dbgStreamBodyWritten(int64_t stream_id);
#endif

    //! Sets the limit of the data of a streaming response that is staged for sending (for example an SSE stream)
    /** Without a limit, a send returns 1 (buffer full) once more than @ref QUIC_MAX_STREAM_BODY is staged.  With a
        limit, a send that would make the staged data exceed it returns 1 instead, unless nothing is staged, so that
        one send larger than the limit can still be made.  Data that has been handed to the transport within the
        peer's flow-control credit is no longer staged.  The limit ends with the stream.

        @param stream_id the stream of a streaming response
        @param limit the limit in bytes; must be > 0
        @param xsink Exception sink for error reporting
        @return 0 on success, -1 on error (exception set: \c QUIC-HTTP3-ERROR if the limit is not positive or the
        stream has no streaming response)
    */
    DLLLOCAL int setStreamSendLimit(int64_t stream_id, int64_t limit, ExceptionSink* xsink);
    //! Client: the stream credit of the stream's response data is granted when the application consumes it
    /** See Http2Session::setStreamCreditOnConsume() (issue #5820).
    */
    DLLLOCAL void setStreamCreditOnConsume(int64_t stream_id);

    //! Grants the stream credit of response data that the application of a client has consumed
    /** See Http2Session::creditConsumedStreamData(); the caller wakes the I/O controller so that MAX_STREAM_DATA is
        sent.

        @return the number of bytes credited
    */
    DLLLOCAL size_t creditConsumedStreamData(int64_t stream_id, size_t len);

    //! Handles a send on a stream that is closed for sending without an error; see sendStreamData()
    /** Must be called with \c mtx_ held.

        @return 0 for an empty half-close (a no-op), otherwise -1 with \c QUIC-STREAM-CLOSED raised
    */
    DLLLOCAL int sendOnClosedStream(int64_t stream_id, size_t len, bool end_stream, ExceptionSink* xsink);

    //! Handles a send on a stream of a closed connection whose staged data is over its limit; see sendStreamData()
    /** A connection's close closes none of its streams (ngtcp2 calls no stream close callback for it), so the stream's
        data record outlives it, and never drains (qore#8432).  Must be called with \c mtx_ held.

        @return -1 with \c QUIC-STREAM-CLOSED raised, naming the cause of the connection's close
    */
    DLLLOCAL int sendOnClosedConnection(int64_t stream_id, ExceptionSink* xsink);

    //! Check whether a streaming body buffer has drained below the backpressure threshold
    /** This method is intentionally nonblocking.  Synchronous public APIs use
        an async-controller poll operation that calls this as its readiness
        predicate and blocks in @ref AsyncIoController::exec(), not in the
        QUIC session.

        @param stream_id the HTTP/3 stream ID
        @param timeout_ms ignored; retained for internal call-site compatibility
        @return 0 if buffer drained, 1 if it is still full, -1 if stream not found or closed
    */
    DLLLOCAL int waitForStreamDrain(int64_t stream_id, int timeout_ms);

    //! Returns 0 if the peer has acknowledged all the data staged for the stream (or the stream is gone), 1 otherwise;
    //! waiters are woken by notifyStreamDrain() when the data is acknowledged or the stream closes
    DLLLOCAL int streamSendFlushed(int64_t stream_id);

    //! Returns the number of bytes of the stream's data that the peer has acknowledged so far (never decreases)
    /** A client waiting for a full send buffer to drain uses it as its measure of progress: the peer takes the data
        only while it reads the stream and grants flow-control credit (issue #6968).

        @return the acknowledged byte count, or -1 if the stream has no staged data record
    */
    DLLLOCAL int64_t streamAckedBytes(int64_t stream_id);

    //! Returns the number of bytes of the stream's data that the peer has not acknowledged yet
    /** Data that was handed to nghttp3 can still be unsent when flow control blocks the stream, so it is included until
        it is acknowledged, as is a pong frame kept for a full buffer.

        @return the byte count, or -1 if the stream has no staged data record or takes no more data
    */
    DLLLOCAL int64_t streamBufferedBytes(int64_t stream_id);

    //! Take the next completed stream (transfers ownership)
    DLLLOCAL std::unique_ptr<QuicStreamInfo> takeCompletedStream();

    //! Check if there are completed streams ready
    /** @note This is a non-authoritative hint for polling loops.
        takeCompletedStream() may return nullptr even after this returns true
        due to TOCTOU (time-of-check-to-time-of-use) races.
    */
    DLLLOCAL bool hasCompletedStreams() const;

    //! Set headers-only dispatch mode
    /** When true, headers-complete streams are kept in the map for
        takeHeadersReadyStreamCopy() to find and dispatch them.
    */
    DLLLOCAL void setHeadersOnlyMode(bool v);

    //! Mark a stream for incremental response body delivery
    /** When set, h3RecvDataCallback pushes each DATA chunk to completed_streams_
        (same pattern as CONNECT tunnels) so the ChannelAction receives data
        incrementally instead of waiting for END_STREAM.
        @param stream_id the stream to mark
        @since %Qore 3.0
    */
    DLLLOCAL void setStreamStreaming(int64_t stream_id);

    //! Sets the record of the data of a client's request, if its stream is still open
    DLLLOCAL void setStreamHttpProgress(int64_t stream_id, std::shared_ptr<HttpClientProgress> progress);

    //! Sets the maximum request body size in bytes (0 = unlimited)
    /** Consistent with Http2Session::setMaxRequestBodySize().
        Bodies exceeding this limit are rejected with a stream reset.
    */
    DLLLOCAL void setMaxRequestBodySize(int64_t size) { max_request_body_size_ = size; }

    //! Sets the maximum size in bytes of a client response body received into memory; <= 0 means no limit
    /** A response body delivered incrementally to a streaming consumer and a CONNECT tunnel are not limited.
    */
    DLLLOCAL void setMaxResponseBodySize(int64_t size) {
        max_response_body_size_.store(size, std::memory_order_relaxed);
    }

    //! Sets the maximum size in bytes of the header list of a received header block (the maximum header size of the
    //! socket; qore#6867)
    DLLLOCAL void setMaxHeaderListSize(size_t size) {
        max_header_list_size_.store(size, std::memory_order_relaxed);
    }

    //! Atomically find first headers-ready stream, copy it, and mark as dispatched
    /** Finds the first stream with headers_complete && !dispatched, creates a copy
        (clears body on copy), marks original as dispatched = true.
        @return copy of the stream info, or nullptr if none found
    */
    DLLLOCAL std::unique_ptr<QuicStreamInfo> takeHeadersReadyStreamCopy();

    //! Records the response header of each client stream, for the event sink of the client
    /** Enabled while a request that reports events is in flight on this connection; the header of a
        response is recorded when it arrives, because a stream is erased from the session as soon as its
        response completes, which can happen in the read cycle that received its header.

        @param v @ref True to record response headers

        @since %Qore 3.0
    */
    DLLLOCAL void setRecordResponseHeaderEvents(bool v);

    //! Takes the recorded response headers
    /** Every recorded header is taken: the caller decides which request each belongs to, and keeps the header of a
        request that is still being registered until the request claims it (see
        Http3ClientPollOperationPriv::reportResponseHeaderEvents()), as the response of such a request can be complete
        and its stream gone from the session before then.

        @param out receives one entry per stream, in the order the headers arrived

        @since %Qore 3.0
    */
    DLLLOCAL void takeResponseHeaderEvents(std::vector<QuicResponseHeaderEvent>& out);

    //! Enables saving client stream send progress snapshots across stream erasure
    DLLLOCAL void setTrackClientSendProgress(bool v) {
        std::lock_guard<QuicSessionMutex> lock(mtx_);
        track_client_send_progress_ = v;
    }

    //! Returns actual QUIC-packet-written send progress (and optional received bytes) for a client stream
    DLLLOCAL bool getClientStreamSendProgress(int64_t stream_id, int64_t& tx_bytes_out,
        bool& fin_written_out, int64_t& fin_written_us_out, bool erase = false,
        int64_t* rx_bytes_out = nullptr);

    //! Records the response header of a stream if recording is enabled; called on the I/O thread
    DLLLOCAL void recordResponseHeaderEvent(const QuicStreamInfo& stream);

    //! Returns true if any stream on this session has been dispatched to a handler
    /** A stream is "dispatched" from the moment
        @ref takeHeadersReadyStreamCopy() (or the CONNECT-tunnel path in
        h3EndHeadersCallback) flips @c QuicStreamInfo::dispatched to true
        until @ref cleanupStream() / @ref resetStream() / @ref cancelStream()
        / @ref takeCompletedStream() erases it from @c streams_.  A drain
        waits for these streams; whether a closed session is still used by a
        handler is told by @ref hasHandlerStreams().
        Atomic so the server's I/O-thread poll loop can read it without
        taking @c mtx_.
    */
    DLLLOCAL bool hasDispatchedStreams() const {
        return dispatched_stream_count_.load(std::memory_order_acquire) > 0;
    }

    //! Returns true if a handler can still use a stream of the session
    /** A closed session stays in the socket's session map while this returns true, so that a handler that uses its
        stream is told that the stream is closed (QUIC-STREAM-CLOSED), and not that the session does not exist
        (qore#9740).  A stream is used:
        - while its dispatch runs: it is dispatched, or the I/O thread cancelled it meanwhile, which released its record
          (@ref engine_cancelled_streams_); cleanupStream() ends this, which the server calls when the dispatch returns
        - while its WebSocket connection has not ended it: the connection's stream context holds the stream's record
          (@ref ws_close_records_), which outlives the dispatch.  noteHandlerDone() ends this, and the destruction of
          the context does if the connection never ended its stream

        hasDispatchedStreams() serves the drain; this method serves the removal of closed sessions.

        Only the removal of a closed session depends on it: a drain does not wait for these streams, as nothing more
        is sent on them, and the removals of all sessions (the abort of the listener's operation, the close of the
        socket) do not either.

        Locks: takes @ref mtx_, and may be called with the socket's lock held, but not with the lock of its session map
        (see qore_socket_private::quic_sessions_lock).  It neither
        takes nor releases a reference of a record, so no destructor runs under mtx_ here; the last reference of a
        record is released by a context without these locks, or by the destructor of the session, which runs without
        mtx_ held.  The last reference of a session must not be released with its own mtx_ held.

        A context gets its record while the dispatch of its stream runs, when the session is kept already, so a
        record that only the session holds here gets no new user after this has returned false.
    */
    DLLLOCAL bool hasHandlerStreams() const;

#ifdef DEBUG
    //! Debug-only: returns true while the dispatch of a stream runs (see hasHandlerStreams())
    DLLLOCAL bool dbgHasRunningDispatch() const {
        std::lock_guard<QuicSessionMutex> lock(mtx_);
        return hasRunningDispatchLocked();
    }

    //! Debug-only: records that a cleanup of the server found the connection closed and left the session in place
    DLLLOCAL void dbgNoteKept();

    //! Debug-only: returns true once dbgNoteKept() was called
    DLLLOCAL bool dbgWasKept() const {
        return dbg_kept_.load(std::memory_order_acquire);
    }

    //! Debug-only: returns true if the peer has reset a stream with an error, and the reset is still recorded
    DLLLOCAL bool dbgHasPeerReset() const;
#endif

    //! Records that the application has ended its use of a server stream: it ended, cancelled or reset the stream
    /** Ends the use that the record of the stream's WebSocket connection stands for (hasHandlerStreams(); qore#9740);
        other streams have no record, and their use ends with cleanupStream()
    */
    DLLLOCAL void noteHandlerDone(int64_t stream_id);

    //! Check if a dispatched stream has received all body data (END_STREAM)
    /** @param stream_id the HTTP/3 stream ID
        @return true if body_complete or stream not found (treat as complete)
    */
    DLLLOCAL bool isStreamComplete(int64_t stream_id) const;

    //! Returns the trailers received for a stream, or nullptr if none were received
    /** @since %Qore 3.0
    */
    DLLLOCAL QoreHashNode* getStreamTrailers(int64_t stream_id) const;

    //! Check if a stream has been fully closed by ngtcp2 (all data ACKed by peer)
    /** The ngtcp2 stream_close callback fires only after ALL stream data (including
        the FIN) has been acknowledged by the remote peer.  This method checks whether
        that callback has fired for the given stream_id.

        @param stream_id the HTTP/3 stream ID
        @return true if the stream close callback has been received for this stream
    */
    DLLLOCAL bool isStreamFullyAcked(int64_t stream_id) const;

    //! Releases the records of a stream after a poll operation has sent its response
    /** @param stream_id the HTTP/3 stream ID
    */
    DLLLOCAL void removeClosedStream(int64_t stream_id);

    //! Releases the records that the session keeps for a stream once the application is done with it
    /** The record of a reset by the peer outlives the stream so that a send reports it (sendStreamData()); once the
        application cannot send on the stream any more, the record is not needed, and a long-lived session must not
        keep one for every stream it served.  A no-op for a stream without records.

        The datagrams that are kept for the stream are dropped, and none is taken for it any more, so this must be
        called only when the application is done with the stream, not when its response has ended
        (@ref releaseStreamRecords()).  On a client, a Queue that is still registered for the datagrams is released as
        by @ref unregisterDatagramQueue(), without a sentinel; a server ends it with the stream or its dispatch.

        @param stream_id the HTTP/3 stream ID
    */
    DLLLOCAL void releaseStream(int64_t stream_id);

    //! Releases the records of a stream that nothing sends on any more, but not its datagrams
    /** Called when a response has ended.  The application can still read the datagrams of the stream, also those that
        arrive after the end, until it releases the stream (@ref releaseStream()) or the connection closes.

        @param stream_id the HTTP/3 stream ID
    */
    DLLLOCAL void releaseStreamRecords(int64_t stream_id);

    //! See @ref releaseStreamRecords(); must be called with mtx_ held
    DLLLOCAL void releaseStreamRecordsLocked(int64_t stream_id);

    //! Client: the application releases each stream of this session with @ref releaseStream()
    /** The datagrams of a stream are then taken and kept until it does.  A client without this keeps those of a stream
        only until the stream has closed and its response has been taken.  Must be called before the first request
    */
    DLLLOCAL void setApplicationReleasesStreams() {
        assert(!is_server_);
        std::lock_guard<QuicSessionMutex> lock(mtx_);
        application_releases_streams_ = true;
    }

    //! Client: the application cannot read datagrams (it has no access to the socket), so none is taken
    /** It does not release its streams either, so those that are kept would stay until the connection closes.  Must be
        called before the first request
    */
    DLLLOCAL void setApplicationReadsNoDatagrams() {
        assert(!is_server_);
        std::lock_guard<QuicSessionMutex> lock(mtx_);
        application_reads_no_datagrams_ = true;
    }

    //! Returns true if no more datagrams are taken for a stream that has been opened
    /** Those that are kept can still be read.  Whatever ends the datagrams of a stream calls
        @ref notifyDatagramData() after that, which wakes the threads that wait for them, or, as resetStream(), has a
        caller that wakes the socket's I/O thread.  False for a stream that has not been opened.

        @param stream_id the HTTP/3 stream ID
    */
    DLLLOCAL bool datagramsEnded(int64_t stream_id) const {
        std::lock_guard<QuicSessionMutex> lock(mtx_);
        return stream_id <= max_bidi_stream_id_ && !canTakeDatagramLocked(stream_id, false);
    }

    //! Returns true if ngtcp2 still has the bidirectional stream open (either side of it has not ended)
    /** A client stream whose response ended while its request side is still open (an extended CONNECT tunnel)
        stays open until the client ends it, and counts against the peer's limit of streams for the life of the
        connection (qore#7443)
    */
    DLLLOCAL bool isBidiStreamOpen(int64_t stream_id) const;

    //! Get the number of bytes in unacknowledged sent packets
    /** Uses ngtcp2_conn_get_conn_info() to read the connection-level
        bytes_in_flight counter.  A non-zero value means some packets have not
        yet been acknowledged by the peer.

        @return bytes in flight (0 if all sent data has been ACKed)
    */
    DLLLOCAL uint64_t getBytesInFlight() const;

#ifdef DEBUG
    //! Returns true when the session has no pending writes, no unsent/unacked streaming body data,
    //! and no bytes in flight (for dbg_quic_wait_idle(); qore#8513)
    DLLLOCAL bool isSendIdle() const;
#endif

    //! true for a server session, false for a client session
    DLLLOCAL bool isServer() const {
        return is_server_;
    }

#ifdef DEBUG
    //! Debug-only, for tests: the packets that the connection sent, and those of them that it declared lost
    /** @return false if the connection is not set up
    */
    DLLLOCAL bool getPacketCounts(uint64_t& sent, uint64_t& lost) const;

    //! Debug-only, for tests: the bytes that the peer's connection window lets this side send now (issue #9822)
    /** @return false if the connection is not set up
    */
    DLLLOCAL bool getConnectionDataLeft(uint64_t& bytes) const;

    //! Debug-only, for tests: true if the peer has received as much data as its connection window allows (issue #9822)
    /** All that this side sent is acknowledged, and it can send no more data before the peer gives credit
    */
    DLLLOCAL bool isConnectionWindowUsed() const;
#endif

    //! Remove a dispatched stream from the session map
    /** Called after the handler has finished processing all body data.
        @param stream_id the HTTP/3 stream ID

        @return true if a frame for the peer was queued (STOP_SENDING for a request that the handler did not read
        to the end, or the connection credit of data that it did not read), which is only written once the I/O thread
        handles the session, or if a tunnel that this side cancelled was released, whose registrations the poll
        operation releases then; the caller must wake it
    */
    DLLLOCAL bool cleanupStream(int64_t stream_id);

    //! Stops reading a request stream: the client is asked to stop sending with STOP_SENDING(H3_NO_ERROR) (server)
    /** Used when the server answers a request without reading all of it (RFC 9114 section 4.1.2); the lock must be
        held.

        @param stream_id the HTTP/3 stream ID
    */
    DLLLOCAL void stopReadingStreamLocked(int64_t stream_id);

    //! Gives the connection the credit of the stream's received data that was never read (issue #9822)
    /** Called with the session's mutex held, before a stream is removed from the session map: the credit of the data
        that is discarded with it would be lost for all streams of the connection otherwise.  The stream itself gets no
        credit, as it receives nothing more.

        @return true if credit was given, which is sent once the I/O thread handles the session
    */
    DLLLOCAL bool settleStreamCreditLocked(QuicStreamInfo& stream);

    //! Lets the data of a dispatched request that waits for a handler use only the window of its own stream
    /** The window of the connection is smaller than those of its streams together: without this, the unread data of
        requests that wait would use it, and the request that a handler reads could not get the rest of its body, so
        that they would wait for each other.  The stream's window still limits what the session keeps for it.

        @param stream_id the HTTP/3 stream ID

        @return true if the connection got credit that is still to be sent
    */
    DLLLOCAL bool creditWaitingStream(int64_t stream_id);

    //! When received body data is credited
    enum class BodyCredit {
        Arrival,    //!< when it was received
        Read,       //!< when the handler read it
        Removal,    //!< when its stream was removed before the handler read it
    };

    //! Gives the connection the credit of received body data; called with the session's mutex held and \c conn_ set
    DLLLOCAL void creditConnectionLocked(uint64_t bytes, BodyCredit kind);

    //! the map of the session's stream records
    using StreamMap = std::unordered_map<int64_t, std::unique_ptr<QuicStreamInfo>>;

    //! Erases the record of a server CONNECT tunnel whose stream has closed and whose dispatch has returned
    /** Called with the session's mutex held; also releases the tunnel's buffered data that no consumer took, the
        stream's count of dispatched streams, and its record of a reset by the peer (releaseStream()) (qore#7786)
    */
    DLLLOCAL void eraseClosedServerTunnelLocked(StreamMap::iterator it);

    //! Ends the Queue and frame state registrations of a CONNECT tunnel, with the end of the stream pushed to them
    /** Called with the session's mutex held

        @param stream_id the HTTP/3 stream ID
    */
    DLLLOCAL void endConnectRegistrationsLocked(int64_t stream_id);

    //! Releases what is kept for a server CONNECT tunnel that has ended and whose dispatch has returned
    /** Called with the session's mutex held, without the tunnel's stream record; records the tunnel in
        @ref released_server_tunnels_

        @param stream_id the HTTP/3 stream ID
    */
    DLLLOCAL void releaseServerTunnelLocked(int64_t stream_id);

    //! Ends a server CONNECT tunnel that this side cancelled or reset, without waiting for the close of its stream
    /** Called with the session's mutex held, after the tunnel's stream record was erased; the tunnel is released now
        or, if its dispatch still runs, when that returns (@ref cleanupStream())

        @param stream_id the HTTP/3 stream ID
        @param returned true if the tunnel's dispatch has returned
        @param cancelled true if nothing more is sent on the stream (@ref cancelStream()), false if only the client's
        side was ended (@ref resetStream())
    */
    DLLLOCAL void endServerTunnelLocked(int64_t stream_id, bool returned, bool cancelled);

    //! Returns true if a server ended this tunnel (@ref cancelStream(), @ref resetStream()) or the stream has closed
    /** Nothing more can arrive then, and a consumer registered then gets the end at once.  A cancelled request that is
        not a tunnel is not recorded, so this is false for it until its stream closes.  Called with the session's mutex
        held
    */
    DLLLOCAL bool isServerStreamEndedLocked(int64_t stream_id) const {
        return is_server_ && (cancelled_server_tunnels_.count(stream_id) || isClosedStreamLocked(stream_id));
    }

    //! Returns true if a server cancelled this tunnel, so that nothing more is sent on it
    /** Called with the session's mutex held
    */
    DLLLOCAL bool isCancelledServerTunnelLocked(int64_t stream_id) const {
        auto it = cancelled_server_tunnels_.find(stream_id);
        return it != cancelled_server_tunnels_.end() && it->second.cancelled;
    }

    //! Reset an HTTP/3 stream by shutting down the read side and cleaning up
    /** Sends STOP_SENDING to the peer and removes the stream from the session map.
        Use this when a body streaming error is detected mid-stream.
        @param stream_id the HTTP/3 stream ID
        @return 0 for OK, -1 for error
    */
    DLLLOCAL int resetStream(int64_t stream_id);

    //! Take accumulated body data from a dispatched stream (atomic with completion check)
    /** Swaps out the body data from stream->body and returns it as BinaryNode*.
        Also sets @a complete to indicate whether the stream has received END_STREAM.
        Both data extraction and completion check happen under a single lock to avoid
        TOCTOU races with the I/O thread.

        When data is consumed, QUIC flow control windows are extended to allow the peer
        to send more data (consumption-driven flow control).

        Used by handler threads to incrementally read request body data.
        @param stream_id the HTTP/3 stream ID
        @param complete [out] set to true if body_complete (END_STREAM received) or stream not found; on a server, also
        if the client has reset the stream; the caller tests whether the connection has closed
        @param credit_due [out] if not null, set to true if credit was granted for the data taken (issue #5820): the
        caller wakes the socket's I/O thread to send it
        @return body data as BinaryNode*, or NOTHING if no data available
    */
    DLLLOCAL QoreValue takeStreamData(int64_t stream_id, bool& complete, bool* credit_due = nullptr);

    //! Returns True if the request body of the stream exceeded the maximum request body size (server)
    /** @see QuicStreamInfo::body_too_large
    */
    DLLLOCAL bool isStreamBodyTooLarge(int64_t stream_id) const;

    //! Returns why the request body of a complete stream ended before the peer's FIN, or nullptr (server)
    /** Called when @ref takeStreamData() reports a complete stream with no more data.

        @param stream_id the stream
        @param ended_by set to who ended the body: "client", "connection" or "server", or to nullptr if this is not
        known

        @return nullptr if the body ended with FIN, if the stream is an extended CONNECT tunnel, or if its read was
        canceled with @ref shutdownStreamRead(); otherwise a description of why the body ended before FIN: the peer
        reset the stream, the stream or the connection was closed, or the reads of all streams were aborted

        @note a client that asked the server to stop sending (STOP_SENDING) has not ended the body with it, as it can still
        send it: if the server stops then, "server" is given
    */
    DLLLOCAL const char* getStreamBodyIncompleteReason(int64_t stream_id, const char*& ended_by) const;

    //! Check if the QUIC handshake is complete
    DLLLOCAL bool isHandshakeComplete() const;

    //! Check if the connection is closed or closing
    DLLLOCAL bool isClosed() const;

    //! Records request bytes written for a client stream (see QuicStreamInfo::tx_bytes); caller holds mtx_
    DLLLOCAL void accountStreamWrite(int64_t stream_id, ngtcp2_ssize ndatalen, int fin, const nghttp3_vec* vec,
        nghttp3_ssize sveccnt);
    //! Records the content bytes of a server's handler-pushed response body that ngtcp2 has written for the first
    //! time (QuicStreamingBodyData::written); caller holds mtx_ (qore#9520)
    DLLLOCAL void accountBodyWriteLocked(int64_t stream_id, ngtcp2_ssize ndatalen, const nghttp3_vec* vec,
        nghttp3_ssize sveccnt);

    //! ngtcp2 log_printf callback that appends to the connection's stall trace ring
    DLLLOCAL static void traceRingPrintf(void* user_data, const char* fmt, ...);

    //! Returns true if ngtcp2 asked this server connection to be dropped silently (see @ref dropped_)
    DLLLOCAL bool isDropped() const {
        return dropped_.load(std::memory_order_acquire);
    }

    //! Returns true if ngtcp2 returned a fatal error (ngtcp2_err_is_fatal()) on this session (qore#8355)
    DLLLOCAL bool hasFatalError() const {
        return fatal_error_.load(std::memory_order_acquire);
    }

    //! Reason for which @ref isClosed() returns true.
    /** Distinguishes the three QUIC close paths so callers can surface
        a specific error code instead of a single misleading
        "closed by peer during read" string for all of them.
    */
    enum class CloseReason {
        Open       = 0,  //!< not closed
        Idle       = 1,  //!< local NGTCP2_ERR_IDLE_CLOSE — our own idle timer expired
        LocalClose = 2,  //!< we sent CONNECTION_CLOSE (in_closing_period)
        PeerClose  = 3,  //!< peer sent CONNECTION_CLOSE (in_draining_period)
        //! a client connection whose peer did not show within its peer response timeout that it received a request
        //! (see setPeerResponseTimeout()): the peer's connection state is gone (ex: it restarted)
        Unresponsive = 4,
        //! a client connection that the server reset with a stateless reset (RFC 9000 section 10.3): it has no state
        //! for the connection (ex: it restarted) (qore#6931)
        StatelessReset = 5,
    };

    //! The peer response timeout of a client connection when its client gives no connect timeout
    static constexpr uint64_t QUIC_DEFAULT_PEER_RESPONSE_TIMEOUT_NS = 30ULL * NGTCP2_SECONDS;

    //! Sets the peer response timeout of a client connection (qore#6930)
    /** Each request submitted on the connection must show within this time after its submission that the peer
        received it: the peer acknowledges data of the request's stream, sends data on it, or the stream closes; a
        live peer acknowledges the request within its maximum ACK delay.  If the time passes for a request, the peer
        has not received it (QUIC acknowledges every packet it receives), so its connection state is gone (ex: the
        server restarted, which a stateless reset reports only if the server can still compute one), and the
        connection is closed with @ref CloseReason::Unresponsive, instead of waiting for the idle timeout.  Another
        packet from the peer does not show it: one that the peer sent before it received the request (or before it
        stopped) can arrive after the submission (qore#7452).  0 disables it; it is at most the connection's idle
        timeout.
    */
    DLLLOCAL void setPeerResponseTimeout(uint64_t timeout_ns);

private:
    //! records a request submitted on the stream for the peer response timeout (client connections only)
    DLLLOCAL void notePeerResponseWaitLocked(int64_t stream_id);

    //! the peer showed that it received the request of the stream, if it waits for that (see setPeerResponseTimeout())
    DLLLOCAL void endPeerResponseWaitLocked(int64_t stream_id) {
        if (!peer_response_waits_.empty()) {
            peer_response_waits_.erase(stream_id);
        }
    }

    //! the time by which the peer must show that it received the oldest request that it has not shown to have received,
    //! or 0 if none (see setPeerResponseTimeout())
    DLLLOCAL ngtcp2_tstamp peerResponseDeadlineLocked() const {
        return peer_response_waits_.empty() ? 0 : peer_response_waits_.begin()->second + peer_response_timeout_ns_;
    }

public:
#ifdef DEBUG
    //! Debug-only: true if a request waits for the peer to show that it received it (see setPeerResponseTimeout());
    //! a test holds only a read pass of a connection with a request in flight with it (qore#9267)
    DLLLOCAL bool dbgAwaitsPeerResponse() const {
        std::lock_guard<QuicSessionMutex> lock(mtx_);
        return peerResponseDeadlineLocked() != 0;
    }
#endif

    //! Returns the close cause; @ref CloseReason::Open if still open.
    DLLLOCAL CloseReason getCloseReason() const;

    //! Returns a description of a close cause, for diagnostics (qore#7443)
    DLLLOCAL static const char* getCloseReasonName(CloseReason reason) {
        switch (reason) {
            case CloseReason::Open: return "open";
            case CloseReason::Idle: return "its idle timer expired";
            case CloseReason::LocalClose: return "closed locally (CONNECTION_CLOSE sent)";
            case CloseReason::PeerClose: return "closed by the peer (CONNECTION_CLOSE received)";
            case CloseReason::Unresponsive: return "the peer did not acknowledge a request (peer response timeout)";
            case CloseReason::StatelessReset: return "reset by the peer (stateless reset)";
        }
        return "unknown";
    }

    //! Drains the stream IDs reset/stop-sent by the peer since the last call
    /** One-shot reporting channel for the H3 server poll operation: each peer
        RESET_STREAM / STOP_SENDING is recorded once (in h3ResetStreamCallback()
        / h3StopSendingCallback()) and returned here so the controller can tear
        down a persistent dedicated handler thread bound to a multiplexed
        connection when the client abandons the stream (e.g. a timed-out
        request).  Protected by mtx_.
    */
    DLLLOCAL std::vector<int64_t> takePendingPeerResetReports() {
        std::lock_guard<QuicSessionMutex> lock(mtx_);
        std::vector<int64_t> rv;
        rv.swap(pending_peer_reset_reports_);
        return rv;
    }

    //! Returns true if the peer reset the stream of a request whose dispatch has not ended
    /** Unlike the one-shot report (takePendingPeerResetReports()), the record is kept until the application releases
        the stream (cleanupStream(), releaseStream()), and on a server also until the stream closes, so that whoever
        starts to watch the stream later learns of the reset. A stream that the peer only stopped reading, without an
        error, was not abandoned.
    */
    DLLLOCAL bool isStreamPeerReset(int64_t stream_id) const {
        std::lock_guard<QuicSessionMutex> lock(mtx_);
        auto it = streams_.find(stream_id);
        if (it != streams_.end() && it->second->peer_reset_reported) {
            return true;
        }
        auto pit = peer_reset_streams_.find(stream_id);
        return pit != peer_reset_streams_.end() && pit->second != NGHTTP3_H3_NO_ERROR;
    }

    //! Returns and clears the IDs of the server CONNECT tunnel streams whose records were released
    /** See @ref released_server_tunnels_; drained by the H3 server poll operation, which releases its own
        registrations of the streams (qore#7802).  Protected by mtx_.
    */
    DLLLOCAL std::vector<int64_t> takeReleasedServerTunnels() {
        std::lock_guard<QuicSessionMutex> lock(mtx_);
        std::vector<int64_t> rv;
        rv.swap(released_server_tunnels_);
        return rv;
    }

    //! Returns the CONNECT tunnels of a server whose Queue has got its end but is still registered with the operation
    /** The client has ended its side, or the tunnel was cancelled, reset or closed while its dispatch still runs; the
        H3 server poll operation has the Queue registered until the tunnel is released
        (@ref takeReleasedServerTunnels()).  When the session closes before that, the operation releases these instead
        of giving them a second end
    */
    DLLLOCAL std::vector<int64_t> getEndedServerTunnels() const {
        std::lock_guard<QuicSessionMutex> lock(mtx_);
        std::vector<int64_t> rv;
        for (const auto& [stream_id, tunnel] : cancelled_server_tunnels_) {
            if (!tunnel.returned) {
                rv.push_back(stream_id);
            }
        }
        for (const auto& [stream_id, info] : streams_) {
            // the client has ended its side, or the stream has closed
            if (info->connect_tunnel_active && info->body_complete) {
                rv.push_back(stream_id);
            }
        }
        return rv;
    }

    //! Watches the response on a server request stream so that the result of its transmission is reported
    /** Must be called before the response is submitted.  One result is reported per watched stream by
        takeResponseSendResults() when ngtcp2 closes the stream: @c true if it was closed without an application
        error, meaning that the response including its FIN has been sent and acknowledged by the peer, or
        @c false if the stream was reset.  A stream that is already closed or reset, or a stream of a closed
        session, is reported at once, as not sent: ngtcp2 does not close the streams of a closed connection, and
        the close of the session, which the H3 server poll operation reports only once (reportCloseIfNew()), may
        already have been reported.  Protected by mtx_.

        @param stream_id the stream whose response is watched
    */
    DLLLOCAL void watchResponseSend(int64_t stream_id) {
        std::lock_guard<QuicSessionMutex> lock(mtx_);
        if (isClosed() || isClosedStreamLocked(stream_id) || peer_reset_streams_.count(stream_id)
                || locally_cancelled_streams_.count(stream_id) || isCancelledServerTunnelLocked(stream_id)) {
            response_send_results_.emplace_back(stream_id, false);
            return;
        }
        response_send_watches_.insert(stream_id);
    }

    //! Drains the transmission results of watched responses (one-shot); see watchResponseSend()
    DLLLOCAL std::vector<std::pair<int64_t, bool>> takeResponseSendResults() {
        std::lock_guard<QuicSessionMutex> lock(mtx_);
        std::vector<std::pair<int64_t, bool>> rv;
        rv.swap(response_send_results_);
        return rv;
    }

    //! Returns true exactly once, after the session has closed
    /** The caller ends the reads of the session (@ref endReads()).

        Lets the H3 server poll operation report a per-session close to the
        controller exactly once, so a persistent dedicated handler thread on a
        multiplexed connection is released on session close — not only on full
        listener shutdown.  mtx_ is recursive, so the inner isClosed() relock
        is safe.
    */
    DLLLOCAL bool reportCloseIfNew() {
        std::lock_guard<QuicSessionMutex> lock(mtx_);
        if (close_reported_ || !isClosed()) {
            return false;
        }
        close_reported_ = true;
        return true;
    }

    //! Mark session as closed — wakes all handler threads waiting for stream data/drain
    /** Called by abort() before removing the session from the socket map.
        Thread-safe: uses atomic store + signals all CVs.
    */
    DLLLOCAL void markClosed();

    //! Gives this server session its connection limit slot when its handshake is complete
    /** Other threads know the session then.  A session that is closed already takes no slot, as nothing would release
        it before the session is destroyed: the slot is released
    */
    DLLLOCAL void setConnectionSlot(HttpConnectionSlot&& slot) noexcept {
        std::lock_guard<std::mutex> lock(connection_slot_mtx_);
        if (closed_.load(std::memory_order_acquire)) {
            slot.reset();
            return;
        }
        connection_slot_ = std::move(slot);
    }

    //! Returns true if the session has its connection limit slot
    DLLLOCAL bool hasConnectionSlot() const noexcept {
        std::lock_guard<std::mutex> lock(connection_slot_mtx_);
        return static_cast<bool>(connection_slot_);
    }

    //! Releases the connection limit slot immediately (idempotent and thread-safe)
    DLLLOCAL void releaseConnectionSlot() noexcept {
        std::lock_guard<std::mutex> lock(connection_slot_mtx_);
        connection_slot_.release();
    }

    //! The next writeConnectionClose() tells the client that the server takes no more connections (CONNECTION_REFUSED)
    DLLLOCAL void setConnectionRefused();

#ifdef DEBUG
    //! Debug-only: records that the session is removed because it is closed and no handler uses it (qore#9740)
    DLLLOCAL void dbgSetReaped() {
        std::lock_guard<QuicSessionMutex> lock(mtx_);
        dbg_reaped_ = true;
    }
#endif

    //! Ends the datagrams of a closed connection: each registered Queue gets one end, and the waiting readers are woken
    /** Called by @ref markClosed() and, for a connection that the peer closed or that failed, by the thread
        that drives it when it sees the close (@ref reportCloseIfNew()): the session is not marked closed then, as the
        data received before the close stays readable.  Can be called more than once

        The datagrams that wait to be sent are released, as nothing more is sent
    */
    DLLLOCAL void endDatagrams();

    //! Ends the reads of a closed connection: those of its datagrams and of the data of its streams (issue #9817)
    /** For the threads that see that the connection has closed (@ref isClosed()); the data received before the close
        stays readable.  Only the first call wakes the readers: a read that registers later sees the close itself
    */
    DLLLOCAL void endReads();

    //! Check if session has been marked closed via markClosed()
    DLLLOCAL bool isMarkedClosed() const { return closed_.load(std::memory_order_acquire); }

    //! Returns true if this side closed the session: it was marked closed, and not because of the idle timeout
    /** The data that arrived before the idle timeout stays readable, as with a connection that the peer closed
    */
    DLLLOCAL bool isLocallyClosed() const {
        // closeIdleLocked() sets the idle flag first
        return isMarkedClosed() && !idle_closed_.load(std::memory_order_acquire);
    }

    //! Get the connection close error (if any)
    DLLLOCAL ngtcp2_ccerr getCloseError() const;

    //! Describes the connection close error received from the peer, for the text of an error (qore#8896)
    /** See describeCloseError(const ngtcp2_ccerr&); the reason phrase is read under the session's lock, as it is
        kept by the connection
    */
    DLLLOCAL std::string describeCloseError() const;

    //! Describes a connection close error, for the text of an error (qore#8896)
    /** Gives the kind of the error (transport, application, or the ngtcp2 types of a close without a CONNECTION_CLOSE
        frame: version negotiation, idle close, connection dropped, retry) and its code, with the name of a QUIC
        transport or HTTP/3 error code, the TLS
        alert of a QUIC \c CRYPTO_ERROR (such as \c certificate \c required when the server refuses the connection
        without a client certificate), and the reason phrase of the peer, if any, quoted, with each character that is
        not printable ASCII (and each quote and backslash) replaced by \c ?, and cut to 256 bytes

        @param ccerr the close error
    */
    DLLLOCAL static std::string describeCloseError(const ngtcp2_ccerr& ccerr);

    //! Returns the exception argument for a connection that the peer closed with a TLS alert (qore#9096)
    /** @return a new hash with the number of the alert in \c ssl_alert, as for a TLS connection over TCP, or nothing if
        the peer did not close the connection with a TLS alert; owned by the caller
    */
    DLLLOCAL QoreValue getPeerTlsAlertArg() const;

    //! Get the ngtcp2 connection handle
    /** @note Caller must hold the socket lock (priv->m) or be on the exclusive
        I/O path (e.g., during handshake or inside continuePoll).
    */
    DLLLOCAL ngtcp2_conn* getConn() { return conn_; }

    //! Set up the HTTP/3 layer after handshake completes
    DLLLOCAL int setupHttp3(ExceptionSink* xsink);

    //! Tear down and re-create the HTTP/3 layer (used after 0-RTT rejection)
    /** When 0-RTT is rejected, all 0-RTT streams are discarded by ngtcp2, including
        the HTTP/3 control and QPACK streams opened during early data. This method
        tears down the old h3 connection and creates a fresh one.
        @param xsink exception sink
        @return 0 on success, -1 on error
    */
    DLLLOCAL int resetHttp3(ExceptionSink* xsink);

    //! Check if HTTP/3 layer is initialized
    DLLLOCAL bool isHttp3Ready() const {
        std::lock_guard<QuicSessionMutex> lock(mtx_);
        return h3_conn_ != nullptr;
    }

    //! Check if this session is attempting 0-RTT
    DLLLOCAL bool isAttempting0Rtt() const { return attempting_0rtt_.load(std::memory_order_acquire); }

    //! Check if 0-RTT early data was rejected by the server
    DLLLOCAL bool isEarlyDataRejected() const { return early_data_rejected_.load(std::memory_order_acquire); }

    //! Check if 0-RTT TX key is installed (can send early data)
    DLLLOCAL bool isEarlyDataReady() const { return early_data_ready_.load(std::memory_order_acquire); }

    //! Check if there is pending data to write (set after submitRequest/submitResponse)
    DLLLOCAL bool hasPendingWrite() const { return pending_write_.load(std::memory_order_acquire); }

    //! Clear the pending write flag (called after writePackets flushes all data)
    DLLLOCAL void clearPendingWrite() { pending_write_.store(false, std::memory_order_release); }

    //! Get current timestamp in nanoseconds (monotonic clock)
    /** In a DEBUG build, the offset set with qore_quic_test_advance_clock() is added
    */
    DLLLOCAL static ngtcp2_tstamp timestamp();

    //! The time of the send-rate and stall checks of the bounds, in milliseconds on the clock of timestamp()
    /** In a DEBUG build it includes the advance of the QUIC test clock, so that a test lets the bounds' time pass with
        dbg_quic_advance_clock() instead of waiting for it (qore#9520)
    */
    DLLLOCAL static int64_t sendRateNowMs() {
        return static_cast<int64_t>(timestamp() / NGTCP2_MILLISECONDS);
    }

    //! Copy the stored remote peer address into caller-provided buffers
    /** Thread-safe: acquires mtx_ to ensure the address and length are read
        atomically.  Copies only the actual address length, not the full
        sockaddr_storage.
        @param out destination buffer (must be at least sizeof(sockaddr_storage))
        @param out_len set to the actual address length
    */
    DLLLOCAL void getRemoteAddrCopy(struct sockaddr_storage& out, socklen_t& out_len) const {
        std::lock_guard<QuicSessionMutex> lock(mtx_);
        memcpy(&out, &remote_addr_, remote_addrlen_);
        out_len = remote_addrlen_;
    }

    //! Copy the stored local address into caller-provided buffers
    /** Thread-safe: acquires mtx_ to ensure the address and length are read
        atomically.  Copies only the actual address length, not the full
        sockaddr_storage.
        @param out destination buffer (must be at least sizeof(sockaddr_storage))
        @param out_len set to the actual address length
    */
    DLLLOCAL void getLocalAddrCopy(struct sockaddr_storage& out, socklen_t& out_len) const {
        std::lock_guard<QuicSessionMutex> lock(mtx_);
        memcpy(&out, &local_addr_, local_addrlen_);
        out_len = local_addrlen_;
    }

    //! Update the stored remote peer address (called after path validation succeeds)
    /** Thread-safe: acquires mtx_ internally.
        @param addr new remote address
        @param len address length
    */
    DLLLOCAL void updateRemoteAddr(const struct sockaddr* addr, socklen_t len);

    //! Update the stored remote peer address — caller MUST hold mtx_
    /** Used by ngtcp2 callbacks (pathValidationCallback), which are already executing
        under mtx_.  Avoids recursive mutex acquisition.
        @param addr new remote address
        @param len address length
    */
    DLLLOCAL void updateRemoteAddrLocked(const struct sockaddr* addr, socklen_t len);

    //! Update the stored local address (called after path validation succeeds)
    /** Thread-safe: acquires mtx_ internally.
        @param addr new local address
        @param len address length
    */
    DLLLOCAL void updateLocalAddr(const struct sockaddr* addr, socklen_t len);

    //! Update the stored local address — caller MUST hold mtx_
    /** Used by ngtcp2 callbacks (pathValidationCallback) which are already executing
        under mtx_.  Avoids recursive mutex acquisition.
        @param addr new local address
        @param len address length
    */
    DLLLOCAL void updateLocalAddrLocked(const struct sockaddr* addr, socklen_t len);

    //! Get the migration generation counter (incremented on each path update)
    /** Memory ordering: acquire pairs with the release in updateRemoteAddr() /
        updateAddrsFromCurrentPathLocked() to ensure the caller sees the updated address data
        (memcpy'd under mtx_) after observing the incremented counter. */
    DLLLOCAL uint64_t getMigrationGen() const { return migration_gen_.load(std::memory_order_acquire); }

    //! Check if a path migration has occurred since the last clearPathMigrated() call
    /** Memory ordering: acquire pairs with the release store in updateRemoteAddr()
        to ensure the new address data is visible when the flag reads true. */
    DLLLOCAL bool hasPathMigrated() const { return path_migrated_.load(std::memory_order_acquire); }

    //! Clear the path migration flag (called after cached addresses are refreshed)
    /** Memory ordering: relaxed would suffice (single-threaded server poll loop),
        but release is used for consistency with the store-true path and to remain
        correct if the threading model ever changes. */
    DLLLOCAL void clearPathMigrated() { path_migrated_.store(false, std::memory_order_release); }

    //! Initiate client-side connection migration to a new network path
    /** Calls ngtcp2_conn_initiate_immediate_migration() to start sending on
        the new path immediately while validating in the background. If validation
        fails, ngtcp2 falls back to the old path automatically.

        A migration is made only when both sides have a spare connection ID: the client one of the server's for the
        new path (ngtcp2 checks it: NGTCP2_ERR_CONN_ID_BLOCKED), and the server one of the client's to answer on the
        new path (RFC 9000 section 5.1.1: the migrating endpoint should ensure it; see serverSpareClientCidsLocked()).
        Without the latter, ngtcp2 1.25.0 took the migration on the connection ID of the path the client left and then
        closed the connection with CONNECTION_ID_LIMIT_ERROR, and ngtcp2 1.26.0 stays on the path the client left,
        so the connection stalls (qore#7847).

        @param new_local new local address (from getsockname on new socket)
        @param new_local_len local address length
        @param new_remote new remote address
        @param new_remote_len remote address length
        @param xsink exception sink
        @param conn_id_blocked if not null, set to true instead of raising an exception when a side has no spare
        connection ID for a new path; nothing is changed then
        @return 0 on success, 1 if the migration was not made for lack of a spare connection ID (only with
        \a conn_id_blocked), -1 on error
    */
    DLLLOCAL int initiateMigration(
        const struct sockaddr* new_local, socklen_t new_local_len,
        const struct sockaddr* new_remote, socklen_t new_remote_len,
        ExceptionSink* xsink, bool* conn_id_blocked = nullptr);

    //! Returns true if the server holds a spare connection ID of the client for a new path (qore#7847)
    /** See serverSpareClientCidsLocked(); a client only.  Thread-safe: acquires mtx_.  A migration that finds none is
        counted (see qore_quic_test_client_spare_cid_blocks(), debug builds only).
    */
    DLLLOCAL bool serverHoldsSpareClientCid();

#ifdef DEBUG
    //! Debug-only: true if the datagrams that the client sends are dropped (see
    //! qore_quic_test_client_dead_next_migration())
    DLLLOCAL bool testDeadPath() const { return test_dead_path_.load(std::memory_order_acquire); }
#endif

    //! Get the peer (client) certificate after TLS handshake completes
    /** Returns the peer's X.509 certificate (with incremented reference count).
        Caller must call X509_free() on the returned certificate.
        @return peer certificate, or nullptr if no peer certificate was presented
    */
    DLLLOCAL X509* getPeerCertificate() const;

    //! Returns the OpenSSL result of the verification of the peer's certificate (qore#9702)
    /** @return the result, or -1 if the peer presented no certificate
    */
    DLLLOCAL long verifyPeerCertificate() const;

    //! Get the negotiated TLS cipher name for this QUIC session
    /** @return the OpenSSL cipher name, or an empty string if no TLS cipher is available */
    DLLLOCAL std::string getCipherName() const;

    //! Get the negotiated TLS cipher version for this QUIC session
    /** @return the OpenSSL cipher version, or an empty string if no TLS cipher is available */
    DLLLOCAL std::string getCipherVersion() const;

    //! Returns an exporter value of the session's TLS connection (RFC 5705, RFC 8446 section 7.5; qore#9152)
    /** @return the value, or nullptr if it cannot be returned (TLS-EXPORTER-ERROR raised); see
        qore_tls_export_keying_material()
    */
    DLLLOCAL BinaryNode* exportKeyingMaterial(const QoreTlsExporterArgs& args, const char* mname,
            ExceptionSink* xsink) const;

    //! Get unique session ID (assigned at creation)
    DLLLOCAL int64_t getSessionId() const { return session_id_; }

    //! Get the server CID (only valid for server sessions)
    DLLLOCAL const ngtcp2_cid& getScid() const { return scid_; }

    //! Submit a response for an extended CONNECT request (RFC 9220)
    /** Used to accept WebSocket over HTTP/3 connections.  Sends response headers
        without END_STREAM, keeping the stream open for bidirectional data transfer.

        @param stream_id Stream ID for the CONNECT request
        @param status_code HTTP status code (200 to accept, 4xx to reject)
        @param headers Response headers
        @param xsink Exception sink for error reporting
        @return 0 on success, -1 on error
    */
    DLLLOCAL int submitConnectResponse(int64_t stream_id, int status_code,
        const qore_http_header_pairs_t& headers, ExceptionSink* xsink);

    //! Read buffered data from an extended CONNECT stream (RFC 9220)
    /** Returns data received on the bidirectional tunnel.

        A client holds the data of a CONNECT stream once, in the stream's body, which this takes; a server, in its
        CONNECT buffer until a Queue or frame state is registered (issue #5821).

        @param stream_id the HTTP/3 stream ID
        @param xsink exception sink
        @param credit_due if not null, set to true if stream credit was granted for the data taken: the caller wakes
        the socket's I/O thread to send it
        @return binary data if available, or QoreValue() (NOTHING) if no data
    */
    DLLLOCAL QoreValue readConnectStreamData(int64_t stream_id, ExceptionSink* xsink, bool* credit_due = nullptr);

    //! Register a Queue for direct data delivery on a CONNECT stream
    /** Once registered, h3RecvDataCallback pushes data directly to the Queue
        instead of buffering in connect_stream_data_.  Any data already buffered
        is flushed to the Queue immediately.  When END_STREAM arrives, a NOTHING
        sentinel is pushed and the registration is automatically removed.

        A bounded Queue is pushed to without waiting (issue #5877): the data that it has no room for waits in the
        registration without stream credit, so that the client cannot send more than the stream's window beyond what
        the Queue holds, and a room listener wakes the socket's I/O thread, which moves the data to the Queue as it
        gets room and grants the stream credit then (drainConnectStreamQueues()).  The end of the stream is pushed
        after the data; the data that waits then is pushed whatever the Queue's maximum size, as no more data can
        arrive.  A Queue that is deleted or set to an error state ends the delivery for good (Queue::clearError()
        does not resume it): the stream's data is discarded from then on, with its credit granted.  The data that
        waits when the registration is replaced is taken by the next one, and when the Queue is deregistered or a
        frame state takes over, it is buffered or given to the frame state in its order; a server defers its credit
        until a registration takes it.  The I/O thread of the async I/O controller of the session moves the data.

        Ownership: the caller transfers ownership of one reference (+1 ref) to
        QuicSession.  QuicSession will call deref() when the registration ends
        (END_STREAM, stream close, cleanup, or session destruction).

        @param stream_id the HTTP/3 stream ID
        @param queue pointer to the Queue; ownership of one reference is transferred
        @param wake_hash the I/O identity hash of the socket whose I/O thread serves the session, which a room
        listener wakes
    */
    DLLLOCAL void registerConnectStreamQueue(int64_t stream_id, Queue* queue, const std::string& wake_hash);

    //! Moves the data that bounded CONNECT stream Queues had no room for to them, as they have room (issue #5877)
    /** Called by the I/O thread; grants the stream credit of the data moved, and pushes the end of a stream whose
        data has all been moved.

        @return true if stream credit was granted, which the session's next packets carry (the I/O thread sends the
        packets of every session after the drain)
    */
    DLLLOCAL bool drainConnectStreamQueues();

    //! Returns true if a CONNECT stream Queue has data waiting for room (issue #5877)
    DLLLOCAL bool hasPendingConnectStreamQueues() const {
        return connect_queue_pending_.load(std::memory_order_acquire);
    }

    //! Deregister a Queue for a CONNECT stream without pushing a sentinel
    /** Called during stream cleanup when the handler has already exited.
        @param stream_id the HTTP/3 stream ID
    */
    DLLLOCAL void deregisterConnectStreamQueue(int64_t stream_id);

    //! Register a C++ WebSocket frame state machine for a CONNECT stream
    /** Once registered, incoming stream DATA frames for this stream_id are
        fed into the state machine (which decodes WS frames and pushes
        completed messages to the Queue the state machine owns) instead of
        being pushed as raw bytes to a Queue.

        Any `connect_stream_data_` buffered for this stream before
        registration is flushed into the state machine immediately.

        The send path (pong / close-echo) issued by the state machine is
        wired internally to this session's `sendStreamData(stream_id, ...)`.

        @param stream_id the HTTP/3 stream ID
        @param msg_queue the Queue the state machine will push complete WS
            messages to; ownership of ONE reference is transferred (same
            contract as `registerConnectStreamQueue`).
        @param wake_hash the socket's I/O identity hash, to wake its I/O thread with when the handler takes messages
            and their stream credit is granted

        On a server, the stream credit of the stream's data is granted as the handler takes the messages made from
        it (and in advance for a message in progress, within the connection's budget; see HttpStreamAdvanceBudget)
    */
    DLLLOCAL void registerConnectStreamFrameState(int64_t stream_id, Queue* msg_queue, const std::string& wake_hash);

    DLLLOCAL void setStreamWebSocketMessageLimit(int64_t stream_id, size_t size);

    //! Returns true if a server frame state whose decoding waits for the handler can go on
    DLLLOCAL bool hasConnectStreamFrameStatesToResume() const {
        return ws_resume_->load(std::memory_order_acquire);
    }

    //! Decodes the data of the server frame states whose decoding waited for the handler to take a message
    /** Called on the I/O thread, as the data is fed (see WebSocketStreamFrameState::setMessageBound())
    */
    DLLLOCAL void resumeConnectStreamFrameStates();

    //! Returns the monotonic time (microseconds) of the last data given to a stream's frame state, 0 if none was
    /** Can be called in any thread.

        @return the time, or -1 if the stream has no frame state (any more)
    */
    DLLLOCAL int64_t getStreamWebSocketLastDataUs(int64_t stream_id) const;

    //! Deregister the WebSocket frame state for a CONNECT stream
    DLLLOCAL void deregisterConnectStreamFrameState(int64_t stream_id);

    //! Returns true if extended CONNECT protocol is enabled locally (server)
    /** A server session advertises it unless its socket disabled it (Socket::setHttp3ConnectProtocolEnabled()); see
        setupHttp3()
    */
    DLLLOCAL bool isExtendedConnectSupported() const {
        return is_server_ && enable_connect_protocol_;
    }

    //! Returns true once the peer's HTTP/3 SETTINGS frame has been received (RFC 9114 section 7.2.4)
    /** The SETTINGS frame is the first frame of the peer's control stream; it can arrive after the QUIC handshake
    */
    DLLLOCAL bool isRemoteSettingsReceived() const {
        return remote_settings_received_.load(std::memory_order_acquire);
    }

    //! The result of waitForRemoteSettings()
    enum class SettingsWait {
        Received,       //!< the peer's SETTINGS have been received
        Closed,         //!< the connection was closed before
        Timeout,        //!< the timeout expired before
        Interrupted,    //!< the thread was cancelled or its Program interrupted; the exception is raised
    };

    //! Waits until the peer's HTTP/3 SETTINGS have been received or the connection is closed
    /** Must not be called on the thread that reads the connection's packets (the async I/O thread), which would never
        receive them.  A close of the connection that the session itself does not see (a client poll operation that is
        closed, a socket that drops the session) wakes the waiters with wakeSettingsWaiters().

        The wait can be interrupted (QoreCondition::waitWithInterrupt(): Qore::cancel_thread(), a Program interrupt),
        and a close found at the deadline wins over the timeout.

        @param timeout_ms the maximum time to wait; negative = no limit, 0 = check only
        @param xsink receives THREAD-CANCELLED or PROGRAM-INTERRUPTED when the wait is interrupted

        @return Received, Closed, Timeout or Interrupted
    */
    DLLLOCAL SettingsWait waitForRemoteSettings(int64_t timeout_ms, ExceptionSink* xsink);

    //! Raises the error of a closed connection for a thread that waited for the peer's SETTINGS; returns its code
    /** HTTP3-IDLE-CLOSE, HTTP3-PEER-CLOSE or HTTP3-LOCAL-CLOSE (also for a session released from its waiters, see
        releaseSettingsWaiters()), which the HTTP clients repeat on a new connection
    */
    DLLLOCAL const char* raiseSettingsWaitCloseError(ExceptionSink* xsink) const;

    //! Raises the error of the close of the connection for a request that was not sent as the connection is closed
    /** Runs on any thread, also when the socket does not have the session anymore (qore#9096)

        @return true if the connection is closed and the error has been raised, false if it is open
    */
    DLLLOCAL bool raiseRequestCloseError(ExceptionSink* xsink) const;

    //! Wakes the threads in waitForRemoteSettings(), which check the SETTINGS and the connection again
    /** May be called with mtx_ held: a waiter never holds settings_wait_lock_ while it takes mtx_
    */
    DLLLOCAL void wakeSettingsWaiters();

    //! Ends the current and later waits in waitForRemoteSettings() with SettingsWait::Closed
    /** For a close that the session does not see itself: the client poll operation of the session is closed, or
        the socket dropped the session; a request submitted afterwards reports the state of the connection
    */
    DLLLOCAL void releaseSettingsWaiters();

    //! Returns true if remote SETTINGS have been received and enable_connect_protocol was not set
    /** Used by the client to detect servers that don't support extended CONNECT (RFC 9220).
    */
    DLLLOCAL bool isExtendedConnectRejected() const {
        return remote_settings_received_.load(std::memory_order_acquire)
            && !remote_enable_connect_protocol_.load(std::memory_order_acquire);
    }

    //! Returns the number of request streams that have closed while their dispatch runs (server)
    DLLLOCAL size_t getHeldStreamCount() const {
        std::lock_guard<QuicSessionMutex> lock(mtx_);
        return std::count_if(dispatched_requests_.begin(), dispatched_requests_.end(),
            [] (const auto& i) { return i.second; });
    }

    //! Cancel a QUIC stream (send RESET_STREAM + STOP_SENDING)
    /** @param stream_id the stream to cancel
        @param app_error_code application error code (e.g. NGHTTP3_H3_REQUEST_CANCELLED)
        @param xsink exception sink
        @return 0 on success, -1 on error
    */
    DLLLOCAL int cancelStream(int64_t stream_id, uint64_t app_error_code, ExceptionSink* xsink);

    //! Send a QUIC DATAGRAM frame associated with an HTTP/3 stream (RFC 9221/9297)
    /** The quarter-stream-ID is computed from the stream ID and prepended to the payload
        as a variable-length integer per RFC 9297 §4.

        The datagram waits until it is written.  If @ref QUIC_MAX_PENDING_DATAGRAMS or
        @ref QUIC_MAX_PENDING_DATAGRAM_BYTES would be exceeded, \c QUIC-DATAGRAM-BUFFER-FULL is raised; the datagrams
        that wait and the connection are not changed.  A datagram that can fit into no packet of the connection is
        refused with \c QUIC-DATAGRAM-SIZE-ERROR (see getMaxDatagramPayloadSize()).  On a closed connection
        \c QUIC-STREAM-CLOSED is raised, as nothing more is sent (see sendOnClosedConnection()).

        @param stream_id the HTTP/3 stream ID (anchor stream for the datagram channel)
        @param data datagram payload
        @param len payload length
        @param xsink exception sink
        @return 0 on success, -1 on error
    */
    DLLLOCAL int submitDatagram(int64_t stream_id, const uint8_t* data, size_t len,
                       ExceptionSink* xsink);

    //! Take the next incoming QUIC datagram for a stream without blocking
    DLLLOCAL BinaryNode* takeDatagram(int64_t stream_id, ExceptionSink* xsink);

    //! Register a @ref Queue to receive incoming QUIC datagrams for a stream (RFC 9221/9297)
    /** When a Queue is registered for a stream, @ref recvDatagramCallback pushes the payload
        to the Queue (as a @ref BinaryNode) instead of appending to the internal deque.
        Handlers can then block on @c Queue::get(timeout) for async-friendly wait semantics
        — no @c Socket::poll() syscall, no C++-level CV wait across the Qore/C++ boundary.

        When the session closes (@ref endDatagrams), one @c NOTHING sentinel is pushed for every registration, so
        that blocked readers wake, and the registration is released. This also happens when a client cancels the
        stream. On a server, it also happens when the stream is cancelled, reset by this side (a tunnel) or closed,
        and when the dispatch of a request that is not a tunnel returns. A Queue registered after that, or on a
        client whose application releases its streams (@ref setApplicationReleasesStreams()) after the stream was
        cancelled or released, gets the datagrams kept for the stream, if any, and then the sentinel at once. The
        Queue is referenced by this session while it is registered; callers must call @ref unregisterDatagramQueue()
        when the stream is no longer reading datagrams to release the reference; no sentinel is pushed then.

        A datagram is dropped if the Queue has its maximum size, or, for a Queue without one, if
        it has @ref QUIC_MAX_QUEUED_DATAGRAMS values or @ref QUIC_MAX_QUEUED_DATAGRAM_BYTES of this
        session's datagrams, for all the streams that it is or was registered for, and if the
        session has @ref QUIC_MAX_CONNECTION_DATAGRAM_BYTES that have not been read.

        If a Queue is already registered for @a stream_id this call replaces it (the old
        Queue is dereferenced and gets no sentinel).  Passing @c nullptr for @a queue is equivalent to
        @ref unregisterDatagramQueue().

        The release of a replaced Queue that no other code holds releases its values too, after the locks of the
        session.  An exception that a destructor raises then is discarded, as for each registration that ends
        (@ref EndedQuicReferences): it is no error of this call, and the Queue can be released later by another
        thread.

        @param stream_id the HTTP/3 stream ID (anchor stream)
        @param queue the @ref Queue to populate; may be @c nullptr to unregister

        @note Any datagrams already buffered in the internal deque at registration time
        are drained into the Queue in arrival order, so no frame is lost in the switch.

        @since %Qore 3.0
    */
    DLLLOCAL void registerDatagramQueue(int64_t stream_id, Queue* queue);

    //! Unregister the @ref Queue previously registered for a stream's datagrams
    /** Subsequent datagrams for @a stream_id fall back to the internal deque path (so
        synchronous @c Socket::readQuicDatagram() callers continue to work).  The
        registered Queue is dereferenced after the locks of the session; an exception that this raises is discarded,
        as in @ref registerDatagramQueue().

        @param stream_id the HTTP/3 stream ID

        @since %Qore 3.0
    */
    DLLLOCAL void unregisterDatagramQueue(int64_t stream_id);

    //! Get the maximum datagram payload size for this connection (RFC 9221)
    /** Returns the maximum payload that can be sent in a single QUIC DATAGRAM frame,
        accounting for quarter-stream-ID encoding overhead.

        @param stream_id the stream ID (for quarter-stream-ID overhead calculation)
        @return max payload size in bytes, or 0 if datagrams are not supported
    */
    DLLLOCAL size_t getMaxDatagramPayloadSize(int64_t stream_id) const;

    //! Check if the remote peer supports QUIC datagrams (RFC 9221)
    /** Returns true if the peer advertised a non-zero max_datagram_frame_size in its
        transport parameters.
    */
    DLLLOCAL bool isDatagramSupported() const;

    //! Returns true if the session was made by a parent process, before fork()
    /** The parent goes on using its connection: a child process that ends the session sends nothing on it, also not
        the frames that wait to be sent (qore#10143)
    */
    DLLLOCAL bool isInherited() const {
        return fork_generation_ != qore_fork_get_generation();
    }

    //! Writes the packets that wait beside the data of the streams, before the connection is closed
    /** These are the datagrams that an earlier write left unsent, and the frames that ngtcp2 has queued, such as the
        RESET_STREAM of a stream that was refused or canceled: a CONNECTION_CLOSE is written without them, and discards
        them.  No new data of a stream is taken, so no code of the application runs.

        Best effort: ngtcp2 writes only acknowledgements while the congestion window is full, or before the time that
        its pacing gives after the last packets.  Nothing is written for a session that was inherited from the parent
        process, which can still use it.  Datagrams of the application (RFC 9221) that wait are not written.

        @param packets gets the packets, to be sent by the caller, which keeps none for later; must be empty
    */
    DLLLOCAL void writeQueuedFrames(QuicPacketBatch& packets);

    //! Write a CONNECTION_CLOSE packet for graceful shutdown
    /** @param buf output buffer (must be at least 1280 bytes for minimum QUIC packet)
        @param buflen size of the output buffer
        @return number of bytes written, or 0 if the connection cannot generate the frame or was inherited from the
        parent process, which can still use it
    */
    DLLLOCAL ssize_t writeConnectionClose(uint8_t* buf, size_t buflen);

    //! Submits the GOAWAY notice of a server drain, once per session (qore#5899)
    /** The client opens no new request stream; the session is closed when the streams that it has end (see
        SocketQuicServerPollOperation::drainSessions())

        @return 0 for success, -1 if an exception was raised
    */
    DLLLOCAL int submitDrainNotice(ExceptionSink* xsink);

    //! Returns true if any application-visible request or response stream is active
    DLLLOCAL bool hasActiveApplicationStreams() const;

    //! Returns true if a request stream of the peer is still open in the QUIC layer
    /** A request stream stays open until ngtcp2 closes it (streamCloseCallback()): once the response sent on it,
        with its FIN, has been acknowledged by the peer and the peer's side has ended.  The application is done with
        the stream before that (cleanupStream() removes its record when the handler has submitted the response), so a
        draining server keeps the session open while this returns true: a CONNECTION_CLOSE sent before then would
        discard a response that has not been sent or acknowledged yet (see
        SocketQuicServerPollOperation::drainSessions())
    */
    DLLLOCAL bool hasOpenRequestStreams() const;

    //! Clear the stored qore_socket_private pointer
    /** Called after session creation to avoid dangling pointer,
        since sock_ is only needed during initialization for TLS context.
    */
    DLLLOCAL void clearSockPtr() { sock_ = nullptr; }

    //! Clear dispatcher pointer (called before dispatcher destruction to prevent use-after-free)
    DLLLOCAL void clearDispatcher() {
        std::lock_guard<QuicSessionMutex> lock(mtx_);
        dispatcher_ = nullptr;
    }

    //! Unregister all of this session's CIDs from the dispatcher and clear the dispatcher pointer
    /** Idempotent (no-op once the dispatcher pointer is cleared); takes @c mtx_ so it
        serializes with in-flight packet processing and the ngtcp2 CID callbacks.

        Must be called when the session is removed from the owning session maps while
        other threads may still hold transient @c shared_ptr references (e.g. session
        reap in SocketQuicServerPollOperation::cleanupClosedSessions() or abort()):
        the destructor — where this cleanup otherwise runs — executes on whatever
        thread drops the last reference, which can be arbitrarily later, leaving the
        CIDs routable to a removed session in the meantime.
    */
    DLLLOCAL void unregisterFromDispatcher();

#ifdef DEBUG
    //! Debug-only: the number of records that the session keeps for its streams, by kind
    /** Tests use it to show that the records of a long-lived session do not grow with the number of streams it has
        finished; see QoreSocketObject::dbgGetStreamRecordCounts()
    */
    DLLLOCAL QoreHashNode* dbgGetStreamRecordCounts();

    //! Debug-only: gives this session other limits for its received datagrams, so that a test needs only a few
    DLLLOCAL void dbgSetDatagramLimits(const DatagramLimits& limits) {
        std::lock_guard<std::mutex> lg(datagram_mutex_);
        datagram_limits_ = limits;
    }
#endif

    //! Submit an HTTP/3 GOAWAY shutdown notice (first phase: max stream ID)
    /** Sends a GOAWAY frame with the maximum stream ID, indicating that the
        server intends to shut down but hasn't decided on the final stream ID yet.
        A no-op after the final GOAWAY (submitShutdown()): the identifier of a GOAWAY never increases (RFC 9114
        section 5.2).
        @param xsink exception sink
        @return 0 on success, -1 on error
    */
    DLLLOCAL int submitShutdownNotice(ExceptionSink* xsink);

    //! Submit an HTTP/3 GOAWAY shutdown (second phase: actual last stream ID)
    /** Sends a GOAWAY frame with the actual last stream ID that the server will
        process.  After this, no new streams will be accepted.  Sent once: a later call is a no-op, as a later GOAWAY
        would carry a larger identifier once a request arrived after the first one (RFC 9114 section 5.2).
        @param xsink exception sink
        @return 0 on success, -1 on error
    */
    DLLLOCAL int submitShutdown(ExceptionSink* xsink);

    //! Check if the final GOAWAY has been queued via submitShutdown()
    /** Returns false during the notice phase (submitShutdownNotice only).
        Set eagerly when queued; frame may not yet be on the wire.
    */
    DLLLOCAL bool isGoawaySent() const { return goaway_sent_.load(std::memory_order_acquire); }

    //! Check if a GOAWAY has been received from the peer
    DLLLOCAL bool isGoawayReceived() const { return goaway_received_.load(std::memory_order_acquire); }

    //! Get the max stream ID from received GOAWAY (-1 if none received)
    DLLLOCAL int64_t getGoawayMaxStreamId() const {
        std::lock_guard<QuicSessionMutex> lock(mtx_);
        return goaway_max_stream_id_;
    }

    //! Info about an InputStream being streamed on an HTTP/3 response
    /** @since %Qore 3.0
    */
    struct StreamInputStreamInfo {
        //! before input_stream, so that the stream is counted until it has been released
        UnknownStreamValues unknown_values;
        SimpleRefHolder<InputStream> input_stream;
        int stream_fd = -1;
        bool is_pollable = false;
        //! TID of the I/O thread that claimed input_stream via reassignThread(), or -1 if unassigned (qore#8547)
        int claim_tid = -1;
        bool eof = false;
        //! A regular file, which is always ready: it is not waited for (see getExtraFds()), as in Http2Session
        bool is_regular_file = false;

        StreamInputStreamInfo() = default;
        //! Takes a reference of its own to the stream
        StreamInputStreamInfo(InputStream* is, std::atomic<int>& unknown_count)
            : unknown_values(is, unknown_count), input_stream((is->ref(), is)),
              stream_fd(is->supportsNonBlockingIo() ? is->getPollableDescriptor() : -1),
              is_pollable(stream_fd >= 0) {
            if (is_pollable) {
                struct stat st;
                is_regular_file = !fstat(stream_fd, &st) && S_ISREG(st.st_mode);
            }
        }
    };

    //! Store an InputStream for a stream (I/O thread will read from it)
    /** @since %Qore 3.0
    */
    DLLLOCAL void setStreamInputStream(int64_t stream_id, InputStream* is, ExceptionSink* xsink);

    //! Adds the values in the Queues that are registered for the session's streams to \a values (qore#9742)
    /** For the registration check of the socket (qore_socket_private::getValuesForCheck()), which calls it with the
        lock of its sessions held.  No code runs under the locks taken here, connect_data_mutex_ and datagram_mutex_,
        and the lock of a Queue, taken with them held, is a leaf lock.  mtx_ is not taken: it is held while packets
        are processed and while Queues are released.

        @param values the list to add the values to

        @return 0 if all values were given, -1 if they cannot be read (now, if the check must not wait)

        @throw std::bad_alloc is handled by the caller
    */
    DLLLOCAL int getValuesForCheck(QoreListNode& values) const;

    //! Returns true if a stream that the session sends can hold values that are not known (qore#9742)
    /** Such a stream is of a type of a binary module, see qore_input_stream_holds_no_values().  Read without a lock
    */
    DLLLOCAL bool hasUnknownStreamValues() const {
        return unknown_stream_values_.load(std::memory_order_acquire) > 0;
    }

    //! Returns true if there are active InputStreams being processed
    /** @since %Qore 3.0
    */
    DLLLOCAL bool hasActiveStreamInputStreams() const;

    //! Returns true if a pumped body can be read now and has no descriptor to wait for
    /** A body read from memory or from a regular file, whose staging buffer has room, is read in timed passes; a
        body whose staging buffer is full waits for the peer's credit, and one read from a descriptor that can wait
        is woken by it (see getExtraFds()), so neither needs a timed pass (qoretechnologies/qore#7654)
    */
    DLLLOCAL bool needsTimedInputStreamPass() const;

    //! Process one chunk from each active InputStream (called by I/O thread)
    /** An error of one stream ends that stream only: it is logged and the stream is reset for the client; no error
        is raised in \a xsink, which is unused (qore#7434)

        @since %Qore 3.0
    */
    DLLLOCAL void processStreamInputStreams(ExceptionSink* xsink);

    //! Sets the bounds of the response bodies that the I/O thread sends from InputStreams (qore#7280)
    /** @param min_rate the minimum rate in bytes per second at which the connection's client must take the data of
        all its streams together while one of them waits for it; 0 disables the check
        @param window_ms the window of the minimum rate in milliseconds
        @param stall_ms the time in milliseconds after which a body that the client acknowledges nothing of is ended

        @param listener_default true for the default of the listener that the session was accepted on: it applies
        only until the bounds are set by a call without it (qore#7653)

        The bounds of a connection are set once, with its first such body; later calls are ignored, except that a
        call without \a listener_default replaces a listener's default; the rate of a listener's default is a floor:
        such a call keeps it unless it brings a higher rate in a window that is not longer (qore#7280).  A rate of
        the bounds is the connection's; without one (no bounds, or bounds without a rate), the minimum rate is set by
        the first checkStreamSendRate() of a send of a handler thread that brings a rate (qore#7280).
    */
    DLLLOCAL void setInputStreamSendBound(int64_t min_rate, int64_t window_ms, int64_t stall_ms,
        bool listener_default = false);

    //! Checks the connection's minimum rate for a send on a handler thread that waits for the client (qore#7280)
    /** The connection's rate is measured across all its streams while one of them waits for the client, the bodies
        that the I/O thread pumps and the sends of handler threads alike; called on the I/O thread

        @param stream_id the stream of the send
        @param waiting true while the send waits for the client; false once it is done, which ends its wait
        @param min_rate the minimum rate in bytes per second of the send, which sets the connection's rate if it has
        none; 0 for a send without a rate of its own, which only the rate of the connection's bounds covers
        @param window_ms the window of the minimum rate in milliseconds, if the connection's rate is not set yet
        @param verdict set to true if this call found the connection below the rate, which ends the other waiting
        bodies as well

        @return true if the connection was found below the minimum rate while the send waited: the send must end
    */
    DLLLOCAL bool checkStreamSendRate(int64_t stream_id, bool waiting, int64_t min_rate, int64_t window_ms,
        bool& verdict);

    //! Returns the time in milliseconds after which the bounds of the pumped bodies must be checked, or -1
    DLLLOCAL int getInputStreamPollTimeoutMs() const;

    //! Returns true if the bounds of the connection's response bodies are set (setInputStreamSendBound())
    /** A response that a streaming poll operation sends is bounded by the connection's minimum rate only then
        (qore#7280)
    */
    DLLLOCAL bool hasInputStreamSendBound() const {
        std::lock_guard<QuicSessionMutex> lock(mtx_);
        return pump_bound_set_;
    }

    //! Returns the connection's minimum rate in bytes per second, or 0 if it has none (qore#7280)
    DLLLOCAL int64_t getSendMinRate() const {
        std::lock_guard<QuicSessionMutex> lock(mtx_);
        return pump_send_rate_.enabled() ? pump_send_rate_.getMinRate() : 0;
    }

    //! Returns the interval in milliseconds at which a send that waits for the client checks the connection's minimum
    //! rate, or -1 if the connection has no minimum rate (qore#7280)
    DLLLOCAL int getSendRateCheckIntervalMs() const {
        std::lock_guard<QuicSessionMutex> lock(mtx_);
        return pump_send_rate_.enabled() ? static_cast<int>(pump_send_rate_.getCheckIntervalMs()) : -1;
    }

    //! Ends the wait of a send that waited for the client without a verdict, as when its stream closes (qore#7280)
    /** For a send that ends otherwise than by a check: the low credit of a connection that was below the rate is found
        by the next check of another wait
    */
    DLLLOCAL void endStreamSendRateWait(int64_t stream_id) {
        std::lock_guard<QuicSessionMutex> lock(mtx_);
        endSendRateWaitUnlocked(stream_id);
    }

    //! Reads and sends the next chunk of one stream's InputStream; an error is the stream's alone (qore#7434)
    DLLLOCAL void processStreamInputStream(int64_t stream_id, StreamInputStreamInfo& info, ExceptionSink* xsink);

    //! Clean up all InputStreams (thread-safe and idempotent; qore#8547, qore#9115)
    /** Called on session close/abort/reap so half-read body InputStreams are released immediately even if another
        thread still holds a @c std::shared_ptr<QuicSession>, and as a backstop from @c ~QuicSession().

        @since %Qore 3.0
    */
    DLLLOCAL void cleanupStreamInputStreams();

    //! Get extra fds for all active pollable InputStreams
    /** @since %Qore 3.0
    */
    DLLLOCAL void getExtraFds(std::vector<std::pair<int, int>>& extra_fds) const;

private:
#ifdef DEBUG
    friend class QuicPacketPacingTest;
    friend class QuicBatchRecvErrorTest;
#endif
    DLLLOCAL QuicSession();

    //! Initialize client-side connection
    DLLLOCAL int initClient(qore_socket_private* sock, ExceptionSink* xsink,
                   const char* host, uint16_t port,
                   const struct sockaddr* local_addr, socklen_t local_addrlen,
                   const struct sockaddr* remote_addr, socklen_t remote_addrlen,
                   int ssl_verify_mode = SSL_VERIFY_NONE,
                   bool enable_0rtt = false,
                   QoreSSLCertificate* client_cert = nullptr,
                   QoreSSLPrivateKey* client_pk = nullptr);

    //! Initialize server-side connection
    //! Answers a request with a fast route of the listening socket, if one qualifies (see
    //! design/http-server-fast-routes.md)
    /** Called from h3EndHeadersCallback() for a server session when the request ended with \c FIN on its \c HEADERS
        (no body), with the session lock held.  Nothing here runs Qore code or blocks: the decision is made by the
        interpreter-free core and the response is submitted to nghttp3, which sends it with the next write.

        @param stream the stream of the request
        @return true if the request was answered (the stream must not be dispatched)
    */
    DLLLOCAL bool serveFastRoute(QuicStreamInfo& stream);

    DLLLOCAL int initServer(qore_socket_private* sock, ExceptionSink* xsink,
                   const ngtcp2_pkt_hd* initial_hdr,
                   QoreSSLCertificate* cert, QoreSSLPrivateKey* pk,
                   const struct sockaddr* local_addr, socklen_t local_addrlen,
                   const struct sockaddr* remote_addr, socklen_t remote_addrlen,
                   QoreDatagramDispatcher* dispatcher,
                   SSL_CTX* shared_ssl_ctx = nullptr,
                   int ssl_verify_mode = SSL_VERIFY_NONE,
                   bool ssl_accept_all_certs = false,
                   const ngtcp2_cid* retry_odcid = nullptr);

    //! Set up SSL_CTX for client
    /** @param host remote hostname for TLS SNI
        @param ssl_verify_mode SSL verification mode for server certificate
        @param xsink exception sink
        @param client_cert optional client certificate for mutual TLS (mTLS)
        @param client_pk optional client private key for mutual TLS (mTLS)
    */
    DLLLOCAL int setupClientSslCtx(const char* host, int ssl_verify_mode, ExceptionSink* xsink,
                          QoreSSLCertificate* client_cert = nullptr,
                          QoreSSLPrivateKey* client_pk = nullptr);

    //! Set up SSL_CTX for server with certificate and private key
    /** @param cert X.509 certificate (used only when shared_ssl_ctx is nullptr or mTLS)
        @param pk private key (used only when shared_ssl_ctx is nullptr or mTLS)
        @param xsink exception sink
        @param shared_ssl_ctx optional shared SSL_CTX for session ticket key continuity;
            ignored when ssl_verify_mode != SSL_VERIFY_NONE (mTLS requires per-session context)
        @param ssl_verify_mode SSL verification mode for client certificates
    */
    DLLLOCAL int setupServerSslCtx(QoreSSLCertificate* cert, QoreSSLPrivateKey* pk,
                          ExceptionSink* xsink, SSL_CTX* shared_ssl_ctx = nullptr,
                          int ssl_verify_mode = SSL_VERIFY_NONE,
                          bool ssl_accept_all_certs = false);

    //! Encode a QUIC variable-length integer (RFC 9000 §16) into a buffer
    /** @param buf destination buffer (must have at least 8 bytes)
        @param value the value to encode (0..2^62-1)
        @return number of bytes written (1, 2, 4, or 8), or 0 on error (value too large)
    */
    DLLLOCAL static size_t encodeVarInt(uint8_t* buf, uint64_t value);

    //! Decode a QUIC variable-length integer (RFC 9000 §16) from a buffer
    /** @param data source buffer
        @param datalen buffer length
        @param value [out] decoded value
        @return number of bytes consumed, or 0 on error (truncated input)
    */
    DLLLOCAL static size_t decodeVarInt(const uint8_t* data, size_t datalen, uint64_t& value);

    //! Get the encoded length of a QUIC variable-length integer
    DLLLOCAL static size_t varIntLen(uint64_t value);

    //! Get timer expiry without locking (caller must hold mtx_)
    DLLLOCAL ngtcp2_tstamp getExpiryLocked() const;

    //! The timestamp to pass to the next ngtcp2_conn call (caller must hold mtx_)
    /** timestamp(), but never earlier than the latest timestamp the connection has seen, since
        ngtcp2 aborts on a timestamp that goes backwards; every timestamp given to conn_ must
        come from here and be read under mtx_.
    */
    DLLLOCAL ngtcp2_tstamp nowLocked() const;

    //! Handle timer expiry without locking (caller must hold mtx_)
    DLLLOCAL int handleExpiryLocked(ExceptionSink* xsink);

    //! Closes the connection as its idle timer does (caller must hold mtx_)
    /** RFC 9000 section 10.1: the close is silent, and no CONNECTION_CLOSE is sent; the waiters on the session are
        woken as for any other close (see markClosed()).
    */
    DLLLOCAL void closeIdleLocked();

    //! Raises an exception and returns true if a request cannot be submitted because the connection is closed
    /** Caller must hold mtx_.  A connection that has been idle for longer than its idle timeout is closed by RFC
        9000 section 10.1 even if its idle timer has not run yet, so the timers that are due are run first (see
        handleExpiryLocked()).  The exception is the one a read raises for the close (HTTP3-IDLE-CLOSE,
        HTTP3-LOCAL-CLOSE or HTTP3-PEER-CLOSE), which tells the caller that the request was not sent; a timer error
        raises QUIC-TIMER-ERROR.

        @param xsink for the exception
        @return true if the connection is closed and the exception was raised
    */
    DLLLOCAL bool refuseRequestOnClosedLocked(ExceptionSink* xsink);

    //! Adds the datagram that ngtcp2 wrote in pkt_buf_ for \a path to \a packets
    /** A server's datagram is sent to its path (see QuicPacketBatch); must be called with mtx_ held
    */
    DLLLOCAL void addWrittenPacketLocked(QuicPacketBatch& packets, size_t len, const ngtcp2_path& path);

    //! Takes the connection's addresses (remote_addr_, local_addr_) from its current path; must be called with mtx_
    //! held
    DLLLOCAL void updateAddrsFromCurrentPathLocked();

    //! Generate outgoing packets without locking (caller must hold mtx_)
    DLLLOCAL int writePacketsLocked(QuicPacketBatch& batch, ExceptionSink* xsink);

    //! Process incoming packet without locking (caller must hold mtx_)
    DLLLOCAL int readPacketLocked(const uint8_t* data, size_t len,
                                  const ngtcp2_path& path, ExceptionSink* xsink);

    //! Records the local connection close error from a failed ngtcp2_conn_read_pkt() call (caller must hold mtx_)
    /** Preserves the first terminal local error so writeConnectionClose() sends the actual TLS alert or transport
        error code instead of NGTCP2_NO_ERROR (ngtcp2_conn_get_ccerr2() returns only the *received* close error;
        qore#8355).
    */
    DLLLOCAL void recordLocalCloseErrorLocked(int rv);

    //! Raises the error for a packet that ngtcp2_conn_read_pkt() could not process (caller must hold mtx_)
    /** A certificate refused by the verification raises \c SOCKET-SSL-ERROR, as for a TLS connection over TCP, with
        the verification result in the \c ssl_verify_error key of the exception argument; any other failure raises
        \c QUIC-READ-ERROR.  Consumes the OpenSSL error queue.

        @param rv the return value of ngtcp2_conn_read_pkt()
        @param xsink for the exception raised
    */
    DLLLOCAL void raiseReadErrorLocked(int rv, ExceptionSink* xsink);

    //! Get or create a stream info entry
    DLLLOCAL QuicStreamInfo* getOrCreateStream(int64_t stream_id);

    //! Mark a stream as complete and move to the completed queue
    DLLLOCAL void markStreamComplete(int64_t stream_id);

    //! Update the QUIC keepalive timer based on whether any streams are active
    /** Mirrors curl's cf_ngtcp2_setup_keep_alive (lib/vquic/curl_ngtcp2.c):
        - When no streams are active and the peer announced an idle timeout,
          disable keepalive (UINT64_MAX) so the peer's idle timer can close
          the connection naturally.  This prevents leaked idle H3 client
          connections from accumulating.
        - When streams are active, set keepalive to half the peer's
          max_idle_timeout to keep the connection alive while in use.
        Caller must hold mtx_.
    */
    DLLLOCAL void updateKeepAliveLocked();

    //! Returns true if any application-visible request or response stream is active
    DLLLOCAL bool hasActiveApplicationStreamsLocked() const;

    //! Updates keepalive after stream tracking changes, arming idle cooldown if needed
    DLLLOCAL void updateKeepAliveAfterStreamStateChangeLocked();

    //! Arms the keepalive cooldown deadline; call when @c streams_ becomes empty
    /** Sets @c keepalive_cooldown_until_ = @c now + (peer_max_idle * 2/3).  Must
        be called *before* @ref updateKeepAliveLocked() so that the cooldown
        check observes the new deadline.  No-op if the peer announced no idle
        timeout.  Caller must hold @c mtx_.
    */
    DLLLOCAL void armKeepAliveCooldownLocked();

    // --- ngtcp2 static callbacks ---

    //! Callback to get ngtcp2_conn from conn_ref (for TLS integration)
    DLLLOCAL static ngtcp2_conn* getConnFromRef(ngtcp2_crypto_conn_ref* conn_ref);

    //! Random number generation callback
    DLLLOCAL static void randCallback(uint8_t* dest, size_t destlen,
                             const ngtcp2_rand_ctx* rand_ctx);

    //! Returns the number of the client's connection IDs that the server holds unused (qore#7847)
    /** The client's connection IDs that it issued and ngtcp2 has not removed (client_cids_) and that the server has
        neither used (seen as the destination of a received packet) nor taken for the path of a migration that the
        client received nothing on, less one for each migration since the client last received a packet with a
        connection ID that the server had not used before.  A connection ID that the server retires stays counted as
        used or taken until ngtcp2 removes it.  The NEW_CONNECTION_ID frame of a connection ID issued is taken as
        received by the server: its packet is sent before those of a migration made after it; if it is lost, the
        server cannot follow the migration until it is sent again.  A client only; must be called with mtx_ held.
    */
    DLLLOCAL int64_t serverSpareClientCidsLocked() const;

    //! Records the destination connection ID of a packet that the client received (a client only, mtx_ held)
    /** A connection ID that the server had not used before, after migrations, is the one of the client's last path;
        the server takes the client's unused connection IDs in the order it received them, so the unused ones issued
        before it were taken for the paths of the migrations before the last one, at most one for each.  A packet with
        a connection ID that the server used before tells nothing about a migration (it can also be one replayed by an
        attacker).

        Limitation: the client takes the order in which it issued its connection IDs for the order in which the server
        received them.  When a NEW_CONNECTION_ID frame is lost and sent again after a later one, the server receives
        them in another order, and a migration whose path the client received nothing on can be counted with the wrong
        connection ID: the one marked as taken is still unused at the server, and the one taken stays counted as spare
        until the server retires it (which removes it).  The count is right again when ngtcp2 removes the one taken,
        except that the one marked stays counted as taken until the server retires it, which it does only when it uses
        it; ngtcp2 does not tell the client which connection IDs the server holds.
    */
    DLLLOCAL void noteReceivedDcidLocked(const uint8_t* data, size_t len);

    //! Generate new connection ID
    DLLLOCAL static int getNewConnectionIdCallback(ngtcp2_conn* conn, ngtcp2_cid* cid,
                                          uint8_t* token, size_t cidlen,
                                          void* user_data);

    //! Stream data received from peer
    DLLLOCAL static int recvStreamDataCallback(ngtcp2_conn* conn, uint32_t flags,
                                      int64_t stream_id, uint64_t offset,
                                      const uint8_t* data, size_t datalen,
                                      void* user_data, void* stream_user_data);

    //! Stream acknowledged data
    DLLLOCAL static int ackedStreamDataOffsetCallback(ngtcp2_conn* conn, int64_t stream_id,
                                             uint64_t offset, uint64_t datalen,
                                             void* user_data, void* stream_user_data);

    //! Stream closed
    DLLLOCAL static int streamCloseCallback(ngtcp2_conn* conn, uint32_t flags,
                                   int64_t stream_id, uint64_t app_error_code,
                                   void* user_data, void* stream_user_data);

    //! The peer sent RESET_STREAM: it abandoned its send side of the stream
    /** Forwards the abort to the HTTP/3 layer (RFC 9114 §4.1.2 requires the
        HTTP/3 stream to be abandoned when its QUIC stream is reset) and records
        the reset so the owner of the stream can be told.  Without this callback
        registered, ngtcp2 has nowhere to report a peer reset and the stream's
        death is invisible until the whole QUIC session closes.
    */
    DLLLOCAL static int streamResetCallback(ngtcp2_conn* conn, int64_t stream_id,
                                   uint64_t final_size, uint64_t app_error_code,
                                   void* user_data, void* stream_user_data);

    //! A stream was opened by the peer
    /** Records a request stream the peer opened, for isClosedStreamLocked()
    */
    DLLLOCAL static int streamOpenCallback(ngtcp2_conn* conn, int64_t stream_id, void* user_data);

    //! Records a client-initiated bidirectional stream that ngtcp2 has opened; must be called with mtx_ held
    DLLLOCAL void noteBidiStreamOpenLocked(int64_t stream_id) {
        if ((stream_id & 3) == 0) {
            open_bidi_streams_.emplace(stream_id, false);
            if (stream_id > max_bidi_stream_id_) {
                max_bidi_stream_id_ = stream_id;
            }
        }
    }

    //! Lets the client open one more request stream (server); must be called with mtx_ held
    DLLLOCAL void creditBidiStreamLocked();

    //! Records that the dispatch of a request has returned, or that it is not dispatched (server)
    /** Must be called with mtx_ held

        @return true if the client got the credit for another stream, which the I/O thread must send
    */
    DLLLOCAL bool endRequestDispatchLocked(int64_t stream_id);

    //! Records a new request stream of a client whose application releases its streams; must be called with mtx_ held
    DLLLOCAL void noteApplicationStreamLocked(int64_t stream_id) {
        if (application_releases_streams_) {
            application_streams_.insert(stream_id);
        }
    }

    //! Returns true if a received datagram's stream can take it; must be called with mtx_ held
    /** False if this side has ended or cancelled the stream, or it is closed, or its ID is one that the connection
        cannot have now; true for a stream that a client may open but whose first packet has not arrived (RFC 9297
        section 2.1)

        @param stream_id the stream ID of the datagram
        @param queued true if a Queue is registered for the stream's datagrams; it matters only on a client, where a
        registered Queue gets every datagram for a stream that has been opened.  On a server a registered Queue gets
        nothing more once the application is done with the stream, as that is not told apart from a cancel
        (released_open_streams_)
    */
    DLLLOCAL bool canTakeDatagramLocked(int64_t stream_id, bool queued) const;

    //! Records that this side cancelled a request that is not a tunnel; must be called with mtx_ held
    /** No more datagrams are taken for it, and a Queue registered for them from now on gets the end at once.  If memory
        runs out, they are taken until its stream closes or its dispatch returns
    */
    DLLLOCAL void noteCancelledRequestLocked(int64_t stream_id) {
        if (open_bidi_streams_.count(stream_id)) {
            try {
                cancelled_requests_.insert(stream_id);
            } catch (const std::bad_alloc&) {
            }
        }
    }

    //! Drops the datagrams kept for a stream (@ref datagram_queues_)
    DLLLOCAL void dropDatagrams(int64_t stream_id);

    //! Returns true if a WebSocket connection can still use the stream of this record (hasHandlerStreams())
    /** The session holds one reference, and the stream context of the connection another; called with mtx_ held
    */
    DLLLOCAL static bool isCloseRecordInUse(const WebSocketCloseRecordRef& rec) {
        return !rec->is_unique() && !rec->isHandlerDone();
    }

    //! Releases the record of the close frame of a released stream (@ref ws_close_records_); mtx_ held
    /** A record in use stays, as it also keeps a closed session for its connection (hasHandlerStreams(), qore#9740): it
        goes when the connection ends its stream (noteHandlerDone()).  If the connection is destroyed without that, it
        goes when a later stream with a record is released, so the number is bounded by the streams that the session
        may have open, the connections in use and the connections that ended since the last release.
    */
    DLLLOCAL void releaseCloseRecordLocked(int64_t stream_id);

    //! Removes the registration of a Queue for a stream's datagrams, if any, without a sentinel
    /** @return the Queue with the reference of the registration, to be released without the locks, or nullptr
    */
    DLLLOCAL Queue* takeDatagramRegistration(int64_t stream_id);

    //! The unread datagrams of this session in a Queue, for all the streams that it is or was registered for
    /** Kept when the last registration of the Queue ends, until the Queue is read or deleted, so that its datagrams
        still count for the connection.  It holds no reference to the Queue, so that it does not keep the datagrams
        alive on a connection that is idle: the watch tells whether the Queue still exists.
    */
    struct DatagramQueue {
        Queue* queue = nullptr;      //!< not referenced: valid while registered or while the watch says so
        std::shared_ptr<QuicDatagramQueueWatch> watch;
        size_t registrations = 0;    //!< the streams that the Queue is registered for
        std::deque<uint32_t> sizes;  //!< the sizes of the values pushed here that can be unread, in order
        size_t bytes = 0;            //!< the sum of @ref sizes
    };

    //! The registration of a Queue for the datagrams of a stream
    struct DatagramRegistration {
        Queue* queue = nullptr;      //!< owns a reference
        DatagramQueue* dq = nullptr; //!< the entry of @ref datagram_queue_info_
    };

    //! Puts a datagram in a registered Queue, or drops it if a limit is reached; never blocks
    /** For the limits, see @ref registerDatagramQueue().  Must be called with datagram_mutex_ held.

        @return false if the datagram was dropped for a limit
    */
    DLLLOCAL bool pushDatagram(DatagramQueue& dq, const uint8_t* data, size_t len);

    //! Forgets the datagrams that the consumer has taken from a registered Queue
    /** A Queue is read in order, so it holds at most as many of the last datagrams pushed as it has entries; entries
        pushed by others make the count too high.  A consumer that takes from the back of the Queue can make it wrong by
        the difference of the sizes.  Must be called with datagram_mutex_ held.
    */
    DLLLOCAL void updateDatagramQueue(DatagramQueue& dq);

    //! Updates all Queues that are or were registered, and forgets those that need not be counted any more
    /** Must be called with datagram_mutex_ held
    */
    DLLLOCAL void updateDatagramQueues();

    //! Forgets a Queue that is not registered any more; must be called with datagram_mutex_ held
    DLLLOCAL std::unordered_map<Queue*, DatagramQueue>::iterator forgetDatagramQueue(
        std::unordered_map<Queue*, DatagramQueue>::iterator it);

    //! Returns true if the unread datagrams of the connection leave no room for another one
    /** Must be called with datagram_mutex_ held

        @param len the bytes of the other datagram
    */
    DLLLOCAL bool connectionDatagramsFull(size_t len);

    //! Ends the registration of a Queue for a stream's datagrams; must be called with datagram_mutex_ held
    /** The caller removes it from @ref datagram_qqueues_ or replaces it

        @return the Queue with the reference of the registration, to be released without the lock
    */
    DLLLOCAL Queue* endDatagramRegistration(const DatagramRegistration& r);

    //! Pushes the end to the Queue registered for a stream's datagrams, if any, and releases the registration
    /** If memory runs out, the registration is released without the end

        @param stream_id the HTTP/3 stream ID
        @param ended takes the Queue
    */
    DLLLOCAL void endDatagramQueue(int64_t stream_id, EndedQuicConsumer& ended);

    //! Pushes the end to a datagram Queue, whatever its size, as nothing may wait for room
    /** Must be called with datagram_mutex_ held; never throws: without memory for it, there is no end
    */
    DLLLOCAL static void pushDatagramEnd(DatagramQueue& dq) noexcept;

    //! Counts datagrams dropped for a limit and logs the first drop of the connection
    DLLLOCAL void noteDatagramsDropped(int64_t stream_id, size_t count);

    //! Returns true if ngtcp2 has closed a client-initiated bidirectional stream; must be called with mtx_ held
    /** See @ref open_bidi_streams_
    */
    DLLLOCAL bool isClosedStreamLocked(int64_t stream_id) const {
        return (stream_id & 3) == 0 && stream_id >= 0 && stream_id <= max_bidi_stream_id_
            && !open_bidi_streams_.count(stream_id);
    }

    //! Describes how a stream that isClosedStreamLocked() reports closed came to close, for a message
    /** The peer's reset is known while its record is kept (until the application releases the stream, see
        releaseStream()).  Must be called with mtx_ held.
    */
    DLLLOCAL std::string describeClosedStreamLocked(int64_t stream_id) const;

    //! The peer sent STOP_SENDING: it stopped reading the stream (ngtcp2 1.24 and later)
    /** Called when the frame arrives, before the frames that follow it are processed, so a sender sees the stop
        before the response that the peer sent after it.  ngtcp2 answers the frame itself by resetting this side's
        send stream with the peer's error code; until this callback was registered, the stop was recorded only when
        the stream closed, which needs the peer's acknowledgment of that RESET_STREAM, so a response could be read
        whole while a send still went out unreported.  See @ref recordPeerStopSending().
    */
    //! a stateless reset that ends a client connection (qore#6931): its close reason is then StatelessReset
    DLLLOCAL static int recvStatelessResetCallback(ngtcp2_conn* conn, const ngtcp2_pkt_stateless_reset* sr,
        void* user_data);

    DLLLOCAL static int recvStopSendingCallback(ngtcp2_conn* conn, int64_t stream_id, uint64_t app_error_code,
                                   void* user_data, void* stream_user_data);

    //! Records that the peer stopped reading a stream
    /** With an error code other than H3_NO_ERROR, the peer aborted the stream: recorded as a reset with
        @ref recordPeerStreamReset(), so a send raises \c QUIC-STREAM-RESET.  With H3_NO_ERROR, the peer only needs
        nothing more on the stream, as a server that sends its complete response before the request is complete
        (RFC 9114 section 4.1.2): the stream is closed for sending, so a send raises \c QUIC-STREAM-CLOSED and an
        empty half-close is a no-op, and the response on the stream is intact.

        @param stream_id the QUIC stream ID
        @param app_error_code the application error code of the STOP_SENDING frame
    */
    DLLLOCAL void recordPeerStopSending(int64_t stream_id, uint64_t app_error_code);

    //! Records a peer-initiated stream abort and marks the stream closed
    /** Shared by the QUIC-transport (@ref streamResetCallback(), @ref recvStopSendingCallback(),
        @ref streamCloseCallback()) and HTTP/3-layer (@ref h3StopSendingCallback(),
        @ref h3ResetStreamCallback()) report paths.  RESET_STREAM and STOP_SENDING
        routinely arrive together for the same stream, and nghttp3 then asks us to
        mirror them, so the one-shot report in @ref pending_peer_reset_reports_ is
        emitted only the first time.

        @param stream_id the QUIC stream ID
        @param app_error_code the application error code the peer sent
    */
    DLLLOCAL void recordPeerStreamReset(int64_t stream_id, uint64_t app_error_code);


    //! Handshake completed
    DLLLOCAL static int handshakeCompletedCallback(ngtcp2_conn* conn, void* user_data);

    //! Extend max local bidi streams (client)
    DLLLOCAL static int extendMaxLocalStreamsBidiCallback(ngtcp2_conn* conn,
                                                  uint64_t max_streams,
                                                  void* user_data);

    //! Extend max remote bidi streams (server)
    DLLLOCAL static int extendMaxRemoteStreamsBidiCallback(ngtcp2_conn* conn,
                                                   uint64_t max_streams,
                                                   void* user_data);

    //! Extend max stream data
    DLLLOCAL static int extendMaxStreamDataCallback(ngtcp2_conn* conn,
                                            int64_t stream_id,
                                            uint64_t max_data,
                                            void* user_data, void* stream_user_data);

    //! Receive TX key (for HTTP/3 uni stream binding and 0-RTT detection)
    DLLLOCAL static int recvTxKeyCallback(ngtcp2_conn* conn,
                                 ngtcp2_encryption_level level,
                                 void* user_data);

    //! TLS new session ticket callback (for caching 0-RTT session tickets)
    DLLLOCAL static int newSessionTicketCallback(SSL* ssl, SSL_SESSION* session);

    //! Records the error of the certificate that a verify callback refuses (qore#10219)
    /** @param x509_ctx the store context of the callback, with the error set
        @param desc the reason for the exception of the handshake
    */
    DLLLOCAL void recordVerifyError(X509_STORE_CTX* x509_ctx, const char* desc);

    //! Verify callback of a client or server that verifies the certificate of the peer
    /** Records why the certificate failed verification in @ref verify_error_, as the verify callback of a TLS
        connection over TCP does, so that the error raised for the refused handshake describes it; the result of the
        verification is not changed.  Called by OpenSSL: no C++ exception propagates from it.
    */
    DLLLOCAL static int peerVerifyCallback(int preverify_ok, X509_STORE_CTX* x509_ctx);

    //! Verify callback of a client whose expected host name OpenSSL refused (qore#9190)
    /** Refuses every certificate, so that the handshake fails closed instead of accepting a certificate that was not
        checked against the host connected to; records the reason in @ref verify_error_.  Called by OpenSSL: no C++
        exception propagates from it.
    */
    DLLLOCAL static int rejectHostSetupVerifyCallback(int preverify_ok, X509_STORE_CTX* x509_ctx);

    //! The certificate verification callback of a client with a pinned certificate (qore#8723)
    /** Replaces the verification of the certificate chain and of the host name: the server is accepted if and only
        if its leaf certificate is the pinned certificate (see q_ssl_check_pinned_cert()); records the reason of a
        refusal in verify_error_.  Called by OpenSSL: no C++ exception propagates from it.

        @param arg the QuicSession
    */
    DLLLOCAL static int pinnedCertVerifyCallback(X509_STORE_CTX* x509_ctx, void* arg);

    //! TLS early data rejected callback (for 0-RTT rejection handling)
    DLLLOCAL static int earlyDataRejectedCallback(ngtcp2_conn* conn, void* user_data);

    //! Path validation result callback (SUCCESS/FAILURE/ABORTED)
    /** On SUCCESS: updates stored addresses via updateRemoteAddr()/updateLocalAddr().
        On FAILURE/ABORTED: logs a diagnostic message.
    */
    DLLLOCAL static int pathValidationCallback(ngtcp2_conn* conn,
                                               uint32_t flags,
                                               const ngtcp2_path* path,
                                               const ngtcp2_path* old_path,
                                               ngtcp2_path_validation_result res,
                                               void* user_data);

    //! Path validation started callback (logging only)
    DLLLOCAL static int beginPathValidationCallback(ngtcp2_conn* conn,
                                                    uint32_t flags,
                                                    const ngtcp2_path* path,
                                                    const ngtcp2_path* fallback_path,
                                                    void* user_data);

    //! Connection ID removal callback (unregisters retired CID from dispatcher)
    DLLLOCAL static int removeConnectionIdCallback(ngtcp2_conn* conn,
                                                   const ngtcp2_cid* cid,
                                                   void* user_data);

    //! DCID status callback (logging only: activate/deactivate lifecycle)
    DLLLOCAL static int dcidStatusCallback(ngtcp2_conn* conn,
                                           ngtcp2_connection_id_status_type type,
                                           uint64_t seq,
                                           const ngtcp2_cid* cid,
                                           const uint8_t* token,
                                           void* user_data);

    // --- nghttp3 static callbacks ---

    //! HTTP/3 begin headers
    DLLLOCAL static int h3BeginHeadersCallback(nghttp3_conn* conn, int64_t stream_id,
                                      void* conn_user_data, void* stream_user_data);

    //! HTTP/3 receive trailer field
    DLLLOCAL static int h3RecvTrailerCallback(nghttp3_conn* conn, int64_t stream_id,
                                    int32_t token, nghttp3_rcbuf* name,
                                    nghttp3_rcbuf* value, uint8_t flags,
                                    void* conn_user_data, void* stream_user_data);

    //! HTTP/3 receive header
    DLLLOCAL static bool h3CheckHeaderListSize(QuicSession* session, QuicStreamInfo& stream, int64_t stream_id,
            size_t name_len, size_t value_len);
    DLLLOCAL static int h3RecvHeaderCallback(nghttp3_conn* conn, int64_t stream_id,
                                    int32_t token, nghttp3_rcbuf* name,
                                    nghttp3_rcbuf* value, uint8_t flags,
                                    void* conn_user_data, void* stream_user_data);

    //! HTTP/3 end headers
    DLLLOCAL static int h3EndHeadersCallback(nghttp3_conn* conn, int64_t stream_id,
                                    int fin, void* conn_user_data,
                                    void* stream_user_data);

    //! HTTP/3 receive data
    DLLLOCAL static int h3RecvDataCallback(nghttp3_conn* conn, int64_t stream_id,
                                  const uint8_t* data, size_t datalen,
                                  void* conn_user_data, void* stream_user_data);

    //! HTTP/3 end stream
    DLLLOCAL static int h3EndStreamCallback(nghttp3_conn* conn, int64_t stream_id,
                                   void* conn_user_data, void* stream_user_data);

    //! HTTP/3 deferred consume
    DLLLOCAL static int h3DeferredConsumeCallback(nghttp3_conn* conn, int64_t stream_id,
                                         size_t consumed, void* conn_user_data,
                                         void* stream_user_data);

    //! HTTP/3 stop sending
    DLLLOCAL static int h3StopSendingCallback(nghttp3_conn* conn, int64_t stream_id,
                                     uint64_t app_error_code,
                                     void* conn_user_data, void* stream_user_data);

    //! HTTP/3 reset stream
    DLLLOCAL static int h3ResetStreamCallback(nghttp3_conn* conn, int64_t stream_id,
                                     uint64_t app_error_code,
                                     void* conn_user_data, void* stream_user_data);

    //! HTTP/3 data reader callback for body data
    DLLLOCAL static nghttp3_ssize h3ReadDataCallback(nghttp3_conn* conn, int64_t stream_id,
                                            nghttp3_vec* vec, size_t veccnt,
                                            uint32_t* pflags,
                                            void* conn_user_data,
                                            void* stream_user_data);

    //! HTTP/3 acked stream data callback
    DLLLOCAL static int h3AckedStreamDataCallback(nghttp3_conn* conn, int64_t stream_id,
                                         uint64_t datalen, void* conn_user_data,
                                         void* stream_user_data);

    //! HTTP/3 SETTINGS received callback — detects enable_connect_protocol
#if NGHTTP3_VERSION_NUM >= 0x010e00  // v1.14.0+: recv_settings2 with nghttp3_proto_settings
    DLLLOCAL static int h3RecvSettings2Callback(nghttp3_conn* conn,
                                                const nghttp3_proto_settings* settings,
                                                void* conn_user_data);
#else
    DLLLOCAL static int h3RecvSettingsCallback(nghttp3_conn* conn,
                                               const nghttp3_settings* settings,
                                               void* conn_user_data);
#endif

    //! QUIC DATAGRAM received callback (RFC 9221)
    /** Routes incoming datagrams to per-stream queues using quarter-stream-ID.
    */
    DLLLOCAL static int recvDatagramCallback(ngtcp2_conn* conn, uint32_t flags,
                                             const uint8_t* data, size_t datalen,
                                             void* user_data);

    //! HTTP/3 shutdown (GOAWAY) callback — invoked when remote sends GOAWAY
    DLLLOCAL static int h3ShutdownCallback(nghttp3_conn* conn, int64_t id,
                                           void* conn_user_data);

    // --- Member data ---

    //! Unique session ID (monotonically increasing)
    static std::atomic<int64_t> next_session_id_;
    int64_t session_id_ = 0;                         //!< unique session ID
    //! The fork generation of the process that made the session (see qore_fork_get_generation())
    const unsigned fork_generation_ = qore_fork_get_generation();

    ngtcp2_conn* conn_ = nullptr;                   //!< ngtcp2 connection handle
    nghttp3_conn* h3_conn_ = nullptr;               //!< nghttp3 HTTP/3 connection handle
    ngtcp2_crypto_ossl_ctx* ossl_ctx_ = nullptr;    //!< ngtcp2 OpenSSL context wrapper
    SSL_CTX* ssl_ctx_ = nullptr;                    //!< OpenSSL context (always ref-counted; freed in destructor)
    SSL* ssl_ = nullptr;                            //!< OpenSSL connection
    ngtcp2_crypto_conn_ref conn_ref_{};              //!< TLS<->ngtcp2 connection reference
    qore_socket_private* sock_ = nullptr;           //!< associated socket
    //! the fast context (routes and extra headers) of the listening socket, taken when a server session is created (the
    //! socket pointer above is cleared after initialization); it is shared with the socket, so routes set later apply
    std::shared_ptr<HttpFastContext> fast_ctx_;
    bool is_server_ = false;                        //!< true if server-side session
    //! True once ngtcp2 asked a server to drop this connection (NGTCP2_ERR_RETRY / NGTCP2_ERR_DROP_CONN)
    /** Set when the first client Initial does not start the ClientHello (the client's first
        datagram was lost or reordered).  The connection is dropped without CONNECTION_CLOSE, reports
        itself closed, and processes no further packets, so the client's retransmitted Initial is
        accepted as a new connection.
    */
    std::atomic<bool> dropped_{false};
    //! True after ngtcp2 returned a fatal error (ngtcp2_err_is_fatal()) on this session (qore#8355).
    /** Distinct from @ref dropped_ (which is strictly server RETRY/DROP_CONN without CONNECTION_CLOSE):
        a fatal error marks the session closed immediately and stops further packet reads while still
        allowing writeConnectionClose() to attempt sending CONNECTION_CLOSE(INTERNAL_ERROR).
    */
    std::atomic<bool> fatal_error_{false};
    //! Local connection close error recorded on terminal ngtcp2 errors (protected by mtx_; qore#8355)
    ngtcp2_ccerr local_ccerr_;
    bool has_local_ccerr_ = false;
    //! True when ngtcp2 asked for a Retry (NGTCP2_ERR_RETRY) on the dropped connection
    std::atomic<bool> retry_requested_{false};
    //! When the last packet was received (timestamp()); reported when an unanswered request is cancelled
    uint64_t last_rx_ts_ = 0;
    //! When a packet was last produced for sending (timestamp())
    uint64_t last_tx_ts_ = 0;
    //! When the I/O thread last ran timers and writes for the connection (timestamp())
    uint64_t last_write_attempt_ts_ = 0;
    //! Client stall trace: the last ngtcp2 log lines of the connection (see QORE_QUIC_STALL_TRACE)
    /** Empty unless the QORE_QUIC_STALL_TRACE environment variable gives a positive line count when the
        connection is created; then ngtcp2's frame log is kept in this ring, under mtx_, and logged with the
        unanswered-request diagnostic.
    */
    std::vector<std::string> trace_ring_;
    //! Next write position in @ref trace_ring_
    size_t trace_pos_ = 0;
    //! Number of lines written to @ref trace_ring_ so far
    uint64_t trace_count_ = 0;
    ngtcp2_duration local_idle_timeout_ns_ = QUIC_IDLE_TIMEOUT_NS; //!< advertised idle timeout for this session
    //! the peer response timeout (see setPeerResponseTimeout()); mtx_ must be held to access it
    uint64_t peer_response_timeout_ns_ = 0;
    //! the submission times of the requests that the peer has not shown to have received, by stream ID (in the order
    //! of their submission, as a client opens its streams in order); mtx_ must be held to access it (see
    //! setPeerResponseTimeout())
    std::map<int64_t, ngtcp2_tstamp> peer_response_waits_;
    //! set when the connection was closed because the peer did not respond (see setPeerResponseTimeout())
    std::atomic<bool> peer_unresponsive_{false};
    //! set when the server reset the client connection with a stateless reset (qore#6931)
    std::atomic<bool> stateless_reset_received_{false};
    int64_t max_request_body_size_ = 0;             //!< maximum request body size (0 = unlimited); consistent with Http2Session
    //! Maximum size of a client response body received into memory; <= 0 = no limit
    // atomic: set from the thread that polls the session while it can be read by callbacks
    std::atomic<int64_t> max_response_body_size_{0};
    //! Maximum size of the header list of a received header block (qore#6867)
    // the default is that of QORE_MAX_HEADER_SIZE; the session is given the limit of its socket when it is created
    std::atomic<size_t> max_header_list_size_{65536};

    //! Server CID for this session (used for CID-based routing)
    ngtcp2_cid scid_{};

    //! Dispatcher for CID-based packet routing (server only, may be nullptr)
    QoreDatagramDispatcher* dispatcher_ = nullptr;
    //! Client's original DCID registered with dispatcher during handshake;
    //! must be explicitly unregistered since ngtcp2_conn_get_scid() may not
    //! include it after ngtcp2 retires it post-handshake
    std::string odcid_registered_;
    std::atomic<bool> handshake_completed_{false};   //!< true when handshake completes
    std::atomic<bool> pending_write_{false};         //!< true when data queued for writing
#ifdef DEBUG
    //! test hook: withhold outbound packets until this timestamp (0 = disabled)
    /** Set by submitConnectResponse() when \c QORE_QUIC_DEFER_CONNECT_RESPONSE_MS is in the
        environment, and cleared by the first sendStreamData() on the tunnel.  It makes the
        extended-CONNECT response and the first tunnel bytes leave in one write cycle — and
        therefore reach the peer in one datagram — so a regression test can deterministically
        drive the coalesced headers+body delivery path that a loaded machine hits by chance.
    */
    ngtcp2_tstamp connect_response_hold_until_ = 0;
#endif
    std::atomic<bool> has_completed_streams_{false};  //!< true when completed streams are queued (lock-free check)
    //! Number of streams currently dispatched to handler threads.
    /** Incremented when a stream's @c dispatched flag transitions to true
        (takeHeadersReadyStreamCopy / the CONNECT-tunnel path in
        h3EndHeadersCallback); decremented when a dispatched stream is
        erased from @c streams_ via cleanupStream / resetStream / cancelStream
        / takeCompletedStream.  See @ref hasDispatchedStreams() for why this
        matters for server-side session lifecycle.
    */
    std::atomic<int> dispatched_stream_count_{0};
    //! The streams that the I/O thread cancelled while their dispatch ran; protected by @ref mtx_ (qore#9740)
    /** See hasHandlerStreams().  An ID is added only while the dispatch of its stream runs, and cleanupStream()
        removes it when the dispatch returns, so there are never more than there are running dispatches.
    */
    std::unordered_set<int64_t> engine_cancelled_streams_;
#ifdef DEBUG
    //! true once the session was removed because it was closed and no handler used it (see the destructor; qore#9740)
    bool dbg_reaped_ = false;
#endif
    //! True while the response headers of client streams are recorded for event reporting
    bool record_response_header_events_{false};

    //! The response headers recorded and not yet taken; see takeResponseHeaderEvents()
    std::vector<QuicResponseHeaderEvent> pending_header_events_;

    struct ClientSendSnapshot {
        int64_t tx_bytes = 0;
        int64_t rx_bytes = 0;
        bool fin_written = false;
        int64_t fin_written_us = 0;
    };
    bool track_client_send_progress_{false};
    std::unordered_map<int64_t, ClientSendSnapshot> client_send_snapshots_;

    //! Saves a client stream's wire-written send and received byte progress before erasing it from streams_; caller holds mtx_
    DLLLOCAL void saveClientSendSnapshotLocked(const QuicStreamInfo& stream) {
        if (!is_server_ && track_client_send_progress_ && !stream.send_progress_consumed) {
            int64_t rx = stream.getClientRecvBytes();
            if (stream.tx_bytes > 0 || stream.fin_written || rx > 0) {
                client_send_snapshots_[stream.stream_id] = {
                    static_cast<int64_t>(stream.tx_bytes),
                    rx,
                    stream.fin_written,
                    stream.fin_written_us,
                };
            }
        }
    }

    bool headers_only_mode_{false};                  //!< when true, markStreamComplete() keeps undispatched headers-complete streams in map
    std::atomic<bool> attempting_0rtt_{false};          //!< true when attempting 0-RTT connection
    std::atomic<bool> early_data_rejected_{false};    //!< true when 0-RTT early data was rejected by server
    std::atomic<bool> early_data_ready_{false};       //!< true when 0-RTT TX key installed (can send early data)
    //! true once submitDrainNotice() submitted the notice; protected by mtx_
    bool drain_notice_sent_ = false;
    std::atomic<bool> goaway_sent_{false};           //!< true when final GOAWAY (submitShutdown) has been queued; false during notice-only phase
    std::atomic<bool> closed_{false};                //!< true when session is being torn down (abort); wakes blocked handlers
    HttpConnectionSlot connection_slot_;             //!< RAII connection limit slot for server sessions
    //! Makes the test of closed_ and the store in setConnectionSlot() one step for a thread that closes the session
    /** A leaf lock: only the counters of the limit are changed under it
    */
    mutable std::mutex connection_slot_mtx_;
    //! True when ngtcp2 reported NGTCP2_ERR_IDLE_CLOSE from handleExpiryLocked.
    /** ngtcp2_conn_handle_expiry() returns NGTCP2_ERR_IDLE_CLOSE without transitioning
        conn->state to CLOSING/DRAINING (see ngtcp2_conn.c:11221) — so
        ngtcp2_conn_in_{closing,draining}_period() both keep returning false.  Without
        a separate flag, isClosed() would keep returning false after idle timeout,
        and the H3 client poll op would never transition to QCS::CLOSED, leaking
        the UDP socket.  isClosed() also consults this flag so all existing callers
        (including SocketQuicClientPollOperation's post-recv close check) correctly
        react to silent idle closes. RFC 9000 Section 10.1: idle timeout is a silent
        close — no CONNECTION_CLOSE frame is sent.
    */
    std::atomic<bool> idle_closed_{false};
    //! Set by the first call of endReads()
    std::atomic<bool> reads_ended_{false};
    //! Keepalive grace deadline after the last stream completes; 0 = no cooldown active.
    /** Mirrors curl's `cf_ngtcp2_setup_keep_alive` policy ("disable keepalive when
        no streams pending") plus a defensive cooldown window.  When @c streams_
        transitions from non-empty to empty we set this to
        @c now + (peer_max_idle * 2/3).  @ref updateKeepAliveLocked() then keeps
        PINGing until this deadline so a new request submitted shortly after the
        last response (the common pool-reuse pattern) does not race the peer's
        idle-close timer.  Re-evaluated from @ref handleExpiryLocked so PINGs are
        actually disabled when the cooldown expires without a new stream —
        preventing the "PING forever" leak the curl pattern tries to avoid.
        Caller must hold @c mtx_.
    */
    ngtcp2_tstamp keepalive_cooldown_until_{0};
    std::atomic<bool> goaway_received_{false};       //!< true when GOAWAY received from peer
    std::atomic<bool> path_migrated_{false};         //!< set by pathValidationCallback on SUCCESS; cleared by clearPathMigrated()
    //! Address change generation counter — incremented each time remote_addr_ is updated.
    /** NOTE: this is a "change generation", NOT a "migration count".  A single
        connection migration can trigger 2-3 increments: once from initiateMigration(),
        once from updateAddrsFromCurrentPathLocked() (the current path), and/or once from
        pathValidationCallback().  This is harmless — the counter's purpose is stale
        address detection, not counting logical migration events.  Consumers must not
        assume a 1:1 mapping between increments and migration operations.
    */
    std::atomic<uint64_t> migration_gen_{0};

    //! A connection ID of a client (its SCID) that the server can hold (qore#7847)
    struct ClientCid {
        std::string cid;
        //! true once the server has used it as the destination of a packet that the client received
        bool used = false;
        //! true if the server took it for the path of a migration that the client received nothing on
        bool taken = false;
    };
    //! A client's connection IDs from its first one and those it issued until ngtcp2 removes them; protected by mtx_
    /** See serverSpareClientCidsLocked(); a client only
    */
    std::vector<ClientCid> client_cids_;
    //! the migrations that the client made since it last received a packet with a connection ID that the server had
    //! not used before: each can take a connection ID of the client at the server; protected by mtx_
    uint64_t client_migrations_pending_ = 0;
    //! true while initiateMigration() runs ngtcp2_conn_initiate_immediate_migration(): a path validation aborted then
    //! is that of a path that a migration left; protected by mtx_
    bool in_initiate_migration_ = false;
    //! the local address of the client's last migration: the path that a failed path validation must be for to
    //! release the migration's count (see pathValidationCallback()); protected by mtx_
    struct sockaddr_storage last_migration_local_ = {};
    socklen_t last_migration_local_len_ = 0;
#ifdef DEBUG
    //! the datagrams that the client sends are dropped until its next migration (see
    //! qore_quic_test_client_dead_next_migration())
    std::atomic<bool> test_dead_path_{false};
#endif
    int64_t goaway_max_stream_id_{-1};               //!< max stream ID from received GOAWAY; protected by mtx_
    std::string host_;                               //!< server hostname for :authority fallback
    //! why the certificate of the peer failed verification (see peerVerifyCallback()); protected by mtx_
    /** written by OpenSSL's certificate verification, which runs in ngtcp2_conn_read_pkt() under mtx_ */
    std::string verify_error_;
    //! the error with which a verify callback refused the certificate; X509_V_OK = none; protected by mtx_
    long verify_error_code_ = X509_V_OK;
    //! the depth of verify_error_code_ in the certificate chain: 0 = the certificate of the peer; protected by mtx_
    int verify_error_depth_ = 0;
    //! the DER bytes of the certificate pinned for this client connection; empty = no pin (qore#8723)
    /** copied from the socket when the TLS context is set up, and read by pinnedCertVerifyCallback() */
    std::string pinned_cert_der_;
    //! the key of this client's session tickets in QuicSessionTicketCache: the origin and the trust configuration
    /** a resumed TLS session is not verified again, so a ticket obtained with one trust configuration (for example
        with all certificates accepted) must never be used by a client with another one
    */
    std::string ticket_cache_key_;
    uint16_t port_ = 0;                             //!< server port

    //! Active streams (unordered_map for O(1) lookup vs O(log n) with std::map)
    // keyed by stream ID (std::hash): bounded by the streams that the session may have open (qore#7750)
    StreamMap streams_;

    //! The client-initiated bidirectional (request) streams that ngtcp2 has opened and not closed yet
    /** With @ref max_bidi_stream_id_, tells whether ngtcp2 has closed a request stream (see isClosedStreamLocked())
        without a record per closed stream: stream IDs of a type are opened in increasing order (RFC 9000 section
        2.1), so a stream at or below the highest one opened that is not open any more is closed.  A set of the
        closed streams grew by one entry with every request of a long-lived session; this one is bounded by the
        number of streams in progress.  Protected by mtx_.
    */
    // keyed by stream ID (std::hash): bounded by the streams that the session may have open (qore#7750)
    /** The value is true once the header section of the stream's request has begun: before that, the stream is known to
        ngtcp2 alone, and no request of it is handed over.
    */
    std::unordered_map<int64_t, bool> open_bidi_streams_;

    //! The highest client-initiated bidirectional stream ID that ngtcp2 has opened, or -1; protected by mtx_
    int64_t max_bidi_stream_id_ = -1;

    //! Request streams that the application released (releaseStream()) while ngtcp2 still had them open
    /** A reset by the peer can still arrive for them; their records are released when ngtcp2 closes them
        (streamCloseCallback()).  A subset of @ref open_bidi_streams_, so bounded the same way.  Protected by mtx_.
    */
    // keyed by stream ID (std::hash): bounded by the streams that the session may have open (qore#7750)
    std::unordered_set<int64_t> released_open_streams_;

    //! The streams of requests that this side cancelled (cancelStream()), on a server except those of tunnels
    /** For their datagrams (canTakeDatagramLocked()); a server's cancelled tunnels are in
        @ref cancelled_server_tunnels_, and @ref application_streams_ tells it for a client whose application releases
        its streams.
        Released when ngtcp2 closes the stream (streamCloseCallback()); a subset of @ref open_bidi_streams_, so bounded
        the same way.  Protected by mtx_.
    */
    // keyed by stream ID (std::hash): bounded by the streams that the session may have open (qore#7750)
    std::unordered_set<int64_t> cancelled_requests_;

    //! Client: the request streams that the application has neither released (releaseStream()) nor cancelled
    /** The datagrams of these are taken, also after the stream has closed.  Used only with
        @ref application_releases_streams_; bounded by the streams that the application holds.  Protected by mtx_.
    */
    // keyed by stream ID (std::hash): the IDs of the client's own streams (qore#7750)
    std::unordered_set<int64_t> application_streams_;

    //! Client: see setApplicationReleasesStreams(); protected by mtx_
    bool application_releases_streams_ = false;

    //! Client: see setApplicationReadsNoDatagrams(); protected by mtx_
    bool application_reads_no_datagrams_ = false;

    //! server: the streams whose client the server asked to stop sending (STOP_SENDING with H3_NO_ERROR,
    //! stopReadingStreamLocked())
    /** The client's RESET_STREAM with H3_NO_ERROR that answers it ends the client's half as asked, and is not reported
        as an abandonment of the stream (qore#7786).  Kept beyond the stream's entry in @ref streams_, which the
        server erases when its handler is done with the request (cleanupStream()), before the answer arrives: the
        answer was reported then, and the streaming response on the stream was ended for it (issue #8113).  Released
        when ngtcp2 closes the stream (streamCloseCallback()); a subset of @ref open_bidi_streams_, so bounded the same
        way.  Protected by mtx_.
    */
    // keyed by stream ID (std::hash): bounded by the streams that the session may have open (qore#7750)
    std::unordered_set<int64_t> stop_sending_streams_;

    //! Peer-initiated stream reset info, persisted beyond streams_.erase()
    /** The application error code of the peer's reset of a stream, or H3_NO_ERROR for a STOP_SENDING without an
        error, which only closes the stream for sending (recordPeerStopSending()).  Populated by
        recordPeerStreamReset() and recordPeerStopSending() so that
        @ref QuicSession::sendStreamData() can still surface a typed
        \c QUIC-STREAM-RESET exception after the stream has been erased from
        streams_ by the normal close path.  Protected by mtx_.  An entry is
        removed when the application is done with its stream (releaseStream(),
        cleanupStream(), removeClosedStream()); on a server, that of a reset
        with an error stays until ngtcp2 has closed the stream as well, unless
        this side cancels the stream (cancelStream()).  So a long-lived session
        does not keep one for every stream the peer reset.
    */
    // keyed by stream ID (std::hash): bounded by the streams that the session may have open (qore#7750)
    std::unordered_map<int64_t, uint64_t> peer_reset_streams_;

    //! Stream IDs reset/cancelled by this side via cancelStream() (qore#9829)
    /** Outlives streaming_body_data_ (which streamCloseCallback() erases) so later writes/trailers still report
        QUIC-STREAM-CLOSED even if the peer's answer to our cancel populated peer_reset_streams_; removed in
        releaseStream() and streamCloseCallback() alongside peer_reset_streams_.  Protected by mtx_.
    */
    std::unordered_set<int64_t> locally_cancelled_streams_;

#ifdef DEBUG
    //! see dbgNoteKept()
    std::atomic<bool> dbg_kept_{false};
#endif

    //! Returns true while the dispatch of a stream runs; called with @ref mtx_ held (see hasHandlerStreams())
    DLLLOCAL bool hasRunningDispatchLocked() const;

    //! Stream IDs reset/stop-sent by the peer, awaiting one-shot reporting
    /** Pushed alongside @ref peer_reset_streams_ in recordPeerStreamReset(), on server sessions only; drained by
        @ref takePendingPeerResetReports() so the H3 server poll operation can surface peer resets to the controller
        (persistent-session teardown on multiplexed connections).  Nothing drains the reports of a client session, so
        they are not kept there.  Protected by mtx_.
    */
    std::vector<int64_t> pending_peer_reset_reports_;

    //! A server CONNECT tunnel that this side ended
    struct EndedServerTunnel {
        bool returned = false;   //!< true once the tunnel's dispatch has returned (or none was made)
        bool cancelled = false;  //!< true if both sides were ended (cancelStream()), so that nothing more is sent
    };

    //! The server CONNECT tunnels that this side cancelled or reset
    /** An entry is erased when the stream has closed and the dispatch has returned, so the number is bounded by the
        streams that the session may have open and the running dispatches; the tunnel is released before that, as the
        client need not let the stream close (endServerTunnelLocked()).  Protected by mtx_.
    */
    std::unordered_map<int64_t, EndedServerTunnel> cancelled_server_tunnels_;

    //! The server CONNECT tunnel streams that releaseServerTunnelLocked() released
    /** The stream has closed or was cancelled, and its dispatch has returned, so nothing uses the stream any more: the
        H3 server poll operation releases its registrations of the stream (its Queue, its listener, qore#7802), which it
        otherwise kept until the session closed or, for its Queue, for the life of the listener.  Drained by
        @ref takeReleasedServerTunnels(); bounded by the tunnels released between two polls.  Protected by mtx_.
    */
    std::vector<int64_t> released_server_tunnels_;

    //! Streams whose response transmission result is reported; see watchResponseSend().  Protected by mtx_.
    // keyed by stream ID (std::hash): bounded by the streams that the session may have open (qore#7750)
    std::unordered_set<int64_t> response_send_watches_;

    //! Response transmission results awaiting takeResponseSendResults().  Protected by mtx_.
    std::vector<std::pair<int64_t, bool>> response_send_results_;

    //! True once a session close has been reported via @ref reportCloseIfNew().  Protected by mtx_.
    bool close_reported_ = false;

    //! Queue of completed stream IDs
    std::queue<int64_t> completed_streams_;

    //! Body data for streams being sent (used by data reader callback)
    // keyed by stream ID (std::hash): bounded by the streams that the session may have open (qore#7750)
    std::unordered_map<int64_t, QuicBodyData> body_data_;

    //! Streaming body data for incremental sending (used by data reader callback)
    // keyed by stream ID (std::hash): bounded by the streams that the session may have open (qore#7750)
    std::unordered_map<int64_t, QuicStreamingBodyData> streaming_body_data_;

    //! server: the streams whose response has been submitted, with or without a body, until they close
    /** A second response on a stream would send a second HEADERS frame, a malformed message (RFC 9114 section 4.1),
        so every response submit refuses a stream in this set (qoretechnologies/qore#7212)
    */
    // keyed by stream ID (std::hash): bounded by the streams that the session may have open (qore#7750)
    std::unordered_set<int64_t> responded_streams_;

    //! server: the streams whose streamed response broke its declared length, to be reset after the HTTP/3 layer's
    //! callback that found it (qore#7212)
    std::vector<int64_t> pending_length_resets_;

    //! Resets the streams of pending_length_resets_; the caller holds the lock and is outside of nghttp3's callbacks
    DLLLOCAL void applyLengthResetsLocked();

    //! Records that a streamed response broke its declared length (\a len bytes): the stream is reset after the
    //! callback; the caller holds the lock
    DLLLOCAL void noteLengthErrorLocked(int64_t stream_id, QuicStreamingBodyData& sbd, uint64_t len);

    //! Returns the request method of a server stream, or an empty string; the caller holds the lock
    DLLLOCAL std::string streamMethodLocked(int64_t stream_id) const {
        auto it = streams_.find(stream_id);
        return it == streams_.end() ? std::string() : it->second->method;
    }

    //! Returns true if a response has been submitted on the stream; the caller holds the lock
    DLLLOCAL bool responseSubmittedLocked(int64_t stream_id) const {
        return responded_streams_.count(stream_id) || body_data_.count(stream_id)
            || streaming_body_data_.count(stream_id);
    }

    //! the stream credit deferred until the data is consumed, or on a server until a registration takes it, per stream
    // keyed by stream ID (std::hash): bounded by the streams that the session may have open (qore#7750)
    std::unordered_map<int64_t, size_t> deferred_stream_credit_;
    //! the advance budget of the WebSocket messages in progress of a server's streams; made with the first frame state
    std::shared_ptr<HttpStreamAdvanceBudget> ws_advance_budget_;
    //! set by the queue of a server frame state whose decoding waits, when the handler has taken a message; the I/O
    //! thread then resumes the frame states that wait (resumeConnectStreamFrameStates())
    std::shared_ptr<std::atomic<bool>> ws_resume_ = std::make_shared<std::atomic<bool>>(false);

    //! the number of streams that the session sends and whose values are not known; before the map, which lowers it
    std::atomic<int> unknown_stream_values_{0};

    //! InputStream storage for I/O thread streaming (set by handler, read by I/O thread)
    /** @since %Qore 3.0
    */
    // keyed by stream ID (std::hash): bounded by the streams that the session may have open (qore#7750)
    std::unordered_map<int64_t, StreamInputStreamInfo> stream_input_streams_;
    //! the bytes that the client has acknowledged on all its streams, which never decreases (qore#7280)
    uint64_t conn_acked_total_ = 0;
    //! the minimum send rate of the connection's pumped bodies, across its streams (qore#7280)
    SendRateWindow pump_send_rate_;
    //! the no-progress bound of a pumped body in milliseconds
    int64_t pump_stall_ms_ = 30 * 60 * 1000;
    //! true once the bounds of the response bodies have been set
    bool pump_bound_set_ = false;
    //! true once the connection has a minimum rate: that of its bounds, or the rate that a send of a handler thread
    //! brought; bounds or a check without a rate leave it unset (qore#7280)
    bool pump_rate_set_ = false;
    //! true if the minimum rate of the connection is that of its bounds (its listener's), which covers its bodies and
    //! every send of a handler thread; a rate that a send brought covers only the sends that bring a rate (qore#7280)
    bool pump_rate_bounds_ = false;
    //! the streams whose sends on handler threads wait for the client, which the connection's minimum rate covers
    std::unordered_set<int64_t> send_rate_waiters_;
    //! the streams whose sends on handler threads waited when the connection was found below its minimum rate, and
    //! which have not been told yet
    std::unordered_set<int64_t> send_rate_ended_;
    //! true if the bounds were set by a call that is not a listener's default (qore#7653)
    bool pump_bound_explicit_ = false;
    //! the minimum rate of the listener's default bounds in bytes per second, or 0: a floor for the bounds that are
    //! set for the connection itself (qore#7280)
    int64_t pump_listener_min_rate_ = 0;
    //! the window of the listener's default bounds in milliseconds: bounds that are set for the connection itself
    //! replace the floor only with a higher rate in a window that is not longer (qore#7280)
    int64_t pump_listener_window_ms_ = 0;

    //! A response body that the bounds charge to its client until the client has acknowledged it (qore#7653)
    struct BoundBody {
        //! the size of a buffered body, whose acknowledged bytes are counted in acked; 0 for a pumped or
        //! handler-pushed body, whose progress is tracked in streaming_body_data_
        uint64_t buffered_size = 0;
        uint64_t acked = 0;
        //! the body's acknowledged bytes (for a handler-pushed body: written bytes) when it last made progress, and the time of it on the monotonic
        //! clock in ms (0: not seen waiting yet)
        int64_t bound_acked = -1;
        int64_t bound_progress_ms = 0;
        //! true for direct handler-pushed writes (sendStreamData / SSE / WebSocket / Connect), which are charged only
        //! while they have data that ngtcp2 has not written to the network yet, staged or provided to nghttp3 (not
        //! while their written data awaits ACK; qore#9520); their progress is the data written
        bool handler_pushed = false;
    };
    //! the response bodies charged to their clients by stream ID, registered while the bounds are set; a body is
    //! removed when its client has acknowledged all its data, when its stream is cancelled or closes, and when a bound
    //! ends it (qore#7653)
    std::unordered_map<int64_t, BoundBody> bound_bodies_;

    //! Registers a response body for the bounds if they are set; \a buffered_size is 0 for a pumped or handler-pushed
    //! body (qore#7653, qore#9520)
    DLLLOCAL void addBoundBody(int64_t stream_id, uint64_t buffered_size, bool handler_pushed = false);
    //! Removes a body from the bounds (qore#7653)
    DLLLOCAL void eraseBoundBody(int64_t stream_id);

    //! Records the end of the connection's wait for its client if no body or send waits any more (qorus#1335)
    /** The send rate of the connection is told that the wait has ended, so that the time until the next wait is not
        charged; called with the session's mutex held
    */
    DLLLOCAL void endSendRateWaitIfIdleUnlocked();
    //! Sets has_active_input_streams_ for the pumped and the bounded bodies; called under mtx_
    DLLLOCAL void updateActiveInputStreams();
    //! Returns the bytes of a bounded body that its client has acknowledged
    DLLLOCAL uint64_t getBoundBodyAcked(int64_t stream_id, const BoundBody& b) const;

    //! Checks the bounds of the response bodies; the bodies of a client below them are ended (qore#7280, qore#7653)
    DLLLOCAL void checkInputStreamSendBound();

    //! Sets the minimum rate of the connection if it has none and \a min_rate is positive; the caller holds the lock
    DLLLOCAL void setSendRateUnlocked(int64_t min_rate, int64_t window_ms);

    //! Returns true if a send of a handler thread other than @p except, or a bounded body, waits for the client
    DLLLOCAL bool isConnectionWaitingUnlocked(int64_t except) const;

    //! Updates the connection's minimum rate; the caller holds the lock
    /** When the connection is below the rate while a body waits, every waiting bounded body is added to @p ended,
        for the caller to end, every waiting send of a handler thread is recorded in send_rate_ended_, and a new
        measurement starts

        @param now_ms the time of the update
        @param ended the bounded bodies that a verdict ends; bodies already in it are not added again
        @param leaving a waiting send that ends its wait with this update, or -1: the time until now is charged as
        waiting time for it, and the time from now on only if another body waits

        @return true if the connection was found below the rate
    */
    DLLLOCAL bool updateSendRateUnlocked(int64_t now_ms, std::vector<int64_t>& ended, int64_t leaving = -1);

    //! Ends the bounded bodies that a bound ended: their sources stop, and their streams are cancelled
    DLLLOCAL void endBoundBodiesUnlocked(const std::vector<int64_t>& ended);

    //! Cancels a stream on the decision of the I/O thread, not of its handler, which can still use the stream
    /** Called with @ref mtx_ held.  The session is kept for a handler whose dispatch runs (hasHandlerStreams()), and
        a send that the handler makes afterwards raises QUIC-STREAM-CLOSED (qore#9740).  The errors of the cancel are
        dropped: the stream can be gone already.
    */
    DLLLOCAL void cancelStreamOnIoThreadLocked(int64_t stream_id, uint64_t app_error_code);

    //! Ends the wait of a send of a handler thread whose stream closes; the caller holds the lock
    /** The state of the connection's measurement is recorded without a verdict (which is not reached inside an
        ngtcp2 callback): the low credit of a connection that was below the rate is found by the next check
    */
    DLLLOCAL void endSendRateWaitUnlocked(int64_t stream_id);

    //! Returns true if a bounded body has data that its client has not acknowledged (qore#7653)
    DLLLOCAL bool isBoundBodyWaiting(int64_t stream_id, const BoundBody& b) const;

    //! Atomic flag for lock-free hasActiveStreamInputStreams() checks in the I/O hot path
    std::atomic<bool> has_active_input_streams_{false};

    //! Per-stream receive buffer for extended CONNECT bidirectional tunnel data
    /** Fallback buffer for data that arrives before a Queue is registered.
        Once a Queue is registered via registerConnectStreamQueue(), data bypasses
        this buffer and is pushed directly to the Queue.
        Protected by connect_data_mutex_.
    */
    // keyed by stream ID (std::hash): bounded by the streams that the session may have open (qore#7750)
    std::unordered_map<int64_t, std::vector<uint8_t>> connect_stream_data_;

    //! Appends received data to a stream's extended-CONNECT buffer; called with connect_data_mutex_ held
    DLLLOCAL void appendConnectStreamDataLocked(int64_t stream_id, const uint8_t* data, size_t len);

    //! Takes the data of a stream's extended-CONNECT buffer, which stays empty; called with connect_data_mutex_ held
    DLLLOCAL std::vector<uint8_t> takeConnectStreamDataLocked(int64_t stream_id);

    //! Removes a stream's extended-CONNECT buffer; called with connect_data_mutex_ held
    DLLLOCAL void eraseConnectStreamDataLocked(int64_t stream_id);

    //! Data that a CONNECT stream Queue had no room for (issue #5877)
    struct ConnectQueueData {
        //! the data; null once a queue took it
        SimpleRefHolder<BinaryNode> data;
        //! true if the stream credit of the data is withheld until a queue takes it
        bool withheld;

        DLLLOCAL ConnectQueueData(BinaryNode* d, bool w) : data(d), withheld(w) {
        }
    };

    //! A Queue registered for the data of a CONNECT stream (issue #5877)
    struct ConnectStreamQueue {
        Queue* queue = nullptr;
        //! the data that the queue had no room for, in order
        std::deque<ConnectQueueData> pending;
        //! set when the queue was deleted or set to an error state: the stream's data is discarded
        bool discarding = false;
        //! the room listener, added to the queue when it was first found full
        std::shared_ptr<QoreQueueRoomListener> room;
    };

    //! Per-stream Queue for direct data delivery to CONNECT handlers
    /** When registered, h3RecvDataCallback pushes data directly to the Queue
        instead of buffering in connect_stream_data_.  Eliminates dependency on
        the I/O poll loop for data delivery, making CONNECT tunnel data available
        to the handler immediately when QUIC packets are processed.
        Protected by connect_data_mutex_.
    */
    // keyed by stream ID (std::hash): bounded by the streams that the session may have open (qore#7750)
    std::unordered_map<int64_t, ConnectStreamQueue> connect_stream_queues_;

    //! the I/O identity hash of the socket whose I/O thread serves the session, for the room listeners
    std::string connect_queue_wake_hash_;

    //! set while a CONNECT stream Queue has data waiting for room
    std::atomic<bool> connect_queue_pending_{false};

    //! The results of pushConnectQueueLocked()
    enum class ConnectQueuePush {
        //! the queue took the data
        Pushed,
        //! the data waits for room in the queue
        Pending,
        //! the queue takes no more data, which is discarded
        Discarded,
    };

    //! Pushes data to a CONNECT stream's queue without waiting; called with connect_data_mutex_ held
    /** @param data the data; the reference is taken
        @param withheld true if the stream credit of the data is withheld until the queue takes it
    */
    DLLLOCAL ConnectQueuePush pushConnectQueueLocked(ConnectStreamQueue& e, BinaryNode* data, bool withheld);

    //! Releases a registration's pending data; returns the bytes whose stream credit was withheld; called with
    //! connect_data_mutex_ held
    DLLLOCAL uint64_t releaseConnectQueuePendingLocked(ConnectStreamQueue& e);

    //! Moves a registration's pending data to \a out, in order, unless its queue takes no more data; returns the bytes
    //! whose stream credit was withheld; called with connect_data_mutex_ held
    DLLLOCAL uint64_t takeConnectQueuePendingLocked(ConnectStreamQueue& e, std::deque<ConnectQueueData>& out);

    //! Takes up to @p len bytes of the stream credit deferred for a stream, to be granted by the caller
    /** Called with mtx_ held; returns the bytes taken
    */
    DLLLOCAL size_t takeDeferredStreamCreditLocked(int64_t stream_id, size_t len);

    //! Grants the stream credit of the data that a queue had no room for; called with mtx_ held
    DLLLOCAL void grantConnectQueueCreditLocked(int64_t stream_id, uint64_t credit);

    //! Registers a Queue for a CONNECT stream; returns the I/O identity hash of the socket to wake to send the stream
    //! credit granted, if any (issue #5877)
    DLLLOCAL std::string registerConnectStreamQueueIntern(int64_t stream_id, Queue* queue,
            const std::string& wake_hash);

    //! Registers a frame state for a CONNECT stream; returns the I/O identity hash of the socket to wake to send the
    //! stream credit granted, if any (issue #5877)
    DLLLOCAL std::string registerConnectStreamFrameStateIntern(int64_t stream_id, Queue* msg_queue,
        const std::string& wake_hash);

    //! Ends a registration: removes its room listener, gives its queue to \a ended and releases its pending data;
    //! returns the bytes whose stream credit was withheld; called with connect_data_mutex_ held
    DLLLOCAL uint64_t finishConnectQueueLocked(ConnectStreamQueue& e, EndedQuicConsumer& ended);

    //! Pushes the end of a stream to its queue after its pending data, which is pushed first without a limit, as no
    //! more of the stream's data can arrive; called with connect_data_mutex_ held
    DLLLOCAL void endConnectQueueLocked(ConnectStreamQueue& e, EndedQuicConsumer& ended);

    //! The records of the close frames of the WebSocket streams, created when their frame state is registered and
    //! kept until the application has released the stream and its connection does not use it any more
    //! (getWebSocketCloseRecord(), #6077; releaseCloseRecordLocked()); protected by mtx_
    /** A stream can close before its stream context is created, which then learns from the record that a close frame
        was sent.  On a server the stream is released when its dispatch, which creates the context, has returned
        (releaseServerTunnelLocked()); a connection that has not ended its stream by then keeps the record, and with it
        a closed session (hasHandlerStreams()), until it does.  Unlike an HTTP/2 socket (one connection), the listener
        socket of a QUIC session serves every session, so it does not keep the records of a session that was removed:
        that would keep a record for every WebSocket stream the listener ever served.  A stream context takes its
        record when it is created, right after the stream is dispatched, and a session is removed only after its drain
        period, so a context finds its session unless its handler thread is delayed past that period; it then gets no
        record, and a send fails for the removed session (QUIC-ERROR) instead of with WEBSOCKET-CLOSING-ERROR.  The
        context's reference otherwise outlives the session.
    */
    // an ordered map, as the stream IDs are the peer's (qore#7750)
    std::map<int64_t, WebSocketCloseRecordRef> ws_close_records_;

    //! Per-stream WebSocket frame state for tunnels that want C++ frame parsing
    /** When registered, h3RecvDataCallback feeds the decoded stream bytes
        through the frame state machine (which decodes WebSocket frames,
        reassembles fragments, auto-replies to pings, etc.) rather than pushing
        raw bytes to a Queue.  Only whole WebSocket messages are dispatched to
        the caller via the Queue owned by the frame state.  This mirrors the
        HTTP/1 async WebSocket path and avoids O(N²) Qore-side concatenation
        when large frames arrive in many small transport chunks.
        Protected by connect_data_mutex_.

        If both a Queue (connect_stream_queues_) and a frame state are
        registered for the same stream, the frame state wins.
    */
    // keyed by stream ID (std::hash): bounded by the streams that the session may have open (qore#7750)
    std::unordered_map<int64_t, std::shared_ptr<WebSocketStreamFrameState>>
        connect_stream_frame_states_;

    //! protects connect_stream_data_, connect_stream_queues_, and connect_stream_frame_states_
    mutable std::mutex connect_data_mutex_;

    //! Per-stream incoming datagram queue (RFC 9221/9297)
    /** Keyed by stream_id.  recvDatagramCallback routes datagrams here based on
        the quarter-stream-ID in the datagram payload.
        Protected by datagram_mutex_; bounded by @ref QUIC_MAX_KEPT_DATAGRAMS and
        @ref QUIC_MAX_KEPT_DATAGRAM_BYTES for the connection.
    */
    // keyed by stream ID (std::hash): bounded by the streams that the session may have open (qore#7750)
    std::unordered_map<int64_t, std::deque<std::vector<uint8_t>>> datagram_queues_;
    //! the number of datagrams in @ref datagram_queues_ and their bytes; protected by datagram_mutex_
    size_t kept_datagrams_ = 0;
    size_t kept_datagram_bytes_ = 0;
    //! the received datagrams dropped for a limit; protected by datagram_mutex_
    uint64_t dropped_datagrams_ = 0;

    //! the bidirectional streams that the client may have opened so far (server); protected by mtx_
    int64_t client_bidi_stream_limit_ = QUIC_INITIAL_MAX_STREAMS_BIDI;

    //! the request streams whose dispatch runs (server), with true if the stream has closed; protected by mtx_
    /** The client may open another stream when one has closed and its handler has returned: otherwise a client that
        resets each request at once could have any number of handlers run at the same time.  Bounded by
        @ref QUIC_INITIAL_MAX_STREAMS_BIDI, as a stream with an entry still counts as one of the client's streams.
        Keyed by stream ID (std::hash), as @ref open_bidi_streams_
    */
    std::unordered_map<int64_t, bool> dispatched_requests_;

    //! Per-stream handler-registered Qore Queue for async datagram delivery (RFC 9221/9297)
    /** When an entry exists for a stream_id, @ref recvDatagramCallback pushes the datagram
        payload (as a @ref BinaryNode) to this Queue instead of the internal deque.  Enables
        handler-side @c Queue::get(timeout) waits with no handler-thread syscall.  The Queue
        reference is owned by this session (ref'd on register, deref'd on unregister / session
        teardown / the end of the stream).  Populated and consumed under @ref datagram_mutex_.

        @since %Qore 3.0
    */
    // keyed by stream ID (std::hash): bounded by the streams that the session may have open (qore#7750)
    std::unordered_map<int64_t, DatagramRegistration> datagram_qqueues_;
    //! The unread datagrams in the Queues that are or were registered; protected by datagram_mutex_
    /** An entry without a registration is removed at the latest when a Queue is registered or the connection's limit is
        reached and its Queue has been read or deleted
    */
    std::unordered_map<Queue*, DatagramQueue> datagram_queue_info_;
    //! the sum of the bytes of @ref datagram_queue_info_; protected by datagram_mutex_
    size_t queued_datagram_bytes_ = 0;
    //! see @ref DatagramLimits; protected by datagram_mutex_
    DatagramLimits datagram_limits_;

    mutable std::mutex datagram_mutex_;  //!< protects datagram_queues_, datagram_qqueues_ and datagram_queue_info_

    //! I/O identity hashes of the sockets to wake when controller-backed datagram reads can make progress
    std::mutex datagram_waiters_mtx_;
    std::unordered_map<std::string, size_t> datagram_waiters_;

    DLLLOCAL void notifyDatagramData();
    DLLLOCAL void wakeDatagramWaiters();

    //! Outgoing datagram queue (written by submitDatagram, consumed by writePacketsLocked)
    /** Each entry is a fully framed datagram (quarter-stream-ID + payload).
        Protected by mtx_.  Limited by @ref QUIC_MAX_PENDING_DATAGRAMS and @ref QUIC_MAX_PENDING_DATAGRAM_BYTES, and
        empty once the close of the connection was seen (endDatagrams())
    */
    std::deque<std::pair<uint64_t, std::vector<uint8_t>>> pending_datagrams_;
    //! the sum of the sizes of the entries of @ref pending_datagrams_ and @ref large_datagrams_; protected by mtx_
    size_t pending_datagram_bytes_ = 0;

    //! Removes the first outgoing datagram; the caller holds mtx_
    DLLLOCAL void popPendingDatagramLocked() {
        assert(!pending_datagrams_.empty());
        assert(pending_datagram_bytes_ >= pending_datagrams_.front().second.size());
        pending_datagram_bytes_ -= pending_datagrams_.front().second.size();
        pending_datagrams_.pop_front();
    }

    //! Datagrams that are too large for a packet on the present path; protected by mtx_
    /** At most @ref QUIC_MAX_LARGE_DATAGRAMS; they count for the limits of @ref pending_datagrams_
    */
    std::deque<std::pair<uint64_t, std::vector<uint8_t>>> large_datagrams_;

    //! Returns the largest size of a datagram with its quarter-stream-ID on any path; the caller holds mtx_
    DLLLOCAL size_t getMaxDatagramSizeLocked(const ngtcp2_transport_params& remote_params) const;
    //! Returns true if a datagram of the size, with its quarter-stream-ID, fits into a packet on the present path
    DLLLOCAL bool datagramFitsPathLocked(size_t size) const;
    //! Moves the datagrams that do not fit from the start of @ref pending_datagrams_ to @ref large_datagrams_
    DLLLOCAL void setLargeDatagramsAsideLocked();
    //! Moves the datagrams of @ref large_datagrams_ that fit now back to the start of @ref pending_datagrams_
    DLLLOCAL void restoreLargeDatagramsLocked();

    //! Remote peer settings for extended CONNECT (RFC 9220)
    std::atomic<bool> remote_enable_connect_protocol_{false};
    std::atomic<bool> remote_settings_received_{false};

    //! Protects settings_wait_gen_ for waitForRemoteSettings(); never held while mtx_ is taken
    QoreThreadLock settings_wait_lock_;
    //! Signaled when settings_wait_gen_ changes; waited on with waitWithInterrupt()
    QoreCondition settings_wait_cond_;
    //! Incremented by wakeSettingsWaiters(): the SETTINGS were received or the connection may have been closed
    uint64_t settings_wait_gen_ = 0;
    //! Set by releaseSettingsWaiters(): waitForRemoteSettings() returns SettingsWait::Closed
    std::atomic<bool> settings_wait_released_{false};

#ifdef DEBUG
    //! DEBUG: the peer's SETTINGS held back from this client session (see qore_quic_test_hold_client_settings())
    bool test_settings_held_ = false;
    //! DEBUG: whether the held SETTINGS advertised SETTINGS_ENABLE_CONNECT_PROTOCOL
    bool test_held_enable_connect_ = false;
    //! DEBUG: set by streamCloseCallback on a client session so readPacket/readPacketBatch notifies
    //! ClientStreamClosed after releasing \c mtx_ on every exit
    std::atomic<bool> dbg_stream_closed_{false};
    friend void qore_quic_test_hold_client_settings(bool hold);
    friend int64_t qore_quic_test_idle_close_held_client_sessions();
#endif

    //! Records the peer's HTTP/3 SETTINGS (RFC 9114 section 7.2.4) and wakes the waiters; from the SETTINGS callback
    DLLLOCAL void onRemoteSettings(bool enable_connect_protocol);

    //! Stores the peer's SETTINGS and wakes the threads in waitForRemoteSettings()
    DLLLOCAL void applyRemoteSettings(bool enable_connect_protocol);

    //! Whether a server session advertises SETTINGS_ENABLE_CONNECT_PROTOCOL (RFC 9220); set before setupHttp3()
    bool enable_connect_protocol_ = true;

    //! Raises an exception and returns -1 if an extended CONNECT request (RFC 9220) must not be sent now
    /** A client must not send a request with the :protocol pseudo-header unless the server's SETTINGS advertised
        SETTINGS_ENABLE_CONNECT_PROTOCOL (RFC 9220 section 3, RFC 8441 section 4)
    */
    DLLLOCAL int checkExtendedConnectAllowed(ExceptionSink* xsink) const;

    //! Stream data received before HTTP/3 layer is initialized (buffered for replay)
    struct BufferedStreamData {
        int64_t stream_id;
        std::vector<uint8_t> data;
        bool fin;
    };
    std::vector<BufferedStreamData> pre_h3_buffer_;
    size_t pre_h3_buffer_size_{0};  //!< Running total of buffered bytes (avoids O(n) sum)

    //! Stored local address for path construction
    struct sockaddr_storage local_addr_{};
    socklen_t local_addrlen_ = 0;

    //! Stored remote address for path construction
    struct sockaddr_storage remote_addr_{};
    socklen_t remote_addrlen_ = 0;

    //! Packet buffer for writePackets()
    uint8_t pkt_buf_[QUIC_COMMON_MAX_PKTLEN]{};

    //! Recursive mutex required because ngtcp2/nghttp3 callbacks (e.g.,
    //! h3RecvDataCallback, streamCloseCallback) are invoked synchronously from
    //! readPacket() and writePackets() while mtx_ is already held. These
    //! callbacks call back into QuicSession methods (getOrCreateStream,
    //! markStreamComplete) that also need the lock. A non-recursive mutex
    //! would deadlock.
    //!
    //! What the registration of a Queue that ends under the lock held is released after it (see
    //! QuicSessionMutex::releaseUnlocked())
    mutable QuicSessionMutex mtx_;

    //! the datagrams that a send did not send, which the next processTimerAndWrite() puts first (qore#7414)
    QuicPacketBatch unsent_;
    //! the delay of unsent_ after a send that failed with ENOBUFS
    QuicSendBackoff send_backoff_;
    //! when the sends began to fail without a datagram sent since, or 0 (see noteSendError()); protected by mtx_
    ngtcp2_tstamp send_error_since_ = 0;
    //! the time when each error of a send was logged last; protected by mtx_
    std::map<int, ngtcp2_tstamp> send_errors_logged_;

    //! I/O identity hashes of the sockets to wake when stream drain notifications fire
    std::mutex drain_waiters_mtx_;
    std::unordered_map<std::string, size_t> drain_waiters_;

    DLLLOCAL void wakeStreamDrainWaiters();

    //! I/O identity hashes of the sockets to wake when stream data notifications fire (server headers-only and client
    //! reads; qore#9949)
    /** Signaled by h3RecvDataCallback, markStreamComplete, and peer stream resets when data arrives or
        a stream completes/resets.  Used by the controller-backed readQuicStreamDataBlock() poll operation.
    */
    std::mutex stream_data_waiters_mtx_;
    std::unordered_map<std::string, size_t> stream_data_waiters_;
    //! Fast-path flag indicating whether any socket is registered in stream_data_waiters_ (qore#9949)
    /** Updated under stream_data_waiters_mtx_ with memory_order_seq_cst so notifyStreamData() avoids
        locking stream_data_waiters_mtx_ when no waiter is registered while preventing lost wakes against
        registerStreamDataWaiter() -> takeStreamData().
    */
    std::atomic<bool> has_stream_data_waiters_{false};

    DLLLOCAL void wakeStreamDataWaiters();

public:
    //! Wake controller poll operations waiting for stream data
    /** They test the stream and the connection again
    */
    DLLLOCAL void notifyStreamData();

    //! Wake controller poll operations waiting for stream drain
    DLLLOCAL void notifyStreamDrain();

    //! Register a controller socket operation waiting for stream drain notifications
    DLLLOCAL void registerStreamDrainWaiter(const std::string& sock_hash);

    //! Unregister a controller socket operation waiting for stream drain notifications
    DLLLOCAL void unregisterStreamDrainWaiter(const std::string& sock_hash);

    //! Register a controller socket operation waiting for QUIC stream data notifications
    DLLLOCAL void registerStreamDataWaiter(const std::string& sock_hash);

    //! Unregister a controller socket operation waiting for QUIC stream data notifications
    DLLLOCAL void unregisterStreamDataWaiter(const std::string& sock_hash);

    //! Marks every live stream as locally shut-down for read and wakes any pending @ref
    //! readQuicStreamDataBlock() callers
    /** Used by @ref Http3ServerPollOperationPriv::abort() during HttpServer shutdown
        to break handler threads out of @c readQuicStreamDataBlock() — without this
        signal a handler that arrived headers-only and is waiting on body data
        blocks the full caller-side timeout, blocking @c HttpServer.stop() for the
        same duration.

        Sets @ref QuicStreamInfo::stream_data_shutdown on every entry in @c streams_,
        then broadcasts the stream-data waiter wake-up.  Already-buffered body
        bytes still drain on the final @c takeStreamData() call before
        @c complete=true is reported (clean EOF semantics).

        Per-stream rather than per-session: a single QUIC listener UDP socket
        hosts many concurrent sessions, and only the streams owned by the H3
        op being aborted should be unblocked — closing the session would
        break unrelated sessions that share the listener.
    */
    DLLLOCAL void shutdownStreamReads();

    //! Marks one live stream as locally shut-down for read and wakes pending @ref
    //! readQuicStreamDataBlock() callers
    /** Single-stream variant of @ref shutdownStreamReads().  Sets
        @ref QuicStreamInfo::stream_data_shutdown on the matching stream (no-op if
        the stream is not present in @c streams_) and broadcasts the stream-data
        waiter wake-up.  Already-buffered body bytes still drain on the final
        @c takeStreamData() call before @c complete=true is reported (clean EOF
        semantics — the caller distinguishes cancel-EOF from real-EOF via its own
        state, not via a different exception path).

        Thread-safe: the flag mutation is under @c mtx_ and the wake-up
        broadcast is delivered via the standard async-I/O notifier, so this can
        be called from any thread.
    */
    DLLLOCAL void shutdownStreamRead(int64_t stream_id);

    //! Register a controller socket operation waiting for QUIC datagram notifications
    DLLLOCAL void registerDatagramWaiter(const std::string& sock_hash);

    //! Unregister a controller socket operation waiting for QUIC datagram notifications
    DLLLOCAL void unregisterDatagramWaiter(const std::string& sock_hash);
};

#ifdef DEBUG
//! Debug-only QUIC test clock: advances the clock of every QUIC connection of the process by @p ms milliseconds
/** QuicSession::timestamp() adds the total of the advances, so the timers of the connections (idle timeout, keep-alive,
    loss detection) run as if that much time had passed; the clock only goes forward, as ngtcp2 requires.  The packets
    already received are processed on the current clock first (the operations of every socket of the async I/O
    controller are woken, and the I/O threads and the worker threads that run the operations implemented in %Qore and
    their onComplete() callbacks are waited for (see AsyncIoControllerPriv::dbgWaitWorkersIdle()), until a pass
    processes no packet and completes no operation, every datagram sent to a socket of the process has been read from
    it, and no socket of the connections has a packet to read (see qore_quic_test_note_receive_fd(),
    qore_quic_test_note_sent() and qore_quic_test_note_received()), as the packets sent while processing are received
    by other connections of the process, an operation submitted again reads what it was sent in the next pass, and
    macOS delivers a loopback datagram after its send has returned), so that
    none is taken as received after the advance.  Each pass ends with the I/O threads of the controller parked between
    two steps (see AsyncIoControllerPriv::dbgParkIoThreads()), and a pass is quiet only if, since the threads were
    parked in the pass before, no connection processed or sent a packet and no operation completed; the clock is
    advanced while they are parked, so that no step of an operation (for a wake, an event or a timer) sends a packet
    between the check and the advance that its peer processes on the new clock, where an acknowledgement in it would
    give an RTT sample as large as the advance (qore#8472).  The worker threads are waited for before the threads are
    parked and only checked while they are (a worker can wait for the I/O threads): a pass with a busy worker is not
    quiet.  The sends counted include those to peers outside the process, so a connection that retransmits on its
    real-time loss detection timers can keep passes from being quiet (up to the limit of 100 passes).  Then the
    operations are woken again, so that they handle the timers that are due on the new clock at once (see
    AsyncIoControllerPriv::dbgWakeAllSockets()).  Advances are serialized: one caller at a time parks the threads; a
    process must not fork while an advance runs (the lock that serializes them has no fork handler).
    A test must make sure that no peer still sends packets that it does not want processed after the advance (a killed
    peer has exited, for example).  A DBG-QUIC-CLOCK-ERROR exception is raised, and the clock is not advanced, if the
    worker threads are not idle within 30 seconds, if the I/O threads do not park within 30 seconds (a step that a
    test holds), if a datagram sent to a socket of the process is not delivered
    within 30 seconds, or if the connections still process packets, or the worker threads are still busy, after 100
    passes.

    @return the total advance in milliseconds
*/
DLLLOCAL int64_t qore_quic_test_advance_clock(int64_t ms, ExceptionSink* xsink);

//! Debug-only: the total advance of the QUIC test clock in milliseconds (see qore_quic_test_advance_clock()), which a
//! test reads to see whether an advance has happened (qore#8472)
DLLLOCAL int64_t qore_quic_test_clock_advance_ms();

//! Debug-only: moves the QUIC test clock forward by the given number of milliseconds at once (qore#9267)
/** Unlike qore_quic_test_advance_clock(), it does not wait for the connections to be quiet and does not wake their
    operations: a test that holds a step of an operation (with dbg_http_hold_at()) moves the clock, and the step sees
    the new clock when it is released.  The test must make sure that no other connection of the process depends on
    the clock then.

    @return the total advance in milliseconds
*/
DLLLOCAL int64_t qore_quic_test_shift_clock(int64_t ms);

//! Debug-only: the number of QUIC packets that client and server connections of the process have processed
DLLLOCAL void qore_quic_test_packets_received(int64_t& client, int64_t& server);

//! Debug-only: holds back the server's HTTP/3 SETTINGS from the client sessions of the process, or releases them
/** While held, a client session that receives the server's SETTINGS does not record them, as if they had not arrived
    yet: QuicSession::isRemoteSettingsReceived() stays false, and QuicSession::waitForRemoteSettings() waits.  A release
    (\a hold false) records the SETTINGS held so far, as they were received, and wakes the waiters, without network
    I/O, so a test controls when they arrive.
*/
DLLLOCAL void qore_quic_test_hold_client_settings(bool hold);

//! Debug-only: server connections closed from now on send nothing to their peer: no HTTP/3 GOAWAY and no
//! CONNECTION_CLOSE, as for a server process that is killed (qore#6930)
DLLLOCAL void qore_quic_test_silent_server_close(bool silent);
//! Debug-only: the limit of the sessions of a QUIC server socket, instead of the one of a normal build (0: not set)
/** So that a test reaches the limit with two sessions (qore#10346)
*/
DLLLOCAL void qore_quic_test_max_server_sessions(size_t max);

//! Debug builds: SocketQuicServerPollOperation::processTimersAndSendAll() does nothing while this is set, so that a
//! test can close the connections before what waits is sent (see QuicSession::writeQueuedFrames())
DLLLOCAL void qore_quic_test_hold_server_output(bool hold);

//! Debug-only: the active_connection_id_limit transport parameter of the server connections created from now on
/** A server connection holds at most this number of the client's connection IDs, so the client provides it fewer
    spare ones, and a test runs it out of them after fewer migrations (qore#7847).

    @param limit the limit (at least 2, as RFC 9000 section 18.2 requires), or 0 for the default
    (QuicSession::QUIC_ACTIVE_CONNECTION_ID_LIMIT)

    @return the previous value (0 for the default)
*/
DLLLOCAL int64_t qore_quic_test_server_active_cid_limit(int64_t limit);

//! Debug-only: the path of the next migration of a QUIC client cannot be validated (qore#7847)
/** The datagrams that the client sends after its next migration are dropped until its migration after it, as on a
    path that cannot reach the server; the client's path validation then fails.

    @param on true to arm, false to disarm
*/
DLLLOCAL void qore_quic_test_client_dead_next_migration(bool on);

//! Debug-only: true if the datagrams that a client session sends are to be dropped (see
//! qore_quic_test_client_dead_next_migration())
DLLLOCAL bool qore_quic_test_client_drops_sends(const QuicSession& session);

//! Debug-only: the number of client migrations that waited because the server held no spare connection ID of the
//! client (see QuicSession::serverHoldsSpareClientCid())
DLLLOCAL int64_t qore_quic_test_client_spare_cid_blocks();

//! Debug-only: the number of client sessions whose SETTINGS are held (see qore_quic_test_hold_client_settings())
DLLLOCAL int64_t qore_quic_test_held_client_settings();

//! Debug-only: closes the client sessions whose SETTINGS are held as their idle timer does; returns their number
/** As if the idle timeout had expired (RFC 9000 section 10.1), without waiting for it; the threads waiting for the
    SETTINGS are woken (see QuicSession::waitForRemoteSettings())
*/
DLLLOCAL int64_t qore_quic_test_idle_close_held_client_sessions();

//! Debug-only: makes the server send interim responses before its next final response over HTTP/3 (qore#9803)
/** A server never sends an interim response itself.  The setting applies to the next response of any HTTP/3 server
    session of the process and is reset by it.

    @param status the status of the interim responses
    @param count the number of interim responses; 0: none
    @param end_stream if true, the last one ends the stream, which is malformed, and the final response is not sent
    @param hold_final if true, the final response is not sent, and the stream stays open until it is reset
*/
DLLLOCAL void qore_quic_test_server_interim_responses(uint16_t status, uint16_t count, bool end_stream,
        bool hold_final);

//! Debug-only: waits until \a count threads of the process wait in QuicSession::waitForRemoteSettings(); returns
//! false on timeout
DLLLOCAL bool qore_quic_test_wait_settings_waiters(int64_t count, int64_t timeout_ms);

//! Debug-only: waits until \a count client sessions of the process hold the server's SETTINGS (see
//! qore_quic_test_hold_client_settings()); returns false on timeout
/** A client session is recorded when the server's SETTINGS arrive, which can be after its first request was sent: the
    server sends them once its side of the handshake is complete
*/
DLLLOCAL bool qore_quic_test_wait_held_client_settings(int64_t count, int64_t timeout_ms);

//! Debug-only: records a UDP socket that QUIC connections of the process receive packets on
/** qore_quic_test_advance_clock() advances the clock only when none of these sockets has a packet waiting to be
    read, and every datagram sent to one of them has been read from it (see qore_quic_test_note_sent())
*/
DLLLOCAL void qore_quic_test_note_receive_fd(int fd);

//! Debug-only: starts counting the datagrams sent and received by the QUIC connections of the process
/** The first advance of the QUIC test clock starts it too; see qore_quic_test_datagram_totals()
*/
DLLLOCAL void qore_quic_test_count_datagrams();

//! Debug-only: the datagrams sent and received by the QUIC connections of the process since they are counted
/** @return <tt>{"sent_to": {"address:port": count, ...}, "received_from": {"address:port": count, ...}}</tt>: the
    datagrams sent to each address and received from each address.  A test whose QUIC peer runs in another process
    exchanges these totals with it to advance the QUIC test clocks of both processes in steps, each step after both
    have read what the other sent (see qore_quic_test_wait_received_from())
*/
DLLLOCAL QoreHashNode* qore_quic_test_datagram_totals();

//! Debug-only: waits until at least @p count datagrams have been received from @p addr since they are counted
/** @param addr \c "address:port"; an empty string or nullptr counts the datagrams received from every address
    @param count the number of datagrams
    @param timeout_ms the maximum time to wait

    @return true if they have been received, false on timeout
*/
DLLLOCAL bool qore_quic_test_wait_received_from(const char* addr, int64_t count, int timeout_ms);

//! Debug-only, for tests: sets the hook that sendQuicPacketsBatch() calls before each send system call
/** The hook gets the socket and the destination address, and returns the error that the send fails with instead of
    being made, or 0 to make it; an empty function removes the hook.  It is called by every thread that sends QUIC
    datagrams in the process, so a test's hook fails only the sends on its own sockets.
*/
DLLLOCAL void qore_quic_test_set_send_hook(std::function<int(int, const struct sockaddr*)> hook);

//! Debug-only, for tests: starts (@p on true) or stops counting datagrams; returns whether they were counted
/** See qore_quic_test_count_datagrams()
*/
DLLLOCAL bool qore_quic_test_set_counting(bool on);

//! Debug-only, for tests: the datagrams counted as sent to an address and not as read from it
DLLLOCAL int64_t qore_quic_test_undelivered_to(const struct sockaddr* addr);

//! Debug-only, for tests: forgets a socket recorded with qore_quic_test_note_receive_fd() before it is closed
DLLLOCAL void qore_quic_test_forget_receive_fd(int fd);

//! Debug-only, for tests: describes the addresses with undelivered datagrams, including each socket's drop count
DLLLOCAL std::string qore_quic_test_describe_undelivered();

//! Debug-only, for tests: waits, as the QUIC test clock does, until every datagram sent to a socket of the process
//! has been read from it
/** @param timeout_ms the maximum time to wait
    @param waiting called with the lock of the counts held, once the wait has found a datagram that has not been
    read and before it waits: a datagram cannot be counted as read or taken back before the wait is waiting

    @return true if no datagram was waited for, or if the wait was woken and found every datagram read; false if it
    was not woken before its timeout
*/
DLLLOCAL bool qore_quic_test_wait_delivered_woken(int timeout_ms, const std::function<void()>& waiting);

//! Debug-only, for tests: hook called in QuicSession::readPacketBatch() to inspect or inject
//! ngtcp2_conn_read_pkt() return values (qore#8355). If @p handled is set to true, the hook's return value is used
//! instead of calling ngtcp2_conn_read_pkt().
using QuicReadPktTestHook = int (*)(QuicSession* session, int pkt_index, bool& handled);
DLLLOCAL extern std::atomic<QuicReadPktTestHook> qore_dbg_quic_read_pkt_hook;

//! Debug-only, for tests: the ID of the server QUIC session whose received packets are dropped unread, as when its
//! client's packets are lost, so that the data the session sent stays unacknowledged; 0: none (qore#9520)
DLLLOCAL extern std::atomic<int64_t> qore_dbg_quic_drop_input_session;
//! Debug-only, for tests: the packets dropped for qore_dbg_quic_drop_input_session (qore#9520)
DLLLOCAL extern std::atomic<int64_t> qore_dbg_quic_dropped_input;
//! Debug-only, for tests: the ID of the server QUIC session whose checks of the bounds of its response bodies do not
//! run, as when no event wakes its connection; 0: none (qore#9520)
DLLLOCAL extern std::atomic<int64_t> qore_dbg_quic_pause_checks_session;
//! Debug-only, for tests: true: the QUIC server operations remove their closed sessions in every pass of the I/O thread
//! instead of in every 100th (qore#9740)
DLLLOCAL extern std::atomic<bool> qore_dbg_quic_cleanup_every_pass;

//! Debug-only, for tests: exercises recvAndDispatchQuicPackets()'s handleDispatchReadError() helper (qore#8355)
DLLLOCAL void qore_quic_test_handle_dispatch_read_error(int fd, QuicSession* target, ExceptionSink* xsink,
    int batch_count);

#endif

#endif // _QORE_INTERN_QUICSESSION_H
