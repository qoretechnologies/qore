/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreHttpClientConnectionBase.cpp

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

#include <qore/Qore.h>
#include <qore/HttpClientConnection.h>
#include <qore/HttpClientConnectionManager.h>
#include <qore/AsyncCompletionAction.h>
#include "qore/intern/SocketSyncPoll.h"
#include "qore/intern/qore_socket_private.h"
#include "qore/intern/QoreSandboxProvenance.h"
#include "qore/intern/ql_debug.h"
#include "qore/intern/QoreMiscMembersOps.h"

#include <cassert>
#include <unordered_map>

HttpClientConnectionBase::HttpClientConnectionBase() : opener_policy(qore_socket_ref_policy_sandbox_manager()) {
}

HttpClientConnectionBase::HttpClientConnectionBase(std::string target_host, int target_port, bool ssl_required)
        : target_host(std::move(target_host)), target_port(target_port), ssl_required(ssl_required),
            opener_policy(qore_socket_ref_policy_sandbox_manager()) {
    // on the monotonic clock: max_age is an interval, which a step of the system clock must not end or extend (#6150)
    created_us_ = q_get_monotonic_us();
}

HttpClientConnectionBase::~HttpClientConnectionBase() {
    // a manager outlives every connection whose back-pointer it has not cleared, so a connection destroyed while
    // its back-pointer is set leaves the manager's count of the connections that notify it
    {
        AutoLocker al(onclose_lock);
        if (manager_) {
            int prev = manager_->attached_connections_.fetch_sub(1, std::memory_order_acq_rel);
            assert(prev > 0);
            (void)prev;
            manager_ = nullptr;
        }
    }
    if (opener_policy) {
        opener_policy->deref();
    }
}

void qore_http_client_connection_base_ops::inheritOpenerImpl(HttpClientConnectionBase* b, const HttpClientConnectionBase& from) {
    if (from.opener_policy) {
        from.opener_policy->ref();
    }
    if (b->opener_policy) {
        b->opener_policy->deref();
    }
    b->opener_policy = from.opener_policy;
}

int qore_http_client_connection_base_ops::checkSandboxUseImpl(HttpClientConnectionBase* b, QoreSandboxManager* sm, ExceptionSink* xsink) {
    if (!sm) {
        return 0;
    }
    std::shared_ptr<const QoreConnectionDestinations> d = b->getDestinations();
    if (d) {
        return d->check(*sm, xsink);
    }
    // the connection is still being made: its connect checks it against the sandbox it was opened for, so it can be
    // used by code under the same sandbox only
    return QoreSandboxComposition::same(b->opener_policy, sm) ? 0 : 1;
}

bool HttpClientConnectionBase::tryReserveStream(bool streaming_send) {
    AutoLocker al(reserve_lock);
    if (streaming_send && (streaming_send_active || pending_streaming_send_count)) {
        return false;
    }
    int max = getMaxConcurrentStreams();
    if (max && (getActiveStreamCount() + pending_stream_count) >= max) {
        return false;
    }
    // A connection stops accepting requests (it is draining) before it releases the stream of the response that
    // ends it, so a stream count that shows the released stream is followed by the draining state: checked after
    // the count, a connection that the response ends is not reserved, even if it was found accepting requests
    // before its stream was released
    if (isDraining() || isClosed() || idle_closing) {
        return false;
    }
    ++pending_stream_count;
    if (streaming_send) {
        ++pending_streaming_send_count;
    }
    return true;
}

void HttpClientConnectionBase::releaseStreamReservation(bool streaming_send) {
    AutoLocker al(reserve_lock);
    // each reservation is released once, by the code that took it, after its submit (qore#7309): a release without
    // a reservation would release the reservation of another request of the connection, so it is an error of the
    // caller; a release build does not let the count go below 0
    assert(pending_stream_count > 0);
    if (pending_stream_count > 0) {
        --pending_stream_count;
    }
    if (streaming_send && pending_streaming_send_count > 0) {
        --pending_streaming_send_count;
    }
}

