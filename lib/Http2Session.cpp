/* -*- indent-tabs-mode: nil -*- */
/*
    Http2Session.cpp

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

#include <climits>
#include <optional>
#include "qore/intern/QoreThreadScratch.h"
#include <qore/Qore.h>
#include "qore/intern/QoreNeverDestroyed.h"
#include <qore/QoreAbstractLoggerInterface.h>

#include "qore/intern/Http2Session.h"
#include "qore/WebSocketFrameCodec.h"
#include "qore/intern/FastRouteGuard.h"
#include "qore/intern/HttpFastRoutes.h"
#include "qore/intern/AsyncIoControllerPriv.h"
#include "qore/intern/QC_SocketPollOperation.h"
#include "qore/intern/QorePollOperationValues.h"
#include "qore/intern/QoreAsyncIoLogger.h"
#include "qore/intern/QoreIoUring.h"
#include "qore/intern/QuicCommon.h"
#include "qore/intern/SocketSyncPoll.h"
#include "qore/intern/qore_socket_private.h"
#include "qore/intern/QoreAsyncIoLogger.h"
#include "qore/intern/qore_url_authority.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cinttypes>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <unordered_set>

extern qore_classid_t CID_ASYNCIOCONTROLLER;

static std::atomic<uint64_t> http2_session_sync_exec_seq{0};

// read once, on the first call, without a static initialization guard (see QoreEnvFlag)
static constinit QoreEnvFlag http2_debug("QORE_HTTP2_DEBUG");

static bool http2DebugEnabled() {
    return http2_debug.get();
}

// nghttp2 1.60.0 introduced nghttp2_session_mem_send2 with nghttp2_ssize
// Use the new API when available for better cross-platform compatibility
#include <nghttp2/nghttp2ver.h>

#include "qore/intern/ql_debug.h"
#include "qore/intern/FileStreamIo.h"
#include "qore/intern/HttpStreamConsumeHook.h"
#include "qore/intern/qore_string_private.h"
#if NGHTTP2_VERSION_NUM >= 0x013c00  // 1.60.0
#define QORE_USE_NGHTTP2_MEM_SEND2 1
#endif

static void http2_raise_poll_result_exception(const QoreHashNode* ex, ExceptionSink* xsink) {
    QoreValue err = ex->getKeyValue("err");
    QoreValue desc = ex->getKeyValue("desc");
    QoreValue arg = ex->getKeyValue("arg");
    // an operation that ended with an error while the thread is cancelled reports the cancellation, whatever ended
    // it: a close of its socket by the code that the cancellation ends, or the peer's reaction to that (see
    // qore_socket_raise_pending_cancel(), issue #5793)
    if (qore_socket_raise_pending_cancel("HTTP/2 socket operation", xsink)) {
        return;
    }
    // note: these values can be held in inline short string storage, which has no QoreStringNode;
    // the node value helper materializes such values so that a reference can be taken
    QoreStringNodeValueHelper err_str(err);
    QoreStringNodeValueHelper desc_str(desc);
    xsink->raiseException(
        err.getType() == NT_STRING
            ? err_str.getReferencedValue()
            : new QoreStringNode("ASYNC-IO-ERROR"),
        desc.getType() == NT_STRING
            ? desc_str.getReferencedValue()
            : new QoreStringNode("async HTTP/2 socket operation failed"),
        arg.refSelf());
}

static bool http2_poll_exception_is(const QoreHashNode& ex, const char* err) {
    // note: the error code can be held in inline short string storage, which has no QoreStringNode
    return QoreStringDataHelper(ex.getKeyValue("err")) == err;
}

class Http2SocketControllerPollable : public AsyncIoRoutedPollable {
public:
    DLLLOCAL Http2SocketControllerPollable(qore_socket_private* sock)
            : sock(sock), close_lock(sock->outer_lock) {
        QoreString tmp;
        qore_get_ptr_hash(tmp, sock);
        identity_hash = tmp.c_str();
        // the reference is taken last: the destructor, which releases it, does not run when memory cannot be
        // allocated in this constructor (std::bad_alloc, qore#8772)
        sock->ref();
    }

    DLLLOCAL ~Http2SocketControllerPollable() {
        sock->deref();
    }

    DLLLOCAL qore_socket_private* getPollSocket() const override {
        return sock;
    }

    DLLLOCAL virtual int getPollableDescriptor() const override {
        return sock->sock;
    }

    DLLLOCAL virtual int holdPollableDescriptor(int fd, std::shared_ptr<void>& hold) const override {
        std::shared_ptr<qore_socket_private::DescriptorHold> h = qore_socket_private::DescriptorHold::take(*sock, fd);
        if (!h) {
            return -1;
        }
        hold = std::move(h);
        return 0;
    }

    DLLLOCAL virtual const std::string& getIoIdentityHash() const override {
        return identity_hash;
    }

    //! Returns the async I/O controller route key: that of the Socket object wrapping the socket, if any
    /** Keeps this wrapper's operations on the I/O thread of the socket's other operations; see
        qore_socket_private::async_io_route_key
    */
    DLLLOCAL virtual const std::string& getAsyncIoRouteKey() const override {
        return sock->async_io_route_key.empty() ? identity_hash : sock->async_io_route_key;
    }

    DLLLOCAL virtual void closeIo(ExceptionSink*) override {
        sock->prepareForClose();
        if (close_lock) {
            AutoLocker al(*close_lock);
            closeIoLocked();
        } else {
            closeIoLocked();
        }
    }

private:
    DLLLOCAL void closeIoLocked() {
        if (sock->isOpen()) {
            sock->shutdownForClose();
            sock->close();
        }
    }

    DLLLOCAL virtual bool hasPendingData() const override {
        if (sock->buflen) {
            return true;
        }
        qore_socket_private::SslRef ssl = sock->getSsl();
        return ssl && ssl->pending() > 0;
    }

    qore_socket_private* sock;
    QoreThreadLock* close_lock;
    std::string identity_hash;
};

static QoreHashNode* http2_exec_poll_operation(qore_socket_private* sock, QoreObject* sock_obj,
        Http2SocketControllerPollable* pollable, QoreObject* op_obj, int timeout_ms, const char* owner_name,
        ExceptionSink* xsink, QoreHashNode** ex_out = nullptr) {
    SocketSyncPoll::assertNotOnIoThread("Http2Session", owner_name, xsink);
    if (*xsink) {
        return nullptr;
    }

    ReferenceHolder<QoreObject> ctl_obj(qore_get_async_io_controller_obj(xsink), xsink);
    if (!ctl_obj) {
        return nullptr;
    }
    ReferenceHolder<AsyncIoControllerPriv> ctrl(
        static_cast<AsyncIoControllerPriv*>(
            (*ctl_obj)->getReferencedPrivateData(CID_ASYNCIOCONTROLLER, xsink)), xsink);
    if (*xsink || !ctrl) {
        return nullptr;
    }

    std::string owner("Http2Session::sync:");
    owner += owner_name;
    owner += ':';
    owner += pollable->getUniqueHash();

    std::string key("Http2Session::sync:");
    key += owner_name;
    key += ':';
    key += pollable->getUniqueHash();
    // Multiple blocking session helpers can target the same socket; keep the
    // cache key unique.  The controller runs the operation on the I/O thread of
    // the socket's other operations whatever its key: the wrapper routes with
    // the key of the Socket object wrapping the socket (if any; see
    // AsyncIoRoutedPollable).
    key += ':';
    key += std::to_string(++http2_session_sync_exec_seq);

    ReferenceHolder<QoreHashNode> info(new QoreHashNode(hashdeclSocketPollOperationInfo, xsink), xsink);
    // as it is: a socket that another thread deletes counts as closed for the operation (qore#7779)
    qore_hash_private::setKeyValueAsStored(**info, "sock", sock_obj->objectRefSelf(), xsink);
    qore_hash_private::setKeyValueAsStored(**info, "spop", op_obj->objectRefSelf(), xsink);
    info->setKeyValue("owner", new QoreStringNode(owner), xsink);
    info->setKeyValue("key", new QoreStringNode(key), xsink);
    info->setKeyValue("to", timeout_ms, xsink);
    if (*xsink) {
        return nullptr;
    }

    ReferenceHolder<QoreHashNode> result(ctrl->exec(*ctl_obj, info.release(), false, xsink), xsink);
    if (*xsink || !result) {
        return nullptr;
    }

    QoreValue ex = result->getKeyValue("ex");
    if (ex.getType() == NT_HASH) {
        if (ex_out) {
            *ex_out = ex.get<const QoreHashNode>()->hashRefSelf();
            return result.release();
        }
        http2_raise_poll_result_exception(ex.get<const QoreHashNode>(), xsink);
        return nullptr;
    }
    return result.release();
}

static QoreValue http2_exec_poll(qore_socket_private* sock, SocketPollOperationBase* poller, int timeout_ms,
        const char* owner_name, const char* goal, ExceptionSink* xsink, QoreHashNode** ex_out = nullptr) {
    ReferenceHolder<SocketPollOperationBase> poller_holder(poller, xsink);
    if (*xsink) {
        return QoreValue();
    }

    Http2SocketControllerPollable* pollable = new Http2SocketControllerPollable(sock);
    ReferenceHolder<QoreObject> sock_obj(new QoreObject(QC_ABSTRACTPOLLABLEIOOBJECTBASE, getProgram(), pollable),
        xsink);
    ReferenceHolder<QoreObject> op_obj(new QoreObject(QC_SOCKETPOLLOPERATION, getProgram(), *poller_holder),
        xsink);
    poller_holder->setSelf(*op_obj);
    poller_holder.release();

    if (!*xsink) {
        qore_poll_op_set_member(op_obj, "sock", (*sock_obj)->objectRefSelf(), xsink);
        qore_poll_op_set_member(op_obj, "goal", new QoreStringNode(goal), xsink);
    }
    if (*xsink) {
        return QoreValue();
    }

    ReferenceHolder<QoreHashNode> result(http2_exec_poll_operation(sock, *sock_obj, pollable, *op_obj, timeout_ms,
        owner_name, xsink, ex_out), xsink);
    if (*xsink) {
        return QoreValue();
    }
    return poller->getOutput();
}

static BinaryNode* http2_socket_recv_some_on_io_thread(qore_socket_private* sock, size_t size, bool& timed_out,
        std::unique_ptr<SocketRecvSomePollState>& saved, int* poll_events, ExceptionSink* xsink) {
    timed_out = false;

    // The normal one-pass read stays on the stack. Keep its original TLS buffer only if
    // the operation must be retried (e.g. a read that needs to write a handshake record).
    std::optional<SocketRecvSomePollState> fresh;
    if (!saved) {
        fresh.emplace(xsink, sock, size);
    }
    if (*xsink) {
        return nullptr;
    }
    SocketRecvSomePollState& state = saved ? *saved : *fresh;
    // Reuse the transport buffer across ordinary reads on this I/O thread. A crossed TLS
    // retry keeps its buffer in the saved operation, even if another connection runs first.
    struct ReadScratch { std::unique_ptr<char[]> buffer; };
    QoreThreadScratch<ReadScratch> scratch;
    if (!saved && scratch) {
        state.swapReadBuffer(scratch->buffer);
    }
    int rc = state.continuePoll(xsink);
    if (scratch && !(rc > 0 && state.mustRetryTlsRead()) && !scratch->buffer) {
        state.swapReadBuffer(scratch->buffer);
    }
    if (*xsink || rc < 0) {
        saved.reset();
        return nullptr;
    }
    if (rc > 0) {
        if (state.mustRetryTlsRead()) {
            if (!saved) {
                saved.reset(new (std::nothrow) SocketRecvSomePollState(std::move(state)));
                if (!saved) {
                    xsink->outOfMemory();
                    return nullptr;
                }
            }
        } else {
            saved.reset();
        }
        if (poll_events) {
            *poll_events = rc;
        }
        timed_out = true;
        return nullptr;
    }
    ValueHolder v(state.takeOutput(), xsink);
    saved.reset();
    if (v->getType() != NT_BINARY) {
        xsink->raiseException("HTTP2-ERROR", "expected binary data from HTTP/2 receive poll state, got '%s'",
            v->getFullTypeName());
        return nullptr;
    }
    return v.release().get<BinaryNode>();
}

// Both public synchronous callers and the persistent poll operation drive the same reader on
// the socket's I/O thread. A zero-timeout call performs one pass, including when TLS needs
// output to finish its read. A timed wait leaves that read available to the next caller.
class Http2SocketControllerRead : public SocketPollOperationBase {
public:
    Http2SocketControllerRead(std::shared_ptr<Http2Session> session, qore_socket_private* sock,
            std::unique_ptr<SocketRecvSomePollState>& saved, size_t size, bool single_pass)
        : session(std::move(session)), sock(sock), saved(saved), size(size), single_pass(single_pass) {
    }

    bool goalReached() const override { return done; }

    void abort(ExceptionSink*) override { done = true; }

    QoreHashNode* continuePoll(ExceptionSink* xsink) override {
        if (done) {
            return nullptr;
        }
        bool waiting = false;
        data = http2_socket_recv_some_on_io_thread(sock, size, waiting, saved, &events, xsink);
        if (*xsink) {
            return nullptr;
        }
        if (waiting && !single_pass) {
            return getSocketPollInfoHash(xsink, events);
        }
        if (!waiting) {
            events = 0;
        }
        done = true;
        return nullptr;
    }

    QoreValue getOutput() const override {
        if (events) {
            return events;
        }
        return data ? data->refSelf() : QoreValue();
    }

    const char* getStateImpl() const override { return done ? "received" : "receiving"; }

private:
    std::shared_ptr<Http2Session> session; // owns saved until the controller releases this operation
    qore_socket_private* sock;
    std::unique_ptr<SocketRecvSomePollState>& saved;
    size_t size;
    bool single_pass;
    bool done = false;
    int events = 0;
    SimpleRefHolder<BinaryNode> data;
};

static BinaryNode* http2_socket_exec_recv_some(qore_socket_private* sock, size_t size, int timeout_ms,
        std::shared_ptr<Http2Session> session, std::unique_ptr<SocketRecvSomePollState>& saved, int* poll_events,
        bool& timed_out, ExceptionSink* xsink) {
    timed_out = false;

    QoreHashNode* ex = nullptr;
    ValueHolder result(http2_exec_poll(sock,
        new Http2SocketControllerRead(std::move(session), sock, saved, size, !timeout_ms),
        timeout_ms, "receiveData", "received", xsink, &ex), xsink);
    ReferenceHolder<QoreHashNode> ex_holder(ex, xsink);
    if (*xsink) {
        return nullptr;
    }
    if (ex_holder) {
        if (http2_poll_exception_is(**ex_holder, "SOCKET-TIMEOUT")) {
            timed_out = true;
            return new BinaryNode;
        }
        http2_raise_poll_result_exception(*ex_holder, xsink);
        return nullptr;
    }
    if (result->getType() == NT_INT) {
        timed_out = true;
        if (poll_events) {
            *poll_events = result->getAsBigInt();
        }
        return new BinaryNode;
    }
    if (result->isNothing()) {
        return new BinaryNode;
    }
    if (result->getType() != NT_BINARY) {
        xsink->raiseException("HTTP2-ERROR", "expected binary data from async HTTP/2 receive operation, got '%s'",
            result->getFullTypeName());
        return nullptr;
    }
    return result.release().get<BinaryNode>();
}


#ifdef DEBUG
namespace {
//! The live sessions, for dbg_http2_session_states() (qore#7826), by weak reference: a description takes a reference
//! to each session outside the lock, so the lock is never held with the lock of a session
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<std::mutex> dbg_h2_sessions_lock_storage;
std::mutex& dbg_h2_sessions_lock = dbg_h2_sessions_lock_storage.value;
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<std::unordered_map<const Http2Session*, std::weak_ptr<Http2Session>>> dbg_h2_sessions_storage;
std::unordered_map<const Http2Session*, std::weak_ptr<Http2Session>>& dbg_h2_sessions = dbg_h2_sessions_storage.value;

//! Registers a session that a factory created
void dbg_h2_register(const std::shared_ptr<Http2Session>& h2) {
    std::lock_guard<std::mutex> lck(dbg_h2_sessions_lock);
    dbg_h2_sessions[h2.get()] = h2;
}
}

DLLLOCAL QoreListNode* qore_dbg_http2_session_states() {
    std::vector<std::shared_ptr<Http2Session>> sessions;
    {
        std::lock_guard<std::mutex> lck(dbg_h2_sessions_lock);
        sessions.reserve(dbg_h2_sessions.size());
        for (const auto& i : dbg_h2_sessions) {
            if (std::shared_ptr<Http2Session> h2 = i.second.lock()) {
                sessions.push_back(std::move(h2));
            }
        }
    }
    ReferenceHolder<QoreListNode> rv(new QoreListNode(stringTypeInfo), nullptr);
    for (const std::shared_ptr<Http2Session>& h2 : sessions) {
        rv->push(new QoreStringNode(h2->describeState()), nullptr);
    }
    return rv.release();
}
#endif

Http2Session::Http2Session(qore_socket_private* sock, bool is_server, const char* scheme)
    : sock(sock), is_server(is_server), scheme(scheme ? scheme : "https"),
        ws_close_records(std::make_shared<Http2WebSocketCloseRecords>()) {
}

Http2Session::~Http2Session() {
#ifdef DEBUG
    {
        std::lock_guard<std::mutex> lck(dbg_h2_sessions_lock);
        dbg_h2_sessions.erase(this);
    }
    // the credit deferred for streams still open when the session ends is settled with them (issue #5820)
    for (auto& i : deferred_stream_credit) {
        qore_dbg_stream_credit_settled(i.second);
    }
#endif
    // No io_uring cleanup needed here — PendingRead holds a weak_ptr<Http2Session>,
    // which expires naturally when this destructor runs. processCompletions() will
    // skip delivery for expired sessions.
    // Release any remaining half-read body InputStreams so they are not left assigned to
    // the I/O thread after the session is destroyed (qore#8547).
    if (!deferred_io_arg.isNothing()) {
        ExceptionSink xsink;
        deferred_io_arg.discard(&xsink);
    }
    cleanupStreamInputStreams();
    {
        ExceptionSink xsink;
        std::unordered_map<QoreObject*, size_t> waiters;
        {
            std::lock_guard<std::mutex> lock(drain_waiters_mtx_);
            waiters.swap(drain_waiters_);
        }
        for (auto& [obj, count] : waiters) {
            (void)count;
            obj->deref(&xsink);
        }
        if (xsink) {
            xsink.clear();
        }
    }
    if (session) {
        nghttp2_session_del(session);
    }
}

std::shared_ptr<Http2Session> Http2Session::createClient(qore_socket_private* sock, ExceptionSink* xsink,
        const char* scheme) {
    // Use shared_ptr with raw pointer since constructor is private
    std::shared_ptr<Http2Session> h2(new Http2Session(sock, false, scheme));
    if (h2->init(xsink)) {
        return nullptr;
    }
#ifdef DEBUG
    dbg_h2_register(h2);
#endif
    return h2;
}

std::shared_ptr<Http2Session> Http2Session::createServer(qore_socket_private* sock, ExceptionSink* xsink,
        const char* scheme) {
    // Use shared_ptr with raw pointer since constructor is private
    std::shared_ptr<Http2Session> h2(new Http2Session(sock, true, scheme));
    if (h2->init(xsink)) {
        return nullptr;
    }
#ifdef DEBUG
    dbg_h2_register(h2);
#endif
    return h2;
}

int Http2Session::init(ExceptionSink* xsink) {
    std::lock_guard<std::recursive_mutex> lg(m);
    local_settings.initial_window_size = 1024 * 1024;
    nghttp2_session_callbacks* callbacks;
    if (nghttp2_session_callbacks_new(&callbacks) != 0) {
        xsink->raiseException("HTTP2-ERROR", "failed to create nghttp2 session callbacks");
        return -1;
    }

    // Set callbacks
    nghttp2_session_callbacks_set_send_callback(callbacks, sendCallback);
    nghttp2_session_callbacks_set_on_frame_recv_callback(callbacks, onFrameRecvCallback);
    nghttp2_session_callbacks_set_on_data_chunk_recv_callback(callbacks, onDataChunkRecvCallback);
    nghttp2_session_callbacks_set_on_stream_close_callback(callbacks, onStreamCloseCallback);
    nghttp2_session_callbacks_set_on_header_callback(callbacks, onHeaderCallback);
    nghttp2_session_callbacks_set_on_begin_headers_callback(callbacks, onBeginHeadersCallback);
    nghttp2_session_callbacks_set_on_frame_send_callback(callbacks, onFrameSendCallback);
    nghttp2_session_callbacks_set_on_invalid_frame_recv_callback(callbacks, onInvalidFrameRecvCallback);
    nghttp2_session_callbacks_set_on_invalid_header_callback(callbacks, onInvalidHeaderCallback);

    nghttp2_option* opts = nullptr;
    int rv = nghttp2_option_new(&opts);
    if (rv != 0) {
        nghttp2_session_callbacks_del(callbacks);
        xsink->raiseException("HTTP2-ERROR", "failed to create nghttp2 session options: %s",
            nghttp2_strerror(rv));
        return -1;
    }
    // On the server, we buffer request DATA frames and want manual WINDOW_UPDATE
    // control so the application can apply backpressure by delaying consumption
    // (e.g. large-body streaming with an InputStream sink).  Received data is credited with
    // nghttp2_session_consume() (see consumeReceivedData()), never with WINDOW_UPDATE frames submitted directly: in
    // manual mode nghttp2 still consumes DATA on locally closed streams itself and credits it only through the same
    // accounting, which a directly submitted WINDOW_UPDATE resets.
    //
    // On the client, body bytes are delivered synchronously via
    // onDataChunkRecvCallback with no intervening buffer, so manual control
    // buys nothing — and it actively breaks flow control when a locally-closed
    // (RST'd) stream still has in-flight DATA arriving from the peer: nghttp2
    // silently consumes the bytes against the connection window and fires no
    // callback at all (not on_data_chunk_recv, not on_frame_recv, not even
    // on_begin_frame — verified empirically).  With no callback, the app has
    // no hook to submit a WINDOW_UPDATE, and with manual mode nghttp2 won't
    // auto-emit one either.  The peer's connection-level remote window then
    // pins at whatever it was when the stream was RST'd and every subsequent
    // DATA frame on every other stream blocks forever.  See Http2.qtest's
    // testHttp2RstStreamDuringInputStreamStreaming (and Qorus issue-1704.qtest
    // which exposed this on conn_mgr via the H2 MultiplexPoll headers-first
    // dispatch fix).
    //
    // The client grants credit in the same way (issue #5820): the connection credit of the data it receives at
    // once, and the stream credit of a streaming response's data only when the application consumes it (see
    // creditConsumedStreamData()), so that the data held for an application that does not read is bounded by the
    // stream's window; the stream credit of a response returned whole is granted when it is received (its size is
    // bounded by the maximum response body size).  As on the server, nghttp2 consumes DATA that arrives on a stream
    // that was reset locally itself, through the same accounting, so the connection window does not pin.
    nghttp2_option_set_no_auto_window_update(opts, 1);
    // RFC 8441: enable extended CONNECT support in nghttp2.

    if (is_server) {
        rv = nghttp2_session_server_new2(&session, callbacks, this, opts);
    } else {
        rv = nghttp2_session_client_new2(&session, callbacks, this, opts);
    }

    nghttp2_option_del(opts);
    nghttp2_session_callbacks_del(callbacks);

    if (rv != 0) {
        xsink->raiseException("HTTP2-ERROR", "failed to create nghttp2 session: %s",
            nghttp2_strerror(rv));
        return -1;
    }

    return 0;
}

int Http2Session::sendConnectionPrefaceNonBlocking(ExceptionSink* xsink) {
    std::lock_guard<std::recursive_mutex> lg(m);

    if (!connection_preface_submitted) {
        // Both client and server must send SETTINGS as part of the connection preface.
        // SETTINGS_ENABLE_PUSH MUST NOT be sent by servers with value 1
        // (RFC 7540 Section 6.5.2), so only client sessions include it.
        std::vector<nghttp2_settings_entry> iv;
        iv.push_back({NGHTTP2_SETTINGS_HEADER_TABLE_SIZE, local_settings.header_table_size});
        if (!is_server) {
            iv.push_back({NGHTTP2_SETTINGS_ENABLE_PUSH, local_settings.enable_push});
        }
        iv.push_back({NGHTTP2_SETTINGS_MAX_CONCURRENT_STREAMS, local_settings.max_concurrent_streams});
        iv.push_back({NGHTTP2_SETTINGS_INITIAL_WINDOW_SIZE, local_settings.initial_window_size});
        iv.push_back({NGHTTP2_SETTINGS_MAX_FRAME_SIZE, local_settings.max_frame_size});
        // the limit that this side enforces on the header list that it receives (qore#6867)
        iv.push_back({NGHTTP2_SETTINGS_MAX_HEADER_LIST_SIZE,
            local_settings.max_header_list_size == UINT32_MAX ? getMaxHeaderListSize()
                : local_settings.max_header_list_size});
        // RFC 8441: Enable extended CONNECT protocol for WebSocket over HTTP/2
        if (local_settings.enable_connect_protocol) {
            iv.push_back({NGHTTP2_SETTINGS_ENABLE_CONNECT_PROTOCOL, local_settings.enable_connect_protocol});
        }

        int rv = nghttp2_submit_settings(session, NGHTTP2_FLAG_NONE, iv.data(), iv.size());
        if (rv != 0) {
            xsink->raiseException("HTTP2-ERROR", "failed to submit SETTINGS: %s",
                nghttp2_strerror(rv));
            return -1;
        }
        // the connection window bounds the data in flight on all the streams of the connection: at the RFC 9113
        // default of 65535 bytes, every 64 KiB received needs a WINDOW_UPDATE round trip whatever the stream windows,
        // and a loaded host that takes ~200 ms to schedule a round trip receives a few hundred KB/s; it is raised to
        // ConnectionWindowStreams stream windows (nghttp2 sends the WINDOW_UPDATE for stream 0; the received data is
        // credited as before, so the stream windows still bound the data buffered for each stream)
#ifdef DEBUG
        // tests that detect lost connection credit by watching the window shrink keep the default window
        if (!qore_dbg_h2_default_connection_window.load())
#endif
        {
            int64_t window = std::min<int64_t>(static_cast<int64_t>(local_settings.initial_window_size)
                * ConnectionWindowStreams, NGHTTP2_MAX_WINDOW_SIZE);
            rv = nghttp2_session_set_local_window_size(session, NGHTTP2_FLAG_NONE, 0, static_cast<int32_t>(window));
            if (rv != 0) {
                xsink->raiseException("HTTP2-ERROR", "failed to set the connection window: %s",
                    nghttp2_strerror(rv));
                return -1;
            }
        }
        connection_preface_submitted = true;
    }

    return sendPendingData(0, xsink);
}

int Http2Session::submitSettings(const Http2Settings& settings, ExceptionSink* xsink) {
    std::lock_guard<std::recursive_mutex> lg(m);
    local_settings = settings;
    if (http2DebugEnabled()) {
        fprintf(stderr, "HTTP2 DEBUG: send SETTINGS enable_connect_protocol=%u\n",
            settings.enable_connect_protocol);
        fflush(stderr);
    }

    // Note: SETTINGS_ENABLE_PUSH MUST NOT be sent by servers with value 1
    std::vector<nghttp2_settings_entry> iv;
    iv.push_back({NGHTTP2_SETTINGS_HEADER_TABLE_SIZE, settings.header_table_size});
    if (!is_server) {
        iv.push_back({NGHTTP2_SETTINGS_ENABLE_PUSH, settings.enable_push});
    }
    iv.push_back({NGHTTP2_SETTINGS_MAX_CONCURRENT_STREAMS, settings.max_concurrent_streams});
    iv.push_back({NGHTTP2_SETTINGS_INITIAL_WINDOW_SIZE, settings.initial_window_size});
    iv.push_back({NGHTTP2_SETTINGS_MAX_FRAME_SIZE, settings.max_frame_size});
    iv.push_back({NGHTTP2_SETTINGS_MAX_HEADER_LIST_SIZE,
        settings.max_header_list_size == UINT32_MAX ? getMaxHeaderListSize() : settings.max_header_list_size});
    // RFC 8441: Enable extended CONNECT protocol for WebSocket over HTTP/2
    if (settings.enable_connect_protocol) {
        iv.push_back({NGHTTP2_SETTINGS_ENABLE_CONNECT_PROTOCOL, settings.enable_connect_protocol});
    }

    int rv = nghttp2_submit_settings(session, NGHTTP2_FLAG_NONE, iv.data(), iv.size());
    if (rv != 0) {
        xsink->raiseException("HTTP2-ERROR", "failed to submit SETTINGS: %s",
            nghttp2_strerror(rv));
        return -1;
    }
    return 0;
}

std::vector<nghttp2_nv> Http2Session::makeNv(const qore_http_header_pairs_t& headers) {
    std::vector<nghttp2_nv> nva;
    nva.reserve(headers.size());

    for (const auto& h : headers) {
        nghttp2_nv nv;
        nv.name = reinterpret_cast<uint8_t*>(const_cast<char*>(h.first.c_str()));
        nv.value = reinterpret_cast<uint8_t*>(const_cast<char*>(h.second.c_str()));
        nv.namelen = h.first.size();
        nv.valuelen = h.second.size();
        nv.flags = NGHTTP2_NV_FLAG_NONE;
        nva.push_back(nv);
    }

    return nva;
}

// HTTP/2 forbids hop-by-hop headers from HTTP/1.x (RFC 9113 Section 8.2.2)
static const auto& forbidden_headers = getForbiddenHopByHopHeaders();

//! Build regular (non-pseudo) headers for nghttp2, lowercasing names in-place
/** Works with any range of pair-like elements (std::map, std::vector<std::pair>, etc.)
    @param nva output vector of nghttp2_nv to append to
    @param lowered_names storage for lowered name strings (must outlive nghttp2 call)
    @param headers input headers to process
    @param skip_host if true, skip "host" header (used for requests where :authority replaces host)
*/
template<typename HeaderRange>
static void buildRegularHeaders(std::vector<nghttp2_nv>& nva,
        std::vector<std::string>& lowered_names, const HeaderRange& headers,
        bool skip_host, bool response = false) {
    for (const auto& h : headers) {
        // Lowercase in-place
        std::string lname(h.first);
        if (lname.empty()) {
            continue;
        }
        std::transform(lname.begin(), lname.end(), lname.begin(), [](unsigned char c) {
            return static_cast<char>(qore_ascii_tolower(c));
        });
        if (lname[0] == ':') {
            continue;
        }
        if (skip_host && lname == "host") {
            continue;
        }
        // a response does not send te either (qoretechnologies/qore#7212)
        if (response ? isForbiddenResponseHeader(lname) : forbidden_headers.count(lname) > 0) {
            continue;
        }
        lowered_names.push_back(std::move(lname));
        nghttp2_nv nv = {
            reinterpret_cast<uint8_t*>(const_cast<char*>(lowered_names.back().c_str())),
            reinterpret_cast<uint8_t*>(const_cast<char*>(h.second.c_str())),
            lowered_names.back().size(), h.second.size(), NGHTTP2_NV_FLAG_NONE
        };
        nva.push_back(nv);
    }
}

int32_t Http2Session::submitRequest(const char* method, const char* path,
        const strcase_str_map_t& headers,
        const void* body, size_t body_len, ExceptionSink* xsink,
        bool streaming, bool whole_response, std::shared_ptr<HttpClientProgress> http_progress) {
    return submitRequestImpl(method, path, headers, body, body_len, xsink, streaming, whole_response,
        std::move(http_progress));
}

int32_t Http2Session::submitRequest(const char* method, const char* path,
        const std::vector<std::pair<std::string, std::string>>& headers,
        const void* body, size_t body_len, ExceptionSink* xsink,
        bool streaming, bool whole_response, std::shared_ptr<HttpClientProgress> http_progress) {
    return submitRequestImpl(method, path, headers, body, body_len, xsink, streaming, whole_response,
        std::move(http_progress));
}

