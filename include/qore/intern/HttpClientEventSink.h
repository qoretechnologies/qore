/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    HttpClientEventSink.h

    Qore Programming Language

    Copyright (C) 2003 - 2026 Qore Technologies, s.r.o.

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

#ifndef _QORE_INTERN_HTTPCLIENTEVENTSINK_H

#define _QORE_INTERN_HTTPCLIENTEVENTSINK_H

#include <qore/Qore.h>
#include <qore/QoreEvents.h>
#include <qore/QoreQueue.h>

#include <atomic>
#include <cerrno>
#include <climits>
#include <cstdlib>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

//! The number of interim (1xx other than 101) responses that a client accepts before the final response to a request
/** Each one is read with the size limit of a response header, so the bytes a server can send before the final response
    are bounded too; the limit is the same for HTTP/1.x, HTTP/2 and HTTP/3
*/
constexpr int QORE_HTTP_MAX_INTERIM_RESPONSES = 16;

//! Returns true if the status is that of an interim response: 1xx other than 101 (RFC 9110 section 15.2)
constexpr bool qore_http_is_interim_status(int code) {
    return code >= 100 && code < 200 && code != 101;
}

#ifndef DEFAULT_SOCKET_MIN_THRESHOLD_BYTES
#define DEFAULT_SOCKET_MIN_THRESHOLD_BYTES 1024
#endif

//! Shared per-request send/recv phase timestamps and exact-once warning gates
/** Shared between the I/O thread (poll operation completion / send progress sync) and the caller
    thread (Future/Channel timeout waiter) so that:
    - timeout while upload is still in flight emits a "send" warning (never "recv"),
    - timeout after upload completes measures only (now - send_done_us) for "recv",
    - neither "send" nor "recv" operation warnings are duplicated across concurrent completion and timeout.
*/
struct HttpClientRequestPhaseState {
    std::atomic<int64> send_start_us{0};
    std::atomic<int64> send_done_us{0};
    std::atomic<bool> send_warn_emitted{false};
    std::atomic<bool> recv_warn_emitted{false};

    DLLLOCAL void markSendStart(int64 ts) {
        if (ts <= 0) {
            return;
        }
        int64 expected = 0;
        send_start_us.compare_exchange_strong(expected, ts, std::memory_order_acq_rel);
    }

    DLLLOCAL void markSendDone(int64 ts) {
        if (ts <= 0) {
            return;
        }
        int64 expected = 0;
        send_done_us.compare_exchange_strong(expected, ts, std::memory_order_acq_rel);
    }

    //! Rolls back a pre-stamped send_done_us if a streaming-send END_STREAM/FIN push failed before enqueueing
    DLLLOCAL void clearSendDone(int64 stamped_ts) {
        if (stamped_ts <= 0) {
            return;
        }
        send_done_us.compare_exchange_strong(stamped_ts, 0, std::memory_order_acq_rel);
    }
};

DLLLOCAL inline int64 qore_ms_to_us_clamped(int64 ms) {
    if (ms > INT64_MAX / 1000) {
        return INT64_MAX;
    }
    if (ms < INT64_MIN / 1000) {
        return INT64_MIN;
    }
    return ms * 1000;
}

