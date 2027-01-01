/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreHttp2ClientConnection.cpp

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
#include <qore/QoreSocketObject.h>
#include <qore/QoreFuture.h>
#include <qore/AsyncCompletionAction.h>
#include <qore/HttpClientConnectionManager.h>
#include "qore/intern/QC_SSLTrustStore.h"
#include "qore/intern/AsyncCompletionAction.h"
#include "qore/intern/QoreChannel.h"
#include "qore/intern/QoreHttp2ClientConnection.h"
#include "qore/intern/QC_Http2ClientPollOperationBase.h"
#include "qore/intern/QC_SocketPollOperation.h"

#include <cstdlib>
#include <memory>
#include "qore/intern/QC_Socket.h"
#include "qore/intern/QoreObjectIntern.h"
#include "qore/intern/QC_FutureImpl.h"
#include "qore/intern/AsyncIoControllerPriv.h"
#include "qore/intern/ql_debug.h"
#include "qore/intern/QoreSocketObjectPrivate.h"
#include "qore/intern/qore_socket_private.h"
#include "qore/intern/QoreMiscMembersOps.h"

#include <cstdio>

// QPP-generated symbols are #include'd later in the umbrella
// single-compilation-unit.cpp; forward-declare them here so we can
// reference them.
extern QoreClass* QC_HTTP2CLIENTPOLLOPERATIONBASE;
extern qore_classid_t CID_HTTP2CLIENTPOLLOPERATIONBASE;

Http2ClientConnection::Http2ClientConnection(const char* target_host, int target_port,
        bool ssl_required, int max_concurrent_streams, const Http1SslConfig& ssl_config, ExceptionSink* xsink,
        HttpClientConnectionManagerBase* mgr)
    : HttpClientConnectionBase(target_host, target_port, ssl_required),
      max_concurrent_streams_(max_concurrent_streams),
      ssl_config_(ssl_config) {
    // a reference of its own on the trust store: the connection can outlive its manager
    if (ssl_config_.trust_store) {
        ssl_config_.trust_store->ref();
    }
    if (mgr) {
        setManager(mgr);
    }
    if (buildAndSubmit(xsink)) {
        // Constructor failure: holders unwound, member pointers stay
        // nullptr, destructor will be a no-op.
        return;
    }
}

Http2ClientConnection::Http2ClientConnection(QoreObject* adopted_sock_obj,
        QoreSocketObject* adopted_sock_priv,
        std::string target_host, int target_port, int max_concurrent_streams,
        ExceptionSink* xsink, HttpClientConnectionManagerBase* mgr, int64_t connect_timeout_us,
        int64_t connect_deadline_us)
    : HttpClientConnectionBase(std::move(target_host), target_port,
          /* ssl_required */ true),
      max_concurrent_streams_(max_concurrent_streams) {
    if (mgr) {
        setManager(mgr);
    }
    if (buildAndSubmitAdopted(adopted_sock_obj, adopted_sock_priv, connect_timeout_us, connect_deadline_us,
            xsink)) {
        return;
    }
}

Http2ClientConnection::~Http2ClientConnection() {
    ExceptionSink xsink;
    closeConnection(&xsink);
    if (ssl_config_.trust_store) {
        ssl_config_.trust_store->deref();
    }
    if (poll_op_obj) {
        poll_op_obj->deref(&xsink);
        poll_op_obj = nullptr;
    }
    if (sock_obj) {
        sock_obj->deref(&xsink);
        sock_obj = nullptr;
    }
    poll_op_priv = nullptr;
    sock_priv = nullptr;
    xsink.clear();
}

QoreSocketObject* Http2ClientConnection::getReferencedSocket() const {
    if (sock_priv) {
        sock_priv->ref();
    }
    return sock_priv;
}