template<typename HeaderRange>
int32_t Http2Session::submitRequestImpl(const char* method, const char* path,
        const HeaderRange& headers,
        const void* body, size_t body_len, ExceptionSink* xsink,
        bool streaming, bool whole_response,
        std::shared_ptr<HttpClientProgress> http_progress) {
    // Build headers outside the lock - no session state access needed here
    // a CR or LF in a field would end it and start another one where an intermediary writes the message to HTTP/1.1
    if (q_check_http_fields(headers, true, xsink)) {
        return -1;
    }
    std::vector<nghttp2_nv> nva;
    nva.reserve(headers.size() + 5);

    // Extract pseudo-headers and special headers from the input
    std::string method_str(method);
    std::string path_str(path ? path : "");
    std::string scheme_str;
    std::string authority;
    std::string protocol;

    for (const auto& h : headers) {
        if (h.first == ":scheme") {
            scheme_str = h.second;
        } else if (h.first == ":authority") {
            authority = h.second;
        } else if (h.first == ":protocol") {
            protocol = h.second;
        } else if (!qore_ascii_strcasecmp(h.first.c_str(), "host") && authority.empty()) {
            authority = h.second;
        }
    }

    // is_server and scheme are set once at construction and never change — safe to read without lock
    if (is_server) {
        xsink->raiseException("HTTP2-ERROR", "cannot submit request on server session");
        return -1;
    }

    // a CONNECT request that is not an extended CONNECT has only the ":method" and ":authority" pseudo-headers, with
    // the target in ":authority" (RFC 9113 section 8.5); the request built here would have the pseudo-headers of
    // another request, which a server rejects as malformed, so it is refused before it is sent (qore#9089; support
    // for it is qore#9133)
    if (protocol.empty() && method_str == "CONNECT") {
        xsink->raiseException("HTTP2-CONNECT-UNSUPPORTED", "a CONNECT request without a \":protocol\" "
            "pseudo-header (that is not an extended CONNECT request) cannot be sent on an HTTP/2 connection; the "
            "request was not sent");
        return -1;
    }

    if (scheme_str.empty()) {
        scheme_str = scheme;
    }

    // the request target, by the rule for every HTTP client request (qore#9089): ":path" is in origin-form (RFC 9113
    // section 8.3.1), with a leading '/' prefixed if missing, except "*" for OPTIONS; a CONNECT request here is an
    // extended CONNECT request (see above)
    {
        std::string target_buf;
        QoreHttpTargetForm target_form;
        const char* target = qore_http_request_target(method_str.c_str(), path_str.c_str(), target_buf,
            target_form, !protocol.empty());
        if (target != path_str.c_str()) {
            path_str = target;
        }
    }
    // the method and target sent may come from the caller's ":method" and ":path" pseudo-headers, so the values that
    // are sent are checked here, for every HTTP/2 client request (qore#9089); a refused request was not sent, and it
    // is not an error of the connection
    if (q_check_http_request_line_parts(method_str.c_str(), method_str.size(), path_str.c_str(), path_str.size(),
            "HTTP2-REQUEST-ERROR", xsink)) {
        return -1;
    }

    // Add :method pseudo-header
    nghttp2_nv nv_method = {
        reinterpret_cast<uint8_t*>(const_cast<char*>(":method")),
        reinterpret_cast<uint8_t*>(const_cast<char*>(method_str.c_str())),
        7, method_str.size(), NGHTTP2_NV_FLAG_NONE
    };
    nva.push_back(nv_method);

    nghttp2_nv nv_path = {
        reinterpret_cast<uint8_t*>(const_cast<char*>(":path")),
        reinterpret_cast<uint8_t*>(const_cast<char*>(path_str.c_str())),
        5, path_str.size(), NGHTTP2_NV_FLAG_NONE
    };
    nva.push_back(nv_path);

    nghttp2_nv nv_scheme = {
        reinterpret_cast<uint8_t*>(const_cast<char*>(":scheme")),
        reinterpret_cast<uint8_t*>(const_cast<char*>(scheme_str.c_str())),
        7, scheme_str.size(), NGHTTP2_NV_FLAG_NONE
    };
    nva.push_back(nv_scheme);

    if (!authority.empty()) {
        nghttp2_nv nv_authority = {
            reinterpret_cast<uint8_t*>(const_cast<char*>(":authority")),
            reinterpret_cast<uint8_t*>(const_cast<char*>(authority.c_str())),
            10, authority.size(), NGHTTP2_NV_FLAG_NONE
        };
        nva.push_back(nv_authority);
    }

    if (!protocol.empty()) {
        nghttp2_nv nv_protocol = {
            reinterpret_cast<uint8_t*>(const_cast<char*>(":protocol")),
            reinterpret_cast<uint8_t*>(const_cast<char*>(protocol.c_str())),
            9, protocol.size(), NGHTTP2_NV_FLAG_NONE
        };
        nva.push_back(nv_protocol);
    }

    // Add regular headers (excluding pseudo-headers, host, and forbidden headers)
    std::vector<std::string> lowered_names;
    lowered_names.reserve(headers.size());
    buildRegularHeaders(nva, lowered_names, headers, true /* skip_host */);

    bool is_extended_connect = (method_str == "CONNECT" && !protocol.empty());

    nghttp2_data_provider* data_prd = nullptr;
    std::unique_ptr<DataProviderContext> provider_ctx;

    bool has_body = false;
    BodyData pending_data;
    if (body && body_len > 0) {
        pending_data = BodyData(body, body_len);
        has_body = true;
    }
    if (has_body || is_extended_connect || streaming) {
        provider_ctx = std::make_unique<DataProviderContext>();
        provider_ctx->h2 = this;
        provider_ctx->provider.source.ptr = provider_ctx.get();
        provider_ctx->provider.read_callback = dataProviderReadCallback;
        provider_ctx->defer_on_empty = is_extended_connect || streaming;
        provider_ctx->no_end_stream = is_extended_connect || streaming;
        provider_ctx->remove_on_empty = !is_extended_connect && !streaming;
        data_prd = &provider_ctx->provider;
    }

    if (http2DebugEnabled()) {
        fprintf(stderr, "HTTP2 DEBUG: submitRequest sending %zu headers:\n", nva.size());
        for (const auto& nv : nva) {
            fprintf(stderr, "  %.*s: %.*s\n", (int)nv.namelen, nv.name, (int)nv.valuelen, nv.value);
        }
        fflush(stderr);
    }

    // Lock only for nghttp2 API calls and session state access
    std::lock_guard<std::recursive_mutex> lg(m);

    // a definitive answer of the server (its SETTINGS), with an error code of its own: HTTP2-CONNECT-ERROR is also the
    // code of failures to connect, which callers retry on a fresh connection (issue #5672)
    if (is_extended_connect && remote_settings_received
            && !remote_settings.enable_connect_protocol) {
        xsink->raiseException("HTTP2-EXTENDED-CONNECT-UNSUPPORTED",
            "server does not support extended CONNECT protocol (RFC 8441); "
            "SETTINGS_ENABLE_CONNECT_PROTOCOL was not advertised");
        return -1;
    }

    int32_t stream_id;
#ifdef DEBUG
    // a test makes the submit fail as when the session has no stream ID left (qore#7443)
    if (qore_dbg_h2_fail_next_submit.exchange(false, std::memory_order_acq_rel)) {
        stream_id = NGHTTP2_ERR_STREAM_ID_NOT_AVAILABLE;
    } else
#endif
    stream_id = nghttp2_submit_request(session, nullptr, nva.data(), nva.size(), data_prd, this);

    if (stream_id < 0) {
        xsink->raiseException("HTTP2-ERROR", "failed to submit request: %s",
            nghttp2_strerror(stream_id));
        return -1;
    }

    if (has_body) {
        pending_body_data.emplace(stream_id, std::move(pending_data));
    }
    if (provider_ctx) {
        pending_data_providers.emplace(stream_id, std::move(provider_ctx));
    }

    Http2StreamInfo* stream = getOrCreateStream(stream_id);
    if (stream) {
        stream->is_connect = (method_str == "CONNECT");
        // a request body sent as a stream does not make the response a streamed one: the caller can wait for the whole
        // response (qore#9779)
        stream->streaming = streaming && !whole_response;
        if (!protocol.empty()) {
            stream->connect_protocol = protocol;
        }
        // set with the lock of the submission: any later call can serialize the frames of the stream, also one that
        // sends data of another stream
        stream->http_progress = std::move(http_progress);
    }
    if (is_extended_connect && stream) {
        stream->stream_type = Http2StreamType::WebSocket;
    }

    return stream_id;
}

int Http2Session::submitResponse(int32_t stream_id, int status_code,
        const strcase_str_map_t& headers,
        const void* body, size_t body_len, ExceptionSink* xsink) {
    return submitResponseImpl(stream_id, status_code, headers, body, body_len, xsink);
}

int Http2Session::submitResponse(int32_t stream_id, int status_code,
        const std::vector<std::pair<std::string, std::string>>& headers,
        const void* body, size_t body_len, ExceptionSink* xsink) {
    return submitResponseImpl(stream_id, status_code, headers, body, body_len, xsink);
}

//! Raises an exception and returns -1 if a status is not one of a final response (qoretechnologies/qore#7212, #7222)
/** An informational (1xx) status is never a final response: a 101 on an HTTP/2 or HTTP/3 stream is malformed and makes
    the peer fail the stream or the whole connection, with the other streams on it, and another 1xx leaves the peer
    waiting for the final response; refused here, at the lowest layer, so that no path of the server can send one
*/
static int h2_check_final_status(int status_code, const char* err, ExceptionSink* xsink) {
    if (status_code < 200 || status_code > 599) {
        xsink->raiseException(err, "the status of a final response must be between 200 and 599; got %d%s",
            status_code, (status_code >= 100 && status_code < 200)
                ? " (an informational status is not a final response)" : "");
        return -1;
    }
    return 0;
}


template<typename HeaderRange>
int Http2Session::submitResponseImpl(int32_t stream_id, int status_code,
        const HeaderRange& headers,
        const void* body, size_t body_len, ExceptionSink* xsink) {
    if (h2_check_final_status(status_code, "HTTP2-ERROR", xsink)) {
        return -1;
    }
    // a CR or LF in a field would end it and start another one where an intermediary writes the message to HTTP/1.1
    if (q_check_http_fields(headers, false, xsink)) {
        return -1;
    }
    // is_server is set once at construction and never changes — safe to read without lock
    if (!is_server) {
        xsink->raiseException("HTTP2-ERROR", "cannot submit response on client session");
        return -1;
    }

    // Build response headers outside the lock
    std::vector<nghttp2_nv> nva;
    nva.reserve(headers.size() + 1);

    // Add :status pseudo-header
    std::string status_str = std::to_string(status_code);
    nghttp2_nv nv_status = {
        reinterpret_cast<uint8_t*>(const_cast<char*>(":status")),
        reinterpret_cast<uint8_t*>(const_cast<char*>(status_str.c_str())),
        7, status_str.size(), NGHTTP2_NV_FLAG_NONE
    };
    nva.push_back(nv_status);

    // Add regular headers, filtering out pseudo and forbidden headers
    std::vector<std::string> lowered_names;
    lowered_names.reserve(headers.size());
    buildRegularHeaders(nva, lowered_names, headers, false /* skip_host */, true /* response */);

    printd(5, "submitResponse() stream_id=%d status=%d body_len=%zu nva.size=%zu\n",
        stream_id, status_code, body_len, nva.size());

    // Lock only for nghttp2 API calls and session state access
    std::lock_guard<std::recursive_mutex> lg(m);

    if (stream_id <= 0) {
        xsink->raiseException("HTTP2-ERROR", "cannot submit a response on stream %d: invalid stream ID", stream_id);
        return -1;
    }

    // a stream that nghttp2 no longer knows was closed (reset) before the response: nghttp2 would drop the response
    // when it sends it, and the response's body and data provider, which onStreamCloseCallback() releases for the
    // streams it closes, would be kept for the session's lifetime
    if (!isStreamOpenLocked(stream_id)) {
        printd(5, "submitResponse() stream_id=%d closed before the response; not sent\n", stream_id);
        return 0;
    }

    // a malformed response is never sent (qoretechnologies/qore#7212)
    QoreHttpResponseBodyRule rule(status_code, nullptr);
    if (checkResponseLocked(stream_id, status_code, nva, body && body_len ? static_cast<int64>(body_len) : 0, rule,
            xsink)) {
        return -1;
    }
    // a response without content sends no body, as with HTTP/1.1
    if (rule.noBody()) {
        body_len = 0;
    }

    nghttp2_data_provider* data_prd = nullptr;
    std::unique_ptr<DataProviderContext> provider_ctx;

    if (body && body_len > 0) {
        provider_ctx = std::make_unique<DataProviderContext>();
        provider_ctx->h2 = this;
        provider_ctx->provider.source.ptr = provider_ctx.get();
        provider_ctx->provider.read_callback = dataProviderReadCallback;
        data_prd = &provider_ctx->provider;
    }

    if (body && body_len > 0) {
        pending_body_data[stream_id] = BodyData(body, body_len);
    }

    int rv;
    try {
        rv = submitResponseLocked(stream_id, nva, data_prd);
    } catch (...) {
        pending_body_data.erase(stream_id);
        throw;
    }
    if (rv != 0) {
        // a later response on the stream does not send this body
        pending_body_data.erase(stream_id);
        xsink->raiseException("HTTP2-ERROR", "failed to submit response: %s",
            nghttp2_strerror(rv));
        return -1;
    }
    // trailers can follow the response now (qoretechnologies/qore#7212)
    if (Http2StreamInfo* rs = getStream(stream_id)) {
        rs->response_submitted = true;
    }

    if (provider_ctx) {
        pending_data_providers.emplace(stream_id, std::move(provider_ctx));
        // a buffered body is charged to its client until the client has taken it, as a pumped one (qore#7653)
        addBoundBody(stream_id);
    }
    return 0;
}

int Http2Session::submitResponseStreaming(int32_t stream_id, int status_code,
        const qore_http_header_pairs_t& headers, ExceptionSink* xsink) {
    if (h2_check_final_status(status_code, "HTTP2-ERROR", xsink)) {
        return -1;
    }
    // a CR or LF in a field would end it and start another one where an intermediary writes the message to HTTP/1.1
    if (q_check_http_fields(headers, false, xsink)) {
        return -1;
    }
    // is_server is set once at construction and never changes — safe to read without lock
    if (!is_server) {
        xsink->raiseException("HTTP2-ERROR", "cannot submit response on client session");
        return -1;
    }

    // Build response headers outside the lock
    std::vector<nghttp2_nv> nva;
    nva.reserve(headers.size() + 1);

    // Add :status pseudo-header
    std::string status_str = std::to_string(status_code);
    nghttp2_nv nv_status = {
        reinterpret_cast<uint8_t*>(const_cast<char*>(":status")),
        reinterpret_cast<uint8_t*>(const_cast<char*>(status_str.c_str())),
        7, status_str.size(), NGHTTP2_NV_FLAG_NONE
    };
    nva.push_back(nv_status);

    // Add regular headers, filtering out pseudo and forbidden headers
    std::vector<std::string> lowered_names;
    lowered_names.reserve(headers.size());
    buildRegularHeaders(nva, lowered_names, headers, false /* skip_host */, true /* response */);

    // Create a deferred data provider - body will be fed via sendStreamData()
    auto provider_ctx = std::make_unique<DataProviderContext>();
    provider_ctx->h2 = this;
    provider_ctx->provider.source.ptr = provider_ctx.get();
    provider_ctx->provider.read_callback = dataProviderReadCallback;
    provider_ctx->defer_on_empty = true;
    provider_ctx->no_end_stream = false;
    provider_ctx->remove_on_empty = true;

    printd(5, "submitResponseStreaming() stream_id=%d status=%d nva.size=%zu\n",
        stream_id, status_code, nva.size());

    // Lock only for nghttp2 API calls and session state access
    std::lock_guard<std::recursive_mutex> lg(m);

    if (stream_id <= 0) {
        xsink->raiseException("HTTP2-ERROR", "cannot submit a response on stream %d: invalid stream ID", stream_id);
        return -1;
    }

    // a stream that nghttp2 no longer knows was closed (reset) before the response; see submitResponseImpl()
    if (!isStreamOpenLocked(stream_id)) {
        printd(5, "submitResponseStreaming() stream_id=%d closed before the response; not sent\n", stream_id);
        return 0;
    }

    // a malformed response is never sent: the length of the streamed content is enforced by
    // dataProviderReadCallback() (qoretechnologies/qore#7212)
    QoreHttpResponseBodyRule rule(status_code, nullptr);
    if (checkResponseLocked(stream_id, status_code, nva, -1, rule, xsink)) {
        return -1;
    }

    int rv = submitResponseLocked(stream_id, nva, &provider_ctx->provider);
    if (rv != 0) {
        xsink->raiseException("HTTP2-ERROR", "failed to submit streaming response: %s",
            nghttp2_strerror(rv));
        return -1;
    }
    if (rule.noBody() || rule.streamLength() >= 0) {
        StreamedResponseRule& sr = streamed_response_rules[stream_id];
        sr.no_body = rule.noBody();
        sr.content_length = rule.streamLength();
        sr.provided = 0;
    }
    // trailers can follow the response now (qoretechnologies/qore#7212)
    if (Http2StreamInfo* rs = getStream(stream_id)) {
        rs->response_submitted = true;
    }

    pending_data_providers.emplace(stream_id, std::move(provider_ctx));
    printd(5, "submitResponseStreaming() SUCCESS stream_id=%d\n", stream_id);
    return 0;
}

int32_t Http2Session::submitPushPromise(int32_t stream_id, const char* path,
        const qore_http_header_pairs_t& headers, ExceptionSink* xsink) {
    // a CR or LF in a field would end it and start another one where an intermediary writes the message to HTTP/1.1;
    // allow_pseudo = true so callers can provide :authority (and :scheme) explicitly (RFC 9113 section 8.3.1), while
    // rejecting other pseudo-headers such as :method, :path, and :protocol
    if (q_check_http_fields(headers, true, xsink)) {
        return -1;
    }
    for (const auto& h : headers) {
        if (!h.first.empty() && h.first[0] == ':' && h.first != ":authority" && h.first != ":scheme") {
            xsink->raiseException("HTTP-HEADER-ERROR",
                "pseudo-header '%s' is not allowed in push promise headers", h.first.c_str());
            return -1;
        }
    }
    std::lock_guard<std::recursive_mutex> lg(m);
    if (!is_server) {
        xsink->raiseException("HTTP2-ERROR", "cannot submit push promise on client session");
        return -1;
    }

    // Build push promise headers
    std::vector<nghttp2_nv> nva;
    nva.reserve(headers.size() + 4);

    // Add pseudo-headers (all pseudo-headers must precede regular headers per RFC 9113 section 8.3)
    std::string method_str("GET");
    std::string path_str(path ? path : "");
    std::string scheme_str(scheme);  // Use stored scheme for h2c support
    std::string authority_str;

    for (const auto& h : headers) {
        if (h.first == ":scheme" && !h.second.empty()) {
            scheme_str = h.second;
        } else if (h.first == ":authority") {
            authority_str = h.second;
        } else if (!qore_ascii_strcasecmp(h.first.c_str(), "host") && authority_str.empty()) {
            // RFC 9113 section 8.3.1: promote Host to :authority in the pseudo-header block
            authority_str = h.second;
        }
    }

    // If neither :authority nor Host was given by the caller, inherit :authority (or Host) from the parent stream
    if (authority_str.empty()) {
        if (Http2StreamInfo* parent = getStream(stream_id)) {
            if (!parent->authority.empty()) {
                authority_str = parent->authority;
            } else {
                auto it = parent->headers.find("host");
                if (it != parent->headers.end() && !it->second.empty() && !it->second[0].empty()) {
                    authority_str = it->second[0];
                }
            }
        }
    }

    nghttp2_nv nv_method = {
        reinterpret_cast<uint8_t*>(const_cast<char*>(":method")),
        reinterpret_cast<uint8_t*>(const_cast<char*>(method_str.c_str())),
        7, method_str.size(), NGHTTP2_NV_FLAG_NONE
    };
    nva.push_back(nv_method);

    nghttp2_nv nv_path = {
        reinterpret_cast<uint8_t*>(const_cast<char*>(":path")),
        reinterpret_cast<uint8_t*>(const_cast<char*>(path_str.c_str())),
        5, path_str.size(), NGHTTP2_NV_FLAG_NONE
    };
    nva.push_back(nv_path);

    nghttp2_nv nv_scheme = {
        reinterpret_cast<uint8_t*>(const_cast<char*>(":scheme")),
        reinterpret_cast<uint8_t*>(const_cast<char*>(scheme_str.c_str())),
        7, scheme_str.size(), NGHTTP2_NV_FLAG_NONE
    };
    nva.push_back(nv_scheme);

    if (!authority_str.empty()) {
        nghttp2_nv nv_authority = {
            reinterpret_cast<uint8_t*>(const_cast<char*>(":authority")),
            reinterpret_cast<uint8_t*>(const_cast<char*>(authority_str.c_str())),
            10, authority_str.size(), NGHTTP2_NV_FLAG_NONE
        };
        nva.push_back(nv_authority);
    }

    // Add regular headers; HTTP/2 field names are lower case, hop-by-hop headers are forbidden, and Host is skipped
    // because :authority carries it in the pseudo-header block (RFC 9113 section 8.3.1)
    std::vector<std::string> lowered_names;
    lowered_names.reserve(headers.size());
    buildRegularHeaders(nva, lowered_names, headers, true /* skip_host */);

    int32_t promised_stream_id = nghttp2_submit_push_promise(session, NGHTTP2_FLAG_NONE,
        stream_id, nva.data(), nva.size(), nullptr);

    if (promised_stream_id < 0) {
        xsink->raiseException("HTTP2-ERROR", "failed to submit push promise: %s",
            nghttp2_strerror(promised_stream_id));
        return -1;
    }

    return promised_stream_id;
}

int Http2Session::submitRstStream(int32_t stream_id, uint32_t error_code, ExceptionSink* xsink) {
    std::lock_guard<std::recursive_mutex> lg(m);
    int rv = nghttp2_submit_rst_stream(session, NGHTTP2_FLAG_NONE, stream_id, error_code);
    if (rv != 0) {
        if (xsink) {
            xsink->raiseException("HTTP2-ERROR", "failed to submit RST_STREAM: %s",
                nghttp2_strerror(rv));
        }
        return -1;
    }
    Http2StreamInfo* stream = getStream(stream_id);
    if (stream) {
        stream->rst_submitted = true;
    }
    // a reset body is bounded until its RST_STREAM frame has been written (qore#7653)
    resetBoundBody(stream_id);
#ifdef DEBUG
    if (nghttp2_session_find_stream(session, stream_id)) {
        dbg_rst_unsent_streams.insert(stream_id);
    }
#endif
    return 0;
}

void Http2Session::releaseResetStream(int32_t stream_id, uint32_t error_code) {
    std::lock_guard<std::recursive_mutex> lg(m);
    if (isSessionClosed() || !session || !nghttp2_session_find_stream(session, stream_id)) {
        return;
    }
    app_reset_unsent_streams[stream_id] = error_code;
    // a reset body is bounded until its RST_STREAM frame has been written (qore#7653)
    resetBoundBody(stream_id);
    // the state that the data provider and the stream's sends use; the data provider's context is kept until the
    // stream closes, as nghttp2 refers to it until then, and it defers while the stream has no buffered data (no
    // DATA goes out before the RST_STREAM anyway, as nghttp2 sends its control frames first)
    pending_body_data.erase(stream_id);
    pending_pongs.erase(stream_id);
    stream_send_limits.erase(stream_id);
    stream_refused_len.erase(stream_id);
    stream_taken_total.erase(stream_id);
    endSendRateWaitUnlocked(stream_id);
    // an InputStream sending on the stream stops, as when the stream closes (see onStreamCloseCallback())
    {
        auto iit = stream_input_streams_.find(stream_id);
        if (iit != stream_input_streams_.end()) {
            iit->second.eof = true;
        }
    }
    // waiters for the stream's buffer to drain are done
    notifyStreamDrain();
}

int Http2Session::submitGoaway(uint32_t error_code, const char* opaque_data,
        size_t len, ExceptionSink* xsink) {
    std::lock_guard<std::recursive_mutex> lg(m);
    int32_t last_id = nghttp2_session_get_last_proc_stream_id(session);
    int rv = nghttp2_submit_goaway(session, NGHTTP2_FLAG_NONE, last_id, error_code,
        reinterpret_cast<const uint8_t*>(opaque_data), len);
    if (rv != 0) {
        if (xsink) {
            xsink->raiseException("HTTP2-ERROR", "failed to submit GOAWAY: %s",
                nghttp2_strerror(rv));
        }
        return -1;
    }
    goaway_sent = true;
    return 0;
}

int Http2Session::submitShutdownGoaway(ExceptionSink* xsink) {
    std::lock_guard<std::recursive_mutex> lg(m);
    // before the server's connection preface (SETTINGS) no other frame may be sent (RFC 9113 section 3.4)
    // a session inherited from the parent process is the parent's too: the peer is not told that it ends (qore#10143)
    if (goaway_sent || !connection_preface_submitted || isInherited()) {
        return 0;
    }
    return submitGoaway(NGHTTP2_NO_ERROR, nullptr, 0, xsink) ? -1 : 0;
}

int Http2Session::startDrain(ExceptionSink* xsink) {
    std::lock_guard<std::recursive_mutex> lg(m);
    draining.store(true, std::memory_order_release);
    return submitShutdownGoaway(xsink);
}

bool Http2Session::isDrainComplete() const {
    std::lock_guard<std::recursive_mutex> lg(m);
    return draining.load(std::memory_order_acquire) && streams.empty() && send_offset >= send_buffer.size()
        && !nghttp2_session_want_write(session);
}

bool Http2Session::isSessionDone() const {
    if (!goaway_exchanged.load(std::memory_order_acquire)) {
        return false;
    }
    std::lock_guard<std::recursive_mutex> lg(m);
    if (!session || nghttp2_session_want_read(session) || nghttp2_session_want_write(session)
            || send_offset < send_buffer.size()) {
        return false;
    }
    // after the GOAWAY of a connection error, the session is dead (nghttp2 reads and writes nothing more); on the
    // client, nghttp2 also wants neither read nor write only once every accepted stream has ended (on the server, a
    // stream that nghttp2 has closed can still have work in the server: a request body that its handler has not read
    // yet, or a handler still running, which ends first, as for isDrainComplete())
    return !is_server || goaway_error_sent >= 0 || streams.empty();
}

std::string Http2Session::getGoawayErrorSentDescription() const {
    std::lock_guard<std::recursive_mutex> lg(m);
    if (goaway_error_sent < 0) {
        return std::string();
    }
    uint32_t code = static_cast<uint32_t>(goaway_error_sent);
    return std::string(nghttp2_http2_strerror(code)) + " (" + std::to_string(code) + ")";
}

//! Returns the name of an HTTP/2 frame type (RFC 9113 section 6, RFC 7838 and RFC 9218)
static const char* qore_h2_frame_type_name(uint8_t type) {
    switch (type) {
        case NGHTTP2_DATA: return "DATA";
        case NGHTTP2_HEADERS: return "HEADERS";
        case NGHTTP2_PRIORITY: return "PRIORITY";
        case NGHTTP2_RST_STREAM: return "RST_STREAM";
        case NGHTTP2_SETTINGS: return "SETTINGS";
        case NGHTTP2_PUSH_PROMISE: return "PUSH_PROMISE";
        case NGHTTP2_PING: return "PING";
        case NGHTTP2_GOAWAY: return "GOAWAY";
        case NGHTTP2_WINDOW_UPDATE: return "WINDOW_UPDATE";
        case NGHTTP2_CONTINUATION: return "CONTINUATION";
        case NGHTTP2_ALTSVC: return "ALTSVC";
        case NGHTTP2_ORIGIN: return "ORIGIN";
        case NGHTTP2_PRIORITY_UPDATE: return "PRIORITY_UPDATE";
        default: return "unknown";
    }
}

std::string Http2Session::getPeerDesc() const {
    struct sockaddr_storage addr;
    socklen_t len = 0;
    ExceptionSink xsink;
    if (!sock || sock->getPeerSockAddr(&xsink, addr, len)) {
        xsink.clear();
        return "an unknown peer";
    }
    char host[NI_MAXHOST];
    char serv[NI_MAXSERV];
    if (getnameinfo(reinterpret_cast<const struct sockaddr*>(&addr), len, host, sizeof host, serv, sizeof serv,
            NI_NUMERICHOST | NI_NUMERICSERV)) {
        return "an unknown peer";
    }
    std::string rv;
    if (addr.ss_family == AF_INET6) {
        rv = "[";
        rv += host;
        rv += "]";
    } else {
        rv = host;
    }
    rv += ":";
    rv += serv;
    return rv;
}

bool Http2Session::takeErrorLogSlot() const {
    if (!qore_async_io_any_logger() || error_frames_logged > QORE_H2_MAX_ERROR_FRAME_LOGS) {
        return false;
    }
    if (++error_frames_logged <= QORE_H2_MAX_ERROR_FRAME_LOGS) {
        return true;
    }
    // a peer that keeps sending frames that are not valid cannot make the server log without bound: the logger runs
    // on the I/O thread that all connections share
    qore_async_io_log(QORE_LOG_LEVEL_WARN, "HTTP/2 %s: %u HTTP/2 error frames logged for the connection with %s; "
        "further ones are not logged", is_server ? "server" : "client", QORE_H2_MAX_ERROR_FRAME_LOGS,
        getPeerDesc().c_str());
    return false;
}

void Http2Session::logErrorFrame(const nghttp2_frame* frame, bool sent) const {
    // NO_ERROR and CANCEL report no error: they are not logged, as they are routine (RFC 9113 section 8.1 resets,
    // abandoned requests, graceful shutdowns)
    uint32_t code = frame->hd.type == NGHTTP2_GOAWAY ? frame->goaway.error_code : frame->rst_stream.error_code;
    if (code == NGHTTP2_NO_ERROR || (frame->hd.type == NGHTTP2_RST_STREAM && code == NGHTTP2_CANCEL)
            || !takeErrorLogSlot()) {
        return;
    }
    const char* role = is_server ? "server" : "client";
    const char* dir = sent ? "sent to" : "received from";
    if (frame->hd.type == NGHTTP2_GOAWAY) {
        std::string debug_data;
        if (frame->goaway.opaque_data_len) {
            // the debug data is opaque (RFC 9113 section 6.8): only its printable ASCII characters are logged
            debug_data = ": ";
            size_t len = std::min<size_t>(frame->goaway.opaque_data_len, 256);
            for (size_t i = 0; i < len; ++i) {
                uint8_t ch = frame->goaway.opaque_data[i];
                debug_data += (ch >= 0x20 && ch < 0x7f) ? static_cast<char>(ch) : '?';
            }
        }
        qore_async_io_log(QORE_LOG_LEVEL_WARN, "HTTP/2 %s: GOAWAY %s %s: %s (%u), last stream %d%s", role, dir,
            getPeerDesc().c_str(), nghttp2_http2_strerror(code), code, frame->goaway.last_stream_id,
            debug_data.c_str());
    } else {
        qore_async_io_log(QORE_LOG_LEVEL_WARN, "HTTP/2 %s: RST_STREAM %s %s on stream %d: %s (%u)", role, dir,
            getPeerDesc().c_str(), frame->hd.stream_id, nghttp2_http2_strerror(code), code);
    }
}

int Http2Session::sendShutdownGoaway(ExceptionSink* xsink) {
    std::lock_guard<std::recursive_mutex> lg(m);
    // what an inherited session has still to send is sent by the parent process (qore#10143)
    if (isInherited()) {
        return 0;
    }
    if (submitShutdownGoaway(xsink)) {
        return -1;
    }
    // the server closes the connection after this frame: any error flushing it (the peer has closed or reset the
    // connection already, for example) means that it cannot be delivered, and there is nothing more to do; the
    // connection's own poll operation sees the same error on its next cycle and closes the connection
    ExceptionSink send_xsink;
    sendPendingData(0, &send_xsink);
    send_xsink.clear();
    return 0;
}

int Http2Session::submitPing(const uint8_t* opaque_data, ExceptionSink* xsink) {
    std::lock_guard<std::recursive_mutex> lg(m);
    int rv = nghttp2_submit_ping(session, NGHTTP2_FLAG_NONE, opaque_data);
    if (rv != 0) {
        if (xsink) {
            xsink->raiseException("HTTP2-ERROR", "failed to submit PING: %s",
                nghttp2_strerror(rv));
        }
        return -1;
    }
    return 0;
}

size_t qore_http_stream_value_body_size(const QoreValue& v) {
    if (v.getType() != NT_HASH) {
        return 0;
    }
    QoreValue body = v.get<const QoreHashNode>()->getKeyValue("body");
    switch (body.getType()) {
        case NT_BINARY:
            return body.get<const BinaryNode>()->size();
        case NT_STRING:
            // the body can be an inline short string, which has no node (issue #7038)
            return QoreStringDataHelper(body).size();
        default:
            return 0;
    }
}

void qore_http_stream_wake_socket(const std::string& sock_hash) noexcept {
    if (sock_hash.empty()) {
        return;
    }
    // no controller is created here: without one, there is no I/O thread to wake
    AsyncIoControllerPriv* ctl = qore_get_async_io_controller_if_exists();
    if (!ctl) {
        return;
    }
    ctl->wakeSocket(sock_hash);
    ctl->derefNoThrow();
}

void qore_http_stream_wake_all_sockets() noexcept {
    if (AsyncIoControllerPriv* ctl = qore_get_async_io_controller_if_exists()) {
        ctl->wakeAllSockets();
        ctl->derefNoThrow();
    }
}

namespace {
//! the wake-ups deferred on this thread (HttpStreamWakeDeferral)
struct HttpStreamWakeDeferralState {
    int depth = 0;
    //! the socket of the outermost deferral, whose wake-ups are dropped, if any
    const std::string* own_hash = nullptr;
    //! set if the outermost deferral was made in a callback: every wake-up is dropped
    bool in_callback = false;
    //! set if there was no memory to record a wake-up: all sockets are woken
    bool all = false;
    std::vector<std::string> hashes;
};
thread_local HttpStreamWakeDeferralState http_stream_wake_deferral;
}

HttpStreamWakeDeferral::HttpStreamWakeDeferral(const std::string* own_hash, bool in_callback)
        : outer(!http_stream_wake_deferral.depth) {
    if (outer) {
        http_stream_wake_deferral.own_hash = own_hash;
        http_stream_wake_deferral.in_callback = in_callback;
    }
    ++http_stream_wake_deferral.depth;
}

HttpStreamWakeDeferral::~HttpStreamWakeDeferral() {
    assert(http_stream_wake_deferral.depth > 0);
    if (--http_stream_wake_deferral.depth || !outer) {
        return;
    }
    std::vector<std::string> hashes;
    hashes.swap(http_stream_wake_deferral.hashes);
    http_stream_wake_deferral.own_hash = nullptr;
    http_stream_wake_deferral.in_callback = false;
    if (http_stream_wake_deferral.all) {
        http_stream_wake_deferral.all = false;
        qore_http_stream_wake_all_sockets();
        return;
    }
    for (const std::string& h : hashes) {
        qore_http_stream_wake_socket(h);
    }
}

bool HttpStreamWakeDeferral::defer(const std::string& sock_hash) noexcept {
    HttpStreamWakeDeferralState& st = http_stream_wake_deferral;
    if (!st.depth) {
        return false;
    }
    // the I/O thread sends the credit of its own socket itself when the deferral ends
    if (!st.in_callback && (!st.own_hash || sock_hash != *st.own_hash)
            && std::find(st.hashes.begin(), st.hashes.end(), sock_hash) == st.hashes.end()) {
        try {
            st.hashes.push_back(sock_hash);
        } catch (const std::bad_alloc&) {
            st.all = true;
        }
    }
    return true;
}

void HttpStreamAdvanceBudget::noteLimit(size_t limit) {
    if (isInherited()) {
        return;
    }
    size_t b = limit > SIZE_MAX / 2 ? SIZE_MAX : limit * 2;
    std::lock_guard<std::mutex> lg(m);
    if (b > budget) {
        budget = b;
    }
}

void HttpStreamAdvanceBudget::addClient() {
    if (isInherited()) {
        return;
    }
    std::lock_guard<std::mutex> lg(m);
    in_progress.reserve(clients + 1);
    ++clients;
}

bool HttpStreamAdvanceBudget::request(const std::shared_ptr<Client>& client, size_t bytes) {
    if (isInherited()) {
        return false;
    }
    std::lock_guard<std::mutex> lg(m);
    // the messages in progress, in the order of their first request; the entries of clients that are gone are
    // removed on the way (a client being destroyed gives its advance back with removeClient())
    Entry* entry = nullptr;
    bool oldest = false;
    bool first = true;
    for (auto i = in_progress.begin(); i != in_progress.end();) {
        if (i->client == client.get()) {
            entry = &*i;
            oldest = first;
            break;
        }
        if (i->ref.expired()) {
            if (i->waiting) {
                --waiting;
            }
            i = in_progress.erase(i);
            continue;
        }
        first = false;
        ++i;
    }
    if (!entry) {
        // there is room for each client added (addClient()), so this does not allocate
        assert(in_progress.size() < in_progress.capacity());
        oldest = in_progress.empty();
        in_progress.emplace_back(client.get(), client);
        entry = &in_progress.back();
    }
    // the oldest message always advances, up to its message limit (the frame state refuses a larger message)
    if (oldest || (advanced <= budget && bytes <= budget - advanced)) {
        advanced += bytes;
#ifdef DEBUG
        qore_dbg_ws_advanced(static_cast<int64_t>(bytes));
#endif
        if (entry->waiting) {
            entry->waiting = false;
            --waiting;
        }
        return true;
    }
    if (!entry->waiting) {
        entry->waiting = true;
        ++waiting;
    }
    return false;
}

void HttpStreamAdvanceBudget::endMessage(const Client* client) {
    if (isInherited()) {
        return;
    }
    bool ask;
    {
        std::lock_guard<std::mutex> lg(m);
        // the next oldest message may advance above the budget now
        ask = removeLocked(client) && markWaitingLocked();
    }
    if (ask) {
        retry();
    }
}