//! Delivers %HTTP client protocol events to the event queue configured on an HTTPClient object
/** The connection manager performs its I/O on pooled connections whose sockets are shared between
    requests and between client objects, so the socket-level event queue of the client object cannot
    be used to report what happens on the wire for one request: a shared connection would mix the
    events of concurrent requests, and the caller's queue would outlive the request that configured it.

    An instance of this class is owned by an HTTPClient object and carries the queue configuration that
    @ref QoreHttpClientObject::setEventQueue() installs.  A request passes a reference to its sink down
    the submit path (see @c HttpClientConnectionManagerBase::request()), where it is attached to the
    per-request completion action, and the protocol layers (H1, H2, H3) report events through the sink
    of the request that they belong to.

    The queue configuration is read under @ref m at each event, so clearing the event queue stops
    delivery for requests that are already in flight, exactly as it does for socket-level events.

    Events are reported from the I/O thread, so the queue must have no maximum size (the
    @c HTTPClient::setEventQueue() method enforces this) — @ref QoreQueue::pushAndTakeRef() never
    blocks and never runs Qore code.

    The event hashes have the same layout as the socket-level events, including the @c "id" key, which
    identifies the client object's own socket, so that events reported here and events reported by the
    client object itself can be correlated by the receiver.

    @since %Qore 3.0
*/
class HttpClientEventSink : public QoreReferenceCounter {
public:
    //! Creates the sink with the identity reported in the @c "id" key of each event
    DLLLOCAL explicit HttpClientEventSink(int64 id) : id(id) {
    }

    DLLLOCAL void ref() {
        ROreference();
    }

    DLLLOCAL void deref(ExceptionSink* xsink) {
        if (ROdereference()) {
            clear(xsink);
            clearWarningQueue(xsink);
            delete this;
        }
    }

    //! Sets the event queue configuration; the queue and argument references are taken
    DLLLOCAL void set(ExceptionSink* xsink, Queue* q, QoreValue new_arg, bool new_with_data) {
        Queue* old_queue;
        QoreValue old_arg;
        {
            AutoLocker al(m);
            old_queue = queue;
            old_arg = arg;
            queue = q;
            arg = new_arg;
            with_data = new_with_data;
        }
        // release the old references outside the lock; a Queue deref can run a destructor
        if (old_arg) {
            old_arg.discard(xsink);
        }
        if (old_queue) {
            old_queue->deref(xsink);
        }
    }

    //! Sets the warning queue configuration; the queue and argument references are taken
    DLLLOCAL void setWarningQueue(ExceptionSink* xsink, int64 warning_ms, int64 warning_bs, Queue* wq,
            QoreValue new_arg, int64 min_ms = 1000) {
        if (warning_ms < 0) {
            warning_ms = 0;
        }
        if (warning_bs < 0) {
            warning_bs = 0;
        }
        Queue* old_queue;
        QoreValue old_arg;
        {
            AutoLocker al(warning_m);
            old_queue = warn_queue;
            old_arg = warn_arg;
            warn_queue = wq;
            warn_arg = new_arg;
            tl_warning_us.store(qore_ms_to_us_clamped(warning_ms), std::memory_order_relaxed);
            tp_warning_bs.store((double)warning_bs, std::memory_order_relaxed);
            tp_us_min.store(qore_ms_to_us_clamped(min_ms), std::memory_order_relaxed);
        }
        if (old_arg) {
            old_arg.discard(xsink);
        }
        if (old_queue) {
            old_queue->deref(xsink);
        }
    }

    //! Clears the warning queue configuration
    DLLLOCAL void clearWarningQueue(ExceptionSink* xsink) {
        Queue* old_queue;
        QoreValue old_arg;
        {
            AutoLocker al(warning_m);
            old_queue = warn_queue;
            old_arg = warn_arg;
            warn_queue = nullptr;
            warn_arg = QoreValue();
            tl_warning_us.store(0, std::memory_order_relaxed);
            tp_warning_bs.store(0.0, std::memory_order_relaxed);
            tp_us_min.store(0, std::memory_order_relaxed);
        }
        if (old_arg) {
            old_arg.discard(xsink);
        }
        if (old_queue) {
            old_queue->deref(xsink);
        }
    }

    //! Adds accumulated connection-manager usage stats into an existing getUsageInfo() hash
    DLLLOCAL void addUsageInfo(QoreHashNode& h) const {
        h.setKeyValue("bytes_sent",
            h.getKeyValue("bytes_sent").getAsBigInt() + tp_bytes_sent.load(std::memory_order_relaxed), nullptr);
        h.setKeyValue("bytes_recv",
            h.getKeyValue("bytes_recv").getAsBigInt() + tp_bytes_recv.load(std::memory_order_relaxed), nullptr);
        h.setKeyValue("us_sent",
            h.getKeyValue("us_sent").getAsBigInt() + tp_us_sent.load(std::memory_order_relaxed), nullptr);
        h.setKeyValue("us_recv",
            h.getKeyValue("us_recv").getAsBigInt() + tp_us_recv.load(std::memory_order_relaxed), nullptr);
    }