bool qore_http_client_connection_base_ops::tryReleaseStreamReservationImpl(HttpClientConnectionBase* b) {
    AutoLocker al(b->reserve_lock);
    if (b->pending_stream_count > 0) {
        --b->pending_stream_count;
        return true;
    }
    return false;
}

void qore_http_client_connection_base_ops::releasePendingStreamingSendImpl(HttpClientConnectionBase* b) {
    AutoLocker al(b->reserve_lock);
    if (b->pending_streaming_send_count > 0) {
        --b->pending_streaming_send_count;
    }
}

bool HttpClientConnectionBase::tryBeginIdleClose(active_stream_count_t active_streams, const void* op) {
#ifdef DEBUG
    // reports a close refused for the hold after the lock is released (qore#9677)
    bool held = false;
    ON_BLOCK_EXIT([&held]() {
        if (held) {
            qore_dbg_http_hold(QoreDbgHttpHoldPoint::IdleHeld);
        }
    });
#endif
    AutoLocker al(reserve_lock);
#ifdef DEBUG
    held = idle_close_hold || body_send_count;
#endif
    // a connection that a request body is still being sent on is in use, also if the server has answered the request
    // before the end of the body and no stream is active any more (qore#9919)
    // a request submitted since the operation found the connection idle shows in the active streams: a submit counts
    // its active stream before it releases its reservation, so a request is in one of the two counts here (the lock
    // order is reserve_lock, then the operation's stream lock, as in tryReserveStream()); the operation counts the
    // active streams of a connection whose owner counts them (a Qore-level connection)
    if (idle_close_hold || body_send_count || pending_stream_count
            || (active_streams ? active_streams(op) : getActiveStreamCount())) {
        return false;
    }
    idle_closing = true;
    return true;
}

void qore_http_client_connection_base_ops::beginBodySendImpl(HttpClientConnectionBase* b) {
    AutoLocker al(b->reserve_lock);
    ++b->body_send_count;
}

void qore_http_client_connection_base_ops::endBodySendImpl(HttpClientConnectionBase* b) {
    AutoLocker al(b->reserve_lock);
    assert(b->body_send_count > 0);
    --b->body_send_count;
}

bool qore_http_client_connection_base_ops::isIdleImpl(const HttpClientConnectionBase* b) {
    {
        AutoLocker al(b->reserve_lock);
        if (b->pending_stream_count || b->body_send_count) {
            return false;
        }
    }
    return !b->getActiveStreamCount();
}

bool HttpClientConnectionBase::tryReservePendingStream(active_stream_count_t active_streams, const void* op,
        int max_streams) {
    assert(active_streams && op);
#ifdef DEBUG
    // tests hold the reservation here, before the reservation lock, while another request is submitted on the
    // connection: the active streams are read under the lock, so the submitted request is seen
    qore_dbg_http_hold(QoreDbgHttpHoldPoint::ReservePending);
#endif
    AutoLocker al(reserve_lock);
    // the active streams are read under the lock, which a release of a reservation takes: a submit counts its active
    // stream before it releases its reservation, so a request that is being submitted is in one of the two counts
    if (max_streams && (active_streams(op) + pending_stream_count) >= max_streams) {
        return false;
    }
    // A connection stops accepting requests (it is draining) before it releases the stream of the response that
    // ends it, so a stream count that shows the released stream is followed by the draining state: checked after
    // the count, as in tryReserveStream(), a connection that the response ends is not reserved
    if (isDraining() || isClosed() || idle_closing) {
        return false;
    }
    ++pending_stream_count;
    return true;
}

void HttpClientConnectionBase::setIdleCloseHold(bool hold) {
    AutoLocker al(reserve_lock);
    idle_close_hold = hold;
}

bool qore_http_client_connection_base_ops::tryHoldIdleCloseImpl(HttpClientConnectionBase* b) {
    AutoLocker al(b->reserve_lock);
    if (b->isDraining() || b->isClosed() || b->idle_closing) {
        return false;
    }
    b->idle_close_hold = true;
    return true;
}

bool qore_http_client_connection_base_ops::isIdleCloseHeldImpl(const HttpClientConnectionBase* b) {
    AutoLocker al(b->reserve_lock);
    return b->idle_close_hold;
}