void HttpStreamAdvanceBudget::release(size_t bytes) {
    if (isInherited()) {
        return;
    }
    bool ask;
    {
        std::lock_guard<std::mutex> lg(m);
        assert(bytes <= advanced);
#ifdef DEBUG
        qore_dbg_ws_advanced(-static_cast<int64_t>(std::min(bytes, advanced)));
#endif
        advanced -= std::min(bytes, advanced);
        ask = markWaitingLocked();
    }
    if (ask) {
        retry();
    }
}

void HttpStreamAdvanceBudget::endClient(const Client* client, size_t bytes) {
    if (isInherited()) {
        return;
    }
    bool ask;
    {
        std::lock_guard<std::mutex> lg(m);
        assert(bytes <= advanced);
#ifdef DEBUG
        qore_dbg_ws_advanced(-static_cast<int64_t>(std::min(bytes, advanced)));
#endif
        advanced -= std::min(bytes, advanced);
        removeLocked(client);
        ask = markWaitingLocked();
    }
    if (ask) {
        retry();
    }
}

void HttpStreamAdvanceBudget::removeClient(const Client* client, size_t bytes) {
    if (isInherited()) {
        return;
    }
    {
        std::lock_guard<std::mutex> lg(m);
        assert(clients);
        --clients;
    }
    endClient(client, bytes);
}

bool HttpStreamAdvanceBudget::markWaitingLocked() {
    if (!waiting) {
        return false;
    }
    for (Entry& e : in_progress) {
        if (e.waiting) {
            e.ask = true;
        }
    }
    return true;
}

bool HttpStreamAdvanceBudget::removeLocked(const Client* client) {
    // the client is found by its address, as its weak reference has expired when it is being destroyed
    bool first = true;
    for (auto i = in_progress.begin(); i != in_progress.end(); ++i) {
        if (i->client == client) {
            if (i->waiting) {
                --waiting;
            }
            in_progress.erase(i);
            return first;
        }
        if (!i->ref.expired()) {
            first = false;
        }
    }
    return false;
}

void HttpStreamAdvanceBudget::retry() {
    // one client at a time, without the lock: a client asked takes the lock again (request()); a client marked by
    // another call meanwhile is asked by this loop or by that call's
    while (true) {
        std::shared_ptr<Client> c;
        {
            std::lock_guard<std::mutex> lg(m);
            for (Entry& e : in_progress) {
                if (e.ask) {
                    e.ask = false;
                    if ((c = e.ref.lock())) {
                        break;
                    }
                }
            }
        }
        if (!c) {
            return;
        }
        c->retryAdvance();
    }
}

namespace {
//! the item data that QueueItemConsumeHook::measure() took on this thread, to be reported by consumed()
thread_local std::vector<std::pair<std::shared_ptr<QoreConsumeHook>, size_t>> queue_item_credit;
}

void QueueItemConsumeHook::record(const void* item, const std::shared_ptr<QoreConsumeHook>& stream_hook,
        size_t bytes) {
    if (!bytes || isInherited()) {
        return;
    }
    std::lock_guard<std::mutex> lg(m);
    auto& e = sizes[item];
    e.first = stream_hook;
    e.second += bytes;
}

void QueueItemConsumeHook::forget(const void* item) {
    if (isInherited()) {
        return;
    }
    std::shared_ptr<QoreConsumeHook> hook;
    size_t bytes = 0;
    {
        std::lock_guard<std::mutex> lg(m);
        auto i = sizes.find(item);
        if (i == sizes.end()) {
            return;
        }
        hook = std::move(i->second.first);
        bytes = i->second.second;
        sizes.erase(i);
    }
    // the item's data is consumed with the item, which was dropped
    if (hook && bytes) {
        hook->consumed(bytes);
    }
}

size_t QueueItemConsumeHook::measure(const QoreValue& v) const {
    const AbstractQoreNode* node = v.getInternalNode();
    if (!node || isInherited()) {
        return 0;
    }
    std::lock_guard<std::mutex> lg(m);
    auto i = sizes.find(node);
    if (i == sizes.end()) {
        return 0;
    }
    size_t rv = i->second.second;
    // an item is reported once: taken, or dropped with the queue; reported to its stream by consumed()
    queue_item_credit.emplace_back(std::move(i->second.first), rv);
    sizes.erase(i);
    return rv;
}

void QueueItemConsumeHook::consumed(size_t bytes) {
    std::vector<std::pair<std::shared_ptr<QoreConsumeHook>, size_t>> items;
    items.swap(queue_item_credit);
    for (auto& i : items) {
        if (i.first) {
            i.first->consumed(i.second);
        }
    }
}

#ifdef DEBUG
void qore_http_stream_credit_orphaned(size_t bytes) {
    qore_dbg_stream_credit_stats.orphaned.fetch_add(bytes, std::memory_order_relaxed);
}
#endif

void Http2Session::setStreamCreditOnConsume(int32_t stream_id) {
    std::lock_guard<std::recursive_mutex> lg(m);
    // a stream that has already ended is not recreated
    Http2StreamInfo* stream = getStream(stream_id);
    if (stream) {
        stream->credit_on_consume = true;
    }
}

size_t Http2Session::setStreamCreditByHook(int32_t stream_id) {
    std::lock_guard<std::recursive_mutex> lg(m);
    Http2StreamInfo* stream = getStream(stream_id);
    if (!stream) {
        return 0;
    }
    // the data received from now on has its stream credit deferred (onDataChunkRecvCallback()).  The data buffered
    // that was credited when it arrived comes first: that which arrived before the deferral began; the stream credit
    // of the rest is deferred (from the request of a WebSocket stream on), and the hook grants it
    size_t held = stream->body.size();
    size_t deferred = 0;
    if (stream->credit_on_consume) {
        auto i = deferred_stream_credit.find(stream_id);
        if (i != deferred_stream_credit.end()) {
            deferred = std::min(held, i->second);
        }
    }
    stream->credit_on_consume = true;
    stream->credit_by_hook = true;
    return held - deferred;
}

std::shared_ptr<HttpStreamAdvanceBudget> Http2Session::getWebSocketAdvanceBudget() {
    std::lock_guard<std::recursive_mutex> lg(m);
    // one of a parent process grants nothing in this one, so the streams of this process have a budget of their own
    if (!ws_advance_budget || ws_advance_budget->isInherited()) {
        ws_advance_budget = std::make_shared<HttpStreamAdvanceBudget>(WS_DEFAULT_MAX_FRAME_SIZE);
    }
    return ws_advance_budget;
}

bool Http2Session::failStream(int32_t stream_id, const char* err, const std::string& desc) {
    std::lock_guard<std::recursive_mutex> lg(m);
    Http2StreamInfo* stream = getStream(stream_id);
    // a stream that has closed can no longer fail: its response is delivered already
    if (!stream || !stream->fail_err.empty() || stream->state == Http2StreamState::Closed) {
        return false;
    }
    stream->fail_err = err;
    stream->fail_desc = desc;
    // the data is discarded and credited as it arrives, as for a response that exceeds its maximum size
    stream->body_too_large = true;
    size_t held = stream->body.size();
    std::vector<char>().swap(stream->body);
    // the client credits the connection as data arrives; the stream credit of the data discarded is granted now if
    // it was deferred (otherwise it was granted as the data arrived)
    if (held && stream->credit_on_consume) {
        creditConsumedStreamData(stream_id, held);
    }
    nghttp2_submit_rst_stream(session, NGHTTP2_FLAG_NONE, stream_id, NGHTTP2_CANCEL);
    return true;
}

size_t Http2Session::creditConsumedStreamData(int32_t stream_id, size_t len) {
    std::lock_guard<std::recursive_mutex> lg(m);
    auto i = deferred_stream_credit.find(stream_id);
    size_t take = (i == deferred_stream_credit.end()) ? 0 : std::min(len, i->second);
#ifdef DEBUG
    if (len > take) {
        qore_dbg_stream_credit_stats.excess.fetch_add(len - take, std::memory_order_relaxed);
    }
#endif
    if (!take) {
        return 0;
    }
    if (!(i->second -= take)) {
        deferred_stream_credit.erase(i);
    }
#ifdef DEBUG
    qore_dbg_stream_credit_credited(take);
#endif
    // a stream that has closed takes no stream credit; nghttp2 refuses it, which is not an error here
    if (session) {
        int rv = nghttp2_session_consume_stream(session, stream_id, take);
        if (rv) {
            printd(5, "creditConsumedStreamData() stream %d: %s\n", stream_id, nghttp2_strerror(rv));
        }
        // nghttp2 queues a WINDOW_UPDATE once half of the window has been consumed; the I/O thread is woken only if
        // the session has something to send (that update, or any other frame that it queued meanwhile)
        if (!nghttp2_session_want_write(session)) {
            return 0;
        }
    }
    return take;
}

int Http2Session::consumeReceivedData(int32_t stream_id, size_t len) {
    std::lock_guard<std::recursive_mutex> lg(m);
    return stream_id
        ? nghttp2_session_consume(session, stream_id, len)
        : nghttp2_session_consume_connection(session, len);
}

int Http2Session::submitPriority(int32_t stream_id, int32_t dependency, int32_t weight,
        bool exclusive, ExceptionSink* xsink) {
    std::lock_guard<std::recursive_mutex> lg(m);
    nghttp2_priority_spec pri_spec;
    nghttp2_priority_spec_init(&pri_spec, dependency, weight, exclusive ? 1 : 0);

    int rv = nghttp2_submit_priority(session, NGHTTP2_FLAG_NONE, stream_id, &pri_spec);
    if (rv != 0) {
        if (xsink) {
            xsink->raiseException("HTTP2-ERROR", "failed to submit PRIORITY: %s",
                nghttp2_strerror(rv));
        }
        return -1;
    }

    // Update stream info
    Http2StreamInfo* stream = getStream(stream_id);
    if (stream) {
        stream->weight = weight;
        stream->dependency = dependency;
        stream->exclusive = exclusive;
    }

    return 0;
}

Http2Session::KeepOpenOnPeerEofGuard::KeepOpenOnPeerEofGuard(qore_socket_private* s, bool enable)
        : sock(enable ? s : nullptr), prev(sock ? sock->getKeepOpenOnPeerEof() : false) {
    if (sock && !prev) {
        sock->setKeepOpenOnPeerEof(true);
    }
}

Http2Session::KeepOpenOnPeerEofGuard::~KeepOpenOnPeerEofGuard() {
    if (sock && !prev) {
        sock->setKeepOpenOnPeerEof(false);
    }
}

void Http2Session::recordDeferredIoError(ExceptionSink* xsink) {
    if (!xsink || !*xsink) {
        return;
    }
    std::lock_guard<std::recursive_mutex> lg(m);
    if (!deferred_io_err.empty()) {
        return;
    }
    const QoreValue err_val = xsink->getExceptionErr();
    if (err_val.getType() == NT_STRING) {
        QoreStringNodeValueHelper err(err_val);
        deferred_io_err = err->c_str();
    } else {
        deferred_io_err = "HTTP2-ERROR";
    }
    const QoreValue desc_val = xsink->getExceptionDesc();
    if (desc_val.getType() == NT_STRING) {
        QoreStringNodeValueHelper desc(desc_val);
        deferred_io_desc = desc->c_str();
    } else {
        deferred_io_desc = "deferred HTTP/2 I/O error";
    }
    const QoreValue arg_val = xsink->getExceptionArg();
    if (!arg_val.isNothing()) {
        deferred_io_arg = arg_val.refSelf();
    }
}

void Http2Session::recordDeferredPeerEof() {
    std::lock_guard<std::recursive_mutex> lg(m);
    deferred_peer_eof = true;
}