    //! Clears accumulated usage statistics without altering warning queue configuration
    DLLLOCAL void clearStats() {
        tp_bytes_sent.store(0, std::memory_order_relaxed);
        tp_bytes_recv.store(0, std::memory_order_relaxed);
        tp_us_sent.store(0, std::memory_order_relaxed);
        tp_us_recv.store(0, std::memory_order_relaxed);
    }

    //! Returns true if an operation duration warning threshold is configured
    DLLLOCAL bool hasOperationWarning() const {
        return tl_warning_us.load(std::memory_order_relaxed) > 0;
    }

    //! Records an operation duration and emits SOCKET-OPERATION-WARNING if dt >= tl_warning_us
    /** @param op operation name ("connect", "send", "recv")
        @param dt elapsed duration in microseconds
        @param once_flag optional per-request atomic flag; when provided, guarantees at most one
            operation warning is emitted across concurrent completion and timeout paths
    */
    DLLLOCAL void recordOperationWarning(const char* op, int64 dt, std::atomic<bool>* once_flag = nullptr) {
        int64 warning_us = tl_warning_us.load(std::memory_order_relaxed);
        if (warning_us <= 0 || dt < warning_us) {
            return;
        }
        AutoLocker al(warning_m);
        if (!warn_queue) {
            return;
        }
        warning_us = tl_warning_us.load(std::memory_order_relaxed);
        if (warning_us <= 0 || dt < warning_us) {
            return;
        }
        if (once_flag && once_flag->exchange(true, std::memory_order_acq_rel)) {
            return;
        }
        ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), nullptr);
        h->setKeyValue("type", new QoreStringNode("SOCKET-OPERATION-WARNING"), nullptr);
        h->setKeyValue("operation", new QoreStringNode(op), nullptr);
        h->setKeyValue("us", dt, nullptr);
        h->setKeyValue("timeout", warning_us, nullptr);
        if (warn_arg) {
            h->setKeyValue("arg", warn_arg.refSelf(), nullptr);
        }
        warn_queue->pushAndTakeRef(h.release());
    }

    //! Classifies a request wait timeout into "send" or "recv" using shared per-request phase timestamps
    /** If the request send has not completed on the transport yet (send_done_us == 0), attributes
        the timeout to "send" over (now_us - send_start_us) using &phase->send_warn_emitted.
        Once send has completed (send_done_us > 0), attributes the timeout to "recv" over
        (now_us - send_done_us) using &phase->recv_warn_emitted so upload duration is never charged
        to recv.  All timestamp deltas are signed and clamped to >= 0.
    */
    DLLLOCAL void recordTimeoutWarning(int64 now_us, int64 wait_start_us, HttpClientRequestPhaseState* phase) {
        if (phase) {
            int64 s_done = phase->send_done_us.load(std::memory_order_acquire);
            if (s_done <= 0) {
                int64 s_start = phase->send_start_us.load(std::memory_order_acquire);
                int64 base_us = s_start > 0 ? s_start : wait_start_us;
                int64 dt = (base_us > 0 && now_us > base_us) ? (now_us - base_us) : 0;
                recordOperationWarning("send", dt, &phase->send_warn_emitted);
                return;
            }
            int64 dt = (now_us > s_done) ? (now_us - s_done) : 0;
            recordOperationWarning("recv", dt, &phase->recv_warn_emitted);
            return;
        }
        int64 dt = (wait_start_us > 0 && now_us > wait_start_us) ? (now_us - wait_start_us) : 0;
        recordOperationWarning("recv", dt, nullptr);
    }

    //! Adds incremental transfer usage stats without emitting warnings
    /** Used to credit streaming chunks as they arrive or partial transmitted bytes on cancellation
        so getUsageInfo() reflects actual wire progress without double-counting or spurious warnings.
    */
    DLLLOCAL void addUsageStats(bool send, int64 bytes, int64 dt) {
        if (bytes <= 0) {
            return;
        }
        if (dt < 0) {
            dt = 0;
        }
        if (send) {
            tp_bytes_sent.fetch_add(bytes, std::memory_order_relaxed);
            tp_us_sent.fetch_add(dt, std::memory_order_relaxed);
        } else {
            tp_bytes_recv.fetch_add(bytes, std::memory_order_relaxed);
            tp_us_recv.fetch_add(dt, std::memory_order_relaxed);
        }
    }

    //! Records a transfer (send/recv): emits operation warning regardless of byte size, updates usage stats for
    //! bytes > 0, and emits throughput warning only when bytes >= DEFAULT_SOCKET_MIN_THRESHOLD_BYTES
    /** @param send true for send, false for recv
        @param bytes total bytes transferred for this operation
        @param dt total elapsed duration in microseconds
        @param op_warn_once optional per-request exact-once guard for the operation warning
        @param already_accounted_bytes bytes already credited incrementally via addUsageStats()
        @param already_accounted_us microseconds already credited incrementally via addUsageStats()
    */
    DLLLOCAL void recordTransfer(bool send, int64 bytes, int64 dt, std::atomic<bool>* op_warn_once = nullptr,
            int64 already_accounted_bytes = 0, int64 already_accounted_us = 0) {
        if (dt < 0) {
            dt = 0;
        }
        recordOperationWarning(send ? "send" : "recv", dt, op_warn_once);

        if (bytes <= 0) {
            return;
        }

        int64 rem_bytes = bytes - already_accounted_bytes;
        int64 rem_us = dt - already_accounted_us;
        if (rem_bytes > 0 || rem_us > 0) {
            if (send) {
                if (rem_bytes > 0) {
                    tp_bytes_sent.fetch_add(rem_bytes, std::memory_order_relaxed);
                }
                if (rem_us > 0) {
                    tp_us_sent.fetch_add(rem_us, std::memory_order_relaxed);
                }
            } else {
                if (rem_bytes > 0) {
                    tp_bytes_recv.fetch_add(rem_bytes, std::memory_order_relaxed);
                }
                if (rem_us > 0) {
                    tp_us_recv.fetch_add(rem_us, std::memory_order_relaxed);
                }
            }
        }

        if (bytes < DEFAULT_SOCKET_MIN_THRESHOLD_BYTES) {
            return;
        }

        double warning_bs = tp_warning_bs.load(std::memory_order_relaxed);
        if (warning_bs <= 0.0 || dt <= 0 || dt < tp_us_min.load(std::memory_order_relaxed)) {
            return;
        }

        double bs = (double)bytes / ((double)dt / (double)1000000.0);
        if (bs > warning_bs) {
            return;
        }

        AutoLocker al(warning_m);
        if (!warn_queue) {
            return;
        }
        warning_bs = tp_warning_bs.load(std::memory_order_relaxed);
        if (warning_bs <= 0.0 || dt < tp_us_min.load(std::memory_order_relaxed) || bs > warning_bs) {
            return;
        }
        ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), nullptr);
        h->setKeyValue("type", new QoreStringNode("SOCKET-THROUGHPUT-WARNING"), nullptr);
        h->setKeyValue("dir", new QoreStringNode(send ? "send" : "recv"), nullptr);
        h->setKeyValue("bytes", bytes, nullptr);
        h->setKeyValue("us", dt, nullptr);
        h->setKeyValue("bytes_sec", bs, nullptr);
        h->setKeyValue("threshold", (int64)warning_bs, nullptr);
        if (warn_arg) {
            h->setKeyValue("arg", warn_arg.refSelf(), nullptr);
        }
        warn_queue->pushAndTakeRef(h.release());
    }

    //! Registers the per-request phase state keyed by the request's Future object
    DLLLOCAL void registerRequestPhaseState(const void* key, std::shared_ptr<HttpClientRequestPhaseState> state) {
        if (!key || !state) {
            return;
        }
        AutoLocker al(req_warn_m);
        req_phase_states[key] = std::move(state);
    }

    //! Takes (retrieves and removes) the per-request phase state for a Future object
    DLLLOCAL std::shared_ptr<HttpClientRequestPhaseState> takeRequestPhaseState(const void* key) {
        if (!key) {
            return nullptr;
        }
        AutoLocker al(req_warn_m);
        auto it = req_phase_states.find(key);
        if (it == req_phase_states.end()) {
            return nullptr;
        }
        std::shared_ptr<HttpClientRequestPhaseState> state = std::move(it->second);
        req_phase_states.erase(it);
        return state;
    }

    //! Removes a per-request phase state on action cleanup if the caller never took it
    DLLLOCAL void eraseRequestPhaseState(const void* key,
            const std::shared_ptr<HttpClientRequestPhaseState>& expected) {
        if (!key || !expected) {
            return;
        }
        AutoLocker al(req_warn_m);
        auto it = req_phase_states.find(key);
        if (it != req_phase_states.end() && it->second == expected) {
            req_phase_states.erase(it);
        }
    }

    //! Estimates serialized HTTP header bytes from a C++ multi-value header map (matching estimateHttpHeaderBytes)
    /** Uses the exact same uncompressed byte accounting as estimateHttpHeaderBytes(const QoreHashNode*)
        so partial buffered byte counts match completed response byte counts.
    */
    template <typename HeaderMap>
    DLLLOCAL static int64 estimateHttpHeaderMapBytes(const HeaderMap& hdrs) {
        int64 total = 0;
        for (const auto& kv : hdrs) {
            if (kv.first.empty() || kv.first[0] == ':' || kv.second.empty()) {
                continue;
            }
            total += static_cast<int64>(kv.first.size()) + 2;
            for (const auto& v : kv.second) {
                total += static_cast<int64>(v.size()) + 2;
            }
        }
        return total;
    }

    //! Estimates serialized HTTP header bytes for protocols with compressed binary header framing (HTTP/2, HTTP/3)
    DLLLOCAL static int64 estimateHttpHeaderBytes(const QoreHashNode* hdrs) {
        if (!hdrs) {
            return 0;
        }
        int64 total = 0;
        ConstHashIterator hi(hdrs);
        while (hi.next()) {
            total += static_cast<int64>(strlen(hi.getKey())) + 2;
            QoreValue v = hi.get();
            if (v.getType() == NT_STRING) {
                QoreStringValueHelper sv(v);
                total += static_cast<int64>(sv->size()) + 2;
            } else if (v.getType() == NT_LIST) {
                ConstListIterator li(v.get<const QoreListNode>());
                while (li.next()) {
                    QoreStringValueHelper sv(li.getValue());
                    total += static_cast<int64>(sv->size()) + 2;
                }
            }
        }
        return total;
    }

    //! Measures response bytes (headers, trailers, body) carried in an HTTP/2 or HTTP/3 response output hash
    DLLLOCAL static int64 measureHttpResponseBytes(const QoreHashNode* output) {
        if (!output) {
            return 0;
        }
        int64 total = 0;
        QoreValue hv = output->getKeyValue("headers");
        if (hv.getType() == NT_HASH) {
            total += estimateHttpHeaderBytes(hv.get<const QoreHashNode>());
        }
        QoreValue tv = output->getKeyValue("trailers");
        if (tv.getType() == NT_HASH) {
            total += estimateHttpHeaderBytes(tv.get<const QoreHashNode>());
        }
        QoreValue bv = output->getKeyValue("body");
        if (bv.getType() == NT_BINARY) {
            total += static_cast<int64>(bv.get<const BinaryNode>()->size());
        } else if (bv.getType() == NT_STRING) {
            QoreStringValueHelper sv(bv);
            total += static_cast<int64>(sv->size());
        }
        return total;
    }

    //! Clears the event queue configuration
    DLLLOCAL void clear(ExceptionSink* xsink) {
        set(xsink, nullptr, QoreValue(), false);
    }

    //! Sets the identity reported in the @c "id" key of each event
    /** Called when the client object's socket is replaced, so that events keep reporting the identity
        of the socket that the client object currently owns.
    */
    DLLLOCAL void setId(int64 new_id) {
        AutoLocker al(m);
        id = new_id;
    }

    //! Returns @ref True if an event queue is configured
    DLLLOCAL bool active() const {
        AutoLocker al(m);
        return (bool)queue;
    }

    //! Returns @ref True if an event queue is configured and data events are enabled
    DLLLOCAL bool dataEnabled() const {
        AutoLocker al(m);
        return queue && with_data;
    }

    //! Reports @ref QORE_EVENT_HTTP_SEND_MESSAGE before a request message is sent
    /** @param msg the request line of the message (ex: @c "GET / HTTP/1.1")
        @param headers the headers of the request
    */
    DLLLOCAL void sendMessage(const QoreString& msg, const QoreHashNode* headers) {
        AutoLocker al(m);
        if (!queue) {
            return;
        }
        ReferenceHolder<QoreHashNode> h(getEventIntern(QORE_EVENT_HTTP_SEND_MESSAGE), nullptr);
        h->setKeyValue("message", new QoreStringNode(msg), nullptr);
        if (headers) {
            h->setKeyValue("headers", headers->copy(), nullptr);
        }
        queue->pushAndTakeRef(h.release());
    }

    //! Reports the response header events: @ref QORE_EVENT_HTTP_MESSAGE_RECEIVED and, if the response
    //! declares one, @ref QORE_EVENT_HTTP_CONTENT_LENGTH
    /** @param hdr the response header hash as delivered to the caller: header names in lower case,
        with the status line reported in the @c "status_code", @c "status_message", and
        @c "http_version" keys
    */
    DLLLOCAL void responseHeaders(const QoreHashNode& hdr) {
        AutoLocker al(m);
        if (!queue) {
            return;
        }
        {
            ReferenceHolder<QoreHashNode> h(getEventIntern(QORE_EVENT_HTTP_MESSAGE_RECEIVED), nullptr);
            h->setKeyValue("headers", hdr.hashRefSelf(), nullptr);
            queue->pushAndTakeRef(h.release());
        }
        int64 len;
        if (!getContentLength(hdr, len)) {
            ReferenceHolder<QoreHashNode> h(getEventIntern(QORE_EVENT_HTTP_CONTENT_LENGTH), nullptr);
            h->setKeyValue("len", len, nullptr);
            queue->pushAndTakeRef(h.release());
        }
    }

    //! Reports @ref QORE_EVENT_HTTP_CHUNK_SIZE when the size of the next chunk of a chunked response is known
    /** @param size the size of the chunk in bytes
        @param total_read the number of bytes read for the chunk size line
    */
    DLLLOCAL void chunkSize(size_t size, size_t total_read) {
        AutoLocker al(m);
        if (!queue) {
            return;
        }
        ReferenceHolder<QoreHashNode> h(getEventIntern(QORE_EVENT_HTTP_CHUNK_SIZE), nullptr);
        h->setKeyValue("size", (int64)size, nullptr);
        h->setKeyValue("total_read", (int64)total_read, nullptr);
        queue->pushAndTakeRef(h.release());
    }

    //! Reports @ref QORE_EVENT_HTTP_CHUNKED_DATA_RECEIVED after a chunk of a chunked response is read
    /** @param bytes the size of the chunk in bytes
        @param total_read the number of bytes read for the chunk including its terminating CRLF
    */
    DLLLOCAL void chunkedDataReceived(size_t bytes, size_t total_read) {
        AutoLocker al(m);
        if (!queue) {
            return;
        }
        ReferenceHolder<QoreHashNode> h(getEventIntern(QORE_EVENT_HTTP_CHUNKED_DATA_RECEIVED), nullptr);
        h->setKeyValue("read", (int64)bytes, nullptr);
        h->setKeyValue("total_read", (int64)total_read, nullptr);
        queue->pushAndTakeRef(h.release());
    }

    //! Reports @ref QORE_EVENT_HTTP_CHUNKED_DATA_READ with the chunk data if data events are enabled
    DLLLOCAL void chunkedDataRead(const void* data, size_t size) {
        AutoLocker al(m);
        if (!queue || !with_data || !size) {
            return;
        }
        ReferenceHolder<QoreHashNode> h(getEventIntern(QORE_EVENT_HTTP_CHUNKED_DATA_READ), nullptr);
        SimpleRefHolder<BinaryNode> b(new BinaryNode);
        b->append(data, size);
        h->setKeyValue("data", b.release(), nullptr);
        queue->pushAndTakeRef(h.release());
    }

    //! Returns the content length declared by a response header hash
    /** @param hdr the response header hash with header names in lower case
        @param len the content length, if the response declares one

        @return 0 if the response declares a content length, -1 if not
    */
    DLLLOCAL static int getContentLength(const QoreHashNode& hdr, int64& len) {
        QoreValue v = hdr.getKeyValue("content-length");
        // a response that repeats the header is delivered as a list; the first value is the one that the
        // response body was read with
        if (v.getType() == NT_LIST) {
            const QoreListNode* l = v.get<const QoreListNode>();
            if (l->empty()) {
                return -1;
            }
            v = l->retrieveEntry(0);
        }
        // the value can be an inline short string, which has no node (issue #7038)
        QoreStringDataHelper str(v);
        if (str) {
            char* end;
            errno = 0;
            long long rv = strtoll(str.c_str(), &end, 10);
            if (errno || end == str.c_str()) {
                return -1;
            }
            len = rv;
            return 0;
        }
        if (v.isNullOrNothing()) {
            return -1;
        }
        len = v.getAsBigInt();
        return 0;
    }