int Http2ClientConnection::buildAndSubmit(ExceptionSink* xsink) {
    QoreProgram* pgm = getProgram();

    // 1. Create the socket QoreSocketObject + QoreObject wrapper.
    ReferenceHolder<QoreSocketObject> sock_priv_holder(new QoreSocketObject, xsink);
    QoreSocketObject* sock_priv_raw = *sock_priv_holder;

    // 1a. Configure ALPN "h2" BEFORE the connect runs (HTTPS only).  This
    //     is required so the SSL handshake negotiates HTTP/2.  For plain
    //     HTTP h2c, ALPN is not used; the server confirms h2 via SETTINGS.
    if (ssl_required) {
        ReferenceHolder<QoreListNode> protocols(new QoreListNode(autoTypeInfo), xsink);
        protocols->push(new QoreStringNode("h2"), xsink);
        if (*xsink) {
            return -1;
        }
        sock_priv_raw->setAlpnProtocols(*protocols, xsink);
        if (*xsink) {
            return -1;
        }
    }

    ReferenceHolder<QoreObject> sock_obj_holder(
        new QoreObject(QC_SOCKET, pgm, sock_priv_holder.release()), xsink);

    // 1b. Apply the TLS configuration to the socket before connecting; it takes effect when the poll op starts the
    //     TLS handshake, so the server certificate is verified as with any other connection
    if (qore_socket_object_private(sock_priv_raw).setSslVerificationForAsyncPoll(&ssl_config_.verify_mode,
            ssl_config_.accept_all, xsink)) {
        return -1;
    }
    if (ssl_config_.cert) {
        ssl_config_.cert->ref();
        sock_priv_raw->setCertificate(ssl_config_.cert);
    }
    if (ssl_config_.key) {
        ssl_config_.key->ref();
        sock_priv_raw->setPrivateKey(ssl_config_.key);
    }
    if (ssl_config_.trust_store) {
        // an in-memory trust store, which takes precedence over the CA locations (qoretechnologies/qore#7248)
        qore_socket_object_private(sock_priv_raw).setSslTrustStoreForAsyncPoll(ssl_config_.trust_store, xsink);
        if (*xsink) {
            return -1;
        }
    }
    if (!ssl_config_.pinned_cert_der.empty()) {
        // the certificate pinned for the server (qore#8723); the socket is not submitted yet
        qore_socket_object_private(sock_priv_raw).setSslPinnedCertForAsyncPoll(ssl_config_.pinned_cert_der, xsink);
        if (*xsink) {
            return -1;
        }
    }
    if (!ssl_config_.ca_file.empty() || !ssl_config_.ca_path.empty()) {
        // the socket is not submitted yet, so it is configured directly
        qore_socket_object_private(sock_priv_raw).setSslCaLocationsForAsyncPoll(
            ssl_config_.ca_file.empty() ? nullptr : ssl_config_.ca_file.c_str(),
            ssl_config_.ca_path.empty() ? nullptr : ssl_config_.ca_path.c_str(), xsink);
        if (*xsink) {
            return -1;
        }
    }

    // Apply TCP_USER_TIMEOUT if the manager configured it.  The value is
    // stored on the socket and re-applied by qore_socket_private at the
    // post-connect hook (applyTcpUserTimeout()).
    if (manager_) {
        int ut_ms = manager_->getOptions().tcp_user_timeout_ms;
        if (ut_ms > 0) {
            // async-poll variant: the adopt-socket path runs on the I/O thread when the ALPN
            // handover happens from continuePoll(), where the public sync API is forbidden
            qore_socket_object_private(sock_priv_raw).setUserTimeoutForAsyncPoll(ut_ms, xsink);
        }
    }

    // 2. Build the TCP connect target string "host:port".
    char target_str[256];
    int n = snprintf(target_str, sizeof(target_str), "%s:%d", target_host.c_str(), target_port);
    if (n <= 0 || (size_t)n >= sizeof(target_str)) {
        xsink->raiseException("HTTPCLIENT-CONNECT-ERROR",
            "target host:port string too long: host='%s' port=%d",
            qore_msg_host_text(target_host).c_str(), target_port);
        return -1;
    }

    // 3. Create the SocketConnectPollOperation.  The ctor takes an
    //    already-ref'd QoreSocketObject pointer and adopts it.
    sock_priv_raw->ref();
    ReferenceHolder<SocketConnectPollOperation> connect_op(
        new SocketConnectPollOperation(xsink, false, target_str, sock_priv_raw, true), xsink);
    if (*xsink) {
        return -1;
    }

    // 4. Create the Http2ClientPollOperationPriv.  Note: H2 priv constructor
    //    has no `is_proxy_plain` parameter (H2 only does HTTPS through
    //    proxy via CONNECT, not plain absolute URI mode).
    sock_priv_raw->ref();
    SocketConnectPollOperation* connect_ptr = connect_op.release();
    ReferenceHolder<Http2ClientPollOperationPriv> priv_holder(
        new Http2ClientPollOperationPriv(
            /* self */ nullptr,
            /* sock */ sock_priv_raw,
            /* connect_op */ connect_ptr,
            /* ssl_required */ ssl_required,
            /* proxy_tunnel */ false,
            /* target_host */ target_host,
            /* target_port */ target_port,
            /* conn_priv */ this),
        xsink);
    Http2ClientPollOperationPriv* priv_raw = *priv_holder;
    // the operation enforces the connect timeout on the I/O thread, so a stalled connect fails even when no
    // caller waits for the connection
    if (manager_ && manager_->getOptions().connect_timeout_ms > 0) {
        priv_raw->setConnectTimeout((int64_t)manager_->getOptions().connect_timeout_ms * 1000);
    }

    // 5. Wrap the priv in a QoreObject.
    ReferenceHolder<QoreObject> poll_obj_holder(
        new QoreObject(QC_HTTP2CLIENTPOLLOPERATIONBASE, pgm, priv_holder.release()), xsink);

    // Enable the DGC custom scanner gate for this object — the QPP
    // destructor at QC_Http2ClientPollOperationBase.qpp:1245 always calls
    // decScanPrivateData(), so the scan_private_data counter must be
    // incremented here to balance it.  The QPP constructor does the
    // matching increment on the Qore-level `new Http2ClientPollOperation`
    // path, but that path is NOT taken when we create the QoreObject
    // directly from C++ as above — bypassing the QPP ctor leaves the
    // counter at 0 and the destructor's assertion trips under Debug builds.
    // See commit 53585cdba1 (H2 DGC scanner) for the scanner contract.
    qore_object_private::get(**poll_obj_holder)->incScanPrivateData();

    // 6. Set up self references.
    priv_raw->setSelf(*poll_obj_holder);
    connect_ptr->setSelf(*poll_obj_holder);

    // 7. Finalize: set poll op members, submit to AsyncIoController, and
    //    on success commit the holders to member pointers.  Shared with
    //    buildAndSubmitAdopted — see design/conn-mgr-alpn-negotiation.md §9.
    return finalizePollOpSubmission(sock_obj_holder, poll_obj_holder,
        priv_raw, sock_priv_raw, "http2-cpp-conn-", xsink);
}