int Http2Session::sendPendingData(int timeout_ms, ExceptionSink* xsink) {
    std::lock_guard<std::recursive_mutex> lg(m);
    if (!deferred_io_err.empty()) {
        xsink->raiseExceptionArg(deferred_io_err.c_str(), deferred_io_arg.refSelf(), "%s",
            deferred_io_desc.c_str());
        return -1;
    }
    // report watched responses whose END_STREAM frame has been written on every exit, after the lock is acquired
    // and before it is released
    struct ResponseSendWatchUpdater {
        Http2Session& h2;
        //! true if the connection waited for its client before the send
        bool was_waiting;
        ResponseSendWatchUpdater(Http2Session& h2) : h2(h2),
                was_waiting(h2.pump_send_rate.enabled() && h2.isConnectionWaitingUnlocked(-1)) {
        }
        ~ResponseSendWatchUpdater() {
            h2.updateResponseSendWatches();
            h2.updateClientSendProgress();
            h2.updateHttpProgress();
            // the bounded bodies whose END_STREAM frame has been written are done (qore#7653)
            h2.updateBoundBodiesWritten();
            // a body whose source has no data ready, and whose data that its client held back has been sent now,
            // waits for its source: the end of the wait is recorded now, as no check of the I/O thread may follow
            // before the source is readable again (qore#7809)
            if (was_waiting) {
                h2.endSendRateWaitIfIdleUnlocked();
            }
        }
    } response_send_watch_updater(*this);
    [[maybe_unused]] size_t pending = send_buffer.size() - send_offset;
    printd(5, "sendPendingData() want_write=%d isServer=%d timeout_ms=%d pending=%zu\n",
        nghttp2_session_want_write(session), is_server, timeout_ms, pending);
    // The output of nghttp2 is collected and written in rounds: a round stops collecting at the high-water mark,
    // and the next one runs only if the socket took the whole buffer; when the socket would block, the rest stays in
    // nghttp2 until the socket is writable again
    while (true) {
        // First, collect data from nghttp2; drain until it reports no more data.
        // We intentionally loop until nghttp2_session_mem_send* returns 0 to avoid
        // relying on nghttp2_session_want_write() as a loop condition.
        // only the debug log reads it
        [[maybe_unused]] size_t total_collected = 0;
        // set when collection stopped at the high-water mark with output left in nghttp2
        const bool retrying = send_offset < send_buffer.size();
        bool capped = retrying;
        // SSL_MODE_ACCEPT_MOVING_WRITE_BUFFER still requires the same bytes and length on a retry.
        // Leave new output in nghttp2 until the TLS write has accepted its original buffer.
        while (!retrying) {
            // nghttp2 serializes DATA only when it is asked for output: the output is taken only while the unwritten
            // part of the buffer is below the high-water mark, so that a peer that does not read (whatever window it
            // grants) leaves the rest in the streams' pending data, where its limits apply (issue #5819)
            if (send_buffer.size() - send_offset >= SEND_BUFFER_HIGH_WATER) {
                capped = true;
                break;
            }
#ifdef DEBUG
            // dbg_http2_hold_stream_reset(): the session's frames, the RST_STREAM of the held stream among them, stay
            // in nghttp2 until the hold ends, as when the I/O thread has not run yet since the reset (qore#7532)
            if (dbgStreamResetHeld()) {
                break;
            }
#endif
            const uint8_t* data;
#ifdef QORE_USE_NGHTTP2_MEM_SEND2
            nghttp2_ssize len = nghttp2_session_mem_send2(session, &data);
#else
            ssize_t len = nghttp2_session_mem_send(session, &data);
#endif
            printd(5, "sendPendingData() nghttp2_session_mem_send len=%zd\n", (ssize_t)len);
            if (len < 0) {
                response_end_streams_serialized.clear();
                bound_data_frames_serialized.clear();
#ifdef QORE_USE_NGHTTP2_MEM_SEND2
                xsink->raiseException("HTTP2-ERROR", "nghttp2_session_mem_send2 failed: %s",
#else
                xsink->raiseException("HTTP2-ERROR", "nghttp2_session_mem_send failed: %s",
#endif
                    nghttp2_strerror(static_cast<int>(len)));
                return -1;
            }
            if (len == 0) {
                break;
            }
            const uint64_t output_start_pos = send_buffer_base + send_buffer.size();
            send_buffer.insert(send_buffer.end(), data, data + len);
            total_collected += len;
            for (auto& progress : http_progress_serialized) {
                http_progress_frames.push_back({std::move(progress), output_start_pos,
                    send_buffer_base + send_buffer.size()});
            }
            http_progress_serialized.clear();
            if (!client_frames_serialized.empty()) {
                uint64_t frame_end_pos = send_buffer_base + send_buffer.size();
                for (auto& csf : client_frames_serialized) {
                    csf.end_pos = frame_end_pos;
                    auto& prog = client_send_progress[csf.stream_id];
                    prog.has_send_progress = true;
                    prog.pending_frames.push_back(csf);
                }
                client_frames_serialized.clear();
            }
        }

        // nghttp2 reports a frame as sent while returning its data, so each END_STREAM frame of a watched response
        // serialized in this pass is in the buffer now
        for (int32_t stream_id : response_end_streams_serialized) {
            auto i = response_send_watches.find(stream_id);
            if (i != response_send_watches.end()) {
                i->second.end_pos = send_buffer_base + send_buffer.size();
                i->second.end_pos_set = true;
            }
            auto bi = bound_bodies.find(stream_id);
            if (bi != bound_bodies.end()) {
                bi->second.end_pos = send_buffer_base + send_buffer.size();
                bi->second.end_pos_set = true;
            }
        }
        response_end_streams_serialized.clear();

        if (!bound_data_frames_serialized.empty()) {
            // conservatively mark the end of the whole collection pass; safe because the send rate is connection-wide
            // (conn_client_taken), so it cannot cause a false disconnect while the connection is writing (qore#9520)
            uint64_t buf_end = send_buffer_base + send_buffer.size();
            for (int32_t stream_id : bound_data_frames_serialized) {
                auto bi = bound_bodies.find(stream_id);
                if (bi != bound_bodies.end()) {
                    bi->second.data_end_pos = buf_end;
                }
            }
            bound_data_frames_serialized.clear();
        }

        // Compact send buffer when consumed prefix exceeds threshold
        if (!retrying && send_offset > SEND_BUFFER_COMPACTION_THRESHOLD) {
            send_buffer.erase(send_buffer.begin(), send_buffer.begin() + send_offset);
            send_buffer_base += send_offset;
            send_offset = 0;
        }

        pending = send_buffer.size() - send_offset;
        printd(5, "sendPendingData() collected %zu bytes from nghttp2, pending=%zu\n",
            total_collected, pending);

#ifdef DEBUG
        // held output stays in the send buffer (dbgHoldWrites(); qore#7653), except for the bytes that
        // dbgAllowHeldWrites() lets through (qore#9520)
        size_t dbg_budget = SIZE_MAX;
        if (dbg_hold_writes.load(std::memory_order_acquire)) {
            int64_t budget = dbg_write_budget.load(std::memory_order_acquire);
            if (budget <= 0) {
                break;
            }
            dbg_budget = static_cast<size_t>(budget);
        }
        // takes the bytes written from the budget; returns true when it is used up
        auto dbg_use_budget = [this, &dbg_budget](size_t sent) -> bool {
            if (dbg_budget == SIZE_MAX) {
                return false;
            }
            size_t used = sent < dbg_budget ? sent : dbg_budget;
            dbg_budget -= used;
            dbg_write_budget.fetch_sub(static_cast<int64_t>(used), std::memory_order_acq_rel);
            return !dbg_budget;
        };
#endif
        // Send buffered data using proper async I/O pattern (like SocketSendPollState::continuePoll)
        if (send_offset < send_buffer.size()) {
            printd(5, "sendPendingData() sending %zu bytes to socket (ssl=%p)\n", pending,
                sock->ssl.load(std::memory_order_relaxed));
            {
                size_t off = send_offset;
                int count = 0;
                while (off + 9 <= send_buffer.size() && count < 32) {
                    const uint8_t* hdr = reinterpret_cast<const uint8_t*>(&send_buffer[off]);
                    uint32_t length = (uint32_t(hdr[0]) << 16) | (uint32_t(hdr[1]) << 8) | uint32_t(hdr[2]);
                    [[maybe_unused]] uint8_t type = hdr[3];
                    [[maybe_unused]] uint8_t flags = hdr[4];
                    [[maybe_unused]] uint32_t stream_id = ((uint32_t(hdr[5]) & 0x7f) << 24) | (uint32_t(hdr[6]) << 16)
                        | (uint32_t(hdr[7]) << 8) | uint32_t(hdr[8]);
                    printd(5, "sendPendingData() frame[%d] len=%u type=%u flags=0x%x stream_id=%u\n",
                        count, length, type, flags, stream_id);
                    size_t frame_size = 9 + length;
                    if (off + frame_size > send_buffer.size()) {
                        printd(5, "sendPendingData() frame[%d] truncated: off=%zu frame_size=%zu buf=%zu\n",
                            count, off, frame_size, send_buffer.size());
                        break;
                    }
                    off += frame_size;
                    ++count;
                }
            }

            // the descriptor and the TLS connection stay valid while another thread closes the socket
            qore_socket_private::IoUseHelper io_use(*sock);
            // Always use non-blocking mode for async I/O
            OptionalNonBlockingHelper nbh(*sock, true, xsink);
            if (*xsink) {
                return -1;
            }

            // Loop until buffer consumed or we need to poll
            while (send_offset < send_buffer.size()) {
                ssize_t rc;
                size_t to_send = send_buffer.size() - send_offset;
#ifdef DEBUG
                if (to_send > dbg_budget) {
                    to_send = dbg_budget;
                }
#endif
                if (SSLSocketHelper* ssl = io_use.getSsl()) {
                    // Use doNonBlockingIo for proper async SSL I/O
                    // Returns: SOCK_POLLIN/SOCK_POLLOUT if need to poll, 0 if done, < 0 on error
                    size_t real_io = 0;
                    printd(5, "sendPendingData() calling doNonBlockingIo to_send=%zu\n", to_send);
#ifdef DEBUG
                    // dbg_http2_client_tls_write_waits_read(): the write waits for the socket to be readable without
                    // writing, as when a TLS read retry is pending (qore#8058)
                    int dbg_waits = is_server ? 0 : qore_dbg_h2_client_tls_write_waits_read.load();
                    while (dbg_waits > 0 && !qore_dbg_h2_client_tls_write_waits_read.compare_exchange_weak(dbg_waits,
                            dbg_waits - 1)) {
                    }
                    if (dbg_waits > 0) {
                        rc = SOCK_POLLIN;
                    } else
#endif
                    rc = ssl->sendNonBlocking(xsink, "sendPendingData",
                        const_cast<char*>(reinterpret_cast<const char*>(send_buffer.data() + send_offset)),
                        to_send, real_io, tls_awaiting_drain);
                    printd(5, "sendPendingData() doNonBlockingIo rc=%zd real_io=%zu xsink=%d\n", rc, real_io, (int)*xsink);
                    if (*xsink) {
                        return -1;
                    }

                    // Advance offset past sent data
                    if (real_io > 0) {
                        send_offset += real_io;
                        printd(5, "sendPendingData() sent %zu bytes, remaining=%zu\n",
                            real_io, send_buffer.size() - send_offset);
                    }
#ifdef DEBUG
                    if (dbg_use_budget(real_io)) {
                        break;
                    }
#endif

                    if (!rc) {
                        // Data was written successfully and SSL doesn't need to poll - continue loop
                        continue;
                    }
                    if (rc == SOCK_POLLOUT || rc == SOCK_POLLIN) {
                        // SSL needs to wait for socket - return the actual poll direction
                        // Note: SOCK_POLLIN can happen during TLS renegotiation even when writing
                        printd(5, "sendPendingData() SSL needs poll for %s, remaining=%zu\n",
                            rc == SOCK_POLLIN ? "POLLIN" : "POLLOUT", send_buffer.size() - send_offset);
                        return rc;  // Return actual poll direction needed
                    }
                    // the TLS layer returns an error code only with an exception
                    // (SSLSocketHelper::doNonBlockingIo()); the unsent data must never be reported as sent
                    assert(!"the TLS layer returned an error code without an exception");
                    xsink->raiseException("SOCKET-SSL-ERROR", "error in sendPendingData(): the TLS layer returned "
                        "code %zd without an exception", rc);
                    return -1;
                } else {
                    // Non-SSL: use regular send
                    rc = ::send(io_use.getDescriptor(), send_buffer.data() + send_offset, to_send, 0);
                    printd(5, "sendPendingData() send rc=%zd errno=%d\n", rc, errno);
                    if (rc >= 0) {
                        // Advance offset past sent data
                        if (rc > 0) {
                            send_offset += rc;
                        }
#ifdef DEBUG
                        if (dbg_use_budget(static_cast<size_t>(rc))) {
                            break;
                        }
#endif
                        continue;
                    }
                    sock_get_error();
                    if (errno == EINTR) {
                        continue;
                    }
                    if (errno == EAGAIN
#ifdef EWOULDBLOCK
                        || errno == EWOULDBLOCK
#endif
                    ) {
                        // Would block - signal poll needed
                        printd(5, "sendPendingData() socket would block, remaining=%zu\n",
                            send_buffer.size() - send_offset);
                        return SOCK_POLLOUT;  // Need to poll for POLLOUT and retry
                    }
                    xsink->raiseErrnoException("SOCKET-SEND-ERROR", errno, "error while sending HTTP/2 data");
                    return -1;
                }
            }

            printd(5, "sendPendingData() all data sent, buffer empty\n");
        } else {
            printd(5, "sendPendingData() no data to send\n");
        }
        // another round only if collection stopped at the mark and the socket took the whole buffer
        if (!capped || send_offset < send_buffer.size()) {
            break;
        }
    }

    // Release memory when fully drained to prevent long-lived idle connections
    // from holding onto large send buffer allocations
    if (send_offset == send_buffer.size()) {
        bool had_data = !send_buffer.empty();
        send_buffer_base += send_buffer.size();
        send_buffer.clear();
        send_offset = 0;
        // a waiter for a stream's data to be sent (streamSendFlushed()) waits for the send buffer as well
        if (had_data) {
            notifyStreamDrain();
        }
    }

    printd(5, "sendPendingData() complete, want_write=%d pending=%zu\n",
        nghttp2_session_want_write(session), send_buffer.size() - send_offset);
    return 0;
}

int Http2Session::receiveData(int timeout_ms, ExceptionSink* xsink, int* poll_events) {
    // Fast-path bail-out when the owning socket is closing (or has
    // closed).  Without this check a caller racing Socket::close() can
    // enter the controller receive path and wait for the full timeout_ms
    // on an fd that's about to be shut down, even though the pre-close fd
    // shutdown in qore_socket_private::prepareForClose() would make the
    // wait return errno=EPIPE almost immediately; skip the pointless
    // round-trip.
    if (poll_events) {
        *poll_events = 0;
    }
    if (session_closed_.load(std::memory_order_acquire)) {
        return 1;  // connection closed — matches the EOF return value
    }
    bool hit_deferred_eof = false;
    {
        std::lock_guard<std::recursive_mutex> lg(m);
        if (!deferred_io_err.empty()) {
            xsink->raiseExceptionArg(deferred_io_err.c_str(), deferred_io_arg.refSelf(), "%s",
                deferred_io_desc.c_str());
            return -1;
        }
        hit_deferred_eof = deferred_peer_eof;
    }
    if (hit_deferred_eof) {
        // Close the socket on recorded peer EOF outside m when keep_open_on_eof is not set,
        // matching SocketRecvSomePollState's normal EOF close so callers that do not close
        // the socket themselves never leave a descriptor open (qore#9967).
        if (sock && !sock->getKeepOpenOnPeerEof() && !sock->getSsl()) {
            sock->prepareForClose();
            sock->close();
        }
        return 1;
    }

    // Do NOT hold Http2Session::m during the blocking controller receive.
    //
    // Lock-order deadlock rationale (macOS Http2.qtest hang seen on
    // job 170360): two worker-path/IO-path contention points take the
    // two mutexes in opposite orders:
    //   - IO thread (this function):   Http2Session::m  ->  socket->priv->m (via receive)
    //   - worker (submitHttp2Request): socket->priv->m  →  Http2Session::m
    // With socket I/O holding session->m across a readiness wait, a
    // concurrent submitHttp2Request from a worker thread can hold the
    // socket outer mutex while waiting for session->m, while the IO thread
    // holds session->m and needs the socket outer mutex to resume.
    //
    // Socket receive does not touch nghttp2_session state; only
    // nghttp2_session_mem_recv below does, and we reacquire m for that.
    printd(5, "receiveData() ENTRY fd=%d isServer=%d timeout_ms=%d\n", sock->sock.load(), is_server, timeout_ms);

    bool timed_out = false;
    SimpleRefHolder<BinaryNode> data(qore_on_async_io_thread()
        ? http2_socket_recv_some_on_io_thread(sock, 16384, timed_out, io_read, poll_events, xsink)
        : http2_socket_exec_recv_some(sock, 16384, timeout_ms, shared_from_this(), io_read, poll_events,
            timed_out, xsink));
    if (*xsink) {
        printd(5, "receiveData() error xsink=%d\n", (int)*xsink);
        if (http2DebugEnabled()) {
            fprintf(stderr, "HTTP2 DEBUG: receiveData() session=%p tid=%d releasing lock (recv error)\n",
                this, q_gettid());
            fflush(stderr);
        }
        return -1;
    }
    if (timed_out) {
        if (poll_events && !*poll_events) {
            *poll_events = SOCK_POLLIN;
        }
        printd(5, "receiveData() timeout (no data)\n");
        if (http2DebugEnabled()) {
            fprintf(stderr, "HTTP2 DEBUG: receiveData() session=%p tid=%d releasing lock (timeout)\n",
                this, q_gettid());
            fflush(stderr);
        }
        return 0;  // Not an error, just no data available
    }

    ssize_t len = static_cast<ssize_t>(data->size());
    printd(5, "receiveData() recv len=%zd fd=%d isServer=%d xsink=%d\n", len, sock->sock.load(), is_server,
        static_cast<int>(*xsink));
    if (len == 0) {
        // EOF received - connection was closed by peer
        printd(5, "receiveData() len=0 (connection closed by peer)\n");
        if (http2DebugEnabled()) {
            fprintf(stderr, "HTTP2 DEBUG: receiveData() session=%p tid=%d releasing lock (EOF)\n",
                this, q_gettid());
            fflush(stderr);
        }
        return 1;  // Connection closed - distinct from timeout (0)
    }
    if (len >= 9) {
        uint8_t* hdr = reinterpret_cast<uint8_t*>(const_cast<void*>(data->getPtr()));
        uint32_t flen = (uint32_t(hdr[0]) << 16) | (uint32_t(hdr[1]) << 8) | uint32_t(hdr[2]);
        [[maybe_unused]] uint8_t ftype = hdr[3];
        [[maybe_unused]] uint8_t fflags = hdr[4];
        [[maybe_unused]] uint32_t fstream = ((uint32_t(hdr[5]) & 0x7f) << 24) | (uint32_t(hdr[6]) << 16)
            | (uint32_t(hdr[7]) << 8) | uint32_t(hdr[8]);
        if (local_settings.max_frame_size && flen > local_settings.max_frame_size) {
            printd(5, "receiveData() first frame header len=%u type=%u flags=0x%x stream_id=%u local_max=%u\n",
                flen, ftype, fflags, fstream, local_settings.max_frame_size);
        }
    }

    // Now acquire m for the stateful nghttp2 call; socket I/O above ran
    // without holding it to avoid the lock-order deadlock with worker-
    // thread submitHttp2Request (see the comment at entry of this
    // function).
    // data was received on the connection; see qore_socket_private::last_data_recv_us
    if (len > 0 && sock) {
        sock->markDataReceived();
    }
#ifdef DEBUG
    struct ClientStreamClosedGuard {
        std::atomic<bool>& flag;
        ~ClientStreamClosedGuard() {
            if (flag.exchange(false, std::memory_order_acq_rel)) {
                qore_dbg_http_hold(QoreDbgHttpHoldPoint::ClientStreamClosed);
            }
        }
    };
    ClientStreamClosedGuard stream_closed_guard{dbg_stream_closed_in_recv};
#endif
    std::lock_guard<std::recursive_mutex> lg(m);
    ssize_t rv = nghttp2_session_mem_recv(session,
        reinterpret_cast<uint8_t*>(const_cast<void*>(data->getPtr())), len);
    printd(5, "receiveData() nghttp2_session_mem_recv rv=%zd (input len=%zd)\n", rv, len);
    if (rv < 0) {
        printd(1, "receiveData() nghttp2_session_mem_recv error: %s (rv=%zd)\n",
            nghttp2_strerror(static_cast<int>(rv)), rv);
        xsink->raiseException("HTTP2-ERROR", "nghttp2_session_mem_recv failed: %s",
            nghttp2_strerror(static_cast<int>(rv)));
        if (http2DebugEnabled()) {
            fprintf(stderr, "HTTP2 DEBUG: receiveData() session=%p tid=%d releasing lock (error)\n",
                this, q_gettid());
            fflush(stderr);
        }
        return -1;
    }

    if (http2DebugEnabled()) {
        fprintf(stderr, "HTTP2 DEBUG: receiveData() session=%p tid=%d releasing lock (success)\n",
            this, q_gettid());
        fflush(stderr);
    }
    return 0;
}

bool Http2Session::hasPendingBodyData(int32_t stream_id) const {
    std::lock_guard<std::recursive_mutex> lg(m);
    return pending_body_data.find(stream_id) != pending_body_data.end();
}

bool Http2Session::hasSocketBufferedData() const {
    if (sock->buflen > 0) {
        return true;
    }
    qore_socket_private::SslRef ssl = sock->getSsl();
    return ssl && ssl->pending() > 0;
}

Http2StreamInfo* Http2Session::getStream(int32_t stream_id) {
    std::lock_guard<std::recursive_mutex> lg(m);
    auto it = streams.find(stream_id);
    if (it != streams.end()) {
        return it->second.get();
    }
    return nullptr;
}

BinaryNode* Http2Session::takeStreamData(int32_t stream_id, size_t max_bytes, ExceptionSink* xsink,
        bool credit_deferred, bool* credit_due) {
    if (credit_due) {
        *credit_due = false;
    }
    std::lock_guard<std::recursive_mutex> lg(m);
    (void)xsink;
    auto it = streams.find(stream_id);
    if (it == streams.end() || it->second->body.empty()) {
        return nullptr;
    }

    size_t avail = it->second->body.size();
    size_t take = (!max_bytes || max_bytes > avail) ? avail : max_bytes;
    if (!take) {
        return nullptr;
    }

    SimpleRefHolder<BinaryNode> rv(new BinaryNode());
    rv->append(it->second->body.data(), take);
    it->second->body.erase(it->second->body.begin(), it->second->body.begin() + take);
    // a caller that hands the data to its consumer directly (not through a Channel or Queue with a consume hook)
    // has it consumed now: its deferred stream credit is granted (issue #5820); the I/O thread sends the update
    // the data of a stream whose frame state's hook grants the credit is credited by the hook (setStreamCreditByHook())
    if (credit_deferred && it->second->credit_on_consume && !it->second->credit_by_hook
            && creditConsumedStreamData(stream_id, take) && credit_due) {
        *credit_due = true;
    }
    // the last data of a closed tunnel whose dispatch has returned: nothing needs its record any more (qore#7770);
    // the caller then sees the stream as closed (isStreamClosed())
    if (is_server && it->second->is_connect && it->second->tunnel_released && it->second->body.empty()
            && it->second->state == Http2StreamState::Closed) {
        printd(5, "takeStreamData(%d) removing the closed CONNECT tunnel\n", stream_id);
        ws_close_records->remove(stream_id);
        boundTunnelResetLocked(stream_id);
        streams.erase(it);
    }
    return rv.release();
}

void Http2Session::sendStreamCredit(const std::string& route_key) {
    // only the thread that owns the socket writes to it: it is woken to send the update, and the wake-up runs its
    // poll operation again, which writes what the session has to send
    qore_http_stream_wake_socket(route_key);
}

Http2StreamInfo* Http2Session::getOrCreateStream(int32_t stream_id) {
    std::lock_guard<std::recursive_mutex> lg(m);
    auto it = streams.find(stream_id);
    if (it != streams.end()) {
        return it->second.get();
    }
    auto info = std::make_unique<Http2StreamInfo>(stream_id);
    info->max_body_size = max_request_body_size.load(std::memory_order_relaxed);
    Http2StreamInfo* ptr = info.get();
    streams[stream_id] = std::move(info);
    return ptr;
}

void Http2Session::markStreamComplete(int32_t stream_id) {
    Http2StreamInfo* stream_ptr = nullptr;
    StreamCompleteCallback callback_copy;
    bool should_erase_after_callback = false;

    {
        std::lock_guard<std::recursive_mutex> lg(m);
        auto it = streams.find(stream_id);
        if (it == streams.end()) {
            return;
        }

        // Prevent duplicate entries in completed_streams
        if (it->second->marked_complete) {
            printd(5, "markStreamComplete(%d) already marked complete, skipping\n", stream_id);
            return;
        }
        it->second->marked_complete = true;
        stream_ptr = it->second.get();

        // If stream was dispatched via headers-only mode, the handler is reading DATA
        // incrementally. Keep stream in map for continued DATA accumulation; don't push
        // to completed_streams or erase.
        if (it->second->dispatched) {
            printd(5, "markStreamComplete(%d) dispatched stream, keeping in map\n", stream_id);
            if (http2DebugEnabled()) {
                fprintf(stderr, "HTTP2 DEBUG: markStreamComplete stream=%d dispatched, keeping in map\n",
                    stream_id);
                fflush(stderr);
            }
            return;
        }

        // In headers-only mode, if headers are complete but the stream hasn't been
        // dispatched yet (e.g., HEADERS + DATA + END_STREAM arrived in one batch),
        // keep the stream in the map so takeHeadersReadyStreamCopy() can find it.
        if (headers_only_mode && it->second->headers_complete) {
            printd(5, "markStreamComplete(%d) headers-only mode, keeping in map for dispatch\n",
                stream_id);
            return;
        }

        bool is_connect = it->second->is_connect;

        // Copy callback to invoke outside the lock
        callback_copy = stream_complete_callback;

        if (callback_copy) {
            // When using callback mechanism, don't push to completed_streams.
            // Erase stream after callback completion:
            // - Server mode: erase non-CONNECT streams (CONNECT needed to detect closes)
            // - Client mode: DO NOT erase — the stream may be in "half-closed
            //   (remote)" state (server sent END_STREAM but client hasn't yet).
            //   Per RFC 7540 section 5.1, the client can still send DATA on a
            //   half-closed (remote) stream.  Erasing here races with the
            //   client calling sendStreamData() / submitTrailers() on a stream
            //   whose response was just processed, causing spurious
            //   "stream N not found" errors.  The stream is erased later by
            //   onStreamCloseCallback() when both sides have sent END_STREAM
            //   (or RST_STREAM).  Matches the no-callback client path below
            //   and the design requirement documented in
            //   design/http3-client-bidi-streaming.md.
            should_erase_after_callback = is_server && !is_connect;
            if (http2DebugEnabled()) {
                fprintf(stderr, "HTTP2 DEBUG: markStreamComplete stream=%d using callback "
                    "(erase_after=%d)\n", stream_id, should_erase_after_callback ? 1 : 0);
                fflush(stderr);
            }
        } else {
            // No callback - use completed_streams queue
            if (is_connect) {
                // CONNECT streams: copy to completed_streams, keep original in map
                // because CONNECT streams are long-lived tunnels that need the stream
                // state for continued I/O
                auto copy = std::make_unique<Http2StreamInfo>(*it->second);
                completed_streams.push(std::move(copy));
            } else if (!is_server) {
                // Client non-CONNECT: copy to completed_streams for takeCompletedStream().
                // Do NOT erase the original — the stream may be in "half-closed (remote)"
                // state (server sent END_STREAM but client hasn't yet).  Per RFC 7540
                // section 5.1, the client can still send DATA on a half-closed (remote)
                // stream.  The stream is erased later by onStreamCloseCallback() when
                // both sides have sent END_STREAM (or RST_STREAM).
                auto copy = std::make_unique<Http2StreamInfo>(*it->second);
                completed_streams.push(std::move(copy));
            } else {
                completed_streams.push(std::move(it->second));
                streams.erase(it);
            }
            if (http2DebugEnabled()) {
                fprintf(stderr, "HTTP2 DEBUG: markStreamComplete stream=%d is_connect=%d completed=%zu\n",
                    stream_id, is_connect ? 1 : 0, completed_streams.size());
                fflush(stderr);
            }
        }
    }

    // Invoke stream completion callback outside the lock to avoid deadlocks
    if (callback_copy) {
        ExceptionSink xsink;
        callback_copy(stream_id, stream_ptr, &xsink);
        // Ignore any exceptions from the callback

        // Now erase server-side non-CONNECT streams to prevent memory leak
        if (should_erase_after_callback) {
            std::lock_guard<std::recursive_mutex> lg(m);
            streams.erase(stream_id);
            if (http2DebugEnabled()) {
                fprintf(stderr, "HTTP2 DEBUG: markStreamComplete stream=%d erased after callback\n",
                    stream_id);
                fflush(stderr);
            }
        }
    }
}

std::unique_ptr<Http2StreamInfo> Http2Session::takeCompletedStream() {
    std::lock_guard<std::recursive_mutex> lg(m);
    if (completed_streams.empty()) {
        return nullptr;
    }
    auto stream = std::move(completed_streams.front());
    completed_streams.pop();
    if (http2DebugEnabled()) {
        fprintf(stderr, "HTTP2 DEBUG: takeCompletedStream stream=%d remaining=%zu\n",
            stream ? stream->stream_id : -1, completed_streams.size());
        fflush(stderr);
    }
    return stream;
}

void Http2Session::setHeadersOnlyMode(bool v) {
    std::lock_guard<std::recursive_mutex> lg(m);
    headers_only_mode = v;
    if (v && is_server) {
        for (auto& [sid, stream] : streams) {
            if (stream && !stream->dispatched) {
                stream->credit_on_consume = true;
            }
        }
    }
}


bool Http2Session::serveFastRoute(Http2StreamInfo& stream) {
    if (stream.is_connect) {
        return false;
    }
    std::shared_ptr<HttpFastContext> fast_ctx = sock->getFastContext();
    if (!fast_ctx) {
        return false;
    }
    HttpFastContext::Snapshot fast = fast_ctx->get();
    std::shared_ptr<HttpFastRoutes>& routes = fast.routes;
    if (!routes) {
        return false;
    }

#ifndef NDEBUG
    // debug builds: Qore code and blocking waits assert if reached from here
    FastRouteScope fast_route_scope;
#endif

    // the request as the core sees it: a view of the stream's strings (which outlive the call)
    HttpFastRequestView view;
    view.method = stream.method;
    view.path = stream.path;
    view.http_version = "2";
    auto find = [&stream](const char* name) -> const std::vector<std::string>* {
        auto i = stream.headers.find(name);
        return i == stream.headers.end() ? nullptr : &i->second;
    };
    if (const std::vector<std::string>* v = find("content-length")) {
        if (v->size() != 1) {
            // repeated: not a request for a fast route
            return false;
        }
        view.content_length = std::string_view((*v)[0]);
    }
    if (const std::vector<std::string>* v = find("connection")) {
        view.connection = v->empty() ? std::string_view() : std::string_view((*v)[0]);
    }
    view.has_transfer_encoding = find("transfer-encoding") != nullptr;
    view.has_expect = find("expect") != nullptr;
    view.has_upgrade = find("upgrade") != nullptr || find("http2-settings") != nullptr;
    // a target that the normal path refuses with 400 (qore#6554)
    view.invalid_text = !qore_http_target_text_valid(stream.path.data(), stream.path.size());

    HttpFastFallback why;
    std::shared_ptr<const HttpFastResponse> response = routes->matchH2(view, why);
    if (!response) {
        return false;
    }

    int us;
    int64 epoch_s = q_epoch_us(us);
    const std::string& body = response->getBody();
    // the response to a HEAD request has the headers of the response to a GET request (with its content-length), and no
    // body (RFC 9110 section 9.3.2)
    const size_t body_size = stream.method == "HEAD" ? 0 : body.size();
    ExceptionSink xs;
    if (submitResponse(stream.stream_id, response->getCode(), response->getH2Headers(epoch_s, fast.extra.get()), body.data(),
            body_size, &xs) || xs) {
        // the stream could not be answered here: the normal path takes it (the exception is dropped)
        xs.clear();
        return false;
    }
    stream.fast_served = true;
    // closing the stream must not report the request as complete
    stream.marked_complete = true;
    return true;
}

std::unique_ptr<Http2StreamInfo> Http2Session::takeHeadersReadyStreamCopy() {
    std::lock_guard<std::recursive_mutex> lg(m);
    for (auto& [id, info] : streams) {
        if (info->headers_complete && !info->dispatched && !info->fast_served) {
            // Copy stream info for the caller (headers, method, path, etc.)
            auto copy = std::make_unique<Http2StreamInfo>(*info);
            // Clear body on the COPY: any DATA that arrived with HEADERS stays
            // in the original for readHttp2StreamDataBlock() to return.
            // getOutput() skips body for H2S_HEADERS_READY mode to prevent
            // duplicate data delivery.
            copy->body.clear();
            info->dispatched = true;
            printd(5, "takeHeadersReadyStreamCopy(%d)\n", id);
            return copy;
        }
    }
    return nullptr;
}

void Http2Session::setRecordResponseHeaderEvents(bool v) {
    std::lock_guard<std::recursive_mutex> lg(m);
    record_response_header_events = v;
}

void Http2Session::recordResponseHeaderEvent(const Http2StreamInfo& stream) {
    std::lock_guard<std::recursive_mutex> lg(m);
    if (!record_response_header_events || is_server) {
        return;
    }
    pending_header_events.push_back({stream.stream_id, stream.status_code, stream.headers});
}

bool Http2Session::isTrailerBlock(const nghttp2_frame& frame, const Http2StreamInfo& stream) const {
    assert(frame.hd.type == NGHTTP2_HEADERS);
    return frame.headers.cat == NGHTTP2_HCAT_HEADERS && (is_server || stream.headers_complete);
}

void Http2Session::skipInterimResponse(Http2StreamInfo& stream) {
    std::lock_guard<std::recursive_mutex> lg(m);
    assert(!is_server && !stream.headers_complete);
    recordResponseHeaderEvent(stream);
    // nothing of an interim response applies to the final one
    stream.headers.clear();
    stream.status_code = 0;
    if (++stream.interim_response_count > QORE_HTTP_MAX_INTERIM_RESPONSES) {
        failStream(stream.stream_id, "HTTP2-RECV-ERROR", "the server sent more than the maximum of "
            + std::to_string(QORE_HTTP_MAX_INTERIM_RESPONSES) + " interim (1xx) responses on HTTP/2 stream "
            + std::to_string(stream.stream_id) + " without sending a final response");
    }
}

void Http2Session::takeResponseHeaderEvents(const std::unordered_set<int32_t>& stream_ids,
        std::vector<Http2ResponseHeaderEvent>& out) {
    std::lock_guard<std::recursive_mutex> lg(m);
    if (pending_header_events.empty()) {
        return;
    }
    std::vector<Http2ResponseHeaderEvent> keep;
    for (auto& event : pending_header_events) {
        if (stream_ids.count(event.stream_id)) {
            out.push_back(std::move(event));
        } else if (streams.find(event.stream_id) != streams.end()) {
            // the request is still registering itself; take the header on a later call
            keep.push_back(std::move(event));
        }
        // a header recorded for a stream that is gone and unclaimed is discarded here
    }
    pending_header_events = std::move(keep);
}

std::unique_ptr<Http2StreamInfo> Http2Session::takeStreamingHeadersReadyCopy() {
    std::lock_guard<std::recursive_mutex> lg(m);
    for (auto& [id, info] : streams) {
        // Non-CONNECT streaming streams that received response headers but haven't
        // yet had a headers-only event dispatched.  CONNECT streams are handled
        // via takeHeadersReadyConnectStreamCopy (which flips @c dispatched).  Using a
        // separate flag here (@c headers_streamed) lets markStreamComplete still
        // fire the completion callback on END_STREAM — @c dispatched would
        // suppress it (see markStreamComplete @ line 1191).
        if (info->headers_complete && !info->headers_streamed
                && info->streaming && !info->is_connect) {
            auto copy = std::make_unique<Http2StreamInfo>(*info);
            // Clear body on the copy: the original keeps any buffered DATA
            // bytes so takeStreamData() returns them on the following
            // intermediate-body push (a duplicate body delivery would double-
            // count bytes for chunked-YAML decoders in ds_get_recv).
            copy->body.clear();
            info->headers_streamed = true;
            printd(5, "takeStreamingHeadersReadyCopy(%d)\n", id);
            return copy;
        }
    }
    return nullptr;
}

bool Http2Session::takeStreamingUndelivered(int32_t stream_id, std::unique_ptr<Http2StreamInfo>& headers,
        std::vector<char>& body) {
    std::lock_guard<std::recursive_mutex> lg(m);
    auto it = streams.find(stream_id);
    if (it == streams.end() || (!it->second->streaming && !it->second->is_connect)) {
        return false;
    }
    Http2StreamInfo& info = *it->second;
    // a tunnel that is completed has not been dispatched: markStreamComplete() does not complete a dispatched one
    assert(!info.is_connect || !info.dispatched);
    // the header precedes the data, as in the read pass (see takeHeadersReadyConnectStreamCopy() and
    // takeStreamingHeadersReadyCopy())
    if (info.headers_complete
            && (info.is_connect ? (!info.dispatched && !info.fast_served) : !info.headers_streamed)) {
        // the body is not copied: it is taken below
        std::vector<char> tmp;
        tmp.swap(info.body);
        try {
            headers = std::make_unique<Http2StreamInfo>(info);
        } catch (...) {
            info.body.swap(tmp);
            throw;
        }
        info.body.swap(tmp);
        if (info.is_connect) {
            info.dispatched = true;
        } else {
            info.headers_streamed = true;
        }
        printd(5, "takeStreamingUndelivered(%d) header\n", stream_id);
    }
    body.clear();
    body.swap(info.body);
    // the caller ends the tunnel with its error: takeStreamingEndStream() does not end it a second time (qore#8139)
    if (info.is_connect) {
        info.end_stream_emitted = true;
    }
    printd(5, "takeStreamingUndelivered(%d) body: %zu bytes\n", stream_id, body.size());
    return true;
}

bool Http2Session::isStreamClosed(int32_t stream_id) const {
    std::lock_guard<std::recursive_mutex> lg(m);
    auto it = streams.find(stream_id);
    if (it == streams.end()) {
        return true;  // Stream not found, treat as closed
    }
    return it->second->state == Http2StreamState::Closed;
}

bool Http2Session::isRequestStreamGone(int32_t stream_id) const {
    std::lock_guard<std::recursive_mutex> lg(m);
    // streams does not tell: without the headers-only mode, a request that was taken has no entry there although its
    // response is still to be sent.  -1: nghttp2 has no such stream: it was closed, or the client has not opened it
    return is_server && session && (stream_id & 1)
        && stream_id <= nghttp2_session_get_last_proc_stream_id(session)
        && nghttp2_session_get_stream_local_close(session, stream_id) == -1;
}

bool Http2Session::isStreamRemoteClosed(int32_t stream_id) const {
    std::lock_guard<std::recursive_mutex> lg(m);
    if (!session) {
        return true;
    }
    return nghttp2_session_get_stream_remote_close(session, stream_id) == 1;
}

bool Http2Session::isStreamLocalOpen(int32_t stream_id) const {
    std::lock_guard<std::recursive_mutex> lg(m);
    // 0: the local side is open; 1: closed; -1: no such stream
    return session && nghttp2_session_get_stream_local_close(session, stream_id) == 0;
}

bool Http2Session::isStreamBodyTooLarge(int32_t stream_id) const {
    std::lock_guard<std::recursive_mutex> lg(m);
    auto it = streams.find(stream_id);
    return it != streams.end() && it->second->body_too_large;
}

QoreHashNode* Http2Session::getStreamTrailers(int32_t stream_id) const {
    std::lock_guard<std::recursive_mutex> lg(m);
    auto it = streams.find(stream_id);
    if (it == streams.end() || it->second->trailers.empty()) {
        return nullptr;
    }
    return httpMultiHeadersToQoreHash(it->second->trailers, true);
}

bool Http2Session::isStreamEndStreamReceived(int32_t stream_id) const {
    std::lock_guard<std::recursive_mutex> lg(m);
    auto it = streams.find(stream_id);
    return it != streams.end() && it->second->end_stream_received;
}

bool Http2Session::isStreamReset(int32_t stream_id) const {
    std::lock_guard<std::recursive_mutex> lg(m);
    auto it = streams.find(stream_id);
    return (it != streams.end() && it->second->reset) || bound_ended_streams.count(stream_id);
}

static void releaseUnreadBodyLocked(Http2StreamInfo& stream) {
    if (!stream.body.empty()) {
        std::vector<char>().swap(stream.body);
    }
}

void Http2Session::cleanupStream(int32_t stream_id) {
    std::lock_guard<std::recursive_mutex> lg(m);
    auto it = streams.find(stream_id);
    if (it != streams.end()) {
        // RFC 7540 §8.3 / RFC 8441: a CONNECT stream is a bidirectional tunnel; after the Qore dispatch closure
        // exits, the stream's entry is kept while the stream is open, or onDataChunkRecvCallback would silently
        // discard subsequent peer-sent frames at `stream == nullptr`.  The entry is removed when the stream closes
        // (onStreamCloseCallback()), as below for the other streams: it was kept for the life of the session before,
        // so that a long-lived connection kept one record for each tunnel it served, and a drain or the end of the
        // session after a GOAWAY never completed (qore#7770)
        // (handler_done is not set for a tunnel: the data of a stream whose handler is done is discarded, but a tunnel
        // is still served after its dispatch has returned)
        if (it->second->is_connect && is_server) {
            if (!it->second->rst_submitted
                    && (it->second->state != Http2StreamState::Closed || !it->second->body.empty())) {
                printd(5, "cleanupStream(%d) keeping the CONNECT tunnel until it closes\n", stream_id);
                if (http2DebugEnabled()) {
                    fprintf(stderr, "HTTP2 DEBUG: cleanupStream stream=%d preserving CONNECT tunnel\n",
                        stream_id);
                    fflush(stderr);
                }
                it->second->tunnel_released = true;
                return;
            }
            printd(5, "cleanupStream(%d) removing the closed CONNECT tunnel\n", stream_id);
            // the record of a reset by the peer is kept: the tunnel is still served after its dispatch, and its next
            // send reports the reset (and removes the record)
            streams.erase(it);
            ws_close_records->remove(stream_id);
            boundTunnelResetLocked(stream_id);
            return;
        }
        if (it->second->is_connect) {
            // a client's CONNECT stream is released by the client itself
            return;
        }
        // the handler is done with the stream, but the stream outlives it while it is open (a response body sent
        // from an InputStream or by a dedicated sender, the rest of a request body that a registered Queue receives,
        // and the report of a reset by the peer need the record), and while a registered Queue has not received the
        // end of the request body: it is removed when it closes or its body consumer is released, whichever is last
        // (a stream that the application has reset is removed at once, as before its RST_STREAM is sent, so that
        // its close is not taken for a reset by the peer)
        if (!it->second->rst_submitted
                && (it->second->state != Http2StreamState::Closed || it->second->body_consumer)) {
            printd(5, "cleanupStream(%d) keeping the stream until it closes (closed: %d body consumer: %d)\n",
                stream_id, it->second->state == Http2StreamState::Closed, it->second->body_consumer);
            it->second->handler_done = true;
            if (!it->second->body_consumer) {
                releaseUnreadBodyLocked(*it->second);
            }
            return;
        }
        printd(5, "cleanupStream(%d) removing dispatched stream\n", stream_id);
        if (http2DebugEnabled()) {
            fprintf(stderr, "HTTP2 DEBUG: cleanupStream stream=%d removing dispatched stream\n",
                stream_id);
            fflush(stderr);
        }
        saveClientRecvProgressLocked(*it->second);
        streams.erase(it);
    }
    // the handler is done with the stream, so it sends nothing more on it: the record of a reset by the peer is not
    // needed any more (handlers that outlive their streams learn of resets from takePendingPeerResetReports()); but for
    // a tunnel, which is still served: its next send reports the reset, also if the stream closed before this
    if (std::find(tunnel_resets.begin(), tunnel_resets.end(), stream_id) == tunnel_resets.end()) {
        peer_reset_streams.erase(stream_id);
        bound_ended_streams.erase(stream_id);
    }
    // a tunnel whose stream closed before its request was handed over
    ws_close_records->remove(stream_id);
}

void Http2Session::setStreamBodyConsumer(int32_t stream_id) {
    std::lock_guard<std::recursive_mutex> lg(m);
    Http2StreamInfo* stream = getStream(stream_id);
    if (stream) {
        stream->body_consumer = true;
    }
}

void Http2Session::releaseStreamBodyConsumer(int32_t stream_id) {
    std::lock_guard<std::recursive_mutex> lg(m);
    auto it = streams.find(stream_id);
    if (it == streams.end()) {
        return;
    }
    it->second->body_consumer = false;
    // the handler is done with the stream: remove it if closed, or release any unread buffered body if still open
    if (it->second->handler_done) {
        if (it->second->state == Http2StreamState::Closed) {
            printd(5, "releaseStreamBodyConsumer(%d) removing the stream\n", stream_id);
            streams.erase(it);
        } else {
            releaseUnreadBodyLocked(*it->second);
        }
    }
}

void Http2Session::releaseTunnelConsumer(int32_t stream_id) {
    std::lock_guard<std::recursive_mutex> lg(m);
    auto it = streams.find(stream_id);
    if (it == streams.end() || !is_server || !it->second->is_connect) {
        return;
    }
    it->second->tunnel_unconsumed = true;
    // the data that no consumer takes any more: its window was given back when it was received
    it->second->body.clear();
    if (it->second->tunnel_released && it->second->state == Http2StreamState::Closed) {
        printd(5, "releaseTunnelConsumer(%d) removing the closed CONNECT tunnel\n", stream_id);
        ws_close_records->remove(stream_id);
        boundTunnelResetLocked(stream_id);
        streams.erase(it);
    }
}

void Http2Session::boundTunnelResetLocked(int32_t stream_id) {
    if (!peer_reset_streams.count(stream_id) && !bound_ended_streams.count(stream_id)) {
        return;
    }
    try {
        tunnel_resets.push_back(stream_id);
    } catch (const std::bad_alloc&) {
        peer_reset_streams.erase(stream_id);
        bound_ended_streams.erase(stream_id);
        return;
    }
    if (tunnel_resets.size() > MaxTunnelResets) {
        // no effect if a send has reported the reset and removed its record
        int32_t oldest = tunnel_resets.front();
        peer_reset_streams.erase(oldest);
        bound_ended_streams.erase(oldest);
        tunnel_resets.pop_front();
    }
}

void Http2Session::releaseStream(int32_t stream_id) {
    std::lock_guard<std::recursive_mutex> lg(m);
    peer_reset_streams.erase(stream_id);
    bound_ended_streams.erase(stream_id);
    // a reset of a stream that is still open is not recorded when it arrives (onStreamCloseCallback())
    Http2StreamInfo* stream = getStream(stream_id);
    if (stream) {
        stream->released = true;
    }
}

//! Returns the name of a stream state of nghttp2
static const char* h2_nghttp2_stream_state_name(nghttp2_stream_proto_state state) {
    switch (state) {
        case NGHTTP2_STREAM_STATE_IDLE: return "idle";
        case NGHTTP2_STREAM_STATE_OPEN: return "open";
        case NGHTTP2_STREAM_STATE_RESERVED_LOCAL: return "reserved (local)";
        case NGHTTP2_STREAM_STATE_RESERVED_REMOTE: return "reserved (remote)";
        case NGHTTP2_STREAM_STATE_HALF_CLOSED_LOCAL: return "half-closed (local)";
        case NGHTTP2_STREAM_STATE_HALF_CLOSED_REMOTE: return "half-closed (remote)";
        case NGHTTP2_STREAM_STATE_CLOSED: return "closed";
    }
    return "unknown";
}

//! Returns "yes", "no" or "no stream" for the result of nghttp2_session_get_stream_local_close() and remote_close()
static const char* h2_close_name(int rc) {
    return rc > 0 ? "yes" : (rc == 0 ? "no" : "no stream");
}

// documented in Http2Session.h
std::string Http2Session::describeStream(int32_t stream_id) const {
    std::lock_guard<std::recursive_mutex> lg(m);
    QoreString str;
    str.sprintf("HTTP/2 stream %d (%s)", (int)stream_id, is_server ? "server" : "client");
    if (!session) {
        str.concat(": no session");
        return str.c_str();
    }
    nghttp2_session* s = session;
    nghttp2_stream* ns = nghttp2_session_find_stream(s, stream_id);
    str.sprintf(": state %s, END_STREAM sent: %s, END_STREAM received: %s",
        ns ? h2_nghttp2_stream_state_name(nghttp2_stream_get_state(ns)) : "closed or unknown",
        h2_close_name(nghttp2_session_get_stream_local_close(s, stream_id)),
        h2_close_name(nghttp2_session_get_stream_remote_close(s, stream_id)));
    // the request (client) or response (server) body handed to nghttp2
    auto bi = pending_body_data.find(stream_id);
    if (bi != pending_body_data.end()) {
        str.sprintf("; body handed to nghttp2: %zu of %zu bytes", bi->second.offset, bi->second.data.size());
    } else if (pending_data_providers.count(stream_id)) {
        str.concat("; body: a data provider is registered");
    } else {
        str.concat("; body: none pending");
    }
    auto si = streams.find(stream_id);
    if (si != streams.end()) {
        const Http2StreamInfo& info = *si->second;
        str.sprintf("; %s headers received: %s, status %d, body received: %zu bytes%s, body complete: %s, "
            "end_stream received: %s, reset: %s (error code %u), RST_STREAM submitted: %s, response submitted: %s, "
            "dispatched: %s, completed: %s", is_server ? "request" : "response",
            info.headers_complete ? "yes" : "no", info.status_code, info.body.size(),
            info.body_too_large ? " (over the limit)" : "", info.body_complete ? "yes" : "no",
            info.end_stream_received ? "yes" : "no", info.reset ? "yes" : "no", info.error_code,
            info.rst_submitted ? "yes" : "no", info.response_submitted ? "yes" : "no", info.dispatched ? "yes" : "no",
            info.marked_complete ? "yes" : "no");
    } else {
        str.concat("; no stream record");
    }
    str.sprintf("; stream window: local %d, remote %d; connection window: local %d, remote %d; session wants to "
        "read: %s, write: %s; send buffer: %zu bytes, %zu bytes of them given to TLS and not yet sent; GOAWAY "
        "exchanged: %s",
        nghttp2_session_get_stream_effective_local_window_size(s, stream_id),
        nghttp2_session_get_stream_remote_window_size(s, stream_id),
        nghttp2_session_get_effective_local_window_size(s), nghttp2_session_get_remote_window_size(s),
        nghttp2_session_want_read(s) ? "yes" : "no", nghttp2_session_want_write(s) ? "yes" : "no",
        send_buffer.size() - send_offset, tls_awaiting_drain,
        goaway_exchanged.load(std::memory_order_relaxed) ? "yes" : "no");
    return str.c_str();
}

// documented in Http2Session.h
std::string Http2Session::describeState() const {
    std::lock_guard<std::recursive_mutex> lg(m);
    std::vector<int32_t> ids;
    ids.reserve(streams.size());
    for (const auto& i : streams) {
        ids.push_back(i.first);
    }
    std::sort(ids.begin(), ids.end());
    std::string rv;
    {
        QoreString str;
        str.sprintf("HTTP/2 session (%s): %zu stream record(s), last stream %d, GOAWAY exchanged: %s, draining: %s",
            is_server ? "server" : "client", streams.size(), (int)last_stream_id,
            goaway_exchanged.load(std::memory_order_relaxed) ? "yes" : "no",
            draining.load(std::memory_order_relaxed) ? "yes" : "no");
        rv = str.c_str();
    }
    for (int32_t id : ids) {
        rv += "\n  ";
        rv += describeStream(id);
    }
    return rv;
}

std::unique_ptr<Http2StreamInfo> Http2Session::takeHeadersReadyConnectStreamCopy() {
    std::lock_guard<std::recursive_mutex> lg(m);
    for (auto& [id, info] : streams) {
        // only a CONNECT stream: a stream marked dispatched is not completed by markStreamComplete(), so a normal
        // stream taken here would never deliver its response (issue #8105)
        if (info->is_connect && info->headers_complete && !info->dispatched && !info->fast_served) {
            auto copy = std::make_unique<Http2StreamInfo>(*info);
            // the data that arrived with the headers stays in the original, for takeStreamData()
            copy->body.clear();
            info->dispatched = true;
            printd(5, "takeHeadersReadyConnectStreamCopy(%d)\n", id);
            return copy;
        }
    }
    return nullptr;
}

void Http2Session::setStreamStreaming(int32_t stream_id) {
    std::lock_guard<std::recursive_mutex> lg(m);
    auto it = streams.find(stream_id);
    if (it != streams.end()) {
        it->second->streaming = true;
    }
}

bool Http2Session::hasStreamingData(int32_t& out_stream_id) {
    std::lock_guard<std::recursive_mutex> lg(m);
    for (auto& it : streams) {
        ASYNC_IO_TRACE("hasStreamingData: stream=%d streaming=%d headers_complete=%d "
            "body_size=%d dispatched=%d\n",
            it.first, (int)it.second->streaming, (int)it.second->headers_complete,
            (int)it.second->body.size(), (int)it.second->dispatched);
        if (it.second->streaming && it.second->headers_complete && !it.second->body.empty()) {
            out_stream_id = it.first;
            return true;
        }
    }
    return false;
}

#ifdef DEBUG
size_t Http2Session::dbgStreamingDataCount() {
    std::lock_guard<std::recursive_mutex> lg(m);
    size_t count = 0;
    for (auto& it : streams) {
        if (it.second->streaming && it.second->headers_complete && !it.second->body.empty()) {
            ++count;
        }
    }
    return count;
}
#endif

bool Http2Session::getStreamEndError(const Http2StreamInfo& stream, std::string& err, std::string& desc) {
    // a stream that the peer closed with RST_STREAM(NO_ERROR) before its END_STREAM is reset as well: the response
    // is incomplete; RST_STREAM(NO_ERROR) leaves a response complete only after END_STREAM (RFC 9113 section 8.1)
    bool reset_no_error = stream.state == Http2StreamState::Closed && !stream.error_code
        && !stream.end_stream_received;
    if (!(stream.reset && stream.error_code) && !reset_no_error) {
        return false;
    }
    // REFUSED_STREAM: the peer did not process the request, which can be sent again on another connection; see
    // raiseStreamReset()
    bool refused = stream.error_code == NGHTTP2_REFUSED_STREAM;
    char errbuf[128];
    if (refused) {
        snprintf(errbuf, sizeof(errbuf), "HTTP/2 stream %d was refused by the peer without being processed "
            "(REFUSED_STREAM)", stream.stream_id);
    } else if (reset_no_error) {
        snprintf(errbuf, sizeof(errbuf), "HTTP/2 stream %d reset by peer before the end of the response "
            "(error_code=0)", stream.stream_id);
    } else {
        snprintf(errbuf, sizeof(errbuf), "HTTP/2 stream %d reset by peer (error_code=%u)", stream.stream_id,
            stream.error_code);
    }
    err = refused ? "HTTP2-STREAM-REFUSED" : "HTTP2-STREAM-RESET";
    desc = errbuf;
    return true;
}

bool Http2Session::takeStreamingEndStream(int32_t& out_stream_id, QoreHashNode** trailers_out, std::string& err,
        std::string& desc) {
    std::lock_guard<std::recursive_mutex> lg(m);
    for (auto& [id, info] : streams) {
        // Surface end-of-stream once peer END_STREAM, or the close of the stream, has arrived (marked_complete) AND
        // - the multiplex op headers-dispatched the stream (CONNECT tunnel via
        //   takeHeadersReadyConnectStreamCopy → dispatched=true), and
        // - all buffered body bytes have been delivered via takeStreamData()
        //   (body.empty()) — body must precede the end marker on the wire.
        // markStreamComplete() returns early for dispatched streams without invoking the
        // per-stream completion callback, so without this path the multiplex op never
        // emits an `end_stream=true` output for them.
        if (info->dispatched && info->marked_complete && !info->end_stream_emitted
                && info->body.empty()) {
            info->end_stream_emitted = true;
            out_stream_id = id;
            // a tunnel that the peer reset or a GOAWAY excluded ends with its error, not as one that the peer ended
            // with END_STREAM (issue #8105)
            if (!getStreamEndError(*info, err, desc)) {
                err.clear();
                desc.clear();
            }
            if (trailers_out) {
                *trailers_out = info->trailers.empty()
                    ? nullptr
                    : httpMultiHeadersToQoreHash(info->trailers, true);
            }
            return true;
        }
    }
    return false;
}

bool Http2Session::wantRead() const {
    std::lock_guard<std::recursive_mutex> lg(m);
    return nghttp2_session_want_read(session) != 0;
}

bool Http2Session::wantWrite() const {
    std::lock_guard<std::recursive_mutex> lg(m);
#ifdef DEBUG
    // held output waits for no event (dbgHoldWrites(); qore#7653), unless some of it may be written
    // (dbgAllowHeldWrites(); qore#9520)
    if (dbg_hold_writes.load(std::memory_order_acquire)) {
        return !dbgWritesHeld() && send_offset < send_buffer.size();
    }
    // dbg_http2_hold_stream_reset(): sendPendingData() collects nothing from nghttp2 while the hold lasts, so the
    // frames that nghttp2 has do not make the I/O thread poll for a write in a loop
    if (dbgStreamResetHeld()) {
        return send_offset < send_buffer.size();
    }
#endif
    return nghttp2_session_want_write(session) != 0 || send_offset < send_buffer.size();
}

bool Http2Session::wantWriteNow() const {
    std::lock_guard<std::recursive_mutex> lg(m);
#ifdef DEBUG
    // held output waits for no event (dbgHoldWrites(); qore#7653)
    if (dbg_hold_writes.load(std::memory_order_acquire)) {
        return false;
    }
#endif
    return send_offset >= send_buffer.size() && nghttp2_session_want_write(session) != 0;
}

// nghttp2 callbacks

int Http2Session::onFrameSendCallback(nghttp2_session* session,
        const nghttp2_frame* frame, void* user_data) {
    Http2Session* h2 = static_cast<Http2Session*>(user_data);
    uint32_t remote_max = h2 ? h2->remote_settings.max_frame_size : 0;
    [[maybe_unused]] uint32_t local_max = h2 ? h2->local_settings.max_frame_size : 0;
    [[maybe_unused]] int is_server = h2 ? h2->is_server : 0;
    [[maybe_unused]] int fd = h2 ? h2->sock->sock.load() : -1;
    printd(5, "onFrameSendCallback type=%d stream_id=%d flags=%d len=%d remote_max_frame=%u local_max_frame=%u "
        "isServer=%d fd=%d\n",
        frame->hd.type, frame->hd.stream_id, frame->hd.flags, (int)frame->hd.length, remote_max, local_max,
        is_server, fd);
    if (remote_max && frame->hd.length > remote_max) {
        printd(1, "HTTP2 WARN: outgoing frame length %d exceeds peer max_frame_size %u\n",
            (int)frame->hd.length, remote_max);
    }
#ifdef DEBUG
    if (frame->hd.type == NGHTTP2_WINDOW_UPDATE && !frame->hd.stream_id) {
        qore_dbg_h2_connection_window_updates[is_server ? 1 : 0].fetch_add(1, std::memory_order_relaxed);
    }
#endif
    // every error frame sent is logged (qore#7770)
    if (h2 && (frame->hd.type == NGHTTP2_GOAWAY || frame->hd.type == NGHTTP2_RST_STREAM)) {
        if (frame->hd.type == NGHTTP2_GOAWAY) {
            if (frame->goaway.error_code != NGHTTP2_NO_ERROR) {
                std::lock_guard<std::recursive_mutex> lg(h2->m);
                h2->goaway_error_sent = frame->goaway.error_code;
            }
            h2->goaway_exchanged.store(true, std::memory_order_release);
        }
        h2->logErrorFrame(frame, true);
    }
    if (frame->hd.type == NGHTTP2_GOAWAY) {
        printd(5, "onFrameSendCallback GOAWAY: last_stream_id=%d error_code=%u\n",
            frame->goaway.last_stream_id, frame->goaway.error_code);
        if (http2DebugEnabled()) {
            fprintf(stderr, "HTTP2 DEBUG: send GOAWAY last_stream_id=%d error_code=%u\n",
                frame->goaway.last_stream_id, frame->goaway.error_code);
            fflush(stderr);
        }
    } else if (frame->hd.type == NGHTTP2_RST_STREAM) {
        printd(5, "onFrameSendCallback RST_STREAM: stream_id=%d error_code=%u\n",
            frame->hd.stream_id, frame->rst_stream.error_code);
        // a reset bounded body is bounded until its RST_STREAM frame has been written (qore#7653)
        if (h2) {
            auto bi = h2->bound_bodies.find(frame->hd.stream_id);
            if (bi != h2->bound_bodies.end() && !bi->second.end_serialized) {
                // this callback is called from nghttp2's C code: no exception may leave it
                try {
                    h2->response_end_streams_serialized.push_back(frame->hd.stream_id);
                } catch (const std::bad_alloc&) {
                    return NGHTTP2_ERR_CALLBACK_FAILURE;
                }
                bi->second.end_serialized = true;
            }
        }
        if (http2DebugEnabled()) {
            fprintf(stderr, "HTTP2 DEBUG: send RST_STREAM stream=%d error_code=%u\n",
                frame->hd.stream_id, frame->rst_stream.error_code);
            fflush(stderr);
        }
    } else if (frame->hd.type == NGHTTP2_HEADERS) {
        bool end_stream = (frame->hd.flags & NGHTTP2_FLAG_END_STREAM) != 0;
        bool end_headers = (frame->hd.flags & NGHTTP2_FLAG_END_HEADERS) != 0;
        if (h2 && !h2->is_server && h2->track_client_send_progress && frame->hd.stream_id > 0) {
            Http2StreamInfo* s = h2->getStream(frame->hd.stream_id);
            if (s && !s->send_progress_consumed) {
                ClientSendFrame csf{frame->hd.stream_id, 0, true, end_stream, 0};
                try {
                    h2->client_frames_serialized.push_back(csf);
                } catch (const std::bad_alloc&) {
                    return NGHTTP2_ERR_CALLBACK_FAILURE;
                }
            }
        }
        if (http2DebugEnabled()) {
            fprintf(stderr, "HTTP2 DEBUG: send HEADERS stream=%d END_STREAM=%d END_HEADERS=%d\n",
                frame->hd.stream_id, end_stream ? 1 : 0, end_headers ? 1 : 0);
            fflush(stderr);
        }
    } else if (frame->hd.type == NGHTTP2_DATA) {
        bool end_stream = (frame->hd.flags & NGHTTP2_FLAG_END_STREAM) != 0;
        if (h2 && h2->is_server && !end_stream) {
            auto bi = h2->bound_bodies.find(frame->hd.stream_id);
            if (bi != h2->bound_bodies.end() && bi->second.handler_pushed) {
                // this callback is called from nghttp2's C code: no exception may leave it
                try {
                    h2->bound_data_frames_serialized.push_back(frame->hd.stream_id);
                } catch (const std::bad_alloc&) {
                    return NGHTTP2_ERR_CALLBACK_FAILURE;
                }
            }
        }
        if (h2 && !h2->is_server && frame->hd.length > 0) {
            Http2StreamInfo* s = h2->getStream(frame->hd.stream_id);
            if (s && s->http_progress) {
                // this callback is called from nghttp2's C code: no exception may leave it
                try {
                    h2->http_progress_serialized.push_back(s->http_progress);
                } catch (const std::bad_alloc&) {
                    return NGHTTP2_ERR_CALLBACK_FAILURE;
                }
            }
        }
        if (h2 && !h2->is_server && h2->track_client_send_progress && frame->hd.stream_id > 0) {
            Http2StreamInfo* s = h2->getStream(frame->hd.stream_id);
            if (s && !s->is_connect && !s->send_progress_consumed) {
                int64_t payload = static_cast<int64_t>(frame->hd.length > frame->data.padlen
                    ? (frame->hd.length - frame->data.padlen) : 0);
                ClientSendFrame csf{frame->hd.stream_id, payload, false, end_stream, 0};
                try {
                    h2->client_frames_serialized.push_back(csf);
                } catch (const std::bad_alloc&) {
                    return NGHTTP2_ERR_CALLBACK_FAILURE;
                }
            }
        }
        if (http2DebugEnabled()) {
            fprintf(stderr, "HTTP2 DEBUG: send DATA stream=%d len=%d END_STREAM=%d\n",
                frame->hd.stream_id, (int)frame->hd.length, end_stream ? 1 : 0);
            fflush(stderr);
        }
    }
    if (h2 && h2->is_server && (frame->hd.type == NGHTTP2_HEADERS || frame->hd.type == NGHTTP2_DATA)
            && (frame->hd.flags & NGHTTP2_FLAG_END_STREAM)) {
        // the frame's data is added to the send buffer by sendPendingData(), which then records its end position
        bool record = false;
        auto i = h2->response_send_watches.find(frame->hd.stream_id);
        if (i != h2->response_send_watches.end() && !i->second.end_stream_serialized) {
            i->second.end_stream_serialized = true;
            record = true;
        }
        // a bounded body is charged until its END_STREAM frame has been written (qore#7653)
        auto bi = h2->bound_bodies.find(frame->hd.stream_id);
        if (bi != h2->bound_bodies.end() && !bi->second.end_serialized) {
            bi->second.end_serialized = true;
            record = true;
        }
        if (record) {
            // this callback is called from nghttp2's C code: no exception may leave it
            try {
                h2->response_end_streams_serialized.push_back(frame->hd.stream_id);
            } catch (const std::bad_alloc&) {
                return NGHTTP2_ERR_CALLBACK_FAILURE;
            }
        }
        h2->stopRequestAfterResponse(frame->hd.stream_id);
    }
    return 0;
}

void Http2Session::watchResponseSend(int32_t stream_id) {
    std::lock_guard<std::recursive_mutex> lg(m);
    assert(is_server);
    // a stream that nghttp2 no longer knows was closed (reset by the peer) before the response could be sent
    if (!session || !nghttp2_session_find_stream(session, stream_id)) {
        response_send_results.emplace_back(stream_id, false);
        return;
    }
    if (sent_responses) {
        sent_responses->add(stream_id);
    }
    response_send_watches[stream_id] = ResponseSendWatch();
}

void Http2Session::updateResponseSendWatches() {
    if (response_send_watches.empty()) {
        return;
    }
    uint64_t written = send_buffer_base + send_offset;
    for (auto i = response_send_watches.begin(); i != response_send_watches.end();) {
        if (i->second.end_pos_set && written >= i->second.end_pos) {
            // recorded here, as the connection can close before the result has been delivered
            if (sent_responses) {
                sent_responses->setSent(i->first);
            }
            response_send_results.emplace_back(i->first, true);
            i = response_send_watches.erase(i);
        } else {
            ++i;
        }
    }
}

void Http2Session::updateClientSendProgress() {
    if (client_send_progress.empty()) {
        return;
    }
    uint64_t written = send_buffer_base + send_offset;
    int64_t now_us = 0;
    for (auto& [sid, prog] : client_send_progress) {
        while (!prog.pending_frames.empty() && written >= prog.pending_frames.front().end_pos) {
            const ClientSendFrame& f = prog.pending_frames.front();
            if (f.is_headers) {
                prog.headers_sent = true;
            } else {
                prog.body_bytes_sent += f.payload_bytes;
            }
            if (f.end_stream && !prog.end_stream_sent) {
                if (!now_us) {
                    now_us = q_get_monotonic_us();
                }
                prog.end_stream_sent = true;
                prog.end_stream_us = now_us;
            }
            prog.pending_frames.pop_front();
        }
    }
}

void Http2Session::updateHttpProgress() {
    if (http_progress_frames.empty()) {
        return;
    }
    const uint64_t written = send_buffer_base + send_offset;
    if (written <= http_progress_pos) {
        return;
    }
    http_progress_pos = written;
    while (!http_progress_frames.empty() && written > http_progress_frames.front().start_pos) {
        http_progress_frames.front().progress->note();
        if (written < http_progress_frames.front().end_pos) {
            break;
        }
        http_progress_frames.pop_front();
    }
}

bool Http2Session::getClientStreamSendProgress(int32_t stream_id, bool& headers_sent_out,
        int64_t& body_bytes_sent_out, bool& end_stream_sent_out, int64_t& end_stream_us_out,
        bool erase, int64_t* rx_bytes_out) {
    std::lock_guard<std::recursive_mutex> lg(m);
    Http2StreamInfo* s = getStream(stream_id);
    int64_t live_rx = s ? s->getClientRecvBytes() : 0;
    if (erase && s) {
        s->send_progress_consumed = true;
    }
    auto it = client_send_progress.find(stream_id);
    if (rx_bytes_out) {
        int64_t snap_rx = (it != client_send_progress.end()) ? it->second.rx_bytes : 0;
        *rx_bytes_out = snap_rx > live_rx ? snap_rx : live_rx;
    }
    if (it == client_send_progress.end()) {
        headers_sent_out = false;
        body_bytes_sent_out = 0;
        end_stream_sent_out = false;
        end_stream_us_out = 0;
        return false;
    }
    bool has_send = it->second.has_send_progress;
    headers_sent_out = it->second.headers_sent;
    body_bytes_sent_out = it->second.body_bytes_sent;
    end_stream_sent_out = it->second.end_stream_sent;
    end_stream_us_out = it->second.end_stream_us;
    if (erase) {
        client_send_progress.erase(it);
    }
    return has_send;
}

void Http2Session::failResponseSendWatch(int32_t stream_id) {
    auto i = response_send_watches.find(stream_id);
    if (i == response_send_watches.end()) {
        return;
    }
    response_send_watches.erase(i);
    response_send_results.emplace_back(stream_id, false);
}

void Http2Session::stopRequestAfterResponse(int32_t stream_id) {
    std::lock_guard<std::recursive_mutex> lg(m);
    // RFC 9113 section 8.1: a server that sends a complete response before the client has sent its complete
    // request asks the client to stop sending with RST_STREAM(NO_ERROR) after the response, and a client must not
    // discard the response because of it.  Without it, the client keeps sending a request body that nobody reads
    // (and that is discarded without crediting the stream's flow control window once the stream is cleaned up),
    // and a client that sends its whole request before reading the response never reads it.  The reset is sent
    // only now that the frame carrying END_STREAM has been written, so it cannot cancel any part of the response.
    // CONNECT tunnels are excluded: each side closes its half of a tunnel independently.  A WebSocket tunnel
    // (RFC 8441) is not: the server ends its half only after its WebSocket connection has closed (after the closing
    // handshake, or after the close timeout or an error), after which the client has nothing left to send.  A
    // client that then closes its WebSocket without ending its half of the stream (Chromium does, qore#7770) would
    // otherwise leave the stream half-closed (local) for the life of the connection, where it counts against
    // SETTINGS_MAX_CONCURRENT_STREAMS (RFC 9113 section 5.1.2): once enough such streams have accumulated, a client
    // that counts them as closed opens a stream over the limit, and nghttp2 ends the whole connection with
    // GOAWAY(PROTOCOL_ERROR), with every other request and WebSocket connection on it.
    if (!session || nghttp2_session_get_stream_remote_close(session, stream_id) != 0) {
        // the client has sent its complete request, or the stream is already closed
        return;
    }
    auto it = streams.find(stream_id);
    if (it != streams.end() && it->second->is_connect && it->second->stream_type != Http2StreamType::WebSocket) {
        return;
    }
    printd(5, "Http2Session::stopRequestAfterResponse() stream %d: response sent before the complete request; "
        "sending RST_STREAM(NO_ERROR)\n", stream_id);
    int rv = nghttp2_submit_rst_stream(session, NGHTTP2_FLAG_NONE, stream_id, NGHTTP2_NO_ERROR);
    if (rv) {
        printd(1, "Http2Session::stopRequestAfterResponse() stream %d: nghttp2_submit_rst_stream() failed: %s\n",
            stream_id, nghttp2_strerror(rv));
    }
}

ssize_t Http2Session::sendCallback(nghttp2_session* session, const uint8_t* data,
        size_t length, int flags, void* user_data) {
    // We use mem_send instead, so this callback just returns success
    return static_cast<ssize_t>(length);
}

int Http2Session::onFrameRecvCallback(nghttp2_session* session,
        const nghttp2_frame* frame, void* user_data) {
    Http2Session* h2 = static_cast<Http2Session*>(user_data);
    if (http2DebugEnabled()) {
        fprintf(stderr, "HTTP2 DEBUG: onFrameRecvCallback session=%p isServer=%d type=%d stream=%d\n",
            h2, h2 ? h2->is_server : -1, frame->hd.type, frame->hd.stream_id);
        fflush(stderr);
    }
    if (h2 && h2->local_settings.max_frame_size
        && frame->hd.length > h2->local_settings.max_frame_size) {
        printd(1, "HTTP2 WARN: incoming frame length %d exceeds local max_frame_size %u\n",
            (int)frame->hd.length, h2->local_settings.max_frame_size);
    }
    printd(5, "onFrameRecvCallback type=%d stream_id=%d flags=%d len=%d isServer=%d fd=%d\n",
        frame->hd.type, frame->hd.stream_id, frame->hd.flags, static_cast<int>(frame->hd.length), h2->is_server,
        h2->sock->sock.load());
    // every error frame received is logged: it reports an error that the session caused (qore#7770)
    if (h2 && (frame->hd.type == NGHTTP2_GOAWAY || frame->hd.type == NGHTTP2_RST_STREAM)) {
        if (frame->hd.type == NGHTTP2_GOAWAY) {
            h2->goaway_exchanged.store(true, std::memory_order_release);
        }
        h2->logErrorFrame(frame, false);
    }
    if (frame->hd.type == NGHTTP2_GOAWAY) {
        printd(5, "onFrameRecvCallback GOAWAY: last_stream_id=%d error_code=%u\n",
            frame->goaway.last_stream_id, frame->goaway.error_code);
        if (http2DebugEnabled()) {
            fprintf(stderr, "HTTP2 DEBUG: recv GOAWAY last_stream_id=%d error_code=%u\n",
                frame->goaway.last_stream_id, frame->goaway.error_code);
            fflush(stderr);
        }
    } else if (frame->hd.type == NGHTTP2_RST_STREAM) {
        printd(5, "onFrameRecvCallback RST_STREAM: stream_id=%d error_code=%u\n",
            frame->hd.stream_id, frame->rst_stream.error_code);
        if (http2DebugEnabled()) {
            fprintf(stderr, "HTTP2 DEBUG: recv RST_STREAM stream=%d error_code=%u\n",
                frame->hd.stream_id, frame->rst_stream.error_code);
            fflush(stderr);
        }
    }

    switch (frame->hd.type) {
        case NGHTTP2_HEADERS: {
            if (frame->hd.flags & NGHTTP2_FLAG_END_HEADERS) {
                Http2StreamInfo* stream = h2->getStream(frame->hd.stream_id);
                if (stream) {
                    if (h2->isTrailerBlock(*frame, *stream)) {
                        // Trailer HEADERS frame (after initial headers + body data)
                        stream->receiving_trailers = false;
                        if (!h2->is_server) {
                            stream->client_recv_header_bytes +=
                                HttpClientEventSink::estimateHttpHeaderMapBytes(stream->trailers);
                        }
                        if (http2DebugEnabled()) {
                            fprintf(stderr,
                                "HTTP2 DEBUG: trailer headers complete stream=%d "
                                "END_STREAM=%d trailer_count=%zu\n",
                                frame->hd.stream_id,
                                (frame->hd.flags & NGHTTP2_FLAG_END_STREAM) ? 1 : 0,
                                stream->trailers.size());
                            fflush(stderr);
                        }
                        if (frame->hd.flags & NGHTTP2_FLAG_END_STREAM) {
                            stream->end_stream_received = true;
                            stream->body_complete = true;
                            h2->markStreamComplete(frame->hd.stream_id);
                        }
                    } else if (!h2->is_server && qore_http_is_interim_status(stream->status_code)) {
                        // nghttp2 resets a stream that an interim response ends
                        assert(!(frame->hd.flags & NGHTTP2_FLAG_END_STREAM));
                        h2->skipInterimResponse(*stream);
                    } else {
                        // Initial HEADERS (request or final response)
                        stream->headers_complete = true;
                        if (!h2->is_server && stream->status_code >= 200) {
                            stream->client_recv_header_bytes =
                                HttpClientEventSink::estimateHttpHeaderMapBytes(stream->headers);
                        }
                        // record the response header for the event sink of the client that issued the
                        // request: the stream is erased from the session as soon as its response
                        // completes, which can happen before the caller's poll operation runs again
                        h2->recordResponseHeaderEvent(*stream);
                        // For requests without a body (like GET), END_STREAM is on the HEADERS frame
                        if (frame->hd.flags & NGHTTP2_FLAG_END_STREAM) {
                            stream->headers_end_stream = true;
                            stream->end_stream_received = true;
                            stream->body_complete = true;
                            // Mark as complete so the handler is called
                            // For CONNECT streams, markStreamComplete() keeps the stream in the map
                            if (http2DebugEnabled()) {
                                fprintf(stderr,
                                    "HTTP2 DEBUG: headers complete stream=%d END_STREAM=1 "
                                    "is_connect=%d\n",
                                    frame->hd.stream_id, stream->is_connect ? 1 : 0);
                                fflush(stderr);
                            }
                            // a request that a fast route of the listener answers is not dispatched
                            if (!(h2->is_server && h2->serveFastRoute(*stream))) {
                                h2->markStreamComplete(frame->hd.stream_id);
                            }
                        } else if (h2->is_server && stream->is_connect) {
                            // RFC 8441: Extended CONNECT with :protocol when
                            // ENABLE_CONNECT_PROTOCOL is not advertised must be rejected.
                            // Some nghttp2 versions don't enforce this automatically, so reject
                            // explicitly to ensure consistent behavior.
                            if (!stream->connect_protocol.empty()
                                    && !h2->local_settings.enable_connect_protocol) {
                                printd(5, "onFrameRecvCallback: rejecting extended CONNECT "
                                    "(ENABLE_CONNECT_PROTOCOL not set) stream=%d\n",
                                    frame->hd.stream_id);
                                if (http2DebugEnabled()) {
                                    fprintf(stderr,
                                        "HTTP2 DEBUG: rejecting extended CONNECT stream=%d "
                                        "(ENABLE_CONNECT_PROTOCOL not set)\n",
                                        frame->hd.stream_id);
                                    fflush(stderr);
                                }
                                // Submit RST_STREAM; onStreamCloseCallback is called
                                // synchronously, which sets reset=true and calls
                                // markStreamComplete()
                                nghttp2_submit_rst_stream(session, NGHTTP2_FLAG_NONE,
                                    frame->hd.stream_id, NGHTTP2_PROTOCOL_ERROR);
                            } else {
                                // Normal CONNECT: request is complete once headers are received.
                                // The client doesn't send END_STREAM because it needs to send
                                // data on the stream after the handshake completes.
                                printd(5, "onFrameRecvCallback: CONNECT request complete "
                                    "(no END_STREAM expected)\n");
                                if (http2DebugEnabled()) {
                                    fprintf(stderr,
                                        "HTTP2 DEBUG: headers complete stream=%d END_STREAM=0 "
                                        "is_connect=1\n",
                                        frame->hd.stream_id);
                                    fflush(stderr);
                                }
                                stream->body_complete = true;
                                h2->markStreamComplete(frame->hd.stream_id);
                            }
                        }
                    }
                }
            }
            break;
        }

        case NGHTTP2_DATA:
            printd(5, "onFrameRecvCallback DATA: stream_id=%d flags=%d END_STREAM=%d isServer=%d\n",
                frame->hd.stream_id, frame->hd.flags,
                (frame->hd.flags & NGHTTP2_FLAG_END_STREAM) != 0, h2->is_server);
            if (frame->hd.flags & NGHTTP2_FLAG_END_STREAM) {
                Http2StreamInfo* stream = h2->getStream(frame->hd.stream_id);
                printd(5, "onFrameRecvCallback DATA END_STREAM: stream=%p headers_complete=%d\n",
                    stream, stream ? stream->headers_complete : -1);
                if (stream) {
                    stream->end_stream_received = true;
                    stream->body_complete = true;
                    if (stream->headers_complete) {
                        printd(5, "onFrameRecvCallback: calling markStreamComplete(%d)\n", frame->hd.stream_id);
                        h2->markStreamComplete(frame->hd.stream_id);
                    }
                }
            }
            break;

        case NGHTTP2_SETTINGS:
            if (frame->hd.flags & NGHTTP2_FLAG_ACK) {
                // Our settings have been acknowledged
            } else {
                // Received remote settings
                h2->remote_settings_received = true;
                if (http2DebugEnabled()) {
                    fprintf(stderr, "HTTP2 DEBUG: received SETTINGS niv=%zu\n", frame->settings.niv);
                    fflush(stderr);
                }
                for (size_t i = 0; i < frame->settings.niv; ++i) {
                    const nghttp2_settings_entry& e = frame->settings.iv[i];
                    switch (e.settings_id) {
                        case NGHTTP2_SETTINGS_HEADER_TABLE_SIZE:
                            h2->remote_settings.header_table_size = e.value;
                            break;
                        case NGHTTP2_SETTINGS_ENABLE_PUSH:
                            h2->remote_settings.enable_push = e.value;
                            break;
                        case NGHTTP2_SETTINGS_MAX_CONCURRENT_STREAMS:
                            h2->remote_settings.max_concurrent_streams = e.value;
                            break;
                        case NGHTTP2_SETTINGS_INITIAL_WINDOW_SIZE:
                            h2->remote_settings.initial_window_size = e.value;
                            break;
                        case NGHTTP2_SETTINGS_MAX_FRAME_SIZE:
                            h2->remote_settings.max_frame_size = e.value;
                            break;
                        case NGHTTP2_SETTINGS_MAX_HEADER_LIST_SIZE:
                            h2->remote_settings.max_header_list_size = e.value;
                            break;
                        case NGHTTP2_SETTINGS_ENABLE_CONNECT_PROTOCOL:
                            // RFC 8441: Server advertises support for extended CONNECT
                            h2->remote_settings.enable_connect_protocol = e.value;
                            if (http2DebugEnabled()) {
                                fprintf(stderr,
                                    "HTTP2 DEBUG: received SETTINGS_ENABLE_CONNECT_PROTOCOL=%u\n", e.value);
                            }
                            break;
                    }
                }
                printd(5, "onFrameRecvCallback SETTINGS: remote max_frame_size=%u initial_window=%u "
                    "max_header_list=%u enable_connect_protocol=%u\n",
                    h2->remote_settings.max_frame_size, h2->remote_settings.initial_window_size,
                    h2->remote_settings.max_header_list_size, h2->remote_settings.enable_connect_protocol);
            }
            break;

        case NGHTTP2_GOAWAY:
            h2->goaway_received = true;
            h2->last_stream_id = frame->goaway.last_stream_id;
            break;

        case NGHTTP2_PRIORITY: {
            // Update stream priority info
            Http2StreamInfo* stream = h2->getStream(frame->hd.stream_id);
            if (stream) {
                stream->weight = frame->priority.pri_spec.weight;
                stream->dependency = frame->priority.pri_spec.stream_id;
                stream->exclusive = frame->priority.pri_spec.exclusive != 0;
            }
            break;
        }

        default:
            break;
    }

    return 0;
}

int Http2Session::onDataChunkRecvCallback(nghttp2_session* session, uint8_t flags,
        int32_t stream_id, const uint8_t* data, size_t len, void* user_data) {
    Http2Session* h2 = static_cast<Http2Session*>(user_data);
    printd(5, "onDataChunkRecvCallback stream_id=%d len=%zu isServer=%d\n", stream_id, len, h2->is_server);
    Http2StreamInfo* stream;
    if (h2->is_server) {
        // Server mode: use getStream() — if the stream was already cleaned up
        // (e.g. handler finished or body streaming error), silently discard the
        // data.  Do NOT send RST_STREAM here — the handler may have just queued
        // an error response that hasn't been flushed yet, and RST_STREAM(CANCEL)
        // can cancel that pending response.  The response's END_STREAM flag will
        // close the server half; the client will stop sending after receiving it.
        stream = h2->getStream(stream_id);
        // the rest of the request body of a stream whose handler is done is discarded like that of a removed stream,
        // unless a Queue that the handler registered receives it
        if (stream && stream->is_connect && stream->tunnel_unconsumed) {
            // a tunnel whose consumer has been ended: its data is discarded and credited on the stream too, as the
            // tunnel stays open until the client ends it, which a client that first sends all its data would never
            // do without the credit (qore#7770)
            printd(5, "onDataChunkRecvCallback: server tunnel %d has no consumer, discarding %zu bytes\n", stream_id,
                len);
            if (len) {
                int rv = h2->consumeReceivedData(stream_id, len);
                if (rv) {
                    printd(5, "onDataChunkRecvCallback: consuming %zu bytes on stream %d failed: %s\n", len,
                        stream_id, nghttp2_strerror(rv));
                }
            }
            return 0;
        }
        if (stream && stream->handler_done && !stream->body_consumer) {
            stream = nullptr;
        }
        if (!stream) {
            printd(5, "onDataChunkRecvCallback: server stream %d already cleaned up, "
                "discarding %zu bytes\n", stream_id, len);
            // the connection window is still credited for the discarded data
            if (len) {
                int rv = h2->consumeReceivedData(0, len);
                if (rv) {
                    printd(5, "onDataChunkRecvCallback: consuming %zu bytes on the connection failed: %s\n", len,
                        nghttp2_strerror(rv));
                }
            }
            return 0;
        }
    } else {
        stream = h2->getOrCreateStream(stream_id);
        // the rest of a response body that exceeded the limit is discarded; its credit is granted at once
        if (stream && stream->body_too_large) {
            if (len) {
                h2->consumeReceivedData(stream_id, len);
            }
            return 0;
        }
    }
    if (stream && stream->body_too_large) {
        // the request is answered with an error; the rest of the body is discarded, and the flow control credit
        // below keeps the peer sending until it receives the response and the RST_STREAM(NO_ERROR) that follows it
        printd(5, "onDataChunkRecvCallback: discarding %zu bytes of oversized body on stream %d\n", len, stream_id);
    } else if (stream) {
        stream->body.insert(stream->body.end(), data, data + len);
        if (len && stream->http_progress) {
            stream->http_progress->note();
        }
        if (h2->is_server && stream->is_connect && len) {
            stream->last_data_us = q_get_monotonic_us();
        }
        if (!h2->is_server && !stream->is_connect) {
            stream->client_recv_body_bytes += static_cast<int64_t>(len);
        }
        printd(5, "onDataChunkRecvCallback stream body_size now=%zu\n", stream->body.size());
        // a client response body that is returned whole is limited by the client's maximum response body size;
        // one delivered incrementally to a streaming consumer and a CONNECT tunnel are not
        if (!h2->is_server && !stream->streaming && !stream->is_connect) {
            int64 max_size = h2->sock ? h2->sock->max_response_body_size.load(std::memory_order_relaxed) : 0;
            if (max_size > 0 && (int64)stream->body.size() > max_size) {
                printd(1, "onDataChunkRecvCallback: response body too large (%zu > " QLLD ") stream %d\n",
                    stream->body.size(), max_size, stream_id);
                stream->max_body_size = max_size;
                stream->body_too_large = true;
                std::vector<char>().swap(stream->body);
                nghttp2_submit_rst_stream(session, NGHTTP2_FLAG_NONE, stream_id, NGHTTP2_CANCEL);
                // the discarded data is credited (in manual mode nghttp2 does not do it for data it handed over)
                h2->consumeReceivedData(stream_id, len);
                return 0;
            }
        }
        // Check body size against limit
        if (stream->max_body_size > 0
                && (int64)stream->body.size() > stream->max_body_size) {
            printd(1, "onDataChunkRecvCallback: body too large (%zu > " QLLD ") stream %d\n",
                stream->body.size(), stream->max_body_size, stream_id);
            if (stream->is_connect) {
                // tunnel data is not a request body that is answered; the tunnel is reset with ENHANCE_YOUR_CALM, as
                // the peer went over the limit: the tunnel was accepted and data was exchanged on it, so
                // REFUSED_STREAM, which tells the peer that the stream was not processed and can be opened again as
                // it was (RFC 9113 section 8.7), would be wrong (issue #8113)
                nghttp2_submit_rst_stream(session, NGHTTP2_FLAG_NONE, stream_id,
                    NGHTTP2_ENHANCE_YOUR_CALM);
                stream->body.clear();
                // the discarded chunk is credited here on both sides: the server credits arriving data below, which
                // this return skips, so its connection window lost the chunk with every oversized tunnel (issue
                // #5841); data that the client credits on consumption is settled with the stream
                if (len) {
                    int rv = h2->consumeReceivedData(stream_id, len);
                    if (rv) {
                        printd(5, "onDataChunkRecvCallback: consuming %zu bytes on stream %d failed: %s\n", len,
                            stream_id, nghttp2_strerror(rv));
                    }
                }
                return 0;
            }
            // A request stream is not reset here: a reset would discard the error response the server sends, and
            // REFUSED_STREAM would tell the client that the request is safe to retry (RFC 9113 section 8.7).  The
            // buffered bytes are kept, so every consumer sees a body larger than the limit and answers it.
            stream->body_too_large = true;
            // a stream that is dispatched with its complete body is dispatched now instead of when the client
            // finishes sending a body that is discarded; a stream dispatched on its headers is completed with an
            // error by the consumer draining its body
            if (!stream->dispatched && !h2->headers_only_mode) {
                stream->body_complete = true;
                h2->markStreamComplete(stream_id);
            }
        }
    }
    // The client is in manual window mode (see init()): it credits data with nghttp2_session_consume() below;
    // the stream credit of a response that a consume hook reports is deferred until it is consumed (issue #5820).
    // The server is in manual mode and credits the stream and the connection with nghttp2_session_consume(), which
    // keeps nghttp2's own accounting of the DATA it consumes itself (DATA on a stream the server has reset, such as
    // the rest of a body after the server's RST_STREAM(NO_ERROR), and padding): WINDOW_UPDATE frames submitted
    // directly reset that accounting, and the peer's connection window shrank by up to half a window with every
    // such stream until the next request could not send its body.
    // a server stream whose request body a bounded Queue receives has its stream credit deferred until the data is
    // taken from it, as a client stream (issue #5859)
    if (len && h2->is_server && !(stream && stream->credit_on_consume && !stream->body_too_large)) {
        int rv = h2->consumeReceivedData(stream_id, len);
        if (rv) {
            printd(5, "onDataChunkRecvCallback: consuming %zu bytes on stream %d failed: %s\n", len, stream_id,
                nghttp2_strerror(rv));
        }
    } else if (len) {
        // client: the connection credit is granted now; the stream credit of a streaming response (and of a CONNECT
        // tunnel) when the application consumes the data, and that of a response returned whole now (issue #5820);
        // server: the same for a stream drained to a bounded Queue (issue #5859)
        if (stream && stream->credit_on_consume && !stream->body_too_large) {
            int rv = h2->consumeReceivedData(0, len);
            if (rv) {
                printd(5, "onDataChunkRecvCallback: consuming %zu bytes on the connection failed: %s\n", len,
                    nghttp2_strerror(rv));
            }
            h2->deferred_stream_credit[stream_id] += len;
#ifdef DEBUG
            qore_dbg_stream_credit_deferred(len);
#endif
        } else {
            int rv = h2->consumeReceivedData(stream_id, len);
            if (rv) {
                printd(5, "onDataChunkRecvCallback: consuming %zu bytes on stream %d failed: %s\n", len, stream_id,
                    nghttp2_strerror(rv));
            }
        }
    }
    return 0;
}

void Http2Session::raiseStreamReset(int32_t stream_id, uint32_t error_code, ExceptionSink* xsink) {
    // REFUSED_STREAM means that the peer did not process the request at all (RFC 9113 section 8.7); nghttp2 also
    // closes a request stream with it when the peer's GOAWAY excludes the stream or forbids its HEADERS, so a client
    // may send the request again on another connection, and the error has its own code
    if (error_code == NGHTTP2_REFUSED_STREAM) {
        xsink->raiseException("HTTP2-STREAM-REFUSED", "stream %d was refused by the peer without being processed "
            "(REFUSED_STREAM)", stream_id);
        return;
    }
    xsink->raiseException("HTTP2-STREAM-RESET", "stream %d was reset by peer (error code %u)", stream_id,
        error_code);
}

int Http2Session::onStreamCloseCallback(nghttp2_session* session, int32_t stream_id,
        uint32_t error_code, void* user_data) {
    Http2Session* h2 = static_cast<Http2Session*>(user_data);
    // a closed stream takes no more stream credit: the credit deferred until the data is consumed is settled
    // (issue #5820); data consumed later is reported in vain
    if (h2) {
        auto dit = h2->deferred_stream_credit.find(stream_id);
        if (dit != h2->deferred_stream_credit.end()) {
#ifdef DEBUG
            qore_dbg_stream_credit_settled(dit->second);
#endif
            h2->deferred_stream_credit.erase(dit);
        }
    }
    if (h2 && http2DebugEnabled()) {
        fprintf(stderr, "HTTP2 DEBUG: stream close stream=%d error_code=%u\n",
            stream_id, error_code);
        fflush(stderr);
    }
    // a watched response is sent only if the stream was closed normally after its END_STREAM frame was serialized;
    // the frame's end position in the send buffer is then reported by updateResponseSendWatches()
    {
        auto i = h2->response_send_watches.find(stream_id);
        if (i != h2->response_send_watches.end() && (error_code || !i->second.end_stream_serialized)) {
            h2->failResponseSendWatch(stream_id);
        }
    }
    // a bounded body whose stream closes before the frame that ends it was serialized is not sent any more; one whose
    // END_STREAM or RST_STREAM frame was serialized stays bounded until the frame has been written, also when the
    // client resets the stream then, as the frame is in the connection's send buffer (qore#7653)
    {
        auto bi = h2->bound_bodies.find(stream_id);
        if (bi != h2->bound_bodies.end() && !bi->second.end_serialized) {
            h2->eraseBoundBody(stream_id);
        }
    }
    Http2StreamInfo* stream = h2->getStream(stream_id);
    if (stream) {
        stream->state = Http2StreamState::Closed;
        stream->error_code = error_code;
        if (error_code != 0) {
            if (!h2->bound_ended_streams.count(stream_id)) {
                stream->reset = true;
                // Record the peer-initiated reset in a standalone map so that
                // sendStreamData() can still surface HTTP2-STREAM-RESET after
                // the stream is erased from `streams` below (mirrors
                // QuicSession::peer_reset_streams_); not for a stream that the
                // application has released or whose handler is done, which nothing
                // sends on any more after its record is removed below
                if (!stream->released && !stream->handler_done) {
                    h2->peer_reset_streams[stream_id] = error_code;
                }
            }
            // One-shot report so the H2 server poll operation can tear down a
            // persistent dedicated handler thread bound to this connection when
            // the stream ends (either by peer reset or by a server send bound).
            // Runs under m (held during mem_recv / send).
            // Only a server's poll operation drains the reports.
            if (h2->is_server) {
                h2->pending_peer_reset_reports.push_back(stream_id);
            }
        }
        // without the headers-only mode, a tunnel that was completed before is handed over as a copy, and its record is
        // not marked as dispatched (takeCompletedStream())
        const bool tunnel_completed = stream->is_connect && stream->marked_complete && !h2->headers_only_mode;
        // Mark as complete even if there was an error (including RST_STREAM without headers)
        stream->body_complete = true;
        h2->markStreamComplete(stream_id);
        // markStreamComplete() keeps CONNECT, dispatched, and pre-dispatch
        // headers-only streams in the map. Only clean up pre-dispatch
        // streams that were closed before being dispatched (e.g. RST_STREAM
        // before dispatch), and dispatched streams whose handler is done
        // (cleanupStream()) and whose request body no registered Queue still
        // has to receive the end of. Do NOT erase other dispatched streams
        // (handler thread may still be reading).  A server's CONNECT stream
        // is erased under the same conditions: it is closed, so no tunnel I/O
        // follows (qore#7770); a client's CONNECT stream is kept as before, as
        // the client releases it itself
        {
            auto it = h2->streams.find(stream_id);
            if (it != h2->streams.end()) {
                const Http2StreamInfo& info = *it->second;
                // a server's tunnel is released once its dispatch has returned and the data received on it has been
                // taken (takeStreamData() releases it then): data received with the close is still delivered
                if (info.is_connect
                        ? (h2->is_server && (!info.dispatched || (info.tunnel_released && info.body.empty())))
                        : (!info.dispatched || (info.handler_done && !info.body_consumer))) {
                    h2->saveClientRecvProgressLocked(info);
                    // the request of the stream is not handed over any more, so nobody releases the record of its
                    // reset; that of a tunnel that was handed over as a copy is kept, as after a dispatch
                    if (h2->is_server && !info.dispatched) {
                        if (tunnel_completed) {
                            h2->boundTunnelResetLocked(stream_id);
                        } else {
                            h2->peer_reset_streams.erase(stream_id);
                            h2->bound_ended_streams.erase(stream_id);
                        }
                    }
                    // the dispatch of a tunnel has returned; for one that was not dispatched, cleanupStream() does this
                    if (info.is_connect && info.dispatched) {
                        h2->ws_close_records->remove(stream_id);
                        h2->boundTunnelResetLocked(stream_id);
                    }
                    h2->streams.erase(it);
                }
            }
        }
    }
    h2->pending_body_data.erase(stream_id);
    h2->pending_data_providers.erase(stream_id);
    h2->pending_pongs.erase(stream_id);
    h2->close_frame_streams.erase(stream_id);
    h2->stream_send_limits.erase(stream_id);
    h2->stream_refused_len.erase(stream_id);
    h2->stream_taken_total.erase(stream_id);
    h2->endSendRateWaitUnlocked(stream_id);
    h2->streamed_response_rules.erase(stream_id);
    h2->answered_streams.erase(stream_id);
    h2->app_reset_unsent_streams.erase(stream_id);
#ifdef DEBUG
    h2->dbg_rst_unsent_streams.erase(stream_id);
    if (!h2->is_server) {
        h2->dbg_stream_closed_in_recv.store(true, std::memory_order_release);
    }
#endif
    // Wake controller-backed waitForStreamDrain() poll operations for this stream.
    h2->notifyStreamDrain();
    // If an InputStream is active for this stream, mark it EOF so
    // processStreamInputStreams() will not attempt to call sendStreamData()
    // after the stream is closed.  Without this, the next poll iteration
    // would find the InputStream still registered, read a chunk from the
    // file, and call sendStreamData() which raises "stream N not found"
    // (because both getStream() and pending_data_providers return nothing),
    // terminating the entire HTTP/2 connection and causing ERR_CONNECTION_CLOSED
    // for all in-flight streams including unrelated ones (e.g. large file transfers).
    {
        auto iit = h2->stream_input_streams_.find(stream_id);
        if (iit != h2->stream_input_streams_.end()) {
            iit->second.eof = true;
        }
    }
    return 0;
}

bool Http2Session::isStreamOpenLocked(int32_t stream_id) const {
    // nghttp2 can keep closed streams for the priorities of others
    nghttp2_stream* stream = nghttp2_session_find_stream(session, stream_id);
    if (!stream) {
        return false;
    }
    // one that is idle has no request
    const nghttp2_stream_proto_state state = nghttp2_stream_get_state(stream);
    return state != NGHTTP2_STREAM_STATE_CLOSED && state != NGHTTP2_STREAM_STATE_IDLE;
}

int Http2Session::submitResponseLocked(int32_t stream_id, const std::vector<nghttp2_nv>& nva,
        const nghttp2_data_provider* data_prd) {
    // recorded first, so that nothing is submitted if there is no memory for it; onStreamCloseCallback() removes the
    // record, so there is none for a stream that is closed already
    const bool recorded = isStreamOpenLocked(stream_id) && answered_streams.insert(stream_id).second;
    int rv = nghttp2_submit_response(session, stream_id, nva.data(), nva.size(), data_prd);
    if (rv && recorded) {
        answered_streams.erase(stream_id);
    }
    return rv;
}

int Http2Session::checkResponseLocked(int32_t stream_id, int status_code, const std::vector<nghttp2_nv>& nva,
        int64 body_len, QoreHttpResponseBodyRule& rule, ExceptionSink* xsink) {
    Http2StreamInfo* stream = getStream(stream_id);
    // a second response on the stream would be a malformed message, which nghttp2 does not refuse; the record of the
    // request can have gone while the response is sent
    if ((stream && stream->response_submitted) || answered_streams.count(stream_id)) {
        xsink->raiseException("HTTP2-ERROR", "response already submitted for stream %d", stream_id);
        return -1;
    }
    rule = QoreHttpResponseBodyRule(status_code, stream ? stream->method.c_str() : nullptr);
    for (const nghttp2_nv& nv : nva) {
        rule.add(reinterpret_cast<const char*>(nv.name), nv.namelen, reinterpret_cast<const char*>(nv.value),
            nv.valuelen);
    }
    std::string err = rule.check(body_len);
    if (!err.empty()) {
        xsink->raiseException("HTTP2-ERROR", "%s", err.c_str());
        return -1;
    }
    return 0;
}

#ifdef DEBUG
namespace {
//! the sessions with a stream held by dbg_http2_hold_stream_data(), which its release resumes
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<std::mutex> dbg_h2_held_sessions_m_storage;
std::mutex& dbg_h2_held_sessions_m = dbg_h2_held_sessions_m_storage.value;
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<std::vector<std::weak_ptr<Http2Session>>> dbg_h2_held_sessions_storage;
std::vector<std::weak_ptr<Http2Session>>& dbg_h2_held_sessions = dbg_h2_held_sessions_storage.value;

void dbg_h2_note_held_session(Http2Session* h2) {
    std::weak_ptr<Http2Session> w = h2->weak_from_this();
    std::lock_guard<std::mutex> lg(dbg_h2_held_sessions_m);
    for (const auto& i : dbg_h2_held_sessions) {
        if (!i.owner_before(w) && !w.owner_before(i)) {
            return;
        }
    }
    dbg_h2_held_sessions.push_back(std::move(w));
}
}
#endif

ssize_t Http2Session::dataProviderReadCallback(nghttp2_session* session, int32_t stream_id,
        uint8_t* buf, size_t length, uint32_t* data_flags, nghttp2_data_source* source,
        void* user_data) {
    DataProviderContext* ctx = static_cast<DataProviderContext*>(source->ptr);
    Http2Session* h2 = ctx ? ctx->h2 : static_cast<Http2Session*>(user_data);
    auto rit = h2 ? h2->streamed_response_rules.find(stream_id) : decltype(h2->streamed_response_rules)::iterator();
    if (!h2 || rit == h2->streamed_response_rules.end()) {
        return dataProviderReadCallbackIntern(session, stream_id, buf, length, data_flags, source, user_data);
    }
    ssize_t rv = dataProviderReadCallbackIntern(session, stream_id, buf, length, data_flags, source, user_data);
    if (rv < 0) {
        return rv;
    }
    // the call does not change the map: the reference is valid
    StreamedResponseRule& sr = rit->second;
    // a response without content sends none of the data given for it (qoretechnologies/qore#7212): the data buffered
    // for the stream is drained and dropped in this call, so that its end, if given, is reached without another
    // call, which nothing would make after a deferral
    if (sr.no_body) {
        while (rv > 0 && !(*data_flags & NGHTTP2_DATA_FLAG_EOF)) {
            rv = dataProviderReadCallbackIntern(session, stream_id, buf, length, data_flags, source, user_data);
            if (rv < 0) {
                return rv;
            }
        }
        if (*data_flags & NGHTTP2_DATA_FLAG_EOF) {
            return 0;
        }
        // nothing more is buffered: the stream is resumed when more data or its end is given
        return NGHTTP2_ERR_DEFERRED;
    }
    // content longer or shorter than declared would make the response malformed: the stream is reset with
    // RST_STREAM (INTERNAL_ERROR) instead (qoretechnologies/qore#7212)
    sr.provided += static_cast<uint64_t>(rv);
    if (sr.provided > static_cast<uint64_t>(sr.content_length)
            || ((*data_flags & NGHTTP2_DATA_FLAG_EOF) && sr.provided != static_cast<uint64_t>(sr.content_length))) {
        qore_async_io_log(QORE_LOG_LEVEL_WARN, "HTTP/2: the streamed response on stream %d has %s content (%llu "
            "bytes) than its content-length (%lld); the stream is reset", stream_id,
            sr.provided > static_cast<uint64_t>(sr.content_length) ? "more" : "less",
            (unsigned long long)sr.provided, (long long)sr.content_length);
        return NGHTTP2_ERR_TEMPORAL_CALLBACK_FAILURE;
    }
    return rv;
}

ssize_t Http2Session::dataProviderReadCallbackIntern(nghttp2_session* session, int32_t stream_id,
        uint8_t* buf, size_t length, uint32_t* data_flags, nghttp2_data_source* source,
        void* user_data) {
    (void)session;
    DataProviderContext* ctx = static_cast<DataProviderContext*>(source->ptr);
    Http2Session* h2 = ctx ? ctx->h2 : static_cast<Http2Session*>(user_data);
    if (!h2 || !ctx) {
        *data_flags |= NGHTTP2_DATA_FLAG_EOF;
        return 0;
    }

    // Helper lambda: submit pending trailers after signaling EOF + NO_END_STREAM.
    // nghttp2_submit_trailer() must be called AFTER the data provider callback signals
    // NGHTTP2_DATA_FLAG_EOF | NGHTTP2_DATA_FLAG_NO_END_STREAM, not before — otherwise
    // nghttp2 may skip DATA frames and send trailer HEADERS immediately.
    auto submitPendingTrailers = [&]() {
        if (ctx->pending_trailers.empty()) {
            return;
        }
        std::vector<nghttp2_nv> nva;
        nva.reserve(ctx->pending_trailers.size());
        for (const auto& t : ctx->pending_trailers) {
            nghttp2_nv nv = {
                reinterpret_cast<uint8_t*>(const_cast<char*>(t.first.c_str())),
                reinterpret_cast<uint8_t*>(const_cast<char*>(t.second.c_str())),
                t.first.size(), t.second.size(), NGHTTP2_NV_FLAG_NONE
            };
            nva.push_back(nv);
        }
        int rv = nghttp2_submit_trailer(session, stream_id, nva.data(), nva.size());
        if (rv != 0) {
            printd(1, "dataProviderReadCallback: nghttp2_submit_trailer failed: %s\n",
                nghttp2_strerror(rv));
            ctx->trailer_submit_error = rv;
        }
        if (http2DebugEnabled()) {
            fprintf(stderr, "HTTP2 DEBUG: dataProviderReadCallback submitted %zu trailers "
                "for stream %d\n", ctx->pending_trailers.size(), stream_id);
            fflush(stderr);
        }
    };

    auto it = h2->pending_body_data.find(stream_id);
    if (it == h2->pending_body_data.end()) {
        // a stream that the application has reset sends nothing more, not even its end (releaseResetStream())
        if (ctx->defer_on_empty
                || h2->app_reset_unsent_streams.find(stream_id) != h2->app_reset_unsent_streams.end()) {
            printd(5, "dataProviderReadCallback() stream_id=%d requested=%zu deferred\n", stream_id, length);
            return NGHTTP2_ERR_DEFERRED;
        }
        *data_flags |= NGHTTP2_DATA_FLAG_EOF;
        if (ctx->no_end_stream) {
            *data_flags |= NGHTTP2_DATA_FLAG_NO_END_STREAM;
            submitPendingTrailers();
            if (ctx->trailer_submit_error) {
                // Trailer submission failed; RST_STREAM this stream
                return NGHTTP2_ERR_TEMPORAL_CALLBACK_FAILURE;
            }
        }
        if (ctx->remove_on_empty) {
            h2->pending_data_providers.erase(stream_id);
        }
        printd(5, "dataProviderReadCallback() stream_id=%d requested=%zu EOF(no data) no_end_stream=%d\n",
            stream_id, length, ctx->no_end_stream ? 1 : 0);
        return 0;
    }

    BodyData& bd = it->second;
#ifdef DEBUG
    // tests hold the buffered data back, as a peer that grants no flow-control credit does: it stays buffered, and
    // the release of the hold resumes the stream
    // the session is recorded so that the release resumes the stream (dbgResumeHeldStreams()), and the hold is checked
    // again after it is recorded: a release in between finds the session recorded, or this check sees it released
    if (qore_dbg_h2_stream_data_held(stream_id)) {
        dbg_h2_note_held_session(h2);
        if (qore_dbg_h2_stream_data_held(stream_id)) {
            return NGHTTP2_ERR_DEFERRED;
        }
    }
#endif
    size_t remaining = bd.data.size() - bd.offset;
    size_t to_copy = std::min(remaining, length);

    if (to_copy > 0) {
        memcpy(buf, bd.data.data() + bd.offset, to_copy);
        bd.offset += to_copy;
        h2->stream_taken_total[stream_id] += to_copy;
        h2->conn_taken_total += to_copy;
    }

    // a WebSocket pong kept while the buffer was full is buffered once the buffered data is under the limit, before
    // the end of the buffered data is handled, so that it is sent next (issue #5900)
    // the room is checked as sendStreamData() admits data, so that the pong is buffered before any data that a
    // sender waiting for room adds after it
    {
        auto pit = h2->pending_pongs.find(stream_id);
        if (pit != h2->pending_pongs.end() && !bd.end_stream
                && h2->hasSendRoomUnlocked(stream_id, bd.data.size() - bd.offset, pit->second.size())) {
            // this callback is called from nghttp2's C code: no exception may leave it
            try {
                bd.data.insert(bd.data.end(), pit->second.begin(), pit->second.end());
            } catch (const std::bad_alloc&) {
                printd(0, "Http2Session::dataProviderReadCallback() stream %d: no memory for a pong of %zu "
                    "bytes; dropped\n", stream_id, pit->second.size());
            }
            h2->pending_pongs.erase(pit);
        }
    }

    if (bd.offset >= bd.data.size()) {
        bool is_end = bd.end_stream;
        h2->pending_body_data.erase(it);
        if (ctx->no_end_stream) {
            if (is_end && ctx->pending_trailers.empty()) {
                // End of stream with no trailers: let DATA carry END_STREAM directly
                // This happens for streaming client requests where sendData(data, True)
                // signals the end of the request body without sending trailers.
                *data_flags |= NGHTTP2_DATA_FLAG_EOF;
                if (ctx->remove_on_empty) {
                    h2->pending_data_providers.erase(stream_id);
                }
            } else {
                *data_flags |= NGHTTP2_DATA_FLAG_NO_END_STREAM;
                if (is_end) {
                    // Trailer mode: signal EOF without END_STREAM so trailers carry END_STREAM
                    *data_flags |= NGHTTP2_DATA_FLAG_EOF;
                    submitPendingTrailers();
                    if (ctx->trailer_submit_error) {
                        // Trailer submission failed; RST_STREAM this stream
                        return NGHTTP2_ERR_TEMPORAL_CALLBACK_FAILURE;
                    }
                    // After trailers + EOF, the data provider is no longer needed;
                    // nghttp2 won't call it again, so clean it up proactively
                    h2->pending_data_providers.erase(stream_id);
                }
            }
        } else if (is_end) {
            // Explicitly signaled end of stream
            *data_flags |= NGHTTP2_DATA_FLAG_EOF;
            if (ctx->remove_on_empty) {
                h2->pending_data_providers.erase(stream_id);
            }
        } else if (ctx->defer_on_empty) {
            // Streaming mode: buffer consumed but more data may arrive;
            // defer until the next sendStreamData() call resumes us.
            // Don't set EOF — the caller will signal end_stream explicitly.
        } else {
            *data_flags |= NGHTTP2_DATA_FLAG_EOF;
            if (ctx->remove_on_empty) {
                h2->pending_data_providers.erase(stream_id);
            }
        }
    }

    // Notify waitForStreamDrain() that buffer space has been freed
    if (to_copy > 0) {
        h2->notifyStreamDrain();
    }

    printd(5, "dataProviderReadCallback() stream_id=%d requested=%zu sent=%zu remaining=%zu flags=%s%s\n",
        stream_id, length, to_copy, remaining > to_copy ? (remaining - to_copy) : 0,
        (*data_flags & NGHTTP2_DATA_FLAG_EOF) ? "EOF" : "",
        (*data_flags & NGHTTP2_DATA_FLAG_NO_END_STREAM) ? "+NO_END_STREAM" : "");
    return static_cast<ssize_t>(to_copy);
}

bool Http2Session::hasUnsentStreamData() const {
    std::lock_guard<std::recursive_mutex> lg(m);
    // a stream that owes data of the application's calls, the end of its data or its trailers has an entry here.
    // Nothing takes the entry of a stream whose end was sent (-1: the stream is not open yet)
    for (const auto& i : pending_body_data) {
        if (!session || nghttp2_session_get_stream_local_close(session, i.first) != 1) {
            return true;
        }
    }
    return false;
}

uint32_t Http2Session::getMaxHeaderListSize() const {
    size_t max_size = sock ? sock->getMaxHeaderSize() : QORE_MAX_HEADER_SIZE;
    return max_size > UINT32_MAX ? UINT32_MAX : static_cast<uint32_t>(max_size);
}

int Http2Session::onHeaderCallback(nghttp2_session* session, const nghttp2_frame* frame,
        const uint8_t* name, size_t namelen, const uint8_t* value, size_t valuelen,
        uint8_t flags, void* user_data) {
    Http2Session* h2 = static_cast<Http2Session*>(user_data);
    Http2StreamInfo* stream = h2->getOrCreateStream(frame->hd.stream_id);
    if (!stream) {
        return 0;
    }

    // a header list larger than the limit of the socket is not kept: nghttp2 rejects the stream with RST_STREAM,
    // and goes on decoding the header block, as the connection's header compression state needs it (qore#6867)
    stream->header_list_size += namelen + valuelen + 32;
    if (stream->header_list_size > h2->getMaxHeaderListSize()) {
        if (!stream->header_list_too_large) {
            stream->header_list_too_large = true;
            // free what was kept of the header list
            stream->headers.clear();
            stream->trailers.clear();
        }
        return NGHTTP2_ERR_TEMPORAL_CALLBACK_FAILURE;
    }
    // after the check of the size, so that a header without end does not keep the request alive
    if (stream->http_progress) {
        stream->http_progress->note();
    }

    std::string header_name(reinterpret_cast<const char*>(name), namelen);
    std::string header_value(reinterpret_cast<const char*>(value), valuelen);

    if (http2DebugEnabled()) {
        fprintf(stderr, "HTTP2 DEBUG: onHeaderCallback stream=%d header=%s: %s trailer=%d\n",
            frame->hd.stream_id, header_name.c_str(), header_value.c_str(),
            stream->receiving_trailers ? 1 : 0);
        fflush(stderr);
    }

    // Trailer headers go to the trailers map
    if (stream->receiving_trailers) {
        stream->trailers[header_name].push_back(header_value);
        return 0;
    }

    // Handle pseudo-headers
    if (header_name == ":status") {
        stream->status_code = std::stoi(header_value);
    } else if (header_name == ":method") {
        stream->method = header_value;
        // RFC 8441: Detect CONNECT requests for WebSocket over HTTP/2
        if (header_value == "CONNECT") {
            stream->is_connect = true;
        }
        if (http2DebugEnabled()) {
            fprintf(stderr, "HTTP2 DEBUG: received :method=%s (is_connect=%d)\n",
                header_value.c_str(), stream->is_connect ? 1 : 0);
            fflush(stderr);
        }
    } else if (header_name == ":path") {
        stream->path = header_value;
    } else if (header_name == ":authority") {
        stream->authority = header_value;
    } else if (header_name == ":scheme") {
        stream->scheme = header_value;
    } else if (header_name == ":protocol") {
        // RFC 8441: Extended CONNECT protocol pseudo-header
        stream->connect_protocol = header_value;
        if (header_value == "websocket") {
            stream->stream_type = Http2StreamType::WebSocket;
            // a server defers the stream credit of a WebSocket stream's data from its request on: the data that
            // arrives before the handler registers the stream (while it waits for a handler thread, for example) is
            // then bounded by the stream's window, and its credit is granted as the handler takes the messages made
            // from it (setStreamCreditByHook()), or by the take of a consumer without a hook (takeStreamData())
            if (h2->is_server) {
                stream->credit_on_consume = true;
            }
        }
        if (http2DebugEnabled()) {
            fprintf(stderr,
                "HTTP2 DEBUG: received :protocol=%s (enable_connect_protocol=%u)\n",
                header_value.c_str(), h2->remote_settings.enable_connect_protocol);
            fflush(stderr);
        }
    } else {
        stream->headers[header_name].push_back(header_value);
    }

    return 0;
}

int Http2Session::onBeginHeadersCallback(nghttp2_session* session,
        const nghttp2_frame* frame, void* user_data) {
    Http2Session* h2 = static_cast<Http2Session*>(user_data);

    if (http2DebugEnabled()) {
        fprintf(stderr, "HTTP2 DEBUG: begin headers stream=%d type=%d flags=0x%x cat=%d\n",
            frame->hd.stream_id, frame->hd.type, frame->hd.flags,
            frame->hd.type == NGHTTP2_HEADERS ? frame->headers.cat : -1);
        fflush(stderr);
    }

    if (frame->hd.type == NGHTTP2_HEADERS) {
        if (frame->headers.cat == NGHTTP2_HCAT_HEADERS) {
            // not the first header block of the stream: trailers, or the header that follows an interim response
            Http2StreamInfo* stream = h2->getStream(frame->hd.stream_id);
            if (stream && h2->isTrailerBlock(*frame, *stream)) {
                stream->receiving_trailers = true;
            }
        } else if (h2->is_server) {
            // For server: Create stream for incoming request
            // For client: Stream already exists for our request
            Http2StreamInfo* stream = h2->getOrCreateStream(frame->hd.stream_id);
            // In headers-only mode, defer stream flow-control credit from the first DATA frame on
            // (before the stream is dispatched), so unread request bodies arriving while the main
            // poll op is paused at REQUEST_READY are bounded by the stream's initial window (qore#9967).
            // onDataChunkRecvCallback() still credits the connection window so one undispatched stream
            // cannot hold up other streams on the connection.
            if (stream && h2->headers_only_mode) {
                stream->credit_on_consume = true;
            }
        }
        // the header list of each header block counts from zero (qore#6867)
        if (Http2StreamInfo* stream = h2->getStream(frame->hd.stream_id)) {
            stream->header_list_size = 0;
        }
    }

    return 0;
}

int Http2Session::onInvalidFrameRecvCallback(nghttp2_session* session,
        const nghttp2_frame* frame, int lib_error_code, void* user_data) {
    // nghttp2 answers the frame itself, with RST_STREAM (a stream error) or GOAWAY (a connection error), which are
    // logged when they are sent; the frame that caused it is logged here (qore#7770)
    Http2Session* h2 = static_cast<Http2Session*>(user_data);
    printd(1, "Http2Session::onInvalidFrameRecvCallback() type: %d stream_id: %d flags: 0x%x len=%d err=%s "
        "remote_max_frame=%u local_max_frame=%u\n",
        frame->hd.type, frame->hd.stream_id, frame->hd.flags, (int)frame->hd.length,
        nghttp2_strerror(lib_error_code), h2->remote_settings.max_frame_size, h2->local_settings.max_frame_size);
    if (h2->takeErrorLogSlot()) {
        qore_async_io_log(QORE_LOG_LEVEL_WARN, "HTTP/2 %s: invalid %s frame received from %s on stream %d (flags "
            "0x%x, length %u): %s", h2->is_server ? "server" : "client", qore_h2_frame_type_name(frame->hd.type),
            h2->getPeerDesc().c_str(), frame->hd.stream_id, frame->hd.flags, static_cast<unsigned>(frame->hd.length),
            nghttp2_strerror(lib_error_code));
    }
    return 0;
}

int Http2Session::onInvalidHeaderCallback(nghttp2_session* session,
        const nghttp2_frame* frame, const uint8_t* name, size_t namelen,
        const uint8_t* value, size_t valuelen, uint8_t flags, void* user_data) {
    std::string hdr_name(reinterpret_cast<const char*>(name), namelen);
    std::string hdr_val(reinterpret_cast<const char*>(value), valuelen);
    if (http2DebugEnabled()) {
        fprintf(stderr, "HTTP2 DEBUG: invalid header stream=%d %s=%s\n",
            frame->hd.stream_id, hdr_name.c_str(), hdr_val.c_str());
        fflush(stderr);
    }
    printd(3, "Http2Session::onInvalidHeaderCallback() stream_id: %d header: %s=%s\n",
        frame->hd.stream_id, hdr_name.c_str(), hdr_val.c_str());

    // RFC 8441: When :protocol is rejected as invalid (e.g., ENABLE_CONNECT_PROTOCOL not set),
    // store the value so onFrameRecvCallback can reject the stream with RST_STREAM via the
    // Layer 2 extended CONNECT rejection check.  We cannot rely on
    // NGHTTP2_ERR_TEMPORAL_CALLBACK_FAILURE here because some nghttp2 versions do not honor
    // this return value from on_invalid_header_callback (they treat it as 0, silently dropping
    // the header and causing the CONNECT to be processed without :protocol).
    if (hdr_name == ":protocol") {
        Http2Session* h2 = static_cast<Http2Session*>(user_data);
        Http2StreamInfo* stream = h2->getStream(frame->hd.stream_id);
        if (stream) {
            stream->connect_protocol = hdr_val;
        }
        return 0;
    }

    return 0;
}

int Http2Session::setStreamSendLimit(int32_t stream_id, int64_t limit, ExceptionSink* xsink) {
    if (limit <= 0) {
        xsink->raiseException("HTTP2-ERROR", "invalid send limit %lld for stream %d: must be > 0", (long long)limit,
            stream_id);
        return -1;
    }
    std::lock_guard<std::recursive_mutex> lg(m);
    Http2StreamInfo* stream = getStream(stream_id);
    // a stream that the application has reset is not open, also before its RST_STREAM is sent (qore#7532)
    if (((!stream || stream->state == Http2StreamState::Closed)
                && pending_data_providers.find(stream_id) == pending_data_providers.end())
            || app_reset_unsent_streams.find(stream_id) != app_reset_unsent_streams.end()) {
        xsink->raiseException("HTTP2-ERROR", "cannot set the send limit of stream %d: the stream is not open",
            stream_id);
        return -1;
    }
    stream_send_limits[stream_id] = (size_t)limit;
    return 0;
}

int Http2Session::sendStreamData(int32_t stream_id, const void* data, size_t len,
        bool end_stream, ExceptionSink* xsink, bool ignore_limit) {
    std::lock_guard<std::recursive_mutex> lg(m);
    if (http2DebugEnabled()) {
        fprintf(stderr, "HTTP2 DEBUG: sendStreamData stream=%d len=%zu end_stream=%d\n",
            stream_id, len, end_stream);
        fflush(stderr);
    }
    printd(5, "sendStreamData() stream_id=%d len=%zu end_stream=%d isServer=%d\n", stream_id, len, end_stream, is_server);
    // a stream ended by the server's own send bound (minimum rate or stall timeout) reports STREAM-SEND-TIMEOUT
    // rather than HTTP2-STREAM-RESET ("reset by peer"), even if the handler was not yet registered in
    // send_rate_waiters when endBoundBody() reset the stream
    {
        auto bit = bound_ended_streams.find(stream_id);
        if (bit != bound_ended_streams.end()) {
            xsink->raiseException("STREAM-SEND-TIMEOUT", "%s", bit->second.c_str());
            return -1;
        }
    }
    // a stream that the application has reset is closed for its sends, also before its RST_STREAM is sent
    // (releaseResetStream()): a stream that it tracks reports the reset, as it does after the stream closes, and
    // another reports a closed stream
    {
        auto rit = app_reset_unsent_streams.find(stream_id);
        if (rit != app_reset_unsent_streams.end()) {
            if (getStream(stream_id)) {
                raiseStreamReset(stream_id, rit->second, xsink);
                return -1;
            }
            return sendOnClosedStream(stream_id, len, end_stream, xsink);
        }
    }
    // For streaming responses, the stream may have been moved to completed_streams
    // when the request was fully received (markStreamComplete), but the response
    // is still being sent via the deferred data provider. Check both streams and
    // pending_data_providers.
    Http2StreamInfo* stream = getStream(stream_id);
    bool has_provider = pending_data_providers.find(stream_id) != pending_data_providers.end();
    if (!stream && !has_provider) {
        // If the stream was reset by the peer and subsequently erased from
        // `streams` by onStreamCloseCallback(), surface HTTP2-STREAM-RESET
        // here — callers racing the close callback would otherwise see a
        // generic "stream not found" and fail to classify the error.  Mirrors
        // QuicSession::peer_reset_streams_.
        auto pit = peer_reset_streams.find(stream_id);
        if (pit != peer_reset_streams.end()) {
            uint32_t ec = pit->second;
            printd(2, "sendStreamData() stream %d ERASED-RESET error_code=%u end_stream=%d\n",
                stream_id, ec, end_stream ? 1 : 0);
            // Drop the entry now that the caller has been notified — stream IDs
            // are monotonic so there's no re-use; this keeps the map bounded on
            // long-lived sessions.
            peer_reset_streams.erase(pit);
            raiseStreamReset(stream_id, ec, xsink);
            return -1;
        }
        // A stream that closed without an error was erased by onStreamCloseCallback(); this includes a stream the
        // peer closed with RST_STREAM(NO_ERROR) after its complete response, before this side sent END_STREAM
        // (RFC 9113 section 8.1)
        if (isClosedStreamIdUnlocked(stream_id)) {
            return sendOnClosedStream(stream_id, len, end_stream, xsink);
        }
        printd(2, "sendStreamData() stream %d NOT FOUND: stream=%p has_provider=%d end_stream=%d\n",
            stream_id, stream, has_provider ? 1 : 0, end_stream ? 1 : 0);
        xsink->raiseException("HTTP2-ERROR", "stream %d not found", stream_id);
        return -1;
    }

    if (stream && stream->state == Http2StreamState::Closed && !stream->reset) {
        // closed without an error, but still tracked (a dispatched or CONNECT stream)
        return sendOnClosedStream(stream_id, len, end_stream, xsink);
    }

    // Check if the stream was closed by RST_STREAM from the peer
    if (stream && stream->state == Http2StreamState::Closed) {
        printd(2, "sendStreamData() stream %d CLOSED: reset=%d error_code=%u end_stream=%d\n",
            stream_id, stream->reset ? 1 : 0, stream->error_code, end_stream ? 1 : 0);
        raiseStreamReset(stream_id, stream->error_code, xsink);
        return -1;
    }

    // a close frame was sent on the stream (by its WebSocket frame state or by the application): no data frame may
    // follow it (RFC 6455 section 5.5.1), so a data frame (an opcode below the control frames') is refused under the
    // lock the close was buffered with; a control frame (a ping) and an end of the stream without data are not
    // (issue #6077)
    if (!ignore_limit && data && len > 0 && !close_frame_streams.empty()
            && (static_cast<const uint8_t*>(data)[0] & 0x0f) < WSOP_CLOSE
            && close_frame_streams.find(stream_id) != close_frame_streams.end()) {
        xsink->raiseException("WEBSOCKET-CLOSING-ERROR", "cannot send data on HTTP/2 stream %d: its WebSocket "
            "connection sent a close frame; no data frame may follow a close frame (RFC 6455 section 5.5.1)",
            stream_id);
        return -1;
    }

    // Check if there's already too much buffered data (flow control backpressure)
    // Limit to 1MB per stream to prevent unbounded memory growth
    // Allow zero-length end_stream sends through — they just set the flag without
    // adding data, so they must not be rejected by backpressure
    // A stream with its own limit (setStreamSendLimit()) refuses data that would take the buffer over it
    auto it = pending_body_data.find(stream_id);
    auto lit = stream_send_limits.find(stream_id);
    // a WebSocket control frame of the frame state is buffered past the limit (sendStreamControlFrame())
    if (ignore_limit) {
    } else if (lit != stream_send_limits.end()) {
        if (len > 0 && it != pending_body_data.end()) {
            size_t pending = it->second.data.size() - it->second.offset;
            if (pending > 0 && pending + len > lit->second) {
                printd(2, "sendStreamData() stream %d over its send limit: %zu bytes pending + %zu > %zu, data "
                    "dropped\n", stream_id, pending, len, lit->second);
                stream_refused_len[stream_id] = len;
                return 1;
            }
        }
        if (len > 0) {
            stream_refused_len.erase(stream_id);
        }
    } else if (it != pending_body_data.end() && (len > 0 || !end_stream)) {
        size_t pending = it->second.data.size() - it->second.offset;
        if (pending > MAX_STREAM_BUFFER) {
            // Return 1 (buffer full, non-fatal) — caller decides how to handle
            printd(2, "sendStreamData() stream %d buffer full: %zu bytes pending, data dropped\n",
                stream_id, pending);
            return 1;
        }
    }

    // Append data to the pending buffer for the data provider callback
    if (it == pending_body_data.end()) {
        // No existing data - create new entry
        pending_body_data[stream_id] = BodyData(data, len, end_stream);
    } else {
        // Append to existing data (preserving unread data)
        BodyData& bd = it->second;
        if (len > 0) {
            const uint8_t* src = reinterpret_cast<const uint8_t*>(data);
            bd.data.insert(bd.data.end(), src, src + len);
        }
        if (end_stream) {
            bd.end_stream = true;
        }
    }
    // Direct server-side sendStreamData() writes are charged against the connection's minimum send rate (qore#9520)
    if (is_server && pump_bound_set && (len > 0 || end_stream)) {
        auto bi = bound_bodies.find(stream_id);
        if (bi == bound_bodies.end()) {
            addBoundBody(stream_id, !end_stream);
        } else if (end_stream && bi->second.handler_pushed) {
            bi->second.handler_pushed = false;
        }
    }
    {
        auto it2 = pending_body_data.find(stream_id);
        [[maybe_unused]] size_t pending = it2 == pending_body_data.end() ? 0 : (it2->second.data.size() - it2->second.offset);
        printd(5, "sendStreamData() stream_id=%d pending_buffer=%zu\n", stream_id, pending);
    }

    // Resume the stream's data provider to trigger sending the data
    // The data provider was set up when the request/response was submitted
    // and returns NGHTTP2_ERR_DEFERRED when no data is available
    int rv = nghttp2_session_resume_data(session, stream_id);
    printd(5, "sendStreamData() nghttp2_session_resume_data rv=%d\n", rv);

    // NGHTTP2_ERR_INVALID_ARGUMENT means the stream is not deferred or doesn't exist
    // This can happen if the data provider hasn't been called yet
    if (rv == NGHTTP2_ERR_INVALID_ARGUMENT) {
        // The stream is not in deferred state - the data will be picked up
        // on the next send cycle when nghttp2 calls the data provider
        printd(5, "sendStreamData() stream not deferred, data queued for next send cycle\n");
    } else if (rv != 0) {
        xsink->raiseException("HTTP2-ERROR", "failed to resume stream data: %s",
            nghttp2_strerror(rv));
        return -1;
    }

    return 0;
}

bool Http2Session::hasSendRoomUnlocked(int32_t stream_id, size_t pending, size_t len) const {
    auto lit = stream_send_limits.find(stream_id);
    if (lit != stream_send_limits.end()) {
        return !pending || pending + len <= lit->second;
    }
    return pending <= MAX_STREAM_BUFFER;
}

int Http2Session::sendStreamControlFrame(int32_t stream_id, const void* data, size_t len, ExceptionSink* xsink) {
    std::lock_guard<std::recursive_mutex> lg(m);
    uint8_t opcode = (data && len) ? (static_cast<const uint8_t*>(data)[0] & 0x0f) : 0;
    // a close frame is buffered past the send limit once per stream: a close is never dropped (issue #5900); one
    // sent before, also by the application (sendStreamCloseFrame()), is not followed by another (issue #6077)
    if (opcode == WSOP_CLOSE) {
        int rv = sendStreamCloseFrame(stream_id, data, len, false, xsink);
        return rv == 2 ? 0 : rv;
    }
    int rv = sendStreamData(stream_id, data, len, false, xsink);
    // no pong is kept to follow a close frame queued before it
    if (rv == 1 && opcode == WSOP_PONG && close_frame_streams.find(stream_id) == close_frame_streams.end()) {
        // the buffer is full: the pong is kept, replacing an older one (it answers the most recent ping, RFC 6455
        // section 5.5.3), and buffered by dataProviderReadCallback() when the buffered data falls under the limit
        const uint8_t* p = static_cast<const uint8_t*>(data);
        pending_pongs[stream_id].assign(p, p + len);
        printd(5, "Http2Session::sendStreamControlFrame() stream %d: buffer full; pong of %zu bytes kept\n",
            stream_id, len);
        return 0;
    }
    if (!rv && opcode == WSOP_PONG) {
        // a pong kept before is answered by this newer one
        pending_pongs.erase(stream_id);
    }
    return rv;
}

int Http2Session::sendStreamCloseFrame(int32_t stream_id, const void* data, size_t len, bool end_stream,
        ExceptionSink* xsink) {
    std::lock_guard<std::recursive_mutex> lg(m);
    if (!close_frame_streams.insert(stream_id).second) {
        // a close frame was sent on the stream before: no other follows it (RFC 6455 section 5.5.1)
        if (end_stream && sendStreamData(stream_id, nullptr, 0, true, xsink) < 0) {
            return -1;
        }
        return 2;
    }
    int rv = sendStreamData(stream_id, data, len, end_stream, xsink, true);
    if (rv) {
        close_frame_streams.erase(stream_id);
    } else {
        // a pong kept before is not sent after the close frame
        pending_pongs.erase(stream_id);
        // the connection's record outlives the stream and the session (#6077).  It is set here, under the
        // session's mutex, because every close frame of the stream is recorded here and the callers hold the mutex
        // already (the frame state's close frame comes through sendStreamControlFrame() under it); setting it is one
        // atomic store under the records' leaf lock, which calls nothing, so it cannot block or re-enter while the
        // mutex is held
        ws_close_records->setCloseSent(stream_id);
    }
    return rv;
}

WebSocketCloseRecordRef Http2Session::getWebSocketCloseRecord(int32_t stream_id, bool create) {
    if (!create) {
        return ws_close_records->get(stream_id);
    }
    // the session's mutex keeps a close frame from being buffered on the stream between the check and the add
    std::lock_guard<std::recursive_mutex> lg(m);
    // a close frame buffered on the stream before the record was made
    return ws_close_records->getOrAdd(stream_id, close_frame_streams.find(stream_id) != close_frame_streams.end());
}

#ifdef DEBUG
QoreHashNode* Http2Session::dbgGetStreamRecordCounts() const {
    std::lock_guard<std::recursive_mutex> lg(m);
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(bigIntTypeInfo), nullptr);
    auto set = [&h](const char* key, size_t count) {
        h->setKeyValue(key, static_cast<int64>(count), nullptr);
    };
    set("streams", streams.size());
    set("stream_data_holds", stream_data_holds.load(std::memory_order_acquire));
    set("peer_reset_streams", peer_reset_streams.size());
    set("bound_ended_streams", bound_ended_streams.size());
    set("pending_peer_reset_reports", pending_peer_reset_reports.size());
    set("response_send_watches", response_send_watches.size());
    set("response_send_results", response_send_results.size());
    set("pending_body_data", pending_body_data.size());
    set("pending_data_providers", pending_data_providers.size());
    set("streamed_response_rules", streamed_response_rules.size());
    set("stream_input_streams", stream_input_streams_.size());
    set("answered_streams", answered_streams.size());
    set("bound_bodies", bound_bodies.size());
    set("pending_pongs", pending_pongs.size());
    set("close_frame_streams", close_frame_streams.size());
    set("ws_close_records", ws_close_records->size());
    return h.release();
}
#endif