int HttpClientConnectionBase::getPendingStreamCount() const {
    AutoLocker al(reserve_lock);
    return pending_stream_count;
}

bool HttpClientConnectionBase::beginStreamingSend() {
    AutoLocker al(reserve_lock);
    if (streaming_send_active) {
        return false;
    }
    if (pending_streaming_send_count > 0) {
        --pending_streaming_send_count;
    }
    streaming_send_active = true;
    return true;
}

void HttpClientConnectionBase::finishStreamingSend() {
    AutoLocker al(reserve_lock);
    streaming_send_active = false;
}

HttpClientConnectionBase::StreamingSendSetupGuard::StreamingSendSetupGuard(
        HttpClientConnectionBase* conn) : conn(conn) {
}

HttpClientConnectionBase::StreamingSendSetupGuard::~StreamingSendSetupGuard() {
    if (!conn || keep_open) {
        return;
    }
    // the regular end of the body is not sent for a request that was submitted, as the server would process it; the
    // submitter gives the request up (HttpStreamedSubmitGuard; qore#9734)
    conn->finishStreamingSend();
}

void HttpClientConnectionBase::StreamingSendSetupGuard::markSubmitted() {
    submitted = true;
}

void HttpClientConnectionBase::StreamingSendSetupGuard::keepOpen() {
    keep_open = true;
}

void HttpClientConnectionBase::setManager(HttpClientConnectionManagerBase* mgr) {
    AutoLocker al(onclose_lock);
    if (manager_ == mgr) {
        return;
    }
    if (manager_) {
        int prev = manager_->attached_connections_.fetch_sub(1, std::memory_order_acq_rel);
        assert(prev > 0);
        (void)prev;
    }
    manager_ = mgr;
    if (mgr) {
        mgr->attached_connections_.fetch_add(1, std::memory_order_acq_rel);
    }
}

void HttpClientConnectionBase::onClosedHook() {
    // Hold the back-pointer lock through the callback.  The manager hook is
    // deliberately nonblocking with respect to the pool: it only appends to
    // an independent notification queue.  Consequently setManager(nullptr)
    // can use this lock as a lifetime handshake without recreating the old
    // manager-pool/connection lock inversion.
    AutoLocker al(onclose_lock);
    // a pool key set after this cannot be seen by the notification: it is refused (see setPoolKey())
    close_notified_ = true;
    if (manager_) {
        manager_->onConnectionClosed(this);
    }
}

QoreHashNode* HttpClientConnectionBase::submitRequest(const char* method, const char* path,
        const QoreHashNode* headers, const void* body, size_t body_len,
        ExceptionSink* xsink, HttpClientEventSink* event_sink) {
    // Default: not implemented.  C++ subclasses (Http1ClientConnection etc.)
    // override with protocol-specific implementations.  Qore subclasses
    // override the QPP method at the Qore level.
    xsink->raiseException("HTTPCLIENT-NOT-IMPLEMENTED",
        "submitRequest not implemented on this connection class");
    return nullptr;
}

int64_t HttpClientConnectionBase::submitRequestStreaming(const char* method, const char* path,
        const QoreHashNode* headers, const void* body, size_t body_len,
        QoreChannel*& channel_out, ExceptionSink* xsink, HttpClientEventSink* event_sink) {
    xsink->raiseException("HTTPCLIENT-NOT-IMPLEMENTED",
        "submitRequestStreaming not implemented on this connection class");
    return -1;
}

int64_t HttpClientConnectionBase::submitRequestWithAction(const char* method, const char* path,
        const QoreHashNode* headers, const void* body, size_t body_len,
        AbstractAsyncAction* action, ExceptionSink* xsink) {
    // Default: not supported.  H1/H2 subclasses override.  We own the
    // action on entry and must release it on failure so the caller does
    // not leak (matches the H1/H2 overrides which also deref on error).
    if (action) {
        action->deref(xsink);
    }
    xsink->raiseException("HTTPCLIENT-NOT-IMPLEMENTED",
        "submitRequestWithAction not implemented on this connection class");
    return -1;
}