int Http2ClientConnection::buildAndSubmitAdopted(QoreObject* adopted_sock_obj,
        QoreSocketObject* adopted_sock_priv, int64_t connect_timeout_us, int64_t connect_deadline_us,
        ExceptionSink* xsink) {
    if (!adopted_sock_obj || !adopted_sock_priv) {
        xsink->raiseException("HTTPCLIENT-ADOPT-ERROR",
            "cannot adopt a null socket");
        return -1;
    }
    QoreProgram* pgm = getProgram();
    (void)pgm;

    // Adopt the caller's ref on the existing socket QoreObject wrapper.
    // Do NOT create a new wrapper — see the extended comment in
    // Http1ClientConnection::buildAndSubmitAdopted for why: the close_internal
    // fires on refcount 0 of the wrapper, so a second wrapper over the same
    // priv would race the original to zero and kill the adopted fd before
    // the H2 multiplex op's first continuePoll runs.
    ReferenceHolder<QoreObject> sock_obj_holder(adopted_sock_obj, xsink);
    QoreSocketObject* sock_priv_raw = adopted_sock_priv;

    // Apply TCP_USER_TIMEOUT to the adopted (already-connected) socket if
    // the manager configured it; setUserTimeout applies immediately when
    // the fd is open.
    if (manager_) {
        int ut_ms = manager_->getOptions().tcp_user_timeout_ms;
        if (ut_ms > 0) {
            // async-poll variant: the adopt-socket path runs on the I/O thread when the ALPN
            // handover happens from continuePoll(), where the public sync API is forbidden
            qore_socket_object_private(sock_priv_raw).setUserTimeoutForAsyncPoll(ut_ms, xsink);
        }
    }

    // Create the adopt-socket H2 poll op priv.  ssl_required is
    // implicitly true for the adopt path (see design doc §5.1).
    sock_priv_raw->ref();
    ReferenceHolder<Http2ClientPollOperationPriv> priv_holder(
        new Http2ClientPollOperationPriv(
            /* self */ nullptr,
            /* sock */ sock_priv_raw,
            /* target_host */ target_host,
            /* target_port */ target_port,
            /* conn_priv */ this),
        xsink);
    Http2ClientPollOperationPriv* priv_raw = *priv_holder;
    // the connection is not ready until the peer has answered the client preface; that exchange completes the
    // connect phase of the connection whose socket was adopted and keeps its deadline
    if (connect_timeout_us > 0 && connect_deadline_us > 0) {
        priv_raw->setConnectDeadline(connect_timeout_us, connect_deadline_us);
    }

    ReferenceHolder<QoreObject> poll_obj_holder(
        new QoreObject(QC_HTTP2CLIENTPOLLOPERATIONBASE, pgm, priv_holder.release()), xsink);

    // Enable the DGC custom scanner gate — see the matching comment in
    // buildAndSubmit() above; the QPP destructor's decScanPrivateData()
    // requires a matching increment when the QoreObject is created
    // directly from C++ instead of via the QPP constructor.
    qore_object_private::get(**poll_obj_holder)->incScanPrivateData();

    priv_raw->setSelf(*poll_obj_holder);

    // Install the H2 multiplex inner op, send the client preface, and
    // transition to READING + ready BEFORE the helper submits to the
    // controller.  Order matters: the I/O thread's first continuePoll()
    // must see h2_state = READING with a live current_op, or
    // handleConnecting would run and error on current_op == nullptr.
    // initAdoptedMultiplex only needs self set — it does not depend on
    // poll_obj members being populated, so running it before the helper
    // (which sets "sock"/"goal") is safe.
    priv_raw->initAdoptedMultiplex(xsink);
    if (*xsink) {
        return -1;
    }

    // Finalize: set poll op members, submit to AsyncIoController, and
    // on success commit the holders to member pointers.  Shared with
    // buildAndSubmit — see design/conn-mgr-alpn-negotiation.md §9.
    return finalizePollOpSubmission(sock_obj_holder, poll_obj_holder,
        priv_raw, sock_priv_raw, "http2-cpp-conn-adopted-", xsink);
}