bool Http2Session::isClosedStreamIdUnlocked(int32_t stream_id) {
    assert(!getStream(stream_id));
    if (stream_id <= 0) {
        return false;
    }
    // clients initiate odd-numbered streams, servers even-numbered ones (RFC 9113 section 5.1.1)
    bool local = (stream_id % 2) == (is_server ? 0 : 1);
    if (local) {
        return stream_id < nghttp2_session_get_next_stream_id(session);
    }
    return stream_id <= nghttp2_session_get_last_proc_stream_id(session);
}

int Http2Session::sendOnClosedStream(int32_t stream_id, size_t len, bool end_stream, ExceptionSink* xsink) {
    printd(2, "sendStreamData() stream %d CLOSED without error: len=%zu end_stream=%d\n", stream_id, len,
        end_stream ? 1 : 0);
    if (!len && end_stream) {
        // the send side of a closed stream is already closed; a half-close has nothing to do
        return 0;
    }
    xsink->raiseException("HTTP2-STREAM-CLOSED", "cannot send data on stream %d: the stream is closed", stream_id);
    return -1;
}

int Http2Session::submitTrailers(int32_t stream_id,
        const qore_http_header_pairs_t& trailers, ExceptionSink* xsink) {
    std::lock_guard<std::recursive_mutex> lg(m);

    if (http2DebugEnabled()) {
        fprintf(stderr, "HTTP2 DEBUG: submitTrailers stream=%d trailer_count=%zu\n",
            stream_id, trailers.size());
        fflush(stderr);
    }
    printd(5, "submitTrailers() stream_id=%d trailer_count=%zu\n", stream_id, trailers.size());

    // a trailer section with a field that cannot be in one is refused before anything is sent: an intermediary that
    // writes it to an HTTP/1.1 message would write a CR or LF in a value, or a name that is not a token, as given
    for (const auto& t : trailers) {
        if (q_check_http_trailer_field(t.first.c_str(), t.first.size(), t.second.c_str(), t.second.size(),
                "HTTP-HEADER-ERROR", xsink)) {
            return -1;
        }
    }

    // Validate that the stream exists — the stream may have been moved to completed_streams
    // after markStreamComplete(), but the data provider should still be active for response
    // streaming.  Check both streams and pending_data_providers (same pattern as sendStreamData).
    Http2StreamInfo* stream = getStream(stream_id);
    // a stream that the application has reset sends nothing more, also before its RST_STREAM is sent: a stream that
    // it tracks reports the reset, as sendStreamData() does (qore#7532)
    {
        auto rit = app_reset_unsent_streams.find(stream_id);
        if (rit != app_reset_unsent_streams.end() && stream) {
            raiseStreamReset(stream_id, rit->second, xsink);
            return -1;
        }
    }
    if ((!stream && pending_data_providers.find(stream_id) == pending_data_providers.end())
            || app_reset_unsent_streams.find(stream_id) != app_reset_unsent_streams.end()) {
        // a client reports a stream that has ended as sendStreamData() does, so that a request whose response is
        // complete can be told from an error: a server can end the stream after its complete response before it has the
        // whole request (RFC 9113 section 8.1; qore#9919)
        if (!is_server && !stream) {
            auto pit = peer_reset_streams.find(stream_id);
            if (pit != peer_reset_streams.end()) {
                uint32_t ec = pit->second;
                peer_reset_streams.erase(pit);
                raiseStreamReset(stream_id, ec, xsink);
                return -1;
            }
            if (isClosedStreamIdUnlocked(stream_id)) {
                xsink->raiseException("HTTP2-STREAM-CLOSED", "cannot send trailers on stream %d: the stream is closed",
                    stream_id);
                return -1;
            }
        }
        xsink->raiseException("HTTP2-ERROR", "stream %d not found; cannot send trailers on a "
            "closed or non-existent stream", stream_id);
        return -1;
    }

    // a client's stream that is closed but still tracked, as in sendStreamData() (qore#9919)
    if (!is_server && stream && stream->state == Http2StreamState::Closed) {
        if (stream->reset) {
            raiseStreamReset(stream_id, stream->error_code, xsink);
        } else {
            xsink->raiseException("HTTP2-STREAM-CLOSED", "cannot send trailers on stream %d: the stream is closed",
                stream_id);
        }
        return -1;
    }

    // Configure data provider to signal EOF without END_STREAM (so trailers carry END_STREAM)
    auto dp_it = pending_data_providers.find(stream_id);
    if (dp_it != pending_data_providers.end()) {
        dp_it->second->no_end_stream = true;
        dp_it->second->defer_on_empty = false;

        // Store trailers in the data provider context — nghttp2_submit_trailer() must be
        // called AFTER the data provider callback signals EOF + NO_END_STREAM, not before.
        // The dataProviderReadCallback will call nghttp2_submit_trailer() at the right time.
        for (const auto& t : trailers) {
            std::string lname(t.first);
            if (lname.empty()) {
                continue;
            }
            std::transform(lname.begin(), lname.end(), lname.begin(), [](unsigned char c) {
                return static_cast<char>(qore_ascii_tolower(c));
            });
            if (lname[0] != ':') {
                dp_it->second->pending_trailers.emplace_back(std::move(lname), t.second);
            }
        }

        // Ensure body data signals end of stream
        auto bd_it = pending_body_data.find(stream_id);
        if (bd_it != pending_body_data.end()) {
            bd_it->second.end_stream = true;
        } else {
            // No pending body data - create an empty entry to trigger EOF
            pending_body_data[stream_id] = BodyData(nullptr, 0, true);
        }

        // Resume the data provider to flush pending body data and trigger EOF
        int rv = nghttp2_session_resume_data(session, stream_id);
        if (rv != 0 && rv != NGHTTP2_ERR_INVALID_ARGUMENT) {
            xsink->raiseException("HTTP2-ERROR", "failed to resume stream data for trailers: %s",
                nghttp2_strerror(rv));
            return -1;
        }
    } else {
        // trailers before the response would be a header block without :status, which the client rejects: a server
        // sends them only after the response (qoretechnologies/qore#7212)
        if (is_server && (!stream || !stream->response_submitted)) {
            xsink->raiseException("HTTP2-ERROR", "cannot send trailers on stream %d before its response", stream_id);
            return -1;
        }
        // No data provider — submit trailers directly (body already complete)
        // lowered_names keeps the lowercased header name strings alive while nghttp2_nv
        // pointers reference their .c_str() data; must outlive the nghttp2_submit_trailer call
        std::vector<std::string> lowered_names;
        std::vector<nghttp2_nv> nva;
        nva.reserve(trailers.size());
        lowered_names.reserve(trailers.size());

        for (const auto& t : trailers) {
            std::string lname(t.first);
            if (lname.empty()) {
                continue;
            }
            std::transform(lname.begin(), lname.end(), lname.begin(), [](unsigned char c) {
                return static_cast<char>(qore_ascii_tolower(c));
            });
            if (lname[0] == ':') {
                continue;
            }
            lowered_names.push_back(std::move(lname));
            nghttp2_nv nv = {
                reinterpret_cast<uint8_t*>(const_cast<char*>(lowered_names.back().c_str())),
                reinterpret_cast<uint8_t*>(const_cast<char*>(t.second.c_str())),
                lowered_names.back().size(), t.second.size(), NGHTTP2_NV_FLAG_NONE
            };
            nva.push_back(nv);
        }

        int rv = nghttp2_submit_trailer(session, stream_id, nva.data(), nva.size());
        if (rv != 0) {
            xsink->raiseException("HTTP2-ERROR", "failed to submit trailers: %s",
                nghttp2_strerror(rv));
            return -1;
        }
    }

    printd(5, "submitTrailers() stream_id=%d SUCCESS\n", stream_id);
    return 0;
}