QoreHashNode* HttpClientConnectionBase::submitRequestStreamingSend(const char* method, const char* path,
        const QoreHashNode* headers, bool streaming_recv,
        QoreChannel*& channel_out, ExceptionSink* xsink, HttpClientEventSink* event_sink) {
    // the submit takes the pending streaming-send slot of the caller's reservation whatever its result (qore#7309)
    qore_http_client_connection_base_ops(this).releasePendingStreamingSend();
    xsink->raiseException("HTTPCLIENT-NOT-IMPLEMENTED",
        "submitRequestStreamingSend not implemented on this connection class");
    return nullptr;
}

void HttpClientConnectionBase::pushSendData(const void* data, size_t len, ExceptionSink* xsink) {
    xsink->raiseException("HTTPCLIENT-NOT-IMPLEMENTED",
        "pushSendData not implemented on this connection class");
}

void HttpClientConnectionBase::setTrailers(const QoreHashNode* trailers, ExceptionSink* xsink) {
    xsink->raiseException("HTTPCLIENT-NOT-IMPLEMENTED",
        "setTrailers not implemented on this connection class");
}

bool HttpClientConnectionBase::cancelRequest(int64_t stream_id, ExceptionSink* xsink) {
    // Default: a connection class with no protocol-level stream tracking has
    // nothing to abandon.  Reporting "not cancelled" keeps callers from
    // tearing down a connection they cannot reason about.
    return false;
}

bool HttpClientConnectionBase::setPoolKey(const std::string& key) {
    AutoLocker al(onclose_lock);
    if (close_notified_) {
        return false;
    }
    pool_key_ = key;
    return true;
}

const std::string& HttpClientConnectionBase::getPoolKey() const {
    return pool_key_;
}

void HttpClientConnectionBase::closeConnection(ExceptionSink* xsink) {
    // Default: just transition the state machine to CLOSED.
    // C++ subclasses override to also abort the poll op and cancel the
    // controller submission.  Qore subclasses override at the Qore level.
    finishStreamingSend();
    setClosed();
}

bool HttpClientConnectionBase::waitForReadyOrError(int64_t timeout_ms, ExceptionSink* xsink) {
    SocketSyncPoll::assertNotOnIoThread("HttpClientConnectionBase", "waitForReadyOrError", xsink);
    if (*xsink) {
        return false;
    }

    // the wait for the connection to leave CONNECTING ends at once if the thread is cancelled or its program is
    // interrupted, as every transition and a cancellation wake it (qore#8301); a timeout of 0 does not wait, and a
    // negative one waits without a limit, which waitForStateChange() takes as a timeout <= 0
    int state_now = getState();
    if (state_now == CONNECTING && timeout_ms) {
        state_now = waitForStateChange(CONNECTING, timeout_ms < 0 ? 0 : timeout_ms, xsink);
        if (state_now < 0) {
            // an exception is raised: normally THREAD-CANCELLED or PROGRAM-INTERRUPTED, or THREAD-CREATION-FAILURE if
            // the thread that wakes cancelled waits cannot be started
            assert(*xsink);
            return false;
        }
    }

    if (state_now == READY) {
        return true;
    }

    // CLOSED takes precedence over wasReady().  A connection can transition
    // CONNECTING → READY → CLOSED faster than this thread can observe the
    // READY tick (common with TLS handshakes that complete locally before
    // the peer's fatal alert is read — e.g. mutual-auth where the server
    // rejects the client cert: SSL_connect succeeds, ALPN is read,
    // onConnectionReady() fires, then the next read on the I/O thread
    // surfaces the alert and setClosed() fires).  Surfacing the error info
    // here (rather than returning true via wasReady()) ensures callers like
    // HttpClientConnectionManagerBase::request see SOCKET-SSL-ERROR instead
    // of the misleading "cannot submit request: connection is closed" they
    // would otherwise get from submitRequest on the dead connection.
    if (isClosed()) {
        ReferenceHolder<QoreHashNode> err(getReferencedErrorInfo(), xsink);
        const char* err_str = "HTTPCLIENT-CONNECT-ERROR";
        const char* desc_str = wasReady()
            ? "connection closed after handshake, before request could be sent"
            : "connection closed before READY";
        std::string err_storage;
        std::string desc_storage;
        if (err) {
            QoreValue err_v = err->getKeyValue("err");
            if (err_v.getType() == NT_STRING) {
                QoreStringValueHelper err_val(err_v);
                err_storage = err_val->c_str();
                err_str = err_storage.c_str();
            }
            QoreValue desc_v = err->getKeyValue("desc");
            if (desc_v.getType() == NT_STRING) {
                QoreStringValueHelper desc_val(desc_v);
                desc_storage = desc_val->c_str();
                desc_str = desc_storage.c_str();
            }
        }
        // the argument of the connection's error is kept, for example the resolver's status of a name lookup error
        xsink->raiseExceptionArg(err_str, err ? err->getKeyValue("arg").refSelf() : QoreValue(), "%s", desc_str);
        return false;
    }

    // Connection went READY → DRAINING (e.g. GOAWAY received) without
    // dropping into CLOSED.  Existing streams may continue; the take-over /
    // submit path will decide whether DRAINING is acceptable for its
    // workload.  Report success so the caller can proceed.
    if (wasReady()) {
        return true;
    }

    // Timeout: no exception, caller decides what to do.
    return false;
}