int Http2ClientConnection::finalizePollOpSubmission(
        ReferenceHolder<QoreObject>& sock_obj_holder,
        ReferenceHolder<QoreObject>& poll_obj_holder,
        Http2ClientPollOperationPriv* priv_raw,
        QoreSocketObject* sock_priv_raw,
        const char* owner_prefix,
        ExceptionSink* xsink) {
    // Set poll op QoreObject members: "sock" and "goal" — same as the
    // QPP binding would.
    qore_poll_op_set_member(poll_obj_holder, "sock", sock_obj_holder->refSelf(), xsink);
    if (*xsink) {
        return -1;
    }
    qore_poll_op_set_member(poll_obj_holder, "goal", new QoreStringNode("http2_client"), xsink);
    if (*xsink) {
        return -1;
    }

    // Get the global AsyncIoController.
    ReferenceHolder<QoreObject> ctl_obj_holder(
        qore_get_async_io_controller_obj(xsink), xsink);
    if (*xsink || !ctl_obj_holder) {
        return -1;
    }
    ReferenceHolder<AsyncIoControllerPriv> ctl_priv_holder(
        static_cast<AsyncIoControllerPriv*>(
            ctl_obj_holder->getReferencedPrivateData(CID_ASYNCIOCONTROLLER, xsink)),
        xsink);
    if (*xsink || !ctl_priv_holder) {
        if (!*xsink) {
            xsink->raiseException("HTTPCLIENT-CONNECT-ERROR",
                "failed to get AsyncIoController singleton");
        }
        return -1;
    }

    // Owner string: caller-supplied (via setOwner) or auto-generated from
    // the supplied prefix + this pointer so cancelByOwner can be used
    // for cleanup.
    char owner_buf[64];
    const char* owner_to_use;
    if (!owner_str.empty()) {
        owner_to_use = owner_str.c_str();
    } else {
        snprintf(owner_buf, sizeof(owner_buf), "%s%p",
            owner_prefix, (void*)this);
        owner_to_use = owner_buf;
    }

    ReferenceHolder<QoreHashNode> info(new QoreHashNode(autoTypeInfo), xsink);
    info->setKeyValue("sock", sock_obj_holder->refSelf(), xsink);
    info->setKeyValue("spop", poll_obj_holder->refSelf(), xsink);
    info->setKeyValue("owner", new QoreStringNode(owner_to_use), xsink);
    // Disable controller-level timeout; the H2 poll op manages its own
    // idle timeout.
    info->setKeyValue("to", -1, xsink);
    if (*xsink) {
        return -1;
    }

    // submit() takes ownership of `info` via the ReferenceHolder in
    // AsyncIoControllerPriv::submit; use .release() not *info.
    ReferenceHolder<QoreObject> submit_rv(
        ctl_priv_holder->submit(*ctl_obj_holder, info.release(), false, xsink), xsink);
    if (*xsink) {
        return -1;
    }

    // Success — commit ownership to member variables atomically.
    sock_priv = sock_priv_raw;
    sock_obj = sock_obj_holder.release();
    poll_op_priv = priv_raw;
    poll_op_obj = poll_obj_holder.release();
    submitted_to_controller = true;
    return 0;
}

int Http2ClientConnection::getActiveStreamCount() const {
    MethodGuard g(const_cast<Http2ClientConnection*>(this));
    if (!g.acquired() || !poll_op_priv) {
        return 0;
    }
    return poll_op_priv->getActiveStreamCount();
}

bool Http2ClientConnection::isOperationClosed() const {
    return poll_op_priv && poll_op_priv->isClosed();
}

QoreHashNode* Http2ClientConnection::submitRequest(const char* method, const char* path,
        const QoreHashNode* headers, const void* body, size_t body_len,
        ExceptionSink* xsink, HttpClientEventSink* event_sink) {
    MethodGuard g(this);
    if (!g.acquired()) {
        xsink->raiseException("HTTPCLIENT-STATE-ERROR",
            "cannot submit request: connection has been closed");
        return nullptr;
    }
    if (!poll_op_priv || isClosed()) {
        raiseClosedSubmitError("cannot submit request: connection is closed",
            xsink);
        return nullptr;
    }
    if (!isReady()) {
        xsink->raiseException("HTTPCLIENT-STATE-ERROR",
            "cannot submit request: connection is not ready "
            "(call waitForReadyOrError first)");
        return nullptr;
    }

    // Promise + Future + FutureImpl QoreObject (same pattern as H1).
    ReferenceHolder<QorePromise> promise_holder(new QorePromise(), xsink);
    QorePromise* promise_raw = *promise_holder;
    ReferenceHolder<QoreFuture> future_holder(promise_holder->getFuture(xsink), xsink);
    if (*xsink) {
        return nullptr;
    }
    QoreProgram* pgm = getProgram();
    ReferenceHolder<QoreObject> future_obj(
        qore_new_future_impl_object(pgm, future_holder.release()), xsink);

    ReferenceHolder<HttpClientPromiseAction> action(
        new HttpClientPromiseAction(promise_raw, /* promise_obj */ nullptr,
            event_sink ? *future_obj : nullptr), xsink);
    // the events of this request are reported to the sink of the client that issued it
    action->setEventSink(event_sink);
    if (event_sink) {
        event_sink->registerRequestPhaseState(*future_obj, action->getPhaseStateShared());
    }

    int64_t stream_id = poll_op_priv->submitRequest(method, path, headers,
        body, body_len, /* streaming */ false, action.release(),
        /* max_streams */ max_concurrent_streams_, xsink);
    if (*xsink || stream_id < 0) {
        // Action was deref'd by submitRequest on failure.
        return nullptr;
    }

    // Wake the I/O controller so it processes the queued request.
    wakeController();

    ReferenceHolder<QoreHashNode> result(new QoreHashNode(autoTypeInfo), xsink);
    result->setKeyValue("stream_id", QoreValue((int64)stream_id), xsink);
    result->setKeyValue("future", future_obj.release(), xsink);
    promise_holder.release()->deref(xsink);
    return result.release();
}