void Http2Session::setStreamType(int32_t stream_id, Http2StreamType type) {
    std::lock_guard<std::recursive_mutex> lg(m);
    Http2StreamInfo* stream = getStream(stream_id);
    if (stream) {
        stream->stream_type = type;
    }
}

int Http2Session::submitConnectResponse(int32_t stream_id, int status_code,
        const qore_http_header_pairs_t& headers, ExceptionSink* xsink) {
    if (h2_check_final_status(status_code, "HTTP2-ERROR", xsink)) {
        return -1;
    }
    // a CR or LF in a field would end it and start another one where an intermediary writes the message to HTTP/1.1
    if (q_check_http_fields(headers, false, xsink)) {
        return -1;
    }
    std::lock_guard<std::recursive_mutex> lg(m);
    if (!is_server) {
        xsink->raiseException("HTTP2-ERROR", "cannot submit CONNECT response on client session");
        return -1;
    }
    if (http2DebugEnabled()) {
        fprintf(stderr, "HTTP2 DEBUG: submitConnectResponse stream=%d status=%d\n",
            stream_id, status_code);
        fflush(stderr);
    }

    Http2StreamInfo* stream = getStream(stream_id);
    if (!stream) {
        xsink->raiseException("HTTP2-ERROR", "stream %d not found", stream_id);
        return -1;
    }
    // a second response on the stream would be a malformed message (qoretechnologies/qore#7212)
    if (stream->response_submitted || answered_streams.count(stream_id)) {
        xsink->raiseException("HTTP2-ERROR", "response already submitted for stream %d", stream_id);
        return -1;
    }

    if (!stream->is_connect) {
        xsink->raiseException("HTTP2-ERROR", "stream %d is not a CONNECT request", stream_id);
        return -1;
    }

    // the client can have reset the stream while its handler made the answer; see submitResponseImpl()
    if (!isStreamOpenLocked(stream_id)) {
        printd(5, "submitConnectResponse() stream_id=%d closed before the response; not sent\n", stream_id);
        return 0;
    }

    // Build response headers
    std::vector<nghttp2_nv> nva;
    nva.reserve(headers.size() + 1);

    // Add :status pseudo-header
    std::string status_str = std::to_string(status_code);
    nghttp2_nv nv_status = {
        reinterpret_cast<uint8_t*>(const_cast<char*>(":status")),
        reinterpret_cast<uint8_t*>(const_cast<char*>(status_str.c_str())),
        7, status_str.size(), NGHTTP2_NV_FLAG_NONE
    };
    nva.push_back(nv_status);

    // Add regular headers - filter out HTTP/2 forbidden headers and convert to lowercase
    // Store lowercase names to keep them alive during the nghttp2 call
    std::vector<std::string> lowered_names;
    lowered_names.reserve(headers.size());

    for (const auto& h : headers) {
        // Skip pseudo-headers (already handled above)
        if (h.first[0] == ':') {
            continue;
        }
        // RFC 7540 Section 8.1.2.2: Skip connection-specific headers (forbidden in HTTP/2)
        std::string lname = h.first;
        std::transform(lname.begin(), lname.end(), lname.begin(),
            [](unsigned char c) { return qore_ascii_tolower(c); });
        if (isForbiddenResponseHeader(lname)) {
            continue;
        }
        // Store lowercase name
        lowered_names.push_back(std::move(lname));
        nghttp2_nv nv = {
            reinterpret_cast<uint8_t*>(const_cast<char*>(lowered_names.back().c_str())),
            reinterpret_cast<uint8_t*>(const_cast<char*>(h.second.c_str())),
            lowered_names.back().size(), h.second.size(), NGHTTP2_NV_FLAG_NONE
        };
        nva.push_back(nv);
    }

    // a 2xx response other than 204 opens the tunnel, and the client drops its content-length; any other response is
    // checked as every response, so that it is never malformed (qoretechnologies/qore#7212; see
    // QoreHttpResponseBodyRule)
    const bool tunnel = status_code >= 200 && status_code < 300 && status_code != 204;
    QoreHttpResponseBodyRule rule(status_code, "CONNECT");
    if (!tunnel && checkResponseLocked(stream_id, status_code, nva, -1, rule, xsink)) {
        return -1;
    }

    std::unique_ptr<DataProviderContext> provider_ctx = std::make_unique<DataProviderContext>();
    provider_ctx->h2 = this;
    provider_ctx->provider.source.ptr = provider_ctx.get();
    provider_ctx->provider.read_callback = dataProviderReadCallback;
    provider_ctx->defer_on_empty = true;
    provider_ctx->no_end_stream = true;
    provider_ctx->remove_on_empty = false;

    int rv = submitResponseLocked(stream_id, nva, &provider_ctx->provider);
    if (rv != 0) {
        xsink->raiseException("HTTP2-ERROR", "failed to submit CONNECT response: %s",
            nghttp2_strerror(rv));
        return -1;
    }
    stream->response_submitted = true;
    if (!tunnel && (rule.noBody() || rule.streamLength() >= 0)) {
        StreamedResponseRule& sr = streamed_response_rules[stream_id];
        sr.no_body = rule.noBody();
        sr.content_length = rule.streamLength();
        sr.provided = 0;
    }
    if (http2DebugEnabled()) {
        fprintf(stderr, "HTTP2 DEBUG: submitConnectResponse ok stream=%d\n", stream_id);
        fflush(stderr);
    }
    pending_data_providers.emplace(stream_id, std::move(provider_ctx));

    // If successful (2xx), mark stream as WebSocket type if protocol is websocket
    if (status_code >= 200 && status_code < 300 && stream->connect_protocol == "websocket") {
        stream->stream_type = Http2StreamType::WebSocket;
    }

    return 0;
}