private:
    mutable QoreThreadLock m;

    //! The event queue (ref'd) or nullptr if no queue is configured
    Queue* queue = nullptr;

    //! The argument reported in the @c "arg" key of each event
    QoreValue arg;

    //! True if data events are enabled
    bool with_data = false;

    //! The identity reported in the @c "id" key of each event
    int64 id;

    //! Protects warning queue pointer and callback argument lifetime
    mutable QoreThreadLock warning_m;
    Queue* warn_queue = nullptr;
    QoreValue warn_arg;
    std::atomic<int64> tl_warning_us{0};
    std::atomic<double> tp_warning_bs{0.0};
    std::atomic<int64> tp_us_min{0};
    std::atomic<int64> tp_bytes_sent{0};
    std::atomic<int64> tp_bytes_recv{0};
    std::atomic<int64> tp_us_sent{0};
    std::atomic<int64> tp_us_recv{0};

    //! Protects per-request Future phase states (leaf lock)
    mutable QoreThreadLock req_warn_m;
    std::unordered_map<const void*, std::shared_ptr<HttpClientRequestPhaseState>> req_phase_states;

    //! Returns a new event hash with the common keys set; @ref m must be held
    DLLLOCAL QoreHashNode* getEventIntern(int event) const {
        ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), nullptr);
        if (arg) {
            h->setKeyValue("arg", arg.refSelf(), nullptr);
        }
        h->setKeyValue("event", event, nullptr);
        h->setKeyValue("source", QORE_SOURCE_HTTPCLIENT, nullptr);
        h->setKeyValue("id", id, nullptr);
        return h.release();
    }
};

#endif // _QORE_INTERN_HTTPCLIENTEVENTSINK_H