int64_t Http2ClientConnection::submitRequestWithAction(const char* method, const char* path,
        const QoreHashNode* headers, const void* body, size_t body_len,
        AbstractAsyncAction* action, ExceptionSink* xsink) {
    ReferenceHolder<AbstractAsyncAction> action_holder(action, xsink);
    MethodGuard g(this);
    if (!g.acquired()) {
        xsink->raiseException("HTTPCLIENT-STATE-ERROR",
            "cannot submit request: connection has been closed");
        return -1;
    }
    if (!poll_op_priv || isClosed()) {
        raiseClosedSubmitError("cannot submit request: connection is closed",
            xsink);
        return -1;
    }
    if (!isReady()) {
        xsink->raiseException("HTTPCLIENT-STATE-ERROR",
            "cannot submit request: connection is not ready");
        return -1;
    }

    int64_t stream_id = poll_op_priv->submitRequest(method, path, headers,
        body, body_len, /* streaming */ false, action_holder.release(),
        /* max_streams */ max_concurrent_streams_, xsink);
    if (*xsink || stream_id < 0) {
        // poll_op_priv->submitRequest deref'd the action on failure.
        return -1;
    }

    // Wake the I/O controller so it processes the queued request.
    wakeController();

    return stream_id;
}

int64_t Http2ClientConnection::submitRequestStreaming(const char* method, const char* path,
        const QoreHashNode* headers, const void* body, size_t body_len,
        QoreChannel*& channel_out, ExceptionSink* xsink, HttpClientEventSink* event_sink) {
    MethodGuard g(this);
    if (!g.acquired()) {
        xsink->raiseException("HTTPCLIENT-STATE-ERROR",
            "cannot submit streaming request: connection has been closed");
        return -1;
    }
    if (!poll_op_priv || isClosed()) {
        raiseClosedSubmitError(
            "cannot submit streaming request: connection is closed", xsink);
        return -1;
    }
    if (!isReady()) {
        xsink->raiseException("HTTPCLIENT-STATE-ERROR",
            "cannot submit streaming request: connection is not ready");
        return -1;
    }

    // Create an unbounded Channel for incremental response delivery
    ReferenceHolder<QoreChannel> ch_holder(new QoreChannel(-1), xsink);
    QoreChannel* ch = *ch_holder;

    // Create ChannelAction — poll op takes ownership via submitRequest
    ch->markSendStart(q_get_monotonic_us());
    ReferenceHolder<ChannelAction> action(new ChannelAction(ch), xsink);
    action->setEventSink(event_sink);

    // streaming=false: Http2ClientPollOperationPriv::submitRequest interprets
    // `streaming` as request-body streaming (caller pushes body via
    // pushSendData), not response streaming.  submitRequestStreaming delivers
    // a one-shot body and only streams the response; passing streaming=true
    // would make the H2 session send HEADERS without END_STREAM and the
    // server would wait indefinitely for DATA frames that never arrive.
    // Response-streaming dispatch is handled via action->isStreaming() in the
    // poll op (setHttp2StreamStreamingDirect).
    int64_t stream_id = poll_op_priv->submitRequest(method, path, headers,
        body, body_len, /* streaming */ false, action.release(),
        /* max_streams */ max_concurrent_streams_, xsink);
    if (*xsink || stream_id < 0) {
        return -1;
    }

    // Wake the I/O controller
    wakeController();

    // Output the channel to the caller (ref'd; caller must deref)
    ch->ref();
    channel_out = ch;
    return stream_id;
}