void Http2Session::setStreamInputStream(int32_t stream_id, InputStream* is, ExceptionSink* xsink,
        int64_t content_length) {
    std::lock_guard<std::recursive_mutex> lg(m);
    if (isSessionClosed()) {
        xsink->raiseException("HTTP2-ERROR", "HTTP/2 session is closed");
        return;
    }
    if (!is->isIoThreadSafe()) {
        xsink->raiseException("HTTP2-ERROR", "InputStream is not I/O thread safe");
        return;
    }
    if (is->supportsNonBlockingIo() && is->getPollableDescriptor() < 0) {
        xsink->raiseException("HTTP2-ERROR",
            "InputStream reports non-blocking I/O support but returned no pollable descriptor");
        return;
    }
    // the caller's reference is taken only if the response has no body yet: if this raises an exception, it stays with
    // the caller, and the body that is being sent is not changed
    auto [it, inserted] = stream_input_streams_.try_emplace(stream_id, is, unknown_stream_values_);
    if (!inserted) {
        xsink->raiseException("HTTP2-ERROR", "response already submitted for stream %d with an InputStream", stream_id);
        return;
    }
    it->second.content_length = content_length;
    try {
        // the body is charged to its client until the client has taken it (qore#7653)
        addBoundBody(stream_id);
    } catch (...) {
        stream_input_streams_.erase(it);
        throw;
    }
    has_active_input_streams_.store(true, std::memory_order_release);
    // the caller's reference; the session has its own
    is->deref(xsink);
    printd(5, "Http2Session::setStreamInputStream() stream_id=%d pollable=%d fd=%d cl=" QLLD "\n",
        stream_id, it->second.is_pollable, it->second.stream_fd,
        (long long)content_length);
}

#ifdef DEBUG
bool Http2Session::dbgStreamResetHeld() const {
    std::lock_guard<std::recursive_mutex> lg(m);
    for (int32_t stream_id : dbg_rst_unsent_streams) {
        if (qore_dbg_h2_stream_reset_held(stream_id)) {
            return true;
        }
    }
    return false;
}

void Http2Session::dbgResumeHeldStreams() {
    std::vector<std::weak_ptr<Http2Session>> sessions;
    {
        std::lock_guard<std::mutex> lg(dbg_h2_held_sessions_m);
        sessions.swap(dbg_h2_held_sessions);
    }
    for (auto& w : sessions) {
        std::shared_ptr<Http2Session> h2 = w.lock();
        if (!h2) {
            continue;
        }
        std::lock_guard<std::recursive_mutex> lg(h2->m);
        if (!h2->session) {
            continue;
        }
        for (auto& i : h2->pending_body_data) {
            // NGHTTP2_ERR_INVALID_ARGUMENT: the stream is not deferred, or is gone
            nghttp2_session_resume_data(h2->session, i.first);
        }
    }
}

#endif
int Http2Session::waitForStreamDrain(int32_t stream_id, int timeout_ms) {
    (void)timeout_ms;

    std::lock_guard<std::recursive_mutex> lg(m);
    auto it = pending_body_data.find(stream_id);
    if (it == pending_body_data.end()) {
        // the buffer of a stream is dropped once nghttp2 has taken all its data: a stream that nghttp2 still has is
        // drained, not gone (issue #6908); a stream that the application has reset is gone (qore#7532)
        if (isSessionClosed() || !session || !nghttp2_session_find_stream(session, stream_id)
                || app_reset_unsent_streams.find(stream_id) != app_reset_unsent_streams.end()) {
            return -1;  // stream not found
        }
        return 0;
    }
    size_t pending = it->second.data.size() - it->second.offset;
    // a stream with its own limit is drained when the data it refused last fits, as sendStreamData() then takes it
    // (issue #6907)
    auto lit = stream_send_limits.find(stream_id);
    if (lit != stream_send_limits.end()) {
        auto rit = stream_refused_len.find(stream_id);
        size_t refused = rit == stream_refused_len.end() ? 0 : rit->second;
        if (!pending || pending + refused <= lit->second) {
            return 0;
        }
    } else if (pending <= MAX_STREAM_BUFFER) {
        return 0;
    }
    // the connection of a WebSocket stream ends: nothing waits for its client to take more data
    return areWebSocketDrainWaitsEnded(stream_id) ? -1 : 1;
}

int64_t Http2Session::streamTakenBytes(int32_t stream_id) {
    std::lock_guard<std::recursive_mutex> lg(m);
    // a stream that the application has reset is gone, also before its RST_STREAM is sent (qore#7532)
    if (isSessionClosed() || !session || !nghttp2_session_find_stream(session, stream_id)
            || app_reset_unsent_streams.find(stream_id) != app_reset_unsent_streams.end()) {
        return -1;
    }
    auto it = stream_taken_total.find(stream_id);
    int64_t taken = it == stream_taken_total.end() ? 0 : static_cast<int64_t>(it->second);
#ifdef DEBUG
    // tests simulate a peer that takes the data of a stream a little at a time
    taken += qore_dbg_quic_simulated_stream_progress(stream_id);
#endif
    return taken;
}

int64_t Http2Session::streamLastDataUs(int32_t stream_id) {
    std::lock_guard<std::recursive_mutex> lg(m);
    // as for streamTakenBytes()
    if (isSessionClosed() || !session || !nghttp2_session_find_stream(session, stream_id)
            || app_reset_unsent_streams.find(stream_id) != app_reset_unsent_streams.end()) {
        return -1;
    }
    auto it = streams.find(stream_id);
    return it == streams.end() ? -1 : it->second->last_data_us;
}

int64_t Http2Session::streamBufferedBytes(int32_t stream_id) {
    std::lock_guard<std::recursive_mutex> lg(m);
    // as for streamTakenBytes()
    if (isSessionClosed() || !session || !nghttp2_session_find_stream(session, stream_id)
            || app_reset_unsent_streams.find(stream_id) != app_reset_unsent_streams.end()) {
        return -1;
    }
    size_t rv = 0;
    auto it = pending_body_data.find(stream_id);
    if (it != pending_body_data.end()) {
        rv = it->second.data.size() - it->second.offset;
    }
    auto pi = pending_pongs.find(stream_id);
    if (pi != pending_pongs.end()) {
        rv += pi->second.size();
    }
    return static_cast<int64_t>(rv);
}

int Http2Session::streamSendFlushed(int32_t stream_id) {
    std::lock_guard<std::recursive_mutex> lg(m);
    // nothing more is sent on a closed session, a stream that nghttp2 no longer has, or one that the application has
    // reset (qore#7532)
    if (isSessionClosed() || !session || !nghttp2_session_find_stream(session, stream_id)
            || app_reset_unsent_streams.find(stream_id) != app_reset_unsent_streams.end()) {
        return 0;
    }
    auto it = pending_body_data.find(stream_id);
    if (it != pending_body_data.end() && it->second.offset < it->second.data.size()) {
        return 1;
    }
    // the data that nghttp2 took is written from the session's send buffer
    return send_offset < send_buffer.size() ? 1 : 0;
}

void Http2Session::notifyStreamDrain() {
    wakeStreamDrainWaiters();
}

void Http2Session::registerStreamDrainWaiter(QoreObject* sock_obj, ExceptionSink* xsink) {
    (void)xsink;
    assert(sock_obj);
    std::lock_guard<std::mutex> lock(drain_waiters_mtx_);
    auto [it, inserted] = drain_waiters_.emplace(sock_obj, 0);
    if (inserted) {
        sock_obj->ref();
    }
    ++it->second;
}

void Http2Session::unregisterStreamDrainWaiter(QoreObject* sock_obj, ExceptionSink* xsink) {
    if (!sock_obj) {
        return;
    }

    QoreObject* deref_obj = nullptr;
    {
        std::lock_guard<std::mutex> lock(drain_waiters_mtx_);
        auto it = drain_waiters_.find(sock_obj);
        if (it == drain_waiters_.end()) {
            return;
        }
        assert(it->second > 0);
        if (!--it->second) {
            deref_obj = it->first;
            drain_waiters_.erase(it);
        }
    }

    if (deref_obj) {
        deref_obj->deref(xsink);
    }
}

void Http2Session::wakeStreamDrainWaiters() noexcept {
    {
        // mostly there is none
        std::lock_guard<std::mutex> lock(drain_waiters_mtx_);
        if (drain_waiters_.empty()) {
            return;
        }
    }
    // called in callbacks of nghttp2, which no exception may leave
    try {
        // made before the references are taken
        ExceptionSink xsink;
        std::vector<QoreObject*> waiters;
        {
            std::lock_guard<std::mutex> lock(drain_waiters_mtx_);
            waiters.reserve(drain_waiters_.size());
            for (auto& [obj, count] : drain_waiters_) {
                (void)count;
                obj->ref();
                waiters.push_back(obj);
            }
        }
        // without a controller, there is no I/O thread to wake
        AsyncIoControllerPriv* ctrl = qore_get_async_io_controller_if_exists();
        for (QoreObject* obj : waiters) {
            if (ctrl) {
                ctrl->wakeSocketByObject(obj, &xsink);
            }
            obj->deref(&xsink);
            xsink.clear();
        }
        if (ctrl) {
            ctrl->derefNoThrow();
        }
    } catch (...) {
        // no memory for the list of the waiters
        qore_http_stream_wake_all_sockets();
    }
}

void Http2Session::resetFailedInputStream(int32_t stream_id, StreamInputStreamInfo& info, ExceptionSink& error,
        ExceptionSink* xsink) {
    QoreStringValueHelper err(error.getExceptionErr());
    QoreStringValueHelper desc(error.getExceptionDesc());
    qore_async_io_log(QORE_LOG_LEVEL_ERROR, "HTTP/2 response body on stream %d failed: %s: %s", stream_id,
        err->c_str(), desc->c_str());
    error.clear();
    info.eof = true;
    submitRstStream(stream_id, NGHTTP2_INTERNAL_ERROR, xsink);
}

void Http2Session::processStreamInputStream(int32_t stream_id, StreamInputStreamInfo& info, ExceptionSink* xsink) {
    // Backpressure: skip if buffer full
    auto it = pending_body_data.find(stream_id);
    if (it != pending_body_data.end()) {
        size_t pending = it->second.data.size() - it->second.offset;
        if (pending > MAX_STREAM_BUFFER) {
            return;
        }
    }

    // Thread reassignment (first call only)
    if (info.claim_tid < 0) {
        info.input_stream->reassignThread(xsink);
        if (*xsink) {
            return;
        }
        info.claim_tid = q_gettid();
    }

    // a chunk that the stream's send limit refused is sent before anything more is read, so that no data is lost and
    // the body is not ended early (qore#7460); first, so that a path chosen later cannot leave it behind
    if (info.retained_chunk) {
        size_t rs = info.retained_chunk->size();
        int rv = sendStreamData(stream_id, info.retained_chunk->getPtr(), rs, false, xsink);
        if (*xsink || rv == 1) {
            return;
        }
        info.bytes_sent += (int64_t)rs;
        info.retained_chunk = nullptr;
        return;
    }

#if defined(__linux__) && defined(HAVE_IO_URING)
    // io_uring path for regular files — truly async kernel reads
    if (info.is_regular_file && io_uring) {
        // First, try to deliver any pending buffer retained due to backpressure
        if (info.pending_iouring_buf) {
            int rv = sendStreamData(stream_id, info.pending_iouring_buf.get(),
                info.pending_iouring_len, false, xsink);
            if (*xsink) {
                return;
            }
            if (rv == 1) {
                // Still full — skip this stream and try again next iteration
                return;
            }
            // Successfully delivered — advance offset and release buffer
            info.file_offset += info.pending_iouring_len;
            info.pending_iouring_buf.reset();
            info.pending_iouring_len = 0;
        }
        if (!info.iouring_read_pending) {
            int rv = io_uring->submitRead(info.stream_fd, info.file_offset,
                                           IOURING_READ_SIZE, stream_id,
                                           shared_from_this());
            if (rv == 0) {
                info.iouring_read_pending = true;
            }
            // If SQ full (rv == -1), try again next iteration
        }
        // while the file is read, the body waits for its source, not for its client (qore#7280)
        info.source_waiting = info.iouring_read_pending;
        // Data delivery happens in handleAsyncReadCompletion()
        return;
    }
#endif

    // Read one chunk per stream per iteration
    if (info.is_pollable) {
        // readNonBlock() returns 0 both at the end and when a read would block, so a descriptor that can wait is
        // read only when it is readable; one that is not is waited for through getExtraFds() (qore#7628)
        if (info.is_epoll_compatible) {
            int ready = qore_file_stream_ready_now(info.stream_fd, POLLIN);
            if (ready < 0) {
                xsink->raiseErrnoException("HTTP2-ERROR", errno, "poll() on the response body's descriptor failed");
                return;
            }
            if (!ready) {
                // the body waits for its source, not for its client (qore#7280)
                info.source_waiting = true;
                return;
            }
        }
        info.source_waiting = false;
        SimpleRefHolder<BinaryNode> chunk(new BinaryNode);
        if (chunk->preallocate(65536, xsink)) {
            return;
        }
        int64 count = info.input_stream->checkCount(info.input_stream->readNonBlock(
            const_cast<void*>(chunk->getPtr()), 65536, xsink), 65536, xsink);
        if (*xsink) {
            return;
        }
        assert(count >= 0);
        if (count == 0) {
            // EOF — if Content-Length was declared and we are short,
            // send RST_STREAM instead of END_STREAM so the client
            // detects the truncation instead of waiting for the
            // promised byte count (FUTURE-TIMEOUT on the wire).
            info.eof = true;
            if (info.content_length >= 0
                    && info.bytes_sent < info.content_length) {
                submitRstStream(stream_id, NGHTTP2_INTERNAL_ERROR, xsink);
            } else {
                sendStreamData(stream_id, nullptr, 0, true, xsink);
            }
        } else {
            chunk->setSize(count);
            int rv = sendStreamData(stream_id, chunk->getPtr(), count, false, xsink);
            if (*xsink) {
                return;
            }
            if (rv == 1) {
                // refused by the stream's send limit: kept and sent first in a later pass (qore#7460)
                info.retained_chunk = chunk.release();
            } else {
                info.bytes_sent += (int64_t)count;
            }
            // Keep info.file_offset in sync with the FileInputStream's
            // internal position.  io_uring reads use pread (positional)
            // off info.file_offset, while readNonBlock advances the
            // stream's own seekable position.  These two counters are
            // independent: if io_uring is set up lazily AFTER the first
            // sync-path read (Phase 3 setIoUring race — see
            // AsyncIoControllerPriv.cpp:3460), the next io_uring submit
            // would pread() from the stale info.file_offset (still 0)
            // and re-read the same range already buffered by the sync
            // path.  Result: server sends more body bytes than the
            // declared Content-Length, client emits RST_STREAM with
            // NGHTTP2_PROTOCOL_ERROR per RFC 7540 §8.1.2.6, and the
            // RestClient surfaces HTTP2-STREAM-RESET.
            info.file_offset += (size_t)count;
        }
    } else {
        // Non-pollable (memory streams) — readHelper never blocks
        SimpleRefHolder<BinaryNode> chunk(info.input_stream->readHelper(65536, xsink));
        if (*xsink) {
            return;
        }
        if (!chunk || !chunk->size()) {
            info.eof = true;
            // Short-stream detection (see is_pollable branch above).
            if (info.content_length >= 0
                    && info.bytes_sent < info.content_length) {
                submitRstStream(stream_id, NGHTTP2_INTERNAL_ERROR, xsink);
            } else {
                sendStreamData(stream_id, nullptr, 0, true, xsink);
            }
        } else {
            size_t cs = chunk->size();
            int rv = sendStreamData(stream_id, chunk->getPtr(), cs, false, xsink);
            if (*xsink) {
                return;
            }
            if (rv == 1) {
                // refused by the stream's send limit: kept and sent first in a later pass (qore#7460)
                info.retained_chunk = chunk.release();
            } else {
                info.bytes_sent += (int64_t)cs;
            }
        }
    }
}