void HttpClientConnectionBase::raiseClosedSubmitError(const char* fallback_desc,
        ExceptionSink* xsink) {
    ReferenceHolder<QoreHashNode> err(getReferencedErrorInfo(), xsink);
    if (*xsink) {
        return;
    }
    if (err) {
        const char* err_str = "HTTPCLIENT-CONNECT-ERROR";
        const char* desc_str = fallback_desc;
        std::string err_storage;
        std::string desc_storage;

        QoreValue err_v = err->getKeyValue("err");
        if (err_v.getType() == NT_STRING) {
            QoreStringValueHelper err_val(err_v);
            err_storage = err_val->c_str();
            err_str = err_storage.c_str();
        }
        QoreValue desc_v = err->getKeyValue("desc");
        if (desc_v.getType() == NT_STRING) {
            QoreStringValueHelper desc_val(desc_v);
            desc_storage = desc_val->c_str();
            desc_str = desc_storage.c_str();
        }
        // the argument of the connection's error is kept, for example the resolver's status of a name lookup error
        xsink->raiseExceptionArg(err_str, err->getKeyValue("arg").refSelf(), "%s", desc_str);
        return;
    }
    xsink->raiseException("HTTPCLIENT-STATE-ERROR", "%s", fallback_desc);
}

// -----------------------------------------------------------------------
// MethodGuard — see HttpClientConnection.h for the design rationale.
//
// The guard's job is to make "Qore code cannot crash libqore" hold for
// concurrent `delete rc` + `rc.get()` on different threads.  Entry CAS-
// increments the in-flight count unless the invalidated bit is set;
// exit decrements and, on the last release after invalidation, wakes
// the thread blocked in drainInFlight().
//
// Re-entrancy: method implementations may call into each other on the
// same thread (e.g., Http1ClientConnection::pushSendData(void*) forwards
// to pushSendData(QoreStringNode*), each of which guards).  A thread-
// local depth map tracks how deeply this thread has guarded a given
// connection; only the OUTERMOST guard touches the shared atomic.
// Inner guards succeed unconditionally because the outer one is still
// holding the count — the connection cannot have drained to zero while
// this thread is still inside a guarded method.  This costs one map
// lookup on entry/exit, amortized against the far-more-expensive atomic
// CAS that first-entry pays.
// -----------------------------------------------------------------------

namespace {
    // Per-thread re-entrancy map: HttpClientConnectionBase* → depth.
    // Only one entry per connection guarded on this thread; absent when
    // not currently guarded.  Cleared fully on thread exit.
    thread_local std::unordered_map<HttpClientConnectionBase*, int>
        s_method_guard_depth;
}