QoreHashNode* Http2ClientConnection::submitRequestStreamingSend(const char* method,
        const char* path, const QoreHashNode* headers, bool streaming_recv,
        QoreChannel*& channel_out, ExceptionSink* xsink, HttpClientEventSink* event_sink) {
    MethodGuard g(this);
    if (!g.acquired()) {
        qore_http_client_connection_base_ops(this).releasePendingStreamingSend();
        xsink->raiseException("HTTPCLIENT-STATE-ERROR",
            "cannot submit streaming send request: connection has been closed");
        return nullptr;
    }
    if (!poll_op_priv || isClosed()) {
        qore_http_client_connection_base_ops(this).releasePendingStreamingSend();
        raiseClosedSubmitError(
            "cannot submit streaming send request: connection is closed",
            xsink);
        return nullptr;
    }
    if (!isReady()) {
        qore_http_client_connection_base_ops(this).releasePendingStreamingSend();
        xsink->raiseException("HTTPCLIENT-STATE-ERROR",
            "cannot submit streaming send request: connection is not ready");
        return nullptr;
    }
    if (!beginStreamingSend()) {
        qore_http_client_connection_base_ops(this).releasePendingStreamingSend();
        xsink->raiseException("HTTPCLIENT-CAPACITY-ERROR",
            "cannot submit streaming send request: another streaming send "
            "request is already in progress on this connection");
        return nullptr;
    }
    StreamingSendSetupGuard setup_guard(this);

    ReferenceHolder<AbstractAsyncAction> action(xsink);
    ReferenceHolder<QoreObject> future_obj(xsink);
    ReferenceHolder<QoreChannel> ch_holder(xsink);

    if (streaming_recv) {
        // Streaming receive via Channel
        ch_holder = new QoreChannel(-1);
        ch_holder->markSendStart(q_get_monotonic_us());
        action = new ChannelAction(*ch_holder);
    } else {
        // Non-streaming receive via Promise/Future
        ReferenceHolder<QorePromise> promise_holder(new QorePromise(), xsink);
        QorePromise* promise_raw = *promise_holder;
        ReferenceHolder<QoreFuture> future_holder(promise_holder->getFuture(xsink), xsink);
        if (*xsink) {
            return nullptr;
        }
        QoreProgram* pgm = getProgram();
        future_obj = qore_new_future_impl_object(pgm, future_holder.release());
        if (*xsink) {
            return nullptr;
        }
        ReferenceHolder<HttpClientPromiseAction> pa(new HttpClientPromiseAction(promise_raw, nullptr,
            event_sink ? *future_obj : nullptr), xsink);
        if (event_sink) {
            event_sink->registerRequestPhaseState(*future_obj, pa->getPhaseStateShared());
        }
        action = pa.release();
        promise_holder.release()->deref(xsink);
    }
    action->setEventSink(event_sink);

    // Submit with streaming=true (no END_STREAM on headers — bidirectional streaming)
    int64_t stream_id = poll_op_priv->submitRequest(method, path, headers,
        nullptr, 0, /* streaming */ true, action.release(),
        /* max_streams */ max_concurrent_streams_, xsink);
    if (*xsink || stream_id < 0) {
        return nullptr;
    }

    // Store stream_id for subsequent pushSendData/setTrailers calls
    streaming_send_stream_id = stream_id;
    setup_guard.markSubmitted();
    HttpStreamedSubmitGuard submit_guard(this, stream_id);

    // Wake the I/O controller
    wakeController();

    // Build result
    ReferenceHolder<QoreHashNode> result(new QoreHashNode(autoTypeInfo), xsink);
    result->setKeyValue("stream_id", QoreValue((int64)stream_id), xsink);
    if (*xsink) {
        return nullptr;
    }
    if (streaming_recv) {
        QoreChannel* ch = *ch_holder;
        ch->ref();
        channel_out = ch;
    } else {
        result->setKeyValue("future", future_obj.release(), xsink);
        if (*xsink) {
            return nullptr;
        }
    }
    submit_guard.dismiss();
    setup_guard.keepOpen();
    return result.release();
}

void Http2ClientConnection::pushSendData(const void* data, size_t len, ExceptionSink* xsink) {
    MethodGuard g(this);
    if (!g.acquired()) {
        xsink->raiseException("HTTPCLIENT-STATE-ERROR",
            "cannot push data: connection has been closed");
        return;
    }
    if (!poll_op_priv) {
        xsink->raiseException("HTTPCLIENT-STATE-ERROR",
            "cannot push data: connection has no poll operation");
        return;
    }
    if (streaming_send_stream_id < 0) {
        xsink->raiseException("HTTPCLIENT-STATE-ERROR",
            "cannot push data: no streaming send in progress");
        return;
    }

    bool end_stream = (!data || !len);
    if (end_stream) {
        // End-of-body: send empty DATA with END_STREAM
        sendStreamDataWaitingForDrain(streaming_send_stream_id, nullptr, true, xsink);
        streaming_send_stream_id = -1;
        finishStreamingSend();
    } else {
        // Create BinaryNode from raw data for the H2 sendStreamData API
        // BinaryNode takes ownership of the buffer, so we must copy
        std::unique_ptr<void, decltype(&free)> buf(malloc(len), free);
        if (!buf) {
            xsink->raiseException("HTTPCLIENT-MEMORY-ERROR",
                "failed to allocate %zu bytes for stream data", len);
            return;
        }
        memcpy(buf.get(), data, len);
        SimpleRefHolder<BinaryNode> bin(new BinaryNode(buf.release(), len));
        sendStreamDataWaitingForDrain(streaming_send_stream_id, *bin, false, xsink);
    }

    // sendStreamData() delegates to the socket-level enqueue operation, which
    // wakes the controller after the DATA frame is queued.
}

void Http2ClientConnection::sendStreamDataWaitingForDrain(int64_t stream_id, const BinaryNode* data,
        bool end_stream, ExceptionSink* xsink) {
    // the wait is bounded by the request timeout of stalled time, not of total time: a large body that a slow peer
    // takes makes progress all the while (as HttpClientIo's Http2ClientConnection::sendStreamData(), issue #6968)
    int stall_timeout_ms = -1;
    {
        AutoLocker al(onclose_lock);
        if (manager_ && manager_->getOptions().request_timeout_ms > 0) {
            stall_timeout_ms = manager_->getOptions().request_timeout_ms;
        }
    }
    while (true) {
        poll_op_priv->sendStreamData(stream_id, data, end_stream, xsink);
        if (!*xsink) {
            return;
        }
        // a full send buffer took nothing of the data: the send waits for the buffer to drain and is made again
        // (qore#7465); a send on the I/O thread cannot wait
        // note: the error code can be held in inline short string storage, which has no QoreStringNode
        QoreStringDataHelper err(xsink->getExceptionErr());
        if (!err || strcmp(err.c_str(), "HTTP2-FLOW-CONTROL") || !sock_priv || qore_on_async_io_thread()) {
            return;
        }
        xsink->clear();
        // the buffered data is sent by the I/O thread
        wakeController();
        int64_t taken_before = qore_socket_object_h2_stream_taken(sock_priv, stream_id, xsink);
        // 0: drained, 1: timed out, -1: the stream has no data buffered any more (sent, or the stream or the
        // connection ended: a reset or the close of the connection ends the wait at once); the send is made again in
        // each case, and reports a stream or a connection that ended
#ifdef DEBUG
        qore_dbg_http_hold(QoreDbgHttpHoldPoint::SendDrainWait, this);
#endif
        int rc = *xsink ? -1 : sock_priv->waitForHttp2StreamDrain(static_cast<int32_t>(stream_id),
            stall_timeout_ms, xsink);
        if (*xsink) {
            // the wait failed: the thread was cancelled (THREAD-CANCELLED), its Program was interrupted, or the
            // session is gone; the data was not sent
            return;
        }
        if (rc == 1) {
#ifdef DEBUG
            qore_dbg_http_hold(QoreDbgHttpHoldPoint::SendDrainAfterTimeout, this);
#endif
            // no drain within the timeout: a stall only if the connection took nothing of the stream's data
            int64_t taken_after = qore_socket_object_h2_stream_taken(sock_priv, stream_id, xsink);
            if (*xsink) {
                return;
            }
            if (taken_after >= 0 && taken_after <= taken_before) {
                xsink->raiseException("HTTP2-FLOW-CONTROL", "stream %lld: the peer took none of the stream's "
                    "buffered data for %d ms; the data was not sent", (long long)stream_id, stall_timeout_ms);
                return;
            }
        }
    }
}