//! Releases the streams of bodies that the session gave up; called without the lock of the session
/** The release of a stream can run code: it is made once the poll operation that runs the step or the abort has left
    its locks too (qore#9742)
*/
static void h2_release_input_stream(SimpleRefHolder<InputStream>& input_stream) {
    EndedQuicReferences ended;
    ended.input_stream = input_stream.release();
    if (ended.input_stream) {
        QuicReleaseScope::release(ended);
    }
}

void Http2Session::processStreamInputStreams(ExceptionSink* xsink) {
    if (isSessionClosed()) {
        cleanupStreamInputStreams();
        return;
    }
    // the bodies that end in this pass; their streams are released after the lock
    std::vector<decltype(stream_input_streams_)::node_type> ended;
    ON_BLOCK_EXIT([&ended]() {
        for (auto& node : ended) {
            h2_release_input_stream(node.mapped().input_stream);
        }
    });
    std::unique_lock<std::recursive_mutex> lg(m);
    if (isSessionClosed()) {
        lg.unlock();
        cleanupStreamInputStreams();
        return;
    }
    // the bounds of the bodies are checked first, so that a body that ends is cleaned up in this pass (qore#7280)
    checkInputStreamSendBound(xsink);
    if (*xsink) {
        return;
    }
    printd(5, "Http2Session::processStreamInputStreams() count=%zu\n", stream_input_streams_.size());
    // whether the connection waits for its client, as the check above recorded it
    bool rate_enabled = pump_send_rate.enabled();
    bool was_waiting = rate_enabled && isConnectionWaitingUnlocked(-1);
    for (auto& [stream_id, info] : stream_input_streams_) {
        if (!info.eof) {
            ExceptionSink stream_error;
            processStreamInputStream(stream_id, info, &stream_error);
            if (stream_error) {
                resetFailedInputStream(stream_id, info, stream_error, xsink);
                if (*xsink) {
                    return;
                }
            }
        }
    }
    // the rate is told when the pass changed what the connection waits for: a body whose source has nothing more
    // ready waits for its source, so that the time until its source is readable again is not charged to the client
    // (qore#7809); the bodies that a verdict ends are ended by the next check
    if (rate_enabled && isConnectionWaitingUnlocked(-1) != was_waiting) {
        updateSendRateUnlocked(sendRateNowMs(), rate_ended_bodies);
    }

    // Clean up completed streams (unassignThread + erase)
    for (auto it = stream_input_streams_.begin(); it != stream_input_streams_.end(); ) {
        if (it->second.eof) {
#if defined(__linux__) && defined(HAVE_IO_URING)
            if (io_uring && it->second.iouring_read_pending) {
                io_uring->cancelStream(it->first, shared_from_this());
            }
#endif
            if (it->second.claim_tid >= 0) {
                ExceptionSink tmp;
                it->second.input_stream->unassignThreadOf(it->second.claim_tid, &tmp);
                assert(!tmp);
                tmp.clear();
                it->second.claim_tid = -1;
            }
            ended.push_back(stream_input_streams_.extract(it++));
        } else {
            ++it;
        }
    }
    // Update atomic flag after cleanup
    updateActiveInputStreams();
}

void Http2Session::cleanupStreamInputStreams() {
    // Thread-safe and idempotent: called on session close/abort while another thread may still
    // hold a shared_ptr<Http2Session> (e.g. a deferred poll-operation release, an in-flight
    // io_uring completion, or a transient lookup), and as a backstop from ~Http2Session()
    // (qore#8547, qore#9115).  Swap the map out AND execute every lock-free atomic
    // unassignThreadOf() CAS under m so any concurrent caller of cleanupStreamInputStreams()
    // that acquires m and observes an empty map is strictly serialized AFTER every stream's
    // recorded TID has been released.  Keep potentially reentrant stream reference destruction
    // outside m, and outside the locks of the poll operation that ends the session (qore#9742).
    std::unordered_map<int32_t, StreamInputStreamInfo> streams_to_release;
    ON_BLOCK_EXIT([&streams_to_release]() {
        for (auto& [stream_id, info] : streams_to_release) {
            h2_release_input_stream(info.input_stream);
        }
    });
    {
        std::lock_guard<std::recursive_mutex> lg(m);
        streams_to_release.swap(stream_input_streams_);
        bound_bodies.clear();
        rate_ended_bodies.clear();
        has_active_input_streams_.store(false, std::memory_order_release);
#ifdef DEBUG
        if (!streams_to_release.empty()) {
            if (qore_dbg_stream_cleanup_hold_hook_t hook =
                    qore_dbg_stream_cleanup_hold_hook.load(std::memory_order_acquire)) {
                hook("h2");
            }
        }
#endif
        for (auto& [stream_id, info] : streams_to_release) {
            if (info.claim_tid >= 0) {
                ExceptionSink tmp;
                info.input_stream->unassignThreadOf(info.claim_tid, &tmp);
                assert(!tmp);
                info.claim_tid = -1;
                if (tmp) {
                    tmp.clear();
                }
            }
        }
    }
}

void Http2Session::setInputStreamSendBound(int64_t min_rate, int64_t window_ms, int64_t stall_ms) {
    std::lock_guard<std::recursive_mutex> lg(m);
    if (pump_bound_set) {
        return;
    }
    pump_bound_set = true;
    // a rate of the bounds (the listener's) is the connection's: it replaces a rate that a check of a handler thread
    // set without them, with a new measurement, as on HTTP/3.  Bounds without a rate leave the connection without
    // one, so that the rate that a send brings applies to it: a listener without a rate never disables the rate of a
    // handler (qore#7280)
    if (min_rate > 0 && window_ms > 0) {
        pump_rate_set = false;
        pump_send_rate = SendRateWindow();
        setSendRateUnlocked(min_rate, window_ms);
        pump_rate_bounds = true;
    }
    if (stall_ms > 0) {
        pump_stall_ms = stall_ms;
    }
}

void Http2Session::setSendRateUnlocked(int64_t min_rate, int64_t window_ms) {
    // no rate leaves the connection without one: a later send that brings a rate sets it (qore#7280)
    if (pump_rate_set || min_rate <= 0 || window_ms <= 0) {
        return;
    }
    pump_rate_set = true;
    pump_send_rate = SendRateWindow(min_rate, window_ms);
    // the transport shows a client's progress in steps of its flow-control window and of TCP's; the I/O thread and
    // the waiting senders check at least every check interval, so a longer time between checks is their own delay
    pump_send_rate.enableProgressSteps();
    pump_send_rate.setMaxWaitCharge(2 * pump_send_rate.getCheckIntervalMs());
}

void Http2Session::refreshClientTakenUnlocked() {
    // the body bytes that the client has taken: the bytes that nghttp2 has taken less those still unwritten, so that
    // data in Qore's send buffer is not counted, nor other frames that are written while flow control holds the
    // bodies (qore#7653)
    uint64_t unwritten = send_buffer.size() - send_offset;
    uint64_t taken = conn_taken_total > unwritten ? conn_taken_total - unwritten : 0;
    if (taken > conn_client_taken) {
        conn_client_taken = taken;
    }
}

bool Http2Session::isConnectionWaitingUnlocked(int32_t except) const {
    for (int32_t id : send_rate_waiters) {
        if (id != except) {
            return true;
        }
    }
    // the bodies are charged only by the rate of the bounds: a rate that a send brought is not the listener's
    // (qore#7280)
    if (!pump_rate_bounds) {
        return false;
    }
    for (auto& [stream_id, b] : bound_bodies) {
        if (isBoundBodyWaiting(stream_id)) {
            return true;
        }
    }
    return false;
}

bool Http2Session::updateSendRateUnlocked(int64_t now_ms, std::vector<int32_t>& ended_bodies, int32_t leaving) {
    if (!pump_send_rate.enabled()) {
        return false;
    }
    refreshClientTakenUnlocked();
    // a send that ends its wait with this update waited until now
    bool was_waiting = leaving >= 0 && send_rate_waiters.count(leaving);
    // waiting from now on: the other sends of handler threads, and the bodies that the bounds charge
    bool waiting = isConnectionWaitingUnlocked(was_waiting ? leaving : -1);
    if (!pump_send_rate.update(static_cast<int64_t>(conn_client_taken), waiting, now_ms)) {
        return false;
    }
    // a debt that no waiting body ends is not left for a later, unrelated wait
    if (!(waiting || was_waiting)) {
        pump_send_rate.restart();
        return false;
    }
    // only the rate of the bounds ends bodies (see isConnectionWaitingUnlocked())
    if (pump_rate_bounds) {
        for (auto& [stream_id, b] : bound_bodies) {
            // a body whose handler waits for the client (StreamSendBound::send()) is not ended here: the handler is told
            // of the verdict below (STREAM-SEND-TIMEOUT with the rate that decided) and ends the stream itself, as a
            // reset first would give it a stream error instead (qore#9520, qore#7280)
            if (isBoundBodyWaiting(stream_id) && !send_rate_waiters.count(stream_id)) {
                ended_bodies.push_back(stream_id);
            }
        }
    }
    // the waiting sends of handler threads end when they check next
    send_rate_ended.insert(send_rate_waiters.begin(), send_rate_waiters.end());
    send_rate_waiters.clear();
    // the next waits start a new measurement: they are not charged for the ended bodies
    pump_send_rate.restart();
    return true;
}

bool Http2Session::checkStreamSendRate(int32_t stream_id, bool waiting, int64_t min_rate, int64_t window_ms,
        bool& verdict) {
    std::lock_guard<std::recursive_mutex> lg(m);
    verdict = false;
    setSendRateUnlocked(min_rate, window_ms);
    if (send_rate_ended.erase(stream_id)) {
        return true;
    }
    // a send without a rate of its own is covered only by the rate of the connection's bounds (its listener's); a
    // rate that another send brought covers the sends that bring a rate (qore#7280)
    if (min_rate <= 0 && !pump_rate_bounds) {
        endSendRateWaitUnlocked(stream_id);
        return false;
    }
    // only an open stream waits: a wait registered for another one would never be ended by its close
    if (waiting && stream_id > 0 && session && !isSessionClosed() && nghttp2_session_find_stream(session, stream_id)) {
        send_rate_waiters.insert(stream_id);
    }
    // the time is read under the lock, so that the measurement's samples are in order whatever thread takes them; the
    // bodies that a verdict ends are ended by the I/O thread, which ending one can make end the connection
    verdict = updateSendRateUnlocked(sendRateNowMs(), rate_ended_bodies,
        waiting ? -1 : stream_id);
    if (!waiting) {
        send_rate_waiters.erase(stream_id);
    }
    // a send that is done is told of a verdict that it waited for as well
    return send_rate_ended.erase(stream_id);
}

void Http2Session::endSendRateWaitUnlocked(int32_t stream_id) {
    send_rate_ended.erase(stream_id);
    if (!send_rate_waiters.count(stream_id)) {
        return;
    }
    if (pump_send_rate.enabled()) {
        refreshClientTakenUnlocked();
        bool waiting = isConnectionWaitingUnlocked(stream_id);
        // a verdict is not reached here; with other waits it is reached by their next check, and without one the
        // debt is not left for a later, unrelated wait
        if (pump_send_rate.update(static_cast<int64_t>(conn_client_taken), waiting,
                sendRateNowMs()) && !waiting) {
            pump_send_rate.restart();
        }
    }
    send_rate_waiters.erase(stream_id);
}

void Http2Session::updateActiveInputStreams() {
    // a pending error that ends the connection keeps the connection's processing of its bodies active, which raises it
    // (qore#7280)
    has_active_input_streams_.store(!stream_input_streams_.empty() || !bound_bodies.empty()
        || !deferred_bound_error.empty(), std::memory_order_release);
}

void Http2Session::addBoundBody(int32_t stream_id, bool handler_pushed) {
    // a body is bounded only while the bounds are set: without them it is not bounded, as before (qore#7653)
    if (!pump_bound_set || !is_server) {
        return;
    }
    BoundBody& b = bound_bodies[stream_id];
    b = BoundBody();
    b.handler_pushed = handler_pushed;
    has_active_input_streams_.store(true, std::memory_order_release);
}

void Http2Session::eraseBoundBody(int32_t stream_id) {
    if (bound_bodies.erase(stream_id)) {
        updateActiveInputStreams();
        endSendRateWaitIfIdleUnlocked();
    }
}

void Http2Session::endSendRateWaitIfIdleUnlocked() {
    // the last body or send that waited for the client has left: the session leaves the I/O thread's check of its
    // bodies, so the end of the wait is recorded now; otherwise the window stayed waiting, and the next body was
    // charged for the idle time before it (qorus#1335).  The measurement is kept across the waits, so that a client
    // cannot reset it with each response; a verdict that no waiting body ends is not left for a later, unrelated wait
    if (!pump_send_rate.enabled() || isConnectionWaitingUnlocked(-1)) {
        return;
    }
    refreshClientTakenUnlocked();
    if (pump_send_rate.update(static_cast<int64_t>(conn_client_taken), false, sendRateNowMs())) {
        pump_send_rate.restart();
    }
}

void Http2Session::resetBoundBody(int32_t stream_id) {
    auto i = bound_bodies.find(stream_id);
    if (i != bound_bodies.end() && !i->second.end_serialized) {
        i->second.reset_pending = true;
    }
}

void Http2Session::updateBoundBodiesWritten() {
    if (bound_bodies.empty()) {
        return;
    }
    uint64_t written = send_buffer_base + send_offset;
    bool erased = false;
    for (auto i = bound_bodies.begin(); i != bound_bodies.end();) {
        if (i->second.end_pos_set && written >= i->second.end_pos) {
            i = bound_bodies.erase(i);
            erased = true;
        } else {
            // a handler-pushed chunk whose DATA frames have been written (data_end_pos <= written, which only grows)
            // no longer waits (isBoundBodyWaiting()), so ~ResponseSendWatchUpdater() ends the wait (qore#9520)
            ++i;
        }
    }
    if (erased) {
        updateActiveInputStreams();
        // the normal end of a body: its last frame has been written (qorus#1335)
        endSendRateWaitIfIdleUnlocked();
    }
}

bool Http2Session::isBoundBodyWaiting(int32_t stream_id) const {
    // a body whose source sends on has more to send: unless its own source has no data ready, what it waits for is
    // the client: the client's data can be in the stream's buffer, in the connection's output, or in the kernel's
    // socket buffers, which a client that stops reading leaves full while Qore's own buffers are empty (qore#7280)
    auto i = stream_input_streams_.find(stream_id);
    if (i != stream_input_streams_.end() && !i->second.eof) {
        if (!i->second.source_waiting) {
            return true;
        }
        // a body whose source has no data ready still waits for its client while it has data that the client has
        // not let it send: the client's flow control, or the connection's output that the client does not read,
        // holds it in the stream's buffer (qore#7809)
        auto pit = pending_body_data.find(stream_id);
        return pit != pending_body_data.end() && pit->second.data.size() > pit->second.offset;
    }
    // a handler-pushed stream waits for its client only while data is queued in pending_body_data or serialized
    // in the connection's send buffer; between chunks once drained, it waits for the handler (qore#9520)
    auto bi = bound_bodies.find(stream_id);
    if (bi != bound_bodies.end() && bi->second.handler_pushed
            && !bi->second.end_pos_set && !bi->second.reset_pending) {
        auto pit = pending_body_data.find(stream_id);
        if (pit != pending_body_data.end()
                && (pit->second.data.size() > pit->second.offset || pit->second.end_stream)) {
            return true;
        }
        uint64_t written = send_buffer_base + send_offset;
        return bi->second.data_end_pos > written;
    }
    // a body whose data is all buffered or sent waits for its client until its END_STREAM frame has been written to
    // the socket, when it is removed (qore#7653)
    return true;
}

int Http2Session::getInputStreamPollTimeoutMs() const {
    if (!hasActiveStreamInputStreams()) {
        return -1;
    }
    std::lock_guard<std::recursive_mutex> lg(m);
    // an error that ends the connection is raised by the connection's operation at once (qore#7280)
    if (!deferred_bound_error.empty()) {
        return 0;
    }
    if (!pump_bound_set) {
        return -1;
    }
    int64_t now = sendRateNowMs();
    int64_t rv = -1;
    for (auto& [stream_id, b] : bound_bodies) {
        if (!isBoundBodyWaiting(stream_id)) {
            continue;
        }
        // a body that waits but was not seen yet is seen at the next check, not a whole stall time later
        int64_t t = b.bound_progress_ms ? b.bound_progress_ms + pump_stall_ms - now : 1;
        if (pump_rate_bounds && pump_send_rate.enabled() && pump_send_rate.getCheckIntervalMs() < t) {
            t = pump_send_rate.getCheckIntervalMs();
        }
        if (rv < 0 || t < rv) {
            rv = t;
        }
    }
    if (rv < 0) {
        return -1;
    }
    return rv < 1 ? 1 : (rv > INT_MAX ? INT_MAX : static_cast<int>(rv));
}

void Http2Session::endBoundBody(int32_t stream_id, const char* reason, ExceptionSink* xsink,
        const char* send_timeout_desc) {
    auto i = bound_bodies.find(stream_id);
    if (i == bound_bodies.end()) {
        return;
    }
    if (!i->second.end_pos_set && !i->second.reset_pending) {
        // the rest of the body is in the stream's own buffer or still to be read: the stream is reset and its buffered
        // data released; the body stays bounded until the RST_STREAM frame has been written, as a client that does
        // not read the connection never gets it
        qore_async_io_log(QORE_LOG_LEVEL_WARN, "HTTP/2 response body on stream %d ended: %s", stream_id, reason);
        auto iit = stream_input_streams_.find(stream_id);
        if (iit != stream_input_streams_.end()) {
            iit->second.eof = true;
        }
        // Record the server-initiated send-bound termination reason under m before submitRstStream() so
        // onStreamCloseCallback() does not treat the CANCEL as a peer reset and sendStreamData() raises
        // STREAM-SEND-TIMEOUT instead of HTTP2-STREAM-RESET.
        Http2StreamInfo* stream = getStream(stream_id);
        if (!stream || (!stream->released && !stream->handler_done)) {
            if (send_timeout_desc) {
                bound_ended_streams[stream_id] = send_timeout_desc;
            } else {
                QoreStringMaker desc("HTTP/2 stream %d: %s", stream_id, reason);
                bound_ended_streams[stream_id] = desc.c_str();
            }
        }
        bool rst_failed;
#ifdef DEBUG
        // tests simulate a reset that nghttp2 cannot submit (out of memory)
        rst_failed = qore_dbg_h2_take_rst_submit_failure() || submitRstStream(stream_id, NGHTTP2_CANCEL, nullptr);
#else
        rst_failed = submitRstStream(stream_id, NGHTTP2_CANCEL, nullptr);
#endif
        if (rst_failed) {
            bound_ended_streams.erase(stream_id);
            // without the reset, the data provider would end the body without its data: the connection is ended
            bound_bodies.erase(stream_id);
            updateActiveInputStreams();
            qore_async_io_log(QORE_LOG_LEVEL_WARN, "HTTP/2 connection ended: the RST_STREAM of the response body of "
                "stream %d could not be submitted", stream_id);
            if (!*xsink) {
                xsink->raiseException("HTTP2-SEND-BOUND-ERROR", "the RST_STREAM of the response body of stream %d "
                    "could not be submitted: %s", stream_id, reason);
            }
            return;
        }
        // no DATA of the stream goes out before its RST_STREAM, which nghttp2 sends first and which closes the stream;
        // the data provider's context is kept until the stream closes, as in releaseResetStream()
        pending_body_data.erase(stream_id);
        pending_pongs.erase(stream_id);
        i = bound_bodies.find(stream_id);
        if (i != bound_bodies.end()) {
            // a new measurement of the body on the connection's writes
            i->second.bound_progress_ms = 0;
        }
        notifyStreamDrain();
        return;
    }
    // the frame that ends the body (its END_STREAM, or the RST_STREAM of an earlier end) is in the connection's send
    // buffer, which only ending the connection frees: the client takes nothing from the connection, as the progress
    // of such a body is the connection's writes (qore#7653)
    bound_bodies.erase(i);
    updateActiveInputStreams();
    qore_async_io_log(QORE_LOG_LEVEL_WARN, "HTTP/2 connection ended: the client did not take the end of the response "
        "body of stream %d from the connection's send buffer: %s", stream_id, reason);
    if (!*xsink) {
        xsink->raiseException("HTTP2-SEND-BOUND-ERROR", "the client did not take the end of the response body of "
            "stream %d from the connection's send buffer: %s", stream_id, reason);
    }
}

void Http2Session::endRateEndedBodiesWithoutBufferedEnd() {
    std::lock_guard<std::recursive_mutex> lg(m);
    if (rate_ended_bodies.empty()) {
        return;
    }
    QoreStringMaker reason("the client took less than the minimum rate of %lld bytes/s",
        (long long)pump_send_rate.getMinRate());
    // the bodies left for the connection's operation
    std::vector<int32_t> left;
    std::vector<int32_t> ended;
    ended.swap(rate_ended_bodies);
    for (int32_t stream_id : ended) {
        auto i = bound_bodies.find(stream_id);
        if (i == bound_bodies.end()) {
            continue;
        }
        if (i->second.end_pos_set || i->second.reset_pending) {
            left.push_back(stream_id);
            continue;
        }
        ExceptionSink end_xsink;
        QoreStringMaker timeout_desc("HTTP/2 stream %d: the peer took less than the minimum rate of %lld bytes/s on "
            "its connection", stream_id, (long long)pump_send_rate.getMinRate());
        endBoundBody(stream_id, reason.c_str(), &end_xsink, timeout_desc.c_str());
        if (end_xsink) {
            // the RST_STREAM could not be submitted: the connection's operation ends the connection
            QoreStringValueHelper desc(end_xsink.getExceptionDesc());
            if (deferred_bound_error.empty()) {
                deferred_bound_error = desc->c_str();
            }
            end_xsink.clear();
        }
    }
    rate_ended_bodies.insert(rate_ended_bodies.end(), left.begin(), left.end());
    // the connection's operation processes its bodies, and so raises a pending error, while this is set
    updateActiveInputStreams();
}

#ifdef DEBUG
namespace {
//! the offset of the clock of the HTTP/2 bounds from the monotonic clock in milliseconds (qore#9520)
std::atomic<int64_t> qore_dbg_http2_send_rate_clock_offset_ms{0};

//! the checks of the bounds of HTTP/2 connections done in the process, which tests wait for (qore#9520)
struct QoreDbgHttp2BoundChecks {
    QoreThreadLock lock;
    QoreCondition cond;
    int64 count = 0;

    static QoreDbgHttp2BoundChecks& get() {
        // never destroyed: code run at exit can still use an HTTP/2 connection (qore#8450)
        static QoreNeverDestroyedLocal<QoreDbgHttp2BoundChecks> state;
        return state.get();
    }
};

//! counts a check of the bounds and wakes the threads waiting for it
void qore_dbg_http2_bound_checked() {
    QoreDbgHttp2BoundChecks& state = QoreDbgHttp2BoundChecks::get();
    AutoLocker al(state.lock);
    ++state.count;
    state.cond.broadcast();
}
}

void qore_dbg_set_http2_send_rate_clock_offset(int64 offset_ms) {
    qore_dbg_http2_send_rate_clock_offset_ms.store(offset_ms, std::memory_order_release);
}

int64 qore_dbg_http2_bound_checks() {
    QoreDbgHttp2BoundChecks& state = QoreDbgHttp2BoundChecks::get();
    AutoLocker al(state.lock);
    return state.count;
}

bool qore_dbg_wait_http2_bound_checks(int64 count, int64 timeout_ms) {
    QoreDbgHttp2BoundChecks& state = QoreDbgHttp2BoundChecks::get();
    // on the monotonic clock, which the offset does not move
    int64 deadline = q_get_monotonic_us() / 1000 + timeout_ms;
    AutoLocker al(state.lock);
    while (state.count < count) {
        int64 remaining = deadline - q_get_monotonic_us() / 1000;
        if (remaining <= 0) {
            return false;
        }
        state.cond.wait(state.lock, static_cast<int>(std::min<int64>(remaining, INT_MAX)));
    }
    return true;
}
#endif

int64_t Http2Session::sendRateNowMs() {
    int64_t now_ms = q_clock_getmicros_monotonic() / 1000;
#ifdef DEBUG
    now_ms += qore_dbg_http2_send_rate_clock_offset_ms.load(std::memory_order_acquire);
#endif
    return now_ms;
}

void Http2Session::checkInputStreamSendBound(ExceptionSink* xsink) {
    std::lock_guard<std::recursive_mutex> lg(m);
    // an error found outside the connection's operation ends the connection now (qore#7280)
    if (!deferred_bound_error.empty()) {
        if (!*xsink) {
            xsink->raiseException("HTTP2-SEND-BOUND-ERROR", "%s", deferred_bound_error.c_str());
        }
        deferred_bound_error.clear();
        updateActiveInputStreams();
    }
    if (!pump_bound_set && send_rate_waiters.empty() && rate_ended_bodies.empty()) {
        return;
    }
    int64_t now = sendRateNowMs();
    uint64_t written = send_buffer_base + send_offset;
    // the bodies that a bound ends, with both the log reason and the STREAM-SEND-TIMEOUT description,
    // which are ended after the iterations
    struct BoundEnd {
        int32_t stream_id;
        std::string reason;
        std::string send_timeout_desc;
    };
    std::vector<BoundEnd> ended;
    // the no-progress bound of each body
    for (auto& [stream_id, b] : bound_bodies) {
        if (!isBoundBodyWaiting(stream_id)) {
            b.bound_progress_ms = 0;
            continue;
        }
        // a body whose ending frame (or a handler-pushed chunk's serialized DATA frames) waits in the connection's
        // output progresses with the connection's writes
        bool by_written = b.end_pos_set || b.reset_pending;
        if (!by_written && b.handler_pushed && b.data_end_pos > written) {
            auto pit = pending_body_data.find(stream_id);
            if (pit == pending_body_data.end() || pit->second.data.size() <= pit->second.offset) {
                by_written = true;
            }
        }
        uint64_t progress;
        if (by_written) {
            progress = written;
        } else {
            auto tit = stream_taken_total.find(stream_id);
            progress = tit == stream_taken_total.end() ? 0 : tit->second;
        }
        if (!b.bound_progress_ms || b.bound_written != by_written || progress > b.bound_progress) {
            b.bound_progress = progress;
            b.bound_written = by_written;
            b.bound_progress_ms = now;
            continue;
        }
        if (now - b.bound_progress_ms >= pump_stall_ms) {
            QoreStringMaker reason("the client took no data for %lld ms", (long long)(now - b.bound_progress_ms));
            QoreStringMaker timeout_desc("HTTP/2 stream %d: %s", stream_id, reason.c_str());
            ended.push_back({stream_id, reason.c_str(), timeout_desc.c_str()});
        }
    }
    // the minimum rate of the connection, across its streams, while a body or a send of a handler thread waits for
    // the client; with the bodies that a check of a handler thread found below the rate, which only this thread ends
    std::vector<int32_t> rate_ended;
    rate_ended.swap(rate_ended_bodies);
    updateSendRateUnlocked(now, rate_ended);
    if (!rate_ended.empty()) {
        QoreStringMaker reason("the client took less than the minimum rate of %lld bytes/s",
            (long long)pump_send_rate.getMinRate());
        for (int32_t stream_id : rate_ended) {
            bool found = false;
            for (auto& e : ended) {
                if (e.stream_id == stream_id) {
                    found = true;
                    break;
                }
            }
            if (!found && bound_bodies.count(stream_id)) {
                QoreStringMaker timeout_desc("HTTP/2 stream %d: the peer took less than the minimum rate of %lld "
                    "bytes/s on its connection", stream_id, (long long)pump_send_rate.getMinRate());
                ended.push_back({stream_id, reason.c_str(), timeout_desc.c_str()});
            }
        }
    }
    for (auto& e : ended) {
        endBoundBody(e.stream_id, e.reason.c_str(), xsink, e.send_timeout_desc.c_str());
    }
#ifdef DEBUG
    qore_dbg_http2_bound_checked();
#endif
}

bool Http2Session::needsInputStreamPass() const {
    if (!hasActiveStreamInputStreams()) {
        return false;
    }
    std::lock_guard<std::recursive_mutex> lg(m);
    for (auto& [stream_id, info] : stream_input_streams_) {
        if (info.eof) {
            continue;
        }
        // in the order of processStreamInputStreams(): a full send buffer waits for the peer's credit, which comes as
        // a frame
        auto it = pending_body_data.find(stream_id);
        size_t pending = it == pending_body_data.end() ? 0 : it->second.data.size() - it->second.offset;
        if (pending > MAX_STREAM_BUFFER) {
            continue;
        }
        // the first pass claims the InputStream for the I/O thread
        if (info.claim_tid < 0) {
            return true;
        }
        // a chunk retained after a refused send is retried only when the send would now take it (qore#7460)
        if (info.retained_chunk) {
            if (hasSendRoomUnlocked(stream_id, pending, info.retained_chunk->size())) {
                return true;
            }
            continue;
        }
        // a read in flight completes by itself, and the I/O thread that delivers its completion runs the connection's
        // operation again
        if (info.iouring_read_pending) {
            continue;
        }
        // a buffer retained after a refused send is retried only when the send would now take it, by the stream's
        // own send limit if it has one, as sendStreamData() decides
        if (info.pending_iouring_buf) {
            if (hasSendRoomUnlocked(stream_id, pending, info.pending_iouring_len)) {
                return true;
            }
            continue;
        }
        // a monitored descriptor wakes the operation when it can be read
        if (info.is_pollable && info.stream_fd >= 0 && info.is_epoll_compatible) {
            continue;
        }
        // memory streams and regular files are read in the pass itself
        return true;
    }
    return false;
}

void Http2Session::getExtraFds(std::vector<std::pair<int, int>>& extra_fds) const {
    std::lock_guard<std::recursive_mutex> lg(m);
    for (auto& [stream_id, info] : stream_input_streams_) {
        if (info.eof || !info.is_pollable || info.stream_fd < 0 || !info.is_epoll_compatible) {
            continue;
        }
        // a stream that cannot read its source now (a full send buffer, or a chunk that the send refused) waits for
        // the peer's credit, which comes as a frame on the socket; waiting for its readable source as well would wake
        // the operation at once, again and again, without a read (qoretechnologies/qore#7654)
        if (info.retained_chunk) {
            continue;
        }
        auto it = pending_body_data.find(stream_id);
        if (it != pending_body_data.end() && it->second.data.size() - it->second.offset > MAX_STREAM_BUFFER) {
            continue;
        }
        extra_fds.push_back({info.stream_fd, SOCK_POLLIN});
    }
}

#if defined(__linux__) && defined(HAVE_IO_URING)
void Http2Session::handleAsyncReadCompletion(int32_t stream_id, const char* data,
                                              size_t length, int error,
                                              std::unique_ptr<char[]> buffer,
                                              ExceptionSink* xsink) {
    std::lock_guard<std::recursive_mutex> lg(m);

    auto it = stream_input_streams_.find(stream_id);
    if (it == stream_input_streams_.end()) {
        // Stream already closed/cancelled — ignore stale completion
        return;
    }

    auto& info = it->second;
    info.iouring_read_pending = false;
    info.source_waiting = false;

    if (info.eof) {
        return;
    }
    ExceptionSink stream_error;
    if (error) {
        stream_error.raiseErrnoException("FILE-READ-ERROR", error, "async file read failed for stream %d", stream_id);
        resetFailedInputStream(stream_id, info, stream_error, xsink);
        return;
    }

    if (length == 0) {
        // EOF
        printd(5, "Http2Session::handleAsyncReadCompletion() stream=%d EOF\n", stream_id);
        info.eof = true;
        sendStreamData(stream_id, nullptr, 0, true, &stream_error);
    } else {
        // Try to send data; handle backpressure (buffer full)
        printd(5, "Http2Session::handleAsyncReadCompletion() stream=%d %zu bytes offset=%zu\n",
            stream_id, length, info.file_offset);
        int rv = sendStreamData(stream_id, data, length, false, &stream_error);
        if (rv == 1) {
            // Buffer full — retain the buffer for retry in processStreamInputStreams()
            // Do NOT advance file_offset until data is successfully delivered
            printd(3, "Http2Session::handleAsyncReadCompletion() stream=%d backpressure, "
                "retaining %zu bytes for later delivery\n", stream_id, length);
            info.pending_iouring_buf = std::move(buffer);
            info.pending_iouring_len = length;
        } else if (!stream_error) {
            // Successfully enqueued — advance file offset
            info.file_offset += length;
        }
    }
    if (stream_error) {
        resetFailedInputStream(stream_id, info, stream_error, xsink);
    }
}

int Http2Session::getSocketFd() const {
    return sock ? sock->sock.load() : -1;
}
#endif

// httpMultiHeadersToQoreHash is a template defined in Http2Session.h