HttpClientConnectionBase::MethodGuard::MethodGuard(
        HttpClientConnectionBase* c)
    : conn_(c), acquired_(false) {
    auto& depth = s_method_guard_depth[conn_];
    if (depth > 0) {
        // Nested call on the same thread — the outer guard is still
        // holding a count, so we're under the protection of the outer
        // barrier.  Skip the atomic CAS entirely; just bump the depth.
        ++depth;
        acquired_ = true;
        return;
    }
    // First guard on this thread: do the full acq-rel CAS loop.
    uint32_t expected = conn_->lifetime_state_.load(std::memory_order_acquire);
    for (;;) {
        if (expected & INVALIDATED_BIT) {
            // Connection is being (or has been) closed — refuse entry.
            // Caller checks acquired() and raises a Qore exception.
            // Clean up the (still-zero) depth entry we just inserted.
            s_method_guard_depth.erase(conn_);
            return;
        }
        // Defensive: the low 31 bits cap at IN_FLIGHT_MASK.  In practice
        // it's impossible to have >2^31 concurrent calls on a single
        // connection, but loop guard anyway to keep the counter domain
        // well-defined under adversarial scenarios.
        if ((expected & IN_FLIGHT_MASK) == IN_FLIGHT_MASK) {
            s_method_guard_depth.erase(conn_);
            return;
        }
        uint32_t desired = expected + 1;
        if (conn_->lifetime_state_.compare_exchange_weak(
                expected, desired,
                std::memory_order_acq_rel,
                std::memory_order_acquire)) {
            acquired_ = true;
            depth = 1;
            return;
        }
        // CAS failure refreshes `expected` with the observed value; loop.
    }
}

HttpClientConnectionBase::MethodGuard::~MethodGuard() {
    if (!acquired_) {
        return;
    }
    auto it = s_method_guard_depth.find(conn_);
    assert(it != s_method_guard_depth.end() && it->second > 0);
    if (--it->second > 0) {
        // Nested release: outer guard still holds the atomic count.
        return;
    }
    s_method_guard_depth.erase(it);

    // Outermost release: decrement the shared atomic.
    uint32_t prev = conn_->lifetime_state_.fetch_sub(
        1, std::memory_order_acq_rel);
    // If we just dropped the LAST in-flight call after invalidation, the
    // closer thread is blocked in drainInFlight() waiting for exactly
    // this moment — wake it.  Take close_mu_ to pair with the wait's
    // unique_lock so the notify happens-before the waiter observes the
    // zero.  Without the lock the waiter could miss the edge if it
    // reloads lifetime_state_ between the fetch_sub here and the CV
    // wait call.
    if ((prev & INVALIDATED_BIT) && (prev & IN_FLIGHT_MASK) == 1) {
        std::lock_guard<std::mutex> lk(conn_->close_mu_);
        conn_->close_cv_.notify_all();
    }
}

uint32_t HttpClientConnectionBase::markInvalidated() {
    // Idempotent: fetch_or returns the previous value, so repeat calls
    // see the bit already set.  acq-rel so the bit becomes visible to
    // concurrent MethodGuard constructors before this returns.
    return lifetime_state_.fetch_or(INVALIDATED_BIT, std::memory_order_acq_rel);
}

void HttpClientConnectionBase::drainInFlight() {
    // Fast path: no call was in flight at invalidation time.  No need to
    // take the mutex / wait on the CV.
    uint32_t cur = lifetime_state_.load(std::memory_order_acquire);
    if ((cur & IN_FLIGHT_MASK) == 0) {
        return;
    }
    // Slow path: wait for the in-flight count to reach zero.  The last
    // MethodGuard to release observes the zero transition and notifies
    // close_cv_ under close_mu_; we take the mutex here and reload the
    // state under it so the notify happens-before our observation of
    // zero.
#ifdef DEBUG
    // tests learn that the close waits for a call in flight
    qore_dbg_http_hold(QoreDbgHttpHoldPoint::DrainWait);
#endif
    std::unique_lock<std::mutex> lk(close_mu_);
    close_cv_.wait(lk, [this] {
        return (lifetime_state_.load(std::memory_order_acquire)
            & IN_FLIGHT_MASK) == 0;
    });
}