void Http2ClientConnection::setTrailers(const QoreHashNode* trailers, ExceptionSink* xsink) {
    MethodGuard g(this);
    if (!g.acquired()) {
        xsink->raiseException("HTTPCLIENT-STATE-ERROR",
            "cannot set trailers: connection has been closed");
        return;
    }
    if (!poll_op_priv || !sock_priv) {
        xsink->raiseException("HTTPCLIENT-STATE-ERROR",
            "cannot set trailers: connection has no poll operation");
        return;
    }
    if (streaming_send_stream_id < 0) {
        xsink->raiseException("HTTPCLIENT-STATE-ERROR",
            "cannot set trailers: no streaming send in progress");
        return;
    }

    sock_priv->sendHttp2Trailers(streaming_send_stream_id, trailers, xsink);

    // sendHttp2Trailers() delegates to the socket-level enqueue operation,
    // which wakes the controller after the trailers are queued.
}

bool Http2ClientConnection::cancelRequest(int64_t stream_id, ExceptionSink* xsink) {
    MethodGuard g(this);
    if (!g.acquired() || !poll_op_priv) {
        // Already closing: the poll op settles every pending stream on the
        // way out, so there is nothing left to abandon here.
        return false;
    }
    // no more data of the request is sent, also if its body has not ended (qore#9734)
    {
        int64_t sid = stream_id;
        streaming_send_stream_id.compare_exchange_strong(sid, -1);
    }
    // Settle the request's completion action first.  A stream that already
    // completed reports false and is left alone — the connection stays in
    // the pool untouched.
    // Errors raised by code that the settled action runs are no errors of
    // the reset: the caller closes the connection for those (qore#9723).
    {
        ExceptionSink action_xsink;
        bool cancelled = poll_op_priv->cancelStream(stream_id, &action_xsink);
        action_xsink.clear();
        if (!cancelled) {
            return false;
        }
    }
    // Then reset the stream on the wire.  HTTP/2 multiplexes, so only this
    // stream ends: concurrent streams on the same connection are unaffected
    // and the connection stays poolable.  Without the RST_STREAM the peer
    // keeps sending a response body nobody reads, consuming the connection's
    // flow-control window.  The enqueue is safe from any thread.
    if (sock_priv) {
#ifdef DEBUG
        // tests simulate a stream that cannot be reset, as when there is no memory for it (qore#9723)
        if (qore_dbg_http_hold(QoreDbgHttpHoldPoint::StreamCancelError)) {
            xsink->raiseException("HTTP2-ERROR", "injected error of the reset of stream " QLLD, (int64)stream_id);
            return true;
        }
#endif
        sock_priv->cancelHttp2Stream(static_cast<int32_t>(stream_id), xsink);
    }
    return true;
}

void Http2ClientConnection::closeConnection(ExceptionSink* xsink) {
    // Lifetime barrier (S1): invalidate so new method calls are refused,
    // then wait for any in-flight calls to finish before tearing down
    // protocol-specific state.  See HttpClientConnection.h.
#ifdef DEBUG
    // tests check that no two closes of the connection run at the same time
    QoreDbgHttpCloseScope dbg_close_scope(this);
#endif
    markInvalidated();
    drainInFlight();
#ifdef DEBUG
    // tests hold the close here, after new calls are refused and before the connection is closed
    qore_dbg_http_hold(QoreDbgHttpHoldPoint::CloseAfterInvalidate);
#endif
    finishStreamingSend();

    if (!poll_op_priv) {
        return;
    }

    // Cut the poll op's link to this connection BEFORE cancel.  The
    // I/O thread's cancel processing calls abort() which marks
    // the connection closed through the link — without the cut, abort() would mark a connection that the app
    // thread is closing (and may destroy after cancel returns) (the H2 cancel-abort race — see project_h2_cancel_race.md).
    poll_op_priv->disarmConnectionPriv();

    // Cancel and close the op in the global AsyncIoController — this
    // synchronously waits until the I/O thread stops processing the
    // operation, then closes the socket on the controller thread.  The I/O
    // thread's cancel processing calls abort() on the poll op via
    // doCancelIntern → callAbort, so we must NOT call abort() again here.
    //
    // NOTE: we must always cancel even if isClosed() is true.  The I/O
    // thread's setError() marks the connection closed (which sets
    // the state to CLOSED) through the link.  If we skip the cancel based
    // on isClosed(), the poll op remains in the I/O controller's cache and
    // the I/O thread processes it later.
    if (submitted_to_controller && sock_priv) {
        ExceptionSink cancel_xsink;
        ReferenceHolder<QoreObject> ctl_obj_holder(
            qore_get_async_io_controller_obj(&cancel_xsink), &cancel_xsink);
        if (ctl_obj_holder) {
            ReferenceHolder<AsyncIoControllerPriv> ctl_priv_holder(
                static_cast<AsyncIoControllerPriv*>(
                    ctl_obj_holder->getReferencedPrivateData(
                        CID_ASYNCIOCONTROLLER, &cancel_xsink)),
                &cancel_xsink);
            if (ctl_priv_holder) {
                ctl_priv_holder->cancelAndClose(sock_priv, &cancel_xsink);
            }
        }
        cancel_xsink.clear();
        submitted_to_controller = false;
    } else if (!isClosed()) {
        // Not submitted to the I/O controller — abort directly.
        poll_op_priv->abort(xsink);
    }

    setClosed();
}

void Http2ClientConnection::wakeController() const {
    if (!sock_obj) {
        return;
    }

    ExceptionSink wake_xsink;
    ReferenceHolder<QoreObject> ctl_obj_holder(
        qore_get_async_io_controller_obj(&wake_xsink), &wake_xsink);
    if (ctl_obj_holder) {
        ReferenceHolder<AsyncIoControllerPriv> ctl_priv_holder(
            static_cast<AsyncIoControllerPriv*>(
                ctl_obj_holder->getReferencedPrivateData(
                    CID_ASYNCIOCONTROLLER, &wake_xsink)),
            &wake_xsink);
        if (ctl_priv_holder) {
            ctl_priv_holder->wakeSocketByObject(sock_obj, &wake_xsink);
        }
    }
    wake_xsink.clear();
}

QoreHashNode* Http2ClientConnection::getReferencedErrorInfo() {
    MethodGuard g(this);
    if (!g.acquired() || !poll_op_priv) {
        return nullptr;
    }
    return poll_op_priv->getErrorInfo();
}

void Http2ClientConnection::setMaxResponseBodySizeHook(int64_t max_size) {
    MethodGuard g(this);
    if (!g.acquired() || !poll_op_priv) {
        return;
    }
    poll_op_priv->setMaxResponseBodySize(max_size);
}

void Http2ClientConnection::setAssumedEncodingHook(const QoreEncoding* enc) {
    MethodGuard g(this);
    if (!g.acquired() || !poll_op_priv) {
        return;
    }
    poll_op_priv->setAssumedEncoding(enc);
}

bool Http2ClientConnection::requestReadPass(const std::shared_ptr<HttpClientReadPassWaiter>& waiter) {
    MethodGuard g(this);
    if (!g.acquired() || !poll_op_priv) {
        return false;
    }
    poll_op_priv->requestReadPass(waiter);
    wakeController();
    return true;
}

void Http2ClientConnection::setIdleTimeoutHook(int64_t timeout_us) {
    MethodGuard g(this);
    if (!g.acquired() || !poll_op_priv) {
        return;
    }
    poll_op_priv->setIdleTimeout(timeout_us);
}

// documented in QoreHttp2ClientConnection.h
std::string Http2ClientConnection::describeStream(int64_t stream_id) const {
    // the lifetime barrier of the connection's methods (see HttpClientConnectionBase::MethodGuard): empty while the
    // connection closes
    MethodGuard g(const_cast<Http2ClientConnection*>(this));
    if (!g.acquired()) {
        return std::string();
    }
    Http2ClientPollOperationPriv* op = poll_op_priv;
    if (!op || stream_id < 0 || stream_id > INT32_MAX) {
        return std::string();
    }
    return op->describeStream(static_cast<int32_t>(stream_id));
}

// documented in QoreHttp2ClientConnection.h
std::string qore_http2_describe_request_stream(HttpClientConnectionBase* conn, int64_t stream_id) {
    Http2ClientConnection* h2 = dynamic_cast<Http2ClientConnection*>(conn);
    return h2 ? h2->describeStream(stream_id) : std::string();
}

// documented in QoreHttp2ClientConnection.h
void qore_http2_append_request_stream_state(ExceptionSink* xsink, HttpClientConnectionBase* conn,
        int64_t stream_id) noexcept {
    assert(xsink);
    if (!*xsink || !conn) {
        return;
    }
    // the diagnostics never keep the caller from abandoning the request: a failure leaves them out, and the timeout
    // is reported as it is
    try {
        // only the timeout of the request's wait (the error code can be an inline short string, issue #7038)
        if (QoreStringDataHelper(xsink->getExceptionErr()) != "FUTURE-TIMEOUT") {
            return;
        }
        std::string desc = qore_http2_describe_request_stream(conn, stream_id);
        if (!desc.empty()) {
            xsink->appendLastDescription("; %s", desc.c_str());
        }
    } catch (...) {
    }
}
