/*
    QoreSocketObject.cpp

    Qore Programming Language

    Copyright (C) 2003 - 2026 Qore Technologies, s.r.o.

    provides a thread-safe interface to the QoreSocket object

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
#include <qore/InputStream.h>
#include <qore/SocketPollOperation.h>
#include "qore/intern/QoreTlsExporter.h"
#include "qore/intern/WeakReferenceNode.h"
#include "qore/intern/AsyncIoControllerPriv.h"
#include "qore/intern/qore_socket_private.h"
#include "qore/intern/SocketRecvHttpLinePollOperation.h"
#include "qore/intern/QC_Socket.h"
#include "qore/intern/QoreSocketObjectPrivate.h"
#include "qore/intern/ql_debug.h"
#include "qore/intern/QC_SocketPollOperation.h"
#include "qore/intern/QC_SocketPollOperationBase.h"
#include "qore/intern/QC_SSLCertificate.h"
#include "qore/intern/QC_SSLPrivateKey.h"
#include "qore/intern/Http2Session.h"
#include "qore/intern/QuicCommon.h"
#include "qore/intern/QuicPollTimeout.h"
#include "qore/intern/SocketSyncPoll.h"
#include "qore/intern/FileInputStream.h"
#include "qore/intern/FileOutputStream.h"
#include "qore/intern/AsyncCompletionAction.h"
#include "qore/intern/HttpStreamConsumeHook.h"
#include "qore/intern/QoreIoClassesOps.h"
#include "qore/intern/QorePollOperationValues.h"
#include "qore/intern/QorePollStepRelease.h"
#include "qore/intern/QoreQueueIntern.h"
#include "qore/intern/QoreSandboxMemory.h"
#include "qore/intern/SqlMutationContext.h"

#include <atomic>
#include <cstdio>
#include <limits>
#include <system_error>
#include <thread>

static std::atomic<uint64_t> qore_socket_object_sync_exec_seq{0};

static void qore_socket_object_raise_poll_result_exception(const QoreHashNode* ex, ExceptionSink* xsink) {
    QoreValue err = ex->getKeyValue("err");
    QoreValue desc = ex->getKeyValue("desc");
    QoreValue arg = ex->getKeyValue("arg");
    // an operation that ended with an error while the thread is cancelled reports the cancellation, whatever ended
    // it: a close of its socket by the code that the cancellation ends, or the peer's reaction to that (issue #5793)
    if (qore_socket_raise_pending_cancel("socket operation", xsink)) {
        return;
    }
    // NT_STRING values may be stored inline (SSO short strings), in which case there is no
    // QoreStringNode to dereference; QoreStringNodeValueHelper materializes a referenced node safely
    xsink->raiseException(
        err.getType() == NT_STRING
            ? QoreStringNodeValueHelper(err).getReferencedValue()
            : new QoreStringNode("ASYNC-IO-ERROR"),
        desc.getType() == NT_STRING
            ? QoreStringNodeValueHelper(desc).getReferencedValue()
            : new QoreStringNode("async socket operation failed"),
        arg.refSelf());
}

//! Raises QUIC-ERROR with the session ID as its argument: the socket has no such QUIC session
/** The argument tells it from the other errors with this code, which have none (see Socket::submitQuicStreamData())
*/
static void qore_socket_object_raise_no_quic_session(int64_t session_id, ExceptionSink* xsink) {
    xsink->raiseExceptionArg("QUIC-ERROR", QoreValue(static_cast<int64>(session_id)),
        "no QUIC session with id %lld on this socket", (long long)session_id);
}

static bool qore_socket_object_exec_exception_is(const QoreHashNode& ex, const char* err) {
    QoreValue ex_err = ex.getKeyValue("err");
    // a NT_STRING value may be an inline (SSO) short string with no QoreStringNode; the data
    // helper reads either representation without allocating
    return QoreStringDataHelper(ex_err) == err;
}

//! Raises SOCKET-CLOSED and returns -1 if the operation of a synchronous call was canceled before it reached its goal
/** A close of the socket by another thread cancels the operation that waits on the I/O thread, whose result has no
    exception; the call must not return as if it had sent, received or connected
*/
static int qore_socket_object_exec_check_canceled(const QoreHashNode* result, const SocketPollOperationBase* poller,
        const char* mname, ExceptionSink* xsink) {
    if (!result || !result->getKeyValue("canceled").getAsBool() || poller->goalReached()) {
        return 0;
    }
    qore_socket_raise_canceled(mname, xsink);
    return -1;
}

// The operation object of a synchronous call holds its socket's object with a weak reference: every read of the
// member (SocketPollOperationBase::getReferencedSocketObject(), in a step of the operation) is made while the
// controller holds the socket's object for the operation, and the call holds it as well, and an ordinary reference
// would cost a scan for recursive references when the member is set and again when the operation's object is deleted
static QoreHashNode* qore_socket_object_exec_poll_operation(QoreSocketObject* s, QoreObject* sock_obj,
        QoreObject* op_obj, int timeout_ms, const char* owner_name, ExceptionSink* xsink,
        QoreHashNode** ex_out = nullptr, const char* timeout_warn_op = nullptr) {
    SocketSyncPoll::assertNotOnIoThread("Socket", owner_name, xsink);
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

    std::string owner("QoreSocketObject::sync:");
    owner += owner_name;
    owner += ':';
    owner += s->getUniqueHash();

    std::string key("QoreSocketObject::sync:");
    key += owner_name;
    key += ':';
    key += s->getUniqueHash();
    // Several synchronous callers can delegate work for the same socket at the
    // same time; keep the cache key unique.  The controller runs every operation
    // on the I/O thread of its socket, whatever its key.
    key += ':';
    key += std::to_string(++qore_socket_object_sync_exec_seq);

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

    int64 start_us = (timeout_warn_op && timeout_ms >= 0) ? q_get_monotonic_us() : 0;
    ReferenceHolder<QoreHashNode> result(ctrl->exec(*ctl_obj, info.release(), false, xsink), xsink);
    if (*xsink || !result) {
        return nullptr;
    }

    QoreValue ex = result->getKeyValue("ex");
    if (ex.getType() == NT_HASH) {
        const QoreHashNode* exh = ex.get<const QoreHashNode>();
        if (timeout_warn_op && timeout_ms >= 0 && QoreStringDataHelper(exh->getKeyValue("err")) == "SOCKET-TIMEOUT") {
            int64 dt = q_get_monotonic_us() - start_us;
            my_socket_priv* priv = my_socket_priv::getPriv(*s);
            AutoLocker al(priv->m);
            if (priv->socket) {
                qore_socket_private::get(*priv->socket)->recordOperationWarning(timeout_warn_op, dt > 0 ? dt : 0);
            }
        }
        if (ex_out) {
            *ex_out = exh->hashRefSelf();
            return nullptr;
        }
        qore_socket_object_raise_poll_result_exception(exh, xsink);
        return nullptr;
    }
    return result.release();
}

class QoreSocketObjectReadinessPollOperation : public SocketPollOperationBase {
public:
    QoreSocketObjectReadinessPollOperation(ExceptionSink* xsink, QoreSocketObject* sock, unsigned direction,
            int events, const char* waiting_state, const char* ready_state)
            : sock(sock), direction(direction), events(events), waiting_state(waiting_state), ready_state(ready_state) {
        init(xsink, true);
    }

    DLLLOCAL void init(ExceptionSink* xsink, bool defer_init) {
        if (defer_init) {
            controller_deferred_tid = q_gettid();
            return;
        }

        my_socket_priv* priv = my_socket_priv::getPriv(*sock);
        AutoLocker al(priv->m);
        initLocked(xsink);
    }

    DLLLOCAL int initLocked(ExceptionSink* xsink) {
        my_socket_priv* priv = my_socket_priv::getPriv(*sock);
        assert(priv->m.trylock());
        if (initialized) {
            return 0;
        }
        if (priv->checkOpen(xsink)
                || priv->setNonBlockFromAsyncController(xsink, direction, controller_deferred_tid)) {
            return -1;
        }
        set_non_block = true;
        initialized = true;
        return 0;
    }

    DLLLOCAL virtual void deref(ExceptionSink* xsink) override {
        if (ROdereference()) {
            clearNonBlock();
            sock->deref(xsink);
            delete this;
        }
    }

    DLLLOCAL virtual bool goalReached() const override {
        return ready;
    }

    DLLLOCAL virtual void abort(ExceptionSink* xsink) override {
        clearNonBlock();
    }

    DLLLOCAL virtual QoreHashNode* continuePoll(ExceptionSink* xsink) override {
        if (!initialized) {
            my_socket_priv* priv = my_socket_priv::getPriv(*sock);
            AutoLocker al(priv->m);
            if (initLocked(xsink)) {
                return nullptr;
            }
        }

        if (!waiting) {
            waiting = true;
            return getSocketPollInfoHash(xsink, events);
        }

        my_socket_priv* priv = my_socket_priv::getPriv(*sock);
        AutoLocker al(priv->m);
        if (set_non_block) {
            priv->clearNonBlock(direction);
            set_non_block = false;
        }
        if (priv->checkOpen(xsink)) {
            return nullptr;
        }
        ready = true;
        return nullptr;
    }

    DLLLOCAL virtual QoreValue getOutput() const override {
        return ready;
    }

    DLLLOCAL virtual const char* getStateImpl() const override {
        return ready ? ready_state : waiting_state;
    }

    //! Releases the operation's claim on the socket when the controller completes the operation, however it ends
    /** Called on the I/O thread before the result is delivered: the code that gets the result can use the socket at
        once, although the operation object is released only later (its last references can be released on a callback
        worker).  The claim is otherwise released when the wait ends or the operation is aborted, but the controller
        ends a wait whose descriptor was closed or replaced without either.  abort() releases nothing else, so the
        claim can be released here whatever the order.
    */
    DLLLOCAL virtual bool handleCompletion(bool canceled, const QoreHashNode* ex_hash, ExceptionSink* xsink) override {
        clearNonBlock();
        return false;
    }

private:
    DLLLOCAL void clearNonBlock() {
        if (set_non_block) {
            my_socket_priv* priv = my_socket_priv::getPriv(*sock);
            AutoLocker al(priv->m);
            priv->clearNonBlock(direction);
            set_non_block = false;
        }
    }

    QoreSocketObject* sock;
    unsigned direction;
    int events;
    const char* waiting_state;
    const char* ready_state;
    bool waiting = false;
    bool ready = false;
    bool set_non_block = false;
    bool initialized = false;
    int controller_deferred_tid = -1;
};

class QoreSocketObjectIdleDataPollOperation : public SocketPollOperationBase {
public:
    QoreSocketObjectIdleDataPollOperation(ExceptionSink* xsink, QoreSocketObject* sock) : sock(sock) {
        init(xsink, true);
    }

    DLLLOCAL void init(ExceptionSink* xsink, bool defer_init) {
        if (defer_init) {
            controller_deferred_tid = q_gettid();
            return;
        }

        my_socket_priv* priv = my_socket_priv::getPriv(*sock);
        AutoLocker al(priv->m);
        initLocked(xsink);
    }

    DLLLOCAL int initLocked(ExceptionSink* xsink) {
        my_socket_priv* priv = my_socket_priv::getPriv(*sock);
        assert(priv->m.trylock());
        if (initialized) {
            return 0;
        }
        if (priv->setNonBlockFromAsyncController(xsink, NB_RECV, controller_deferred_tid)) {
            return -1;
        }
        set_non_block = true;
        initialized = true;
        return 0;
    }

    DLLLOCAL virtual void deref(ExceptionSink* xsink) override {
        if (ROdereference()) {
            clearNonBlock();
            sock->deref(xsink);
            delete this;
        }
    }

    DLLLOCAL virtual bool goalReached() const override {
        return done;
    }

    DLLLOCAL virtual void abort(ExceptionSink*) override {
        done = true;
        result = -1;
    }

    DLLLOCAL virtual QoreHashNode* continuePoll(ExceptionSink* xsink) override {
        if (done) {
            return nullptr;
        }

        if (!initialized) {
            my_socket_priv* priv = my_socket_priv::getPriv(*sock);
            AutoLocker al(priv->m);
            if (initLocked(xsink)) {
                done = true;
                result = -1;
                return nullptr;
            }
        }

        my_socket_priv* priv = my_socket_priv::getPriv(*sock);
        AutoLocker al(priv->m);
        result = qore_socket_object_private(sock).checkIdleDataForAsyncPollLocked(xsink);
        done = true;
        // the check is done: its claim on the socket is released before the controller delivers its result, so the
        // caller can use the socket as soon as it has the result, while the operation object is released later
        if (set_non_block) {
            priv->clearNonBlock(NB_RECV);
            set_non_block = false;
        }
        return nullptr;
    }

    DLLLOCAL virtual QoreValue getOutput() const override {
        return result;
    }

    DLLLOCAL virtual const char* getStateImpl() const override {
        return done ? "idle-data-checked" : "checking-idle-data";
    }

private:
    DLLLOCAL void clearNonBlock() {
        if (set_non_block) {
            my_socket_priv* priv = my_socket_priv::getPriv(*sock);
            AutoLocker al(priv->m);
            priv->clearNonBlock(NB_RECV);
            set_non_block = false;
        }
    }

    QoreSocketObject* sock;
    int result = 0;
    bool done = false;
    bool set_non_block = false;
    bool initialized = false;
    int controller_deferred_tid = -1;
};

static std::shared_ptr<QuicSession> qore_socket_object_get_quic_session(const QoreSocketObject* s,
        int64_t session_id);
static std::shared_ptr<QuicSession> qore_socket_object_get_first_quic_session(const QoreSocketObject* s);

class QoreSocketObjectStreamDrainPollOperation : public SocketPollOperationBase {
public:
    DLLLOCAL QoreSocketObjectStreamDrainPollOperation(Http2SessionPtr h2, int64_t stream_id)
            : h2(std::move(h2)), stream_id(stream_id) {
    }

    DLLLOCAL QoreSocketObjectStreamDrainPollOperation(std::shared_ptr<QuicSession> quic, int64_t stream_id)
            : quic(std::move(quic)), stream_id(stream_id) {
    }

    DLLLOCAL QoreSocketObjectStreamDrainPollOperation(QoreSocketObject* sock, int32_t stream_id, bool http2)
            : sock(sock), stream_id(stream_id), use_h2_session(http2) {
        assert(http2);
        sock->ref();
    }

    DLLLOCAL QoreSocketObjectStreamDrainPollOperation(QoreSocketObject* sock, int64_t stream_id)
            : sock(sock), stream_id(stream_id), use_first_quic_session(true) {
        sock->ref();
    }

    DLLLOCAL QoreSocketObjectStreamDrainPollOperation(QoreSocketObject* sock, int64_t session_id,
            int64_t stream_id)
            : sock(sock), stream_id(stream_id), quic_session_id(session_id) {
        sock->ref();
    }

    //! Waits until the stream has no data buffered to be sent, instead of until its buffer is under the threshold
    DLLLOCAL void setFlush() {
        flush = true;
    }

    DLLLOCAL ~QoreSocketObjectStreamDrainPollOperation() override {
        ExceptionSink xsink;
        cleanup(&xsink);
        if (xsink) {
            xsink.clear();
        }
        if (sock) {
            sock->deref(&xsink);
            if (xsink) {
                xsink.clear();
            }
        }
    }

    DLLLOCAL virtual bool goalReached() const override {
        return done;
    }

    DLLLOCAL virtual void abort(ExceptionSink* xsink) override {
        output = -1;
        done = true;
        cleanup(xsink);
    }

    DLLLOCAL virtual QoreHashNode* continuePoll(ExceptionSink* xsink) override {
        if (done) {
            return nullptr;
        }

        int rc = checkDrain(xsink);
        if (rc != 1) {
            output = rc;
            done = true;
            cleanup(xsink);
            return nullptr;
        }

        if (!registered && registerWaiter(xsink)) {
            output = -1;
            done = true;
            cleanup(xsink);
            return nullptr;
        }

        rc = checkDrain(xsink);
        if (rc != 1) {
            output = rc;
            done = true;
            cleanup(xsink);
            return nullptr;
        }

        if (!wake_requested) {
            wake_requested = true;
            wakeIoThread(xsink);
            if (*xsink) {
                output = -1;
                done = true;
                cleanup(xsink);
                return nullptr;
            }
        }

        return getSocketPollInfoHash(xsink, SOCK_POLLIN);
    }

    DLLLOCAL virtual QoreValue getOutput() const override {
        return output;
    }

    DLLLOCAL virtual const char* getStateImpl() const override {
        return done ? "stream-drained" : "waiting-stream-drain";
    }

private:
    DLLLOCAL bool ensureSession(ExceptionSink* xsink) {
        if (h2 || quic) {
            return true;
        }
        assert(sock);
        if (use_h2_session) {
            h2 = qore_socket_object_get_h2_session(sock);
            if (!h2) {
                xsink->raiseException("HTTP2-ERROR", "no HTTP/2 session active");
                return false;
            }
            return true;
        }
        quic = use_first_quic_session
            ? qore_socket_object_get_first_quic_session(sock)
            : qore_socket_object_get_quic_session(sock, quic_session_id);
        if (!quic) {
            if (use_first_quic_session) {
                xsink->raiseException("QUIC-ERROR", "no active QUIC session on this socket");
            } else {
                qore_socket_object_raise_no_quic_session(quic_session_id, xsink);
            }
            return false;
        }
        return true;
    }

    DLLLOCAL int checkDrain(ExceptionSink* xsink) {
        if (!ensureSession(xsink)) {
            return -1;
        }
        if (flush) {
            return h2
                ? h2->streamSendFlushed(static_cast<int32_t>(stream_id))
                : quic->streamSendFlushed(stream_id);
        }
        return h2
            ? h2->waitForStreamDrain(static_cast<int32_t>(stream_id), 0)
            : quic->waitForStreamDrain(stream_id, 0);
    }

    DLLLOCAL int registerWaiter(ExceptionSink* xsink) {
        if (!ensureSession(xsink)) {
            return -1;
        }
        if (quic) {
            quic->registerStreamDrainWaiter(sock->getIoIdentityHash());
            registered = true;
            return 0;
        }
        ReferenceHolder<QoreObject> obj(getReferencedSocketObject(xsink), xsink);
        if (*xsink) {
            return -1;
        }
        h2->registerStreamDrainWaiter(*obj, xsink);
        if (*xsink) {
            return -1;
        }
        waiter_sock_obj = obj.release();
        registered = true;
        return 0;
    }

    DLLLOCAL void cleanup(ExceptionSink* xsink) {
        if (registered) {
            if (quic) {
                quic->unregisterStreamDrainWaiter(sock->getIoIdentityHash());
            } else {
                h2->unregisterStreamDrainWaiter(waiter_sock_obj, xsink);
            }
            registered = false;
        }
        if (waiter_sock_obj) {
            waiter_sock_obj->deref(xsink);
            waiter_sock_obj = nullptr;
        }
    }

    QoreSocketObject* sock = nullptr;
    Http2SessionPtr h2;
    std::shared_ptr<QuicSession> quic;
    QoreObject* waiter_sock_obj = nullptr;
    int64_t stream_id;
    int64_t quic_session_id = 0;
    int output = -1;
    bool done = false;
    bool registered = false;
    bool wake_requested = false;
    bool use_h2_session = false;
    bool use_first_quic_session = false;
    //! true: wait until the stream has no data buffered to be sent (see setFlush())
    bool flush = false;
};

bool QoreSocketObjectQuicStreamDataPollOperation::ensureSession(ExceptionSink* xsink) {
    if (session) {
        return true;
    }
    session = qore_socket_object_get_quic_session(sock, session_id);
    if (!session) {
        done = true;
        xsink->raiseException("QUIC-ERROR", "no QUIC session with id %lld on this socket",
            (long long)session_id);
        return false;
    }
    return true;
}

QoreHashNode* QoreSocketObjectQuicStreamDataPollOperation::continuePoll(ExceptionSink* xsink) {
    if (done) {
        return nullptr;
    }

    int rc = checkData(xsink);
    if (rc != 1) {
        cleanup();
        return nullptr;
    }

    if (!registered && registerWaiter(xsink)) {
        done = true;
        cleanup();
        return nullptr;
    }

    rc = checkData(xsink);
    if (rc != 1) {
        cleanup();
        return nullptr;
    }

    if (!wake_requested) {
        wake_requested = true;
        // the session's poll operation sends the credit for the data that was taken before: a client that has used
        // up its window sends nothing until then; woken by the socket, not with wakeIoThread(), which does
        // nothing if this operation runs in another one
        qore_http_stream_wake_socket(sock->getIoIdentityHash());
    }

    return getSocketPollInfoHash(xsink, SOCK_POLLIN);
}

int QoreSocketObjectQuicStreamDataPollOperation::checkData(ExceptionSink* xsink) {
    if (!ensureSession(xsink)) {
        return -1;
    }
    // on a server, the data that arrived is read first whoever closed the session, and checkEnd() tells who did: the
    // result does not depend on whether the read runs before or after the session is marked closed (qore#9817)
    if (!session->isServer() && session->isLocallyClosed()) {
        done = true;
        raiseSessionClosed(xsink);
        return -1;
    }

    // a connection that the peer closed, that failed or whose idle timeout expired gets no more data, and its close
    // closes no stream (ngtcp2 calls no stream close callback for it), so a body that is not complete never will be;
    // tested before the data is taken, so that all data that arrived before the close is returned first.  The thread
    // that drives the session wakes the readers when it sees the close (QuicSession::reportCloseIfNew())
    // a session that is only marked closed is tested as a safeguard: whatever marks a server's session closed ends its
    // streams or makes isClosed() true as well (qore#9817)
    const bool closed = session->isMarkedClosed() || session->isClosed();
    bool complete = false;
    bool credit_due;
    QoreValue chunk = session->takeStreamData(stream_id, complete, &credit_due);
    if (credit_due) {
        // the credit granted is sent by the session's poll operation, which the wake-up runs again
        qore_http_stream_wake_socket(sock->getIoIdentityHash());
    }
    if (chunk.getType() == NT_BINARY) {
        qore_poll_output_set(this, data, chunk.take<BinaryNode>());
        done = true;
        return 0;
    }
    if (complete) {
        done = true;
        return checkEnd(xsink);
    }
    if (closed) {
        done = true;
        // the body of a request ends as when its stream is closed; an extended CONNECT tunnel, whose data has no end
        // of its own, ends without an error
        if (session->isServer()) {
            return checkEnd(xsink);
        }
        raiseSessionClosed(xsink);
        return -1;
    }
    return 1;
}

int QoreSocketObjectQuicStreamDataPollOperation::checkEnd(ExceptionSink* xsink) {
    // a body that exceeded the maximum size ends with an error after its buffered bytes, so it can never be
    // taken for a complete body
    if (session->isStreamBodyTooLarge(stream_id)) {
        xsink->raiseException("HTTP-BODY-TOO-LARGE", "HTTP/3 request body on stream %lld exceeds the "
            "maximum request body size", (long long)stream_id);
        return -1;
    }
    // a body that ended before the client's FIN ends with an error, so it can never be taken for a
    // complete body
    const char* ended_by;
    if (const char* reason = session->getStreamBodyIncompleteReason(stream_id, ended_by)) {
        raiseIncomplete(ended_by, reason, xsink);
        return -1;
    }
    return 0;
}

void QoreSocketObjectQuicStreamDataPollOperation::raiseIncomplete(const char* ended_by, const char* reason,
        ExceptionSink* xsink) {
    // the argument tells an error of the client from a server that stops
    ReferenceHolder<QoreHashNode> arg(xsink);
    if (ended_by) {
        arg = new QoreHashNode(autoTypeInfo);
        arg->setKeyValue("ended_by", new QoreStringNode(ended_by), xsink);
    }
    xsink->raiseExceptionArg("HTTP-BODY-INCOMPLETE", arg.release(), "HTTP/3 request body on stream %lld ended before "
        "the client sent FIN: %s", (long long)stream_id, reason);
}

BinaryNode* QoreSocketObjectQuicStreamDataPollOperation::takeOutput(ExceptionSink* xsink) {
    // no other thread uses the operation any more
    if (aborted && checkData(xsink) == 1) {
        // the stream is still open, and nothing more arrives on the closed socket
        if (!session->isServer()) {
            raiseSessionClosed(xsink);
        } else {
            // the data of an extended CONNECT tunnel has no end of its own: its read ends without an error
            const char* ended_by;
            if (session->getStreamBodyIncompleteReason(stream_id, ended_by)) {
                raiseIncomplete("server", "the server closed its socket", xsink);
            }
        }
    }
    return *xsink ? nullptr : data.release();
}

void QoreSocketObjectQuicStreamDataPollOperation::raiseSessionClosed(ExceptionSink* xsink) {
    xsink->raiseException("QUIC-ERROR", "QUIC session closed during stream read (session %lld, stream %lld)",
        (long long)session_id, (long long)stream_id);
}

class QoreSocketObjectQuicDatagramPollOperation : public SocketPollOperationBase {
public:
    DLLLOCAL QoreSocketObjectQuicDatagramPollOperation(QoreSocketObject* sock, int64_t session_id,
            int64_t stream_id)
            : sock(sock), session_id(session_id), stream_id(stream_id) {
        sock->ref();
    }

    DLLLOCAL ~QoreSocketObjectQuicDatagramPollOperation() override {
        cleanup();
        ExceptionSink xsink;
        sock->deref(&xsink);
        if (xsink) {
            xsink.clear();
        }
    }

    DLLLOCAL virtual bool goalReached() const override {
        return done;
    }

    DLLLOCAL virtual void abort(ExceptionSink*) override {
        done = true;
        data.discard();
        cleanup();
    }

    DLLLOCAL virtual QoreHashNode* continuePoll(ExceptionSink* xsink) override {
        if (done) {
            return nullptr;
        }

        int rc = checkData(xsink);
        if (rc != 1) {
            cleanup();
            return nullptr;
        }

        if (!registered && registerWaiter(xsink)) {
            done = true;
            cleanup();
            return nullptr;
        }

        rc = checkData(xsink);
        if (rc != 1) {
            cleanup();
            return nullptr;
        }

        if (!wake_requested) {
            wake_requested = true;
            wakeIoThread(xsink);
            if (*xsink) {
                done = true;
                cleanup();
                return nullptr;
            }
        }

        return getSocketPollInfoHash(xsink, SOCK_POLLIN);
    }

    DLLLOCAL virtual QoreValue getOutput() const override {
        return data ? data->refSelf() : QoreValue();
    }

    DLLLOCAL virtual const char* getStateImpl() const override {
        return done ? "quic-datagram-read" : "waiting-quic-datagram";
    }

    DLLLOCAL QoreValue takeOutput() {
        return data ? QoreValue(data.release()) : QoreValue();
    }

private:
    DLLLOCAL bool ensureSession(ExceptionSink* xsink) {
        if (session) {
            return true;
        }
        session = qore_socket_object_get_quic_session(sock, session_id);
        if (!session) {
            done = true;
            xsink->raiseException("QUIC-ERROR", "no QUIC session with id %lld on this socket",
                (long long)session_id);
            return false;
        }
        return true;
    }

    DLLLOCAL int checkData(ExceptionSink* xsink) {
        if (!ensureSession(xsink)) {
            return -1;
        }
        // a closed connection gets no more datagrams (QuicSession::endDatagrams() wakes the readers), and neither does
        // a stream that has ended; tested first, so that the datagrams that arrived before the end are taken
        const bool ended = session->isMarkedClosed() || session->isClosed() || session->datagramsEnded(stream_id);
        BinaryNode* chunk = session->takeDatagram(stream_id, xsink);
        if (*xsink) {
            done = true;
            return -1;
        }
        if (chunk) {
            data = chunk;
            done = true;
            return 0;
        }
        if (ended) {
            done = true;
            return 0;
        }
        return 1;
    }

    DLLLOCAL int registerWaiter(ExceptionSink* xsink) {
        if (!ensureSession(xsink)) {
            return -1;
        }
        session->registerDatagramWaiter(sock->getIoIdentityHash());
        registered = true;
        return 0;
    }

    DLLLOCAL void cleanup() {
        if (registered) {
            session->unregisterDatagramWaiter(sock->getIoIdentityHash());
            registered = false;
        }
    }

    QoreSocketObject* sock;
    std::shared_ptr<QuicSession> session;
    SimpleRefHolder<BinaryNode> data;
    int64_t session_id;
    int64_t stream_id;
    bool done = false;
    bool registered = false;
    bool wake_requested = false;
};

class QoreSocketObjectQuicConnectStreamDataPollOperation : public SocketPollOperationBase {
public:
    DLLLOCAL QoreSocketObjectQuicConnectStreamDataPollOperation(QoreSocketObject* sock, int64_t session_id,
            int64_t stream_id)
            : sock(sock), session_id(session_id), stream_id(stream_id) {
        sock->ref();
    }

    DLLLOCAL ~QoreSocketObjectQuicConnectStreamDataPollOperation() override {
        ExceptionSink xsink;
        sock->deref(&xsink);
        if (xsink) {
            xsink.clear();
        }
    }

    DLLLOCAL virtual bool goalReached() const override {
        return done;
    }

    DLLLOCAL virtual void abort(ExceptionSink*) override {
        done = true;
        data.discard();
    }

    DLLLOCAL virtual QoreHashNode* continuePoll(ExceptionSink* xsink) override {
        if (done) {
            return nullptr;
        }

        std::shared_ptr<QuicSession> session = qore_socket_object_get_quic_session(sock, session_id);
        if (!session) {
            xsink->raiseException("QUIC-ERROR", "no QUIC session with id %lld on this socket",
                (long long)session_id);
            done = true;
            return nullptr;
        }

        bool credit_due;
        QoreValue rv = session->readConnectStreamData(stream_id, xsink, &credit_due);
        if (credit_due) {
            // the credit granted is sent by the session's poll operation, which the wake-up runs again (issue #5821)
            qore_http_stream_wake_socket(sock->getIoIdentityHash());
        }
        if (*xsink) {
            done = true;
            return nullptr;
        }
        if (rv.getType() == NT_BINARY) {
            data = rv.take<BinaryNode>();
        } else if (!rv.isNothing()) {
            std::string type = rv.getFullTypeName();
            rv.discard(xsink);
            if (!*xsink) {
                xsink->raiseException("QUIC-ERROR", "unexpected %s value reading QUIC CONNECT stream data",
                    type.c_str());
            }
        }
        done = true;
        return nullptr;
    }

    DLLLOCAL virtual QoreValue getOutput() const override {
        return data ? data->refSelf() : QoreValue();
    }

    DLLLOCAL virtual const char* getStateImpl() const override {
        return done ? "quic-connect-stream-data-read" : "reading-quic-connect-stream-data";
    }

    DLLLOCAL QoreValue takeOutput() {
        return data ? QoreValue(data.release()) : QoreValue();
    }

private:
    QoreSocketObject* sock;
    SimpleRefHolder<BinaryNode> data;
    int64_t session_id;
    int64_t stream_id;
    bool done = false;
};

class QoreSocketObjectQuicFlushPollOperation : public SocketPollOperationBase {
public:
    DLLLOCAL QoreSocketObjectQuicFlushPollOperation(QoreSocketObject* sock, int64_t session_id)
            : sock(sock), session_id(session_id) {
        sock->ref();
    }

    DLLLOCAL ~QoreSocketObjectQuicFlushPollOperation() override {
        ExceptionSink xsink;
        sock->deref(&xsink);
        if (xsink) {
            xsink.clear();
        }
    }

    DLLLOCAL virtual bool goalReached() const override {
        return done;
    }

    DLLLOCAL virtual void abort(ExceptionSink*) override {
        done = true;
    }

    DLLLOCAL virtual QoreHashNode* continuePoll(ExceptionSink* xsink) override {
        if (done) {
            return nullptr;
        }

        std::shared_ptr<QuicSession> session = qore_socket_object_get_quic_session(sock, session_id);
        if (!session) {
            xsink->raiseException("QUIC-ERROR", "no QUIC session with id %lld on this socket",
                static_cast<long long>(session_id));
            done = true;
            return nullptr;
        }
        if (session->isClosed()) {
            done = true;
            return nullptr;
        }

#ifdef DEBUG
        // a test can hold a stream's data until this flush, which writes it then (on the I/O thread of the socket)
        qore_dbg_quic_flush_releases_held(session_id);
#endif
        // the datagrams that earlier sends of the session did not send come first (qore#7414)
        QuicPacketBatch pkt_batch;
        auto tw = session->processTimerAndWrite(pkt_batch, xsink);
        if (tw.error || *xsink) {
            done = true;
            return nullptr;
        }

        if (!pkt_batch.empty()) {
            struct sockaddr_storage peer_addr;
            socklen_t peer_addrlen;
            session->getRemoteAddrCopy(peer_addr, peer_addrlen);

            struct sockaddr_storage local_addr;
            socklen_t local_addrlen;
            session->getLocalAddrCopy(local_addr, local_addrlen);

            my_socket_priv* priv = my_socket_priv::getPriv(*sock);
            int fd = qore_socket_ops(priv->socket).getDescriptor();
            // the datagrams not sent are kept by the session and sent when they can be, by this operation or by
            // whichever writes next for the session: ngtcp2 counts them as sent (qore#7414)
#ifdef DEBUG
            // a test can fail the sends of this operation alone
            QuicTestFlushSending flush_sending;
#endif
            QuicSendResult rc = session->sendPackets(fd, pkt_batch,
                reinterpret_cast<const struct sockaddr*>(&peer_addr), peer_addrlen,
                reinterpret_cast<const struct sockaddr*>(&local_addr), local_addrlen);
            switch (rc) {
                case QuicSendResult::Sent:
                    break;
                case QuicSendResult::WaitWritable:
                    return getSocketPollInfoHash(xsink, SOCK_POLLOUT);
                case QuicSendResult::Backoff: {
                    // no event reports when the datagrams can be sent, and a UDP socket is writable all the while:
                    // the operation waits for no event, only for the time to send them again
                    ReferenceHolder<QoreHashNode> poll_info(getSocketPollInfoHash(xsink, 0), xsink);
                    if (poll_info) {
                        poll_info->setKeyValue("poll_timeout_ms",
                            qore_quic_poll_timeout_ms(session->getSendRetryAt(), QuicSession::timestamp()), xsink);
                    }
                    return poll_info.release();
                }
                case QuicSendResult::Error:
                    xsink->raiseErrnoException("QUIC-SEND-ERROR", errno, "sendto/sendmmsg() failed");
                    break;
            }
        }

        done = true;
        return nullptr;
    }

    DLLLOCAL virtual const char* getStateImpl() const override {
        return done ? "quic-pending-data-flushed" : "flushing-quic-pending-data";
    }

private:
    QoreSocketObject* sock;
    int64_t session_id;
    bool done = false;
};

//! Returns a certificate in DER format, or nullptr if there is none or it cannot be encoded (qore#9702)
static BinaryNode* qore_x509_get_der(X509* cert) {
    int len = cert ? i2d_X509(cert, nullptr) : 0;
    if (len <= 0) {
        return nullptr;
    }
    std::vector<unsigned char> der(static_cast<size_t>(len));
    unsigned char* p = der.data();
    if (i2d_X509(cert, &p) != len) {
        return nullptr;
    }
    SimpleRefHolder<BinaryNode> rv(new BinaryNode);
    rv->append(der.data(), der.size());
    return rv.release();
}

class QoreSocketObjectQuicQueryPollOperation : public SocketPollOperationBase {
public:
    enum class Action {
        FirstSessionId,
        GoawayState,
        GoawayReceived,
        PeerCertificate,
        //! the peer's certificate in DER format (qore#9702)
        PeerCertificateDer,
        //! the result of the verification of the peer's certificate (qore#9702)
        VerifyPeerCertificate,
        CipherName,
        CipherVersion,
        StreamTrailers,
        MaxDatagramSize,
        DatagramSupported,
        FirstSessionStreamAcked,
        StreamAcked,
        StreamBuffered,
        SetInputStreamSendBound,
        CheckStreamSendRate,
        //! an exporter value of the session's TLS connection (qore#9152)
        TlsExporter,
        //! the number of actions, not an action: every action is declared before it (see actionName() and
        //! dbgQuicQueryAbortValues())
        Count,
    };

    //! returns the name of an action, for the tests of the actions; nullptr for Action::Count, which is not an action
    static constexpr const char* actionNameOf(Action action) {
        switch (action) {
            case Action::FirstSessionId: return "FirstSessionId";
            case Action::GoawayState: return "GoawayState";
            case Action::GoawayReceived: return "GoawayReceived";
            case Action::PeerCertificate: return "PeerCertificate";
            case Action::PeerCertificateDer: return "PeerCertificateDer";
            case Action::VerifyPeerCertificate: return "VerifyPeerCertificate";
            case Action::CipherName: return "CipherName";
            case Action::CipherVersion: return "CipherVersion";
            case Action::StreamTrailers: return "StreamTrailers";
            case Action::MaxDatagramSize: return "MaxDatagramSize";
            case Action::DatagramSupported: return "DatagramSupported";
            case Action::FirstSessionStreamAcked: return "FirstSessionStreamAcked";
            case Action::StreamAcked: return "StreamAcked";
            case Action::StreamBuffered: return "StreamBuffered";
            case Action::SetInputStreamSendBound: return "SetInputStreamSendBound";
            case Action::CheckStreamSendRate: return "CheckStreamSendRate";
            case Action::TlsExporter: return "TlsExporter";
            case Action::Count: break;
        }
        return nullptr;
    }

    //! true if every action has a name
    static constexpr bool everyActionNamed() {
        for (size_t i = 0; i < static_cast<size_t>(Action::Count); ++i) {
            if (!actionNameOf(static_cast<Action>(i))) {
                return false;
            }
        }
        return true;
    }

#ifdef DEBUG
    //! returns the name of the action, for the tests of the actions
    DLLLOCAL static const char* actionName(Action action) {
        assert(action < Action::Count);
        return actionNameOf(action);
    }
#endif

    //! Sets the bounds that the SetInputStreamSendBound action applies (qore#7280)
    DLLLOCAL void setSendBound(int64_t n_min_rate, int64_t n_window_ms, int64_t n_stall_ms) {
        min_rate = n_min_rate;
        window_ms = n_window_ms;
        stall_ms = n_stall_ms;
    }

    //! Sets the arguments of the TlsExporter action (qore#9152)
    DLLLOCAL void setExporterArgs(QoreTlsExporterArgs&& args) {
        exporter_args = std::move(args);
    }

    //! Sets the arguments of the CheckStreamSendRate action (qore#7280)
    DLLLOCAL void setSendRateCheck(bool n_waiting, int64_t n_min_rate, int64_t n_window_ms) {
        waiting = n_waiting;
        min_rate = n_min_rate;
        window_ms = n_window_ms;
    }

    DLLLOCAL QoreSocketObjectQuicQueryPollOperation(QoreSocketObject* sock, Action action,
            int64_t session_id = 0, int64_t stream_id = 0)
            : sock(sock), action(action), session_id(session_id), stream_id(stream_id) {
        sock->ref();
    }

    DLLLOCAL ~QoreSocketObjectQuicQueryPollOperation() override {
        ExceptionSink xsink;
        output.discard(&xsink);
        if (xsink) {
            xsink.clear();
        }
        sock->deref(&xsink);
        if (xsink) {
            xsink.clear();
        }
    }

    DLLLOCAL virtual bool goalReached() const override {
        return done;
    }

    DLLLOCAL virtual void abort(ExceptionSink* xsink) override {
        output.discard(xsink);
        output = defaultValue();
        done = true;
    }

    DLLLOCAL virtual QoreHashNode* continuePoll(ExceptionSink* xsink) override {
        if (done) {
            return nullptr;
        }

        switch (action) {
            case Action::FirstSessionId:
                setFirstSessionId(xsink);
                break;

            case Action::GoawayState:
                setGoawayState(xsink);
                break;

            case Action::GoawayReceived:
                setGoawayReceived();
                break;

            case Action::PeerCertificate:
                setPeerCertificate(xsink);
                break;

            case Action::PeerCertificateDer:
                setPeerCertificateDer(xsink);
                break;

            case Action::VerifyPeerCertificate:
                setVerifyPeerCertificate(xsink);
                break;

            case Action::CipherName:
                setCipherName(xsink);
                break;

            case Action::CipherVersion:
                setCipherVersion(xsink);
                break;

            case Action::StreamTrailers:
                setStreamTrailers();
                break;

            case Action::MaxDatagramSize:
                setMaxDatagramSize(xsink);
                break;

            case Action::DatagramSupported:
                setDatagramSupported(xsink);
                break;

            case Action::FirstSessionStreamAcked:
                setFirstSessionStreamAcked();
                break;

            case Action::StreamAcked:
                setStreamAcked();
                break;

            case Action::StreamBuffered:
                setStreamBuffered();
                break;

            case Action::SetInputStreamSendBound: {
                std::shared_ptr<QuicSession> session = qore_socket_object_get_quic_session(sock, session_id);
                if (session) {
                    session->setInputStreamSendBound(min_rate, window_ms, stall_ms);
                }
                output = (bool)session;
                break;
            }

            // bit 0: the send must end for the rate; bit 1: this check found the connection below the rate; -1: no
            // session
            case Action::CheckStreamSendRate: {
                std::shared_ptr<QuicSession> session = qore_socket_object_get_quic_session(sock, session_id);
                if (!session) {
                    output = -1;
                    break;
                }
                bool verdict;
                bool ended = session->checkStreamSendRate(stream_id, waiting, min_rate, window_ms, verdict);
                output = (ended ? 1 : 0) | (verdict ? 2 : 0);
                break;
            }

            case Action::TlsExporter:
                setTlsExporter(xsink);
                break;

            // not an action
            case Action::Count:
                assert(false);
                break;
        }

        if (*xsink) {
            output.discard(xsink);
            output = defaultValue();
        }
        done = true;
        return nullptr;
    }

    DLLLOCAL virtual QoreValue getOutput() const override {
        return output.refSelf();
    }

    DLLLOCAL virtual const char* getStateImpl() const override {
        return done ? "quic-query-done" : "querying-quic-session";
    }

private:
    //! the bounds that SetInputStreamSendBound applies, and the arguments of CheckStreamSendRate
    int64_t min_rate = 0;
    int64_t window_ms = 0;
    int64_t stall_ms = 0;
    bool waiting = false;
    //! the arguments of the TlsExporter action
    QoreTlsExporterArgs exporter_args;

    DLLLOCAL QoreValue defaultValue() const {
        switch (action) {
            case Action::FirstSessionId:
            case Action::MaxDatagramSize:
                return 0;
            // as when there is no session: -1 (qore#8375)
            case Action::FirstSessionStreamAcked:
            case Action::StreamAcked:
            case Action::StreamBuffered:
            case Action::CheckStreamSendRate:
            case Action::VerifyPeerCertificate:
                return -1;
            case Action::GoawayReceived:
            case Action::DatagramSupported:
            case Action::SetInputStreamSendBound:
                return false;
            case Action::GoawayState:
            case Action::PeerCertificate:
            case Action::PeerCertificateDer:
            case Action::CipherName:
            case Action::CipherVersion:
            case Action::StreamTrailers:
            case Action::TlsExporter:
                return QoreValue();
            // not an action
            case Action::Count:
                assert(false);
                break;
        }
        return QoreValue();
    }

    DLLLOCAL std::shared_ptr<QuicSession> getSession(ExceptionSink* xsink, const char* err,
            const char* desc) const {
        std::shared_ptr<QuicSession> session = qore_socket_object_get_quic_session(sock, session_id);
        if (!session) {
            xsink->raiseException(err, desc, (long long)session_id);
        }
        return session;
    }

    DLLLOCAL void setFirstSessionStreamAcked() {
        std::shared_ptr<QuicSession> session = qore_socket_object_get_first_quic_session(sock);
        output = session ? session->streamAckedBytes(stream_id) : static_cast<int64_t>(-1);
    }

    DLLLOCAL void setStreamAcked() {
        std::shared_ptr<QuicSession> session = qore_socket_object_get_quic_session(sock, session_id);
        output = session ? session->streamAckedBytes(stream_id) : static_cast<int64_t>(-1);
    }

    DLLLOCAL void setStreamBuffered() {
        std::shared_ptr<QuicSession> session = qore_socket_object_get_quic_session(sock, session_id);
        output = session ? session->streamBufferedBytes(stream_id) : static_cast<int64_t>(-1);
    }

    DLLLOCAL void setFirstSessionId(ExceptionSink* xsink) {
        my_socket_priv* priv = my_socket_priv::getPriv(*sock);
        AutoLocker al(priv->m);
        qore_socket_private* sp = qore_socket_private::get(*priv->socket);
        output = sp->getFirstQuicSessionId(xsink);
    }

    DLLLOCAL void setGoawayState(ExceptionSink* xsink) {
        std::shared_ptr<QuicSession> session = getSession(xsink, "QUIC-SESSION-ERROR",
            "session %lld not found");
        if (*xsink) {
            return;
        }
        ReferenceHolder<QoreHashNode> h(new QoreHashNode(hashdeclQuicGoawayStateInfo, xsink), xsink);
        if (*xsink) {
            return;
        }
        h->setKeyValue("goaway_sent", session->isGoawaySent(), xsink);
        h->setKeyValue("goaway_received", session->isGoawayReceived(), xsink);
        h->setKeyValue("goaway_max_stream_id", session->getGoawayMaxStreamId(), xsink);
        if (!*xsink) {
            output = h.release();
        }
    }

    DLLLOCAL void setGoawayReceived() {
        std::shared_ptr<QuicSession> session = qore_socket_object_get_quic_session(sock, session_id);
        output = session ? session->isGoawayReceived() : false;
    }

    DLLLOCAL void setPeerCertificate(ExceptionSink* xsink) {
        std::shared_ptr<QuicSession> session = getSession(xsink, "QUIC-SESSION-ERROR",
            "no QUIC session with id %lld on this socket");
        if (*xsink) {
            return;
        }
        X509* cert = session->getPeerCertificate();
        if (cert) {
            output = new QoreObject(QC_SSLCERTIFICATE, getProgram(), new QoreSSLCertificate(cert));
        }
    }

    DLLLOCAL void setPeerCertificateDer(ExceptionSink* xsink) {
        std::shared_ptr<QuicSession> session = getSession(xsink, "QUIC-SESSION-ERROR",
            "no QUIC session with id %lld on this socket");
        if (*xsink) {
            return;
        }
        std::unique_ptr<X509, decltype(&X509_free)> cert(session->getPeerCertificate(), &X509_free);
        if (BinaryNode* der = qore_x509_get_der(cert.get())) {
            output = der;
        }
    }

    DLLLOCAL void setVerifyPeerCertificate(ExceptionSink* xsink) {
        std::shared_ptr<QuicSession> session = getSession(xsink, "QUIC-SESSION-ERROR",
            "no QUIC session with id %lld on this socket");
        if (*xsink) {
            return;
        }
        output = static_cast<int64>(session->verifyPeerCertificate());
    }

    DLLLOCAL void setCipherName(ExceptionSink* xsink) {
        std::shared_ptr<QuicSession> session = getSession(xsink, "QUIC-SESSION-ERROR",
            "no QUIC session with id %lld on this socket");
        if (*xsink) {
            return;
        }
        setStringValue(session->getCipherName());
    }

    DLLLOCAL void setCipherVersion(ExceptionSink* xsink) {
        std::shared_ptr<QuicSession> session = getSession(xsink, "QUIC-SESSION-ERROR",
            "no QUIC session with id %lld on this socket");
        if (*xsink) {
            return;
        }
        setStringValue(session->getCipherVersion());
    }

    DLLLOCAL void setTlsExporter(ExceptionSink* xsink) {
        std::shared_ptr<QuicSession> session = getSession(xsink, "QUIC-SESSION-ERROR",
            "no QUIC session with id %lld on this socket");
        if (*xsink) {
            return;
        }
        BinaryNode* b = session->exportKeyingMaterial(exporter_args, "Socket::getQuicTlsExporter", xsink);
        if (b) {
            output = b;
        }
    }

    DLLLOCAL void setStringValue(const std::string& str) {
        if (!str.empty()) {
            output = new QoreStringNode(str.c_str());
        }
    }

    DLLLOCAL void setStreamTrailers() {
        std::shared_ptr<QuicSession> session = qore_socket_object_get_quic_session(sock, session_id);
        if (session) {
            output = session->getStreamTrailers(stream_id);
        }
    }

    DLLLOCAL void setMaxDatagramSize(ExceptionSink* xsink) {
        std::shared_ptr<QuicSession> session = getSession(xsink, "QUIC-ERROR",
            "no QUIC session with id %lld on this socket");
        if (*xsink) {
            return;
        }
        output = static_cast<int64_t>(session->getMaxDatagramPayloadSize(stream_id));
    }

    DLLLOCAL void setDatagramSupported(ExceptionSink* xsink) {
        std::shared_ptr<QuicSession> session = getSession(xsink, "QUIC-ERROR",
            "no QUIC session with id %lld on this socket");
        if (*xsink) {
            return;
        }
        output = session->isDatagramSupported();
    }

    QoreSocketObject* sock;
    QoreValue output;
    Action action;
    int64_t session_id;
    int64_t stream_id;
    bool done = false;
};

// an action without a name fails to compile in every build: actionNameOf() names each action explicitly
static_assert(QoreSocketObjectQuicQueryPollOperation::everyActionNamed(), "every QUIC query action has a name");

static QoreObject* qore_socket_object_make_pollable_wrapper(QoreSocketObject* s) {
    s->ref();
    return new QoreObject(QC_ABSTRACTPOLLABLEIOOBJECTBASE, getProgram(), s);
}

void qore_socket_object_wake_async_controller(QoreSocketObject* s, ExceptionSink* xsink) {
    if (qore_on_async_io_thread()) {
        // the step that runs here can be the one of another socket's operation, and the socket can belong to another
        // I/O thread: the wake is queued for the next round of the thread that has the socket, and nothing waits
        qore_http_stream_wake_socket(s->getIoIdentityHash());
        return;
    }

    ReferenceHolder<QoreObject> sock_obj(qore_socket_object_make_pollable_wrapper(s), xsink);
    if (*xsink || !sock_obj) {
        return;
    }
    ReferenceHolder<QoreObject> ctl_obj(qore_get_async_io_controller_obj(xsink), xsink);
    if (*xsink || !ctl_obj) {
        return;
    }
    ReferenceHolder<AsyncIoControllerPriv> ctl_priv(
        static_cast<AsyncIoControllerPriv*>(
            (*ctl_obj)->getReferencedPrivateData(CID_ASYNCIOCONTROLLER, xsink)), xsink);
    if (*xsink || !ctl_priv) {
        return;
    }
    ctl_priv->wakeSocketByObject(*sock_obj, xsink);
}

static std::shared_ptr<QuicSession> qore_socket_object_get_quic_session(const QoreSocketObject* s,
        int64_t session_id) {
    my_socket_priv* priv = my_socket_priv::getPriv(*const_cast<QoreSocketObject*>(s));
    AutoLocker al(priv->m);
    qore_socket_private* sp = qore_socket_private::get(*priv->socket);
    return sp->getQuicSession(session_id);
}

static std::shared_ptr<QuicSession> qore_socket_object_get_first_quic_session(const QoreSocketObject* s) {
    my_socket_priv* priv = my_socket_priv::getPriv(*const_cast<QoreSocketObject*>(s));
    AutoLocker al(priv->m);
    qore_socket_private* sp = qore_socket_private::get(*priv->socket);
    AutoLocker al2(sp->quic_sessions_lock);
    if (sp->quic_sessions.empty()) {
        return nullptr;
    }
    return sp->quic_sessions.begin()->second;
}

Http2SessionPtr qore_socket_object_get_h2_session(const QoreSocketObject* s) {
    my_socket_priv* priv = my_socket_priv::getPriv(*const_cast<QoreSocketObject*>(s));
    AutoLocker al(priv->m);
    qore_socket_private* sp = qore_socket_private::get(*priv->socket);
    return sp->h2_session;
}

WebSocketCloseRecordRef qore_socket_object_get_h2_ws_close_record(QoreSocketObject* s, int32_t stream_id,
        bool create) {
    qore_socket_private* sp;
    {
        my_socket_priv* priv = my_socket_priv::getPriv(*s);
        AutoLocker al(priv->m);
        sp = qore_socket_private::get(*priv->socket);
    }
    // the session's record, or, after the session ended, the one that the socket kept: read in one step, as the
    // session can leave the socket meanwhile (#6077, qore#8476)
    return sp->h2_session.getWebSocketCloseRecord(stream_id, create);
}

WebSocketCloseRecordRef qore_socket_object_get_quic_ws_close_record(QoreSocketObject* s, int64_t session_id,
        int64_t stream_id) {
    std::shared_ptr<QuicSession> session = qore_socket_object_get_quic_session(s, session_id);
    return session ? session->getWebSocketCloseRecord(stream_id) : WebSocketCloseRecordRef();
}

void qore_socket_object_end_h2_drain_waits(QoreSocketObject* s, int32_t stream_id) {
    WebSocketCloseRecordRef rec = qore_socket_object_get_h2_ws_close_record(s, stream_id);
    if (!rec) {
        return;
    }
    // the flag is set before the waiters are woken: a wait that begins meanwhile finds it
    rec->endDrainWaits();
    if (Http2SessionPtr h2 = qore_socket_object_get_h2_session(s)) {
        h2->notifyStreamDrain();
    }
}

void qore_socket_object_end_quic_drain_waits(QoreSocketObject* s, int64_t session_id, int64_t stream_id) {
    std::shared_ptr<QuicSession> session = qore_socket_object_get_quic_session(s, session_id);
    if (!session) {
        return;
    }
    if (WebSocketCloseRecordRef rec = session->getWebSocketCloseRecord(stream_id)) {
        rec->endDrainWaits();
        session->notifyStreamDrain();
    }
}

//! Enqueues HTTP/2 DATA directly on the session from the async I/O execution path
/** Called only when the caller already runs on the async I/O controller's I/O thread or in a
    controller-owned continuePoll worker; see qore_socket_object_submit_http2_request() for the
    full rationale.  Http2Session::sendStreamData() is a recursive_mutex-protected nghttp2
    enqueue that performs no socket I/O, so it is safe from either context, while the blocking
    controller facade is not.

    This deliberately does NOT flush (no sendPendingData() call) off the I/O thread: a
    continuePoll worker does not own the socket, and an app-thread write racing controller-driven
    write processing is exactly what design/async-socket-io.md rules out.  Waking the controller
    is sufficient: both SocketHttp2ClientMultiplexPollOperation::continuePoll() and the
    server-side HTTP/2 poll operation flush pending session data at the top of every cycle.

    @param s the socket object
    @param on_io_thread True if the caller runs on the async I/O controller's I/O thread, in
    which case it is a step of the operation of this socket: the surrounding continuePoll cycle
    flushes and no wake is needed

    @return 0 on success, -1 with an exception raised on error
*/
static int qore_socket_object_send_http2_stream_data_direct(QoreSocketObject* s, bool on_io_thread,
        int32_t stream_id, const BinaryNode* data, bool end_stream, ExceptionSink* xsink, bool ws_close = false) {
    Http2SessionPtr h2 = qore_socket_object_get_h2_session(s);
    if (!h2) {
        xsink->raiseException("HTTP2-ERROR", "no HTTP/2 session active");
        return -1;
    }

    const void* ptr = data ? data->getPtr() : nullptr;
    size_t len = data ? data->size() : 0;
    int rv = ws_close
        ? h2->sendStreamCloseFrame(stream_id, ptr, len, end_stream, xsink)
        : h2->sendStreamData(stream_id, ptr, len, end_stream, xsink);
    if (*xsink || rv < 0) {
        return -1;
    }
    if (rv == 2 && ws_close) {
        // a close frame was sent on the stream before: this one is not sent
        if (!on_io_thread && end_stream) {
            qore_socket_object_wake_async_controller(s, xsink);
            if (*xsink) {
                return -1;
            }
        }
        return 1;
    }
    if (rv > 0) {
        // the facade path raises this from the enqueue poll operation; the fast path raises it
        // inline - same exception, same condition, one controller cycle earlier
        xsink->raiseException("HTTP2-FLOW-CONTROL", "stream %d buffer full: data dropped", stream_id);
        return -1;
    }
    if (!on_io_thread) {
        qore_socket_object_wake_async_controller(s, xsink);
        if (*xsink) {
            return -1;
        }
    }
    return 0;
}

//! Submits an HTTP/2 RST_STREAM directly on the session from the async I/O execution path
/** @see qore_socket_object_send_http2_stream_data_direct() - Http2Session::submitRstStream() is
    likewise a pure, mutex-protected nghttp2 enqueue with no socket I/O.

    @return 0 on success, -1 with an exception raised on error
*/
static int qore_socket_object_submit_http2_rst_stream_direct(QoreSocketObject* s, int32_t stream_id,
        uint32_t error_code, ExceptionSink* xsink) {
    Http2SessionPtr h2 = qore_socket_object_get_h2_session(s);
    if (!h2) {
        xsink->raiseException("HTTP2-ERROR", "no HTTP/2 session active");
        return -1;
    }

    int rv = h2->submitRstStream(stream_id, error_code, xsink);
    if (*xsink || rv < 0) {
        return -1;
    }
    qore_socket_object_wake_async_controller(s, xsink);
    return *xsink ? -1 : 0;
}

class QoreSocketObjectHttp2StreamDataPollOperation : public SocketPollOperationBase {
public:
    DLLLOCAL QoreSocketObjectHttp2StreamDataPollOperation(QoreSocketObject* sock, int32_t stream_id,
            size_t max_bytes)
            : sock(sock), stream_id(stream_id), max_bytes(max_bytes) {
        sock->ref();
    }

    DLLLOCAL ~QoreSocketObjectHttp2StreamDataPollOperation() override {
        ExceptionSink xsink;
        sock->deref(&xsink);
        if (xsink) {
            xsink.clear();
        }
    }

    DLLLOCAL virtual bool goalReached() const override {
        return done;
    }

    DLLLOCAL virtual void abort(ExceptionSink*) override {
        done = true;
        data.discard();
    }

    DLLLOCAL virtual QoreHashNode* continuePoll(ExceptionSink* xsink) override {
        if (done) {
            return nullptr;
        }

        Http2SessionPtr h2 = qore_socket_object_get_h2_session(sock);
        if (!h2) {
            xsink->raiseException("HTTP2-ERROR", "no HTTP/2 session active");
            done = true;
            return nullptr;
        }

        bool credit_due;
        data = h2->takeStreamData(stream_id, max_bytes, xsink, true, &credit_due);
        // the stream credit granted for the data taken (issue #5820) is sent by the session's poll operation
        if (credit_due) {
            h2->sendStreamCredit(sock->getIoIdentityHash());
        }
        done = true;
        return nullptr;
    }

    DLLLOCAL virtual QoreValue getOutput() const override {
        return data ? data->refSelf() : QoreValue();
    }

    DLLLOCAL virtual const char* getStateImpl() const override {
        return done ? "http2-stream-data-read" : "reading-http2-stream-data";
    }

    DLLLOCAL BinaryNode* takeOutput() {
        return data.release();
    }

private:
    QoreSocketObject* sock;
    SimpleRefHolder<BinaryNode> data;
    int32_t stream_id;
    size_t max_bytes;
    bool done = false;
};

class QoreSocketObjectHttp2StreamStatePollOperation : public SocketPollOperationBase {
public:
    enum class Action {
        Closed,
        RemoteClosed,
    };

    DLLLOCAL QoreSocketObjectHttp2StreamStatePollOperation(QoreSocketObject* sock, int32_t stream_id,
            Action action)
            : sock(sock), stream_id(stream_id), action(action) {
        sock->ref();
    }

    DLLLOCAL ~QoreSocketObjectHttp2StreamStatePollOperation() override {
        ExceptionSink xsink;
        sock->deref(&xsink);
        if (xsink) {
            xsink.clear();
        }
    }

    DLLLOCAL virtual bool goalReached() const override {
        return done;
    }

    DLLLOCAL virtual void abort(ExceptionSink*) override {
        output = true;
        done = true;
    }

    DLLLOCAL virtual QoreHashNode* continuePoll(ExceptionSink*) override {
        if (done) {
            return nullptr;
        }

        Http2SessionPtr h2 = qore_socket_object_get_h2_session(sock);
        if (!h2) {
            output = true;
        } else if (action == Action::Closed) {
            output = h2->isStreamClosed(stream_id);
        } else {
            output = h2->isStreamRemoteClosed(stream_id);
        }
        done = true;
        return nullptr;
    }

    DLLLOCAL virtual QoreValue getOutput() const override {
        return output;
    }

    DLLLOCAL virtual const char* getStateImpl() const override {
        return done ? "http2-stream-state-checked" : "checking-http2-stream-state";
    }

private:
    QoreSocketObject* sock;
    int32_t stream_id;
    Action action;
    bool output = true;
    bool done = false;
};

// a header with several values is one field per value, and non-string values are formatted as for HTTP/1.x; the
// error of a string value that cannot be converted to UTF-8 is given in text_error, which the operation raises before
// anything is sent
static void qore_socket_object_set_h2_headers(qore_http_header_pairs_t& out, const QoreHashNode* headers,
        std::string& text_error) {
    qore_get_http_header_pairs(headers, out, text_error);
}

static void qore_socket_object_set_quic_headers(qore_http_header_pairs_t& out, const QoreHashNode* headers,
        std::string& text_error) {
    qore_get_http_header_pairs(headers, out, text_error);
}

static QoreHashNode* qore_socket_object_make_sockaddr_output(const struct sockaddr_storage& addr, socklen_t len,
        const std::string& socketname, const std::string& hostname = std::string(), int v6only = -1) {
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), nullptr);
    SimpleRefHolder<BinaryNode> b(new BinaryNode());
    b->append(&addr, sizeof(addr));
    h->setKeyValue("addr", b.release(), nullptr);
    h->setKeyValue("len", static_cast<int64>(len), nullptr);
    if (!socketname.empty()) {
        h->setKeyValue("socketname", new QoreStringNode(socketname), nullptr);
    }
    if (!hostname.empty()) {
        h->setKeyValue("hostname", new QoreStringNode(hostname), nullptr);
    }
    if (v6only >= 0) {
        h->setKeyValue("v6only", static_cast<int64>(v6only), nullptr);
    }
    return h.release();
}

class QoreSocketObjectHttp2EnqueuePollOperation : public SocketPollOperationBase {
public:
    enum class Action {
        PushPromise,
        Response,
        ConnectResponse,
        Request,
        Cancel,
        StreamData,
        Trailers,
        StreamingResponseHeaders,
        StreamingResponseWithStream,
        Cleanup,
        Reset,
        WatchResponseSend,
        Goaway,
        Drain,
    };

    DLLLOCAL QoreSocketObjectHttp2EnqueuePollOperation(QoreSocketObject* sock, Action action,
            int32_t stream_id, const char* path, const QoreHashNode* headers)
            : sock(sock), action(action), stream_id(stream_id), path(path ? path : "") {
        qore_socket_object_set_h2_headers(header_map, headers, text_error);
        sock->ref();
    }

    DLLLOCAL QoreSocketObjectHttp2EnqueuePollOperation(QoreSocketObject* sock, Action action,
            int32_t stream_id, int status_code, const QoreHashNode* headers, const void* body_ptr = nullptr,
            size_t body_len = 0)
            : sock(sock), action(action), stream_id(stream_id), status_code(status_code) {
        qore_socket_object_set_h2_headers(header_map, headers, text_error);
        if (body_ptr && body_len) {
            SimpleRefHolder<BinaryNode> b(new BinaryNode);
            b->append(body_ptr, body_len);
            body = b.release();
        }
        sock->ref();
    }

    DLLLOCAL QoreSocketObjectHttp2EnqueuePollOperation(QoreSocketObject* sock, const QoreHashNode* headers,
            const void* body_ptr, size_t body_len, bool streaming, bool whole_response, bool wake_controller,
            std::shared_ptr<HttpClientProgress> http_progress, ExceptionSink* xsink)
            : sock(sock), action(Action::Request), streaming(streaming), whole_response(whole_response),
            http_progress(std::move(http_progress)), wake_controller(wake_controller) {
        qore_get_http2_request_headers(headers, method, path, request_headers, xsink);
        if (body_ptr && body_len) {
            SimpleRefHolder<BinaryNode> b(new BinaryNode);
            b->append(body_ptr, body_len);
            body = b.release();
        }
        sock->ref();
    }

    DLLLOCAL QoreSocketObjectHttp2EnqueuePollOperation(QoreSocketObject* sock, int32_t stream_id,
            const BinaryNode* data, bool end_stream, bool ws_close = false)
            : sock(sock), action(Action::StreamData), stream_id(stream_id), end_stream(end_stream),
            ws_close(ws_close) {
        if (data && data->size()) {
            SimpleRefHolder<BinaryNode> b(new BinaryNode);
            b->append(data->getPtr(), data->size());
            body = b.release();
        }
        sock->ref();
    }

    DLLLOCAL QoreSocketObjectHttp2EnqueuePollOperation(QoreSocketObject* sock, Action action,
            int32_t stream_id, bool wake_controller = true)
            : sock(sock), action(action), stream_id(stream_id), wake_controller(wake_controller) {
        sock->ref();
    }

    DLLLOCAL QoreSocketObjectHttp2EnqueuePollOperation(QoreSocketObject* sock, Action action,
            int32_t stream_id, uint32_t error_code, bool wake_controller = true)
            : sock(sock), action(action), stream_id(stream_id), h2_error_code(error_code),
            wake_controller(wake_controller) {
        assert(action == Action::Reset || action == Action::Cancel);
        sock->ref();
    }

    DLLLOCAL QoreSocketObjectHttp2EnqueuePollOperation(QoreSocketObject* sock, int32_t stream_id,
            int status_code, const QoreHashNode* headers, InputStream* input_stream, int64_t content_length)
            : sock(sock), action(Action::StreamingResponseWithStream), stream_id(stream_id),
            status_code(status_code), input_stream(input_stream), content_length(content_length) {
        // the caller can release its reference although the session has the body: the wait can be canceled after that
        input_stream->ref();
        qore_socket_object_set_h2_headers(header_map, headers, text_error);
        sock->ref();
    }

    DLLLOCAL void deref(ExceptionSink* xsink) override {
        if (ROdereference()) {
            sock->deref(xsink);
            delete this;
        }
    }

    DLLLOCAL virtual bool goalReached() const override {
        return completed.load(std::memory_order_acquire);
    }

    DLLLOCAL virtual void abort(ExceptionSink*) override {
        if (!completed.load(std::memory_order_acquire)) {
            output = -1;
        }
        done = true;
    }

    DLLLOCAL bool canceledIsOk() const {
        return action == Action::Cleanup || action == Action::Reset
            || action == Action::Goaway || action == Action::Drain;
    }

    DLLLOCAL virtual QoreHashNode* continuePoll(ExceptionSink* xsink) override {
        if (done) {
            return nullptr;
        }

        // a header value that cannot be converted to UTF-8 is refused before anything is sent
        if (qore_raise_http_header_text_error(text_error, xsink)) {
            output = -1;
            done = true;
            return nullptr;
        }

        Http2SessionPtr h2 = qore_socket_object_get_h2_session(sock);
        if (!h2) {
            if (canceledIsOk()) {
                output = 0;
                completed.store(true, std::memory_order_release);
                done = true;
                return nullptr;
            }
            xsink->raiseException("HTTP2-ERROR", "no HTTP/2 session active");
            output = -1;
            done = true;
            return nullptr;
        }

        switch (action) {
            case Action::PushPromise:
                output = h2->submitPushPromise(stream_id, path.c_str(), header_map, xsink);
                break;

            case Action::Response: {
                const void* ptr = body ? body->getPtr() : nullptr;
                size_t len = body ? body->size() : 0;
                output = h2->submitResponse(stream_id, status_code, header_map, ptr, len, xsink);
                break;
            }

            case Action::ConnectResponse:
                output = h2->submitConnectResponse(stream_id, status_code, header_map, xsink);
                break;

            case Action::Request: {
                const void* ptr = body ? body->getPtr() : nullptr;
                size_t len = body ? body->size() : 0;
                output = h2->submitRequest(method.c_str(), path.c_str(), request_headers, ptr, len, xsink,
                    streaming, whole_response, std::move(http_progress));
                break;
            }

            case Action::Cancel:
                output = h2->submitRstStream(stream_id, NGHTTP2_CANCEL, xsink);
                break;

            case Action::StreamData: {
                const void* ptr = body ? body->getPtr() : nullptr;
                size_t len = body ? body->size() : 0;
                int rv = ws_close
                    ? h2->sendStreamCloseFrame(stream_id, ptr, len, end_stream, xsink)
                    : h2->sendStreamData(stream_id, ptr, len, end_stream, xsink);
                if (rv == 2 && ws_close) {
                    // a close frame was sent on the stream before: this one is not sent
                    output = 1;
                } else if (rv > 0 && !*xsink) {
                    xsink->raiseException("HTTP2-FLOW-CONTROL", "stream %d buffer full: data dropped", stream_id);
                    output = -1;
                } else if (rv == 0) {
                    // Synchronously drive nghttp2 to serialize the just-enqueued
                    // chunk and push the bytes onto the socket BEFORE this
                    // poll-op completes.  Without this, sendStreamData() only
                    // appends to pending_body_data + flips the data provider
                    // out of the deferred state — the actual DATA frame isn't
                    // emitted until the next I/O loop iteration that processes
                    // the wakeSocket() command.  For SSE / event-stream flows
                    // emitting one event per multi-second interval, that
                    // round-trip latency was empirically observed as a 30+
                    // minute "all events dump on response close" symptom: each
                    // chunk waits for the next event to provoke a wake.
                    // Driving sendPendingData here matches the H1 chunked-body
                    // sender's per-chunk synchronous flush
                    // (lib/QoreSocketObject.cpp:4031 path).
                    //
                    // Safe lock-wise: sendPendingData acquires the same
                    // recursive Http2Session mutex that sendStreamData just
                    // released.  Safe I/O-wise: the inner socket write uses
                    // the existing OptionalNonBlockingHelper, so a partial
                    // write on a blocked socket leaves the remainder in
                    // send_buffer for the next I/O loop drain — the wake the
                    // caller eventually issues will still flush it.
                    if (h2->sendPendingData(0, xsink) < 0) {
                        output = -1;
                    } else {
                        output = 0;
                    }
                } else {
                    output = rv;
                }
                break;
            }

            case Action::Trailers:
                output = h2->submitTrailers(stream_id, header_map, xsink);
                break;

            case Action::StreamingResponseHeaders:
                output = h2->submitResponseStreaming(stream_id, status_code, header_map, xsink);
                break;

            case Action::StreamingResponseWithStream:
                output = h2->submitResponseStreaming(stream_id, status_code, header_map, xsink);
                if (!output && !*xsink) {
                    h2->setStreamInputStream(stream_id, *input_stream, xsink, content_length);
                    if (!*xsink) {
                        // the session has the reference now
                        input_stream.release();
                    }
                }
                break;

            case Action::Cleanup:
                h2->cleanupStream(stream_id);
                output = 0;
                // the end of the last stream of a draining connection, or of a session that has ended after a GOAWAY:
                // the connection's poll operation must run to close it (qore#5899, qore#7770)
                if ((h2->isDraining() && h2->isDrainComplete()) || h2->isSessionDone()) {
                    wake_controller = true;
                }
                break;

            case Action::WatchResponseSend:
                h2->watchResponseSend(stream_id);
                output = 0;
                break;

            case Action::Goaway:
                output = h2->isServer() ? h2->sendShutdownGoaway(xsink) : 0;
                break;

            case Action::Drain:
                // the GOAWAY is written by the wake that follows: the connection's poll operation flushes the session
                // and then sees whether the drain is complete
                output = h2->isServer() ? h2->startDrain(xsink) : 0;
                break;

            case Action::Reset:
                output = h2->submitRstStream(stream_id, h2_error_code, xsink);
                if (output != 0) {
                    printd(2, "resetHttp2StreamAsync() submitRstStream failed for stream %d (rv=%d), "
                        "cleaning up local state anyway\n", stream_id, (int)output);
                } else {
                    // the RST_STREAM is sent with the session's next write, after the wake that follows; the
                    // stream's send state is released now, so that the stream is gone when the reset returns
                    // (qore#7532)
                    h2->releaseResetStream(stream_id, h2_error_code);
                }
                h2->cleanupStream(stream_id);
                break;
        }

        if (!*xsink && output >= 0 && wake_controller) {
            wakeIoThread(xsink);
        }
        if (*xsink) {
            output = -1;
        } else {
            completed.store(true, std::memory_order_release);
        }
        done = true;
        return nullptr;
    }

    DLLLOCAL virtual QoreValue getOutput() const override {
        return static_cast<int64>(output);
    }

    DLLLOCAL virtual const char* getStateImpl() const override {
        return done ? "done" : "enqueueing";
    }

private:
    QoreSocketObject* sock;
    Action action;
    //! the error of a header value that cannot be converted to UTF-8, raised when the operation runs
    std::string text_error;
    int32_t stream_id = 0;
    int status_code = 0;
    uint32_t h2_error_code = NGHTTP2_CANCEL;
    std::string method;
    std::string path;
    qore_http_header_pairs_t header_map;
    std::vector<std::pair<std::string, std::string>> request_headers;
    SimpleRefHolder<BinaryNode> body;
    SimpleRefHolder<InputStream> input_stream;
    int64_t content_length = -1;
    bool end_stream = false;
    //! true if the data is the application's WebSocket close frame (see Http2Session::sendStreamCloseFrame())
    bool ws_close = false;
    bool streaming = false;
    //! true if the response to a request with a streamed body is returned whole (qore#9779)
    bool whole_response = false;
    //! the record of the data of a request, if any
    std::shared_ptr<HttpClientProgress> http_progress;
    bool wake_controller = true;
    int64 output = -1;
    bool done = false;
    std::atomic<bool> completed{false};
};

class QoreSocketObjectQuicEnqueuePollOperation : public SocketPollOperationBase {
public:
    enum class Action {
        Request,
        RequestStreaming,
        ClientStreamData,
        Cancel,
        Refuse,
        Response,
        ShutdownNotice,
        Shutdown,
        ResponseStreaming,
        StreamData,
        SetStreamInputStream,
        StreamingResponseWithStream,
        ConnectResponse,
        Cleanup,
        Reset,
        Datagram,
        Trailers,
        RegisterConnectQueue,
        DeregisterConnectQueue,
        RegisterConnectFrameState,
        DeregisterConnectFrameState,
        RegisterDatagramQueue,
        UnregisterDatagramQueue,
        WatchResponseSend,
    };

    DLLLOCAL QoreSocketObjectQuicEnqueuePollOperation(QoreSocketObject* sock, const char* method,
            const char* path, const QoreHashNode* headers, const void* body_ptr, size_t body_len,
            bool streaming, bool wake_controller = true)
            : sock(sock), action(streaming ? Action::RequestStreaming : Action::Request),
            method(method ? method : ""), path(path ? path : ""), use_first_session(true),
            wake_controller(wake_controller) {
        qore_socket_object_set_quic_headers(header_map, headers, text_error);
        setBody(body_ptr, body_len);
        sock->ref();
    }

    DLLLOCAL QoreSocketObjectQuicEnqueuePollOperation(QoreSocketObject* sock, Action action,
            int64_t session_id, int64_t stream_id, const void* body_ptr, size_t body_len, bool end_stream,
            bool ws_close = false)
            : sock(sock), action(action), session_id(session_id), stream_id(stream_id),
            end_stream(end_stream), ws_close(ws_close) {
        assert(!ws_close || action == Action::StreamData);
        assert(action == Action::ClientStreamData || action == Action::StreamData || action == Action::Datagram);
        use_first_session = action == Action::ClientStreamData;
        setBody(body_ptr, body_len);
        sock->ref();
    }

    DLLLOCAL QoreSocketObjectQuicEnqueuePollOperation(QoreSocketObject* sock, Action action,
            int64_t session_id, int64_t stream_id, int status_code, const QoreHashNode* headers,
            const void* body_ptr = nullptr, size_t body_len = 0)
            : sock(sock), action(action), session_id(session_id), stream_id(stream_id),
            status_code(status_code) {
        assert(action == Action::Response || action == Action::ResponseStreaming
            || action == Action::ConnectResponse || action == Action::Trailers);
        use_first_session = action == Action::Trailers;
        qore_socket_object_set_quic_headers(header_map, headers, text_error);
        setBody(body_ptr, body_len);
        sock->ref();
    }

    DLLLOCAL QoreSocketObjectQuicEnqueuePollOperation(QoreSocketObject* sock, Action action,
            int64_t session_id, int64_t stream_id = 0)
            : sock(sock), action(action), session_id(session_id), stream_id(stream_id) {
        assert(action == Action::Cancel || action == Action::Refuse || action == Action::ShutdownNotice
            || action == Action::Shutdown || action == Action::Cleanup || action == Action::Reset
            || action == Action::DeregisterConnectQueue || action == Action::DeregisterConnectFrameState
            || action == Action::UnregisterDatagramQueue || action == Action::WatchResponseSend);
        sock->ref();
    }

    DLLLOCAL QoreSocketObjectQuicEnqueuePollOperation(QoreSocketObject* sock, Action action,
            int64_t session_id, int64_t stream_id, Queue* queue)
            : sock(sock), action(action), session_id(session_id), stream_id(stream_id), queue(queue) {
        assert(action == Action::RegisterConnectQueue || action == Action::RegisterConnectFrameState
            || action == Action::RegisterDatagramQueue);
        sock->ref();
    }

    DLLLOCAL QoreSocketObjectQuicEnqueuePollOperation(QoreSocketObject* sock, int64_t session_id,
            int64_t stream_id, InputStream* input_stream, bool ref_input_stream)
            : sock(sock), action(Action::SetStreamInputStream), session_id(session_id), stream_id(stream_id) {
        sock->ref();
        setInputStream(input_stream, ref_input_stream);
    }

    DLLLOCAL QoreSocketObjectQuicEnqueuePollOperation(QoreSocketObject* sock, int64_t session_id,
            int64_t stream_id, int status_code, const QoreHashNode* headers, InputStream* input_stream,
            bool ref_input_stream)
            : sock(sock), action(Action::StreamingResponseWithStream), session_id(session_id),
            stream_id(stream_id), status_code(status_code) {
        qore_socket_object_set_quic_headers(header_map, headers, text_error);
        setInputStream(input_stream, ref_input_stream);
        sock->ref();
    }

    DLLLOCAL void deref(ExceptionSink* xsink) override {
        if (ROdereference()) {
            if (queue) {
                queue->deref(xsink);
                queue = nullptr;
            }
            sock->deref(xsink);
            delete this;
        }
    }

    DLLLOCAL virtual bool goalReached() const override {
        return completed.load(std::memory_order_acquire);
    }

    DLLLOCAL virtual void abort(ExceptionSink*) override {
        if (!completed.load(std::memory_order_acquire)) {
            output = -1;
        }
        done = true;
    }

    DLLLOCAL bool canceledIsOk() const {
        return sessionMissingIsOk();
    }

    DLLLOCAL virtual QoreHashNode* continuePoll(ExceptionSink* xsink) override {
        if (done) {
            return nullptr;
        }

        // a header value that cannot be converted to UTF-8 is refused before anything is sent
        if (qore_raise_http_header_text_error(text_error, xsink)) {
            output = -1;
            done = true;
            return nullptr;
        }

        std::shared_ptr<QuicSession> session = getSession(xsink);
        if (*xsink || !session) {
            if (!*xsink && sessionMissingIsOk()) {
                output = 0;
                completed.store(true, std::memory_order_release);
            } else {
                output = -1;
            }
            done = true;
            return nullptr;
        }

        switch (action) {
            case Action::Request:
                output = session->submitRequest(method.c_str(), path.c_str(), header_map,
                    body ? body->getPtr() : nullptr, body ? body->size() : 0, xsink);
                break;

            case Action::RequestStreaming:
                output = session->submitRequestStreaming(method.c_str(), path.c_str(), header_map, xsink);
                break;

            case Action::ClientStreamData:
            case Action::StreamData:
                if (ws_close) {
                    int rv = session->sendStreamCloseFrame(stream_id, body ? body->getPtr() : nullptr,
                        body ? body->size() : 0, end_stream, xsink);
                    // 2: a close frame was staged on the stream before: this one is not sent
                    output = rv == 2 ? 1 : rv;
                    if (end_stream) {
                        session->noteHandlerDone(stream_id);
                    }
                } else {
                    output = session->sendStreamData(stream_id, body ? body->getPtr() : nullptr,
                        body ? body->size() : 0, end_stream, xsink);
                    // the application is done with a stream that it ends, also if the stream has failed; an end that
                    // is refused with its data for a full send buffer (1) is sent again (qore#9740)
                    if (end_stream && output != 1) {
                        session->noteHandlerDone(stream_id);
                    }
                }
                break;

            case Action::Cancel:
            case Action::Refuse:
                output = session->cancelStream(stream_id, action == Action::Refuse
                    ? NGHTTP3_H3_REQUEST_REJECTED : NGHTTP3_H3_REQUEST_CANCELLED, xsink);
                // also if the stream was gone already (qore#9740)
                session->noteHandlerDone(stream_id);
                break;

            case Action::Response:
                output = session->submitResponse(stream_id, status_code, header_map,
                    body ? body->getPtr() : nullptr, body ? body->size() : 0, xsink);
                break;

            case Action::ShutdownNotice:
                output = session->submitShutdownNotice(xsink);
                break;

            case Action::Shutdown:
                output = session->submitShutdown(xsink);
                break;

            case Action::ResponseStreaming:
                output = session->submitResponseStreaming(stream_id, status_code, header_map, xsink);
                break;

            case Action::SetStreamInputStream:
                session->setStreamInputStream(stream_id, *input_stream, xsink);
                if (!*xsink) {
                    input_stream.release();
                    output = 0;
                }
                break;

            case Action::StreamingResponseWithStream:
                output = session->submitResponseStreaming(stream_id, status_code, header_map, xsink);
                if (!output && !*xsink) {
                    session->setStreamInputStream(stream_id, *input_stream, xsink);
                    if (!*xsink) {
                        input_stream.release();
                        output = 0;
                    }
                }
                break;

            case Action::ConnectResponse:
                output = session->submitConnectResponse(stream_id, status_code, header_map, xsink);
                break;

            case Action::Cleanup:
                cleanup_queued_frame = session->cleanupStream(stream_id);
                output = 0;
                break;

            case Action::WatchResponseSend:
                session->watchResponseSend(stream_id);
                output = 0;
                break;

            case Action::Reset:
                output = session->resetStream(stream_id);
                session->noteHandlerDone(stream_id);
                break;

            case Action::Datagram:
                output = session->submitDatagram(stream_id,
                    body ? reinterpret_cast<const uint8_t*>(body->getPtr()) : nullptr,
                    body ? body->size() : 0, xsink);
                break;

            case Action::Trailers:
                output = session->submitTrailers(stream_id, header_map, xsink);
                break;


            case Action::RegisterConnectQueue:
            {
                // the room listener of a bounded queue wakes the socket's I/O thread (issue #5877); the reference is
                // the session's from the call
                Queue* q = queue;
                queue = nullptr;
                session->registerConnectStreamQueue(stream_id, q, sock->getIoIdentityHash());
                output = 0;
                break;
            }

            case Action::DeregisterConnectQueue:
                session->deregisterConnectStreamQueue(stream_id);
                output = 0;
                break;

            case Action::RegisterConnectFrameState:
                session->registerConnectStreamFrameState(stream_id, queue, sock->getIoIdentityHash());
                queue = nullptr;
                output = 0;
                break;

            case Action::DeregisterConnectFrameState:
#ifdef DEBUG
                qore_dbg_http_hold(QoreDbgHttpHoldPoint::QuicConnectFrameStateEnd);
#endif
                session->deregisterConnectStreamFrameState(stream_id);
                output = 0;
                break;

            case Action::RegisterDatagramQueue: {
                // the reference is the session's from the call
                Queue* q = queue;
                queue = nullptr;
                session->registerDatagramQueue(stream_id, q);
                if (!*xsink) {
                    output = 0;
                }
                break;
            }

            case Action::UnregisterDatagramQueue:
                session->unregisterDatagramQueue(stream_id);
                if (!*xsink) {
                    output = 0;
                }
                break;
        }

        if (!*xsink && shouldWakeController()) {
            wakeIoThread(xsink);
        }
        if (*xsink) {
            output = -1;
        } else {
            completed.store(true, std::memory_order_release);
        }
        done = true;
#ifdef DEBUG
        if (qore_dbg_sync_exec_hold_armed.load(std::memory_order_relaxed)
                && completed.load(std::memory_order_acquire)
                && (action == Action::Request || action == Action::RequestStreaming)) {
            qore_dbg_http_hold(QoreDbgHttpHoldPoint::QuicEnqueueCompleted,
                static_cast<const AbstractPollableIoObjectBase*>(sock));
        }
#endif
        return nullptr;
    }

    DLLLOCAL virtual QoreValue getOutput() const override {
        return static_cast<int64>(output);
    }

    DLLLOCAL virtual const char* getStateImpl() const override {
        return done ? "done" : "quic-enqueueing";
    }

private:
    //! the error of a header value that cannot be converted to UTF-8, raised when the operation runs
    std::string text_error;

    DLLLOCAL void setBody(const void* body_ptr, size_t body_len) {
        if (body_ptr && body_len) {
            body = new BinaryNode;
            body->append(body_ptr, body_len);
        }
    }

    DLLLOCAL void setInputStream(InputStream* is, bool add_ref) {
        if (is && add_ref) {
            is->ref();
        }
        input_stream = is;
    }

    DLLLOCAL std::shared_ptr<QuicSession> getSession(ExceptionSink* xsink) const {
        if (use_first_session) {
            std::shared_ptr<QuicSession> session = qore_socket_object_get_first_quic_session(sock);
            if (!session) {
                if (action == Action::Request || action == Action::RequestStreaming) {
                    xsink->raiseException("QUIC-ERROR", "no active QUIC session on this socket; "
                        "use startPollQuicConnect() first");
                } else {
                    xsink->raiseException("QUIC-ERROR", "no active QUIC session on this socket");
                }
            }
            return session;
        }

        std::shared_ptr<QuicSession> session = qore_socket_object_get_quic_session(sock, session_id);
        if (!session) {
            if (sessionMissingIsOk()) {
                return nullptr;
            } else if (action == Action::ShutdownNotice || action == Action::Shutdown) {
                xsink->raiseException("QUIC-SESSION-ERROR", "session %lld not found",
                    (long long)session_id);
            } else {
                qore_socket_object_raise_no_quic_session(session_id, xsink);
            }
        }
        return session;
    }

    DLLLOCAL bool shouldWakeController() const {
        if (!wake_controller) {
            return false;
        }
        switch (action) {
            case Action::Request:
            case Action::RequestStreaming:
                return output >= 0;
            case Action::ClientStreamData:
            case Action::StreamData:
            case Action::Cancel:
            case Action::Refuse:
            case Action::Response:
            case Action::ShutdownNotice:
            case Action::Shutdown:
            case Action::ResponseStreaming:
            case Action::SetStreamInputStream:
            case Action::StreamingResponseWithStream:
            case Action::ConnectResponse:
            case Action::Datagram:
            case Action::Trailers:
                return output == 0;
            case Action::Reset:
                // the stream has ended for the application also if there was no memory for the STOP_SENDING: a read that
                // waits for its datagrams runs again (QuicSession::datagramsEnded())
                return true;
            case Action::Cleanup:
                // a STOP_SENDING queued by the cleanup is only written when the I/O thread handles the session; while
                // the server drains, the end of a stream can end the drain of its session, which the I/O thread
                // closes when it handles it (qore#5899)
                return cleanup_queued_frame || qore_socket_object_private(sock).isHttpDraining();
            case Action::WatchResponseSend:
            case Action::RegisterConnectQueue:
            case Action::DeregisterConnectQueue:
            case Action::RegisterConnectFrameState:
            case Action::DeregisterConnectFrameState:
            case Action::RegisterDatagramQueue:
            case Action::UnregisterDatagramQueue:
                return false;
        }
        return false;
    }

    DLLLOCAL bool sessionMissingIsOk() const {
        return action == Action::DeregisterConnectQueue
            || action == Action::DeregisterConnectFrameState
            || action == Action::UnregisterDatagramQueue;
    }

    QoreSocketObject* sock;
    Action action;
    int64_t session_id = 0;
    int64_t stream_id = 0;
    //! true if a Cleanup action queued a frame for the peer (a STOP_SENDING for an unfinished request)
    bool cleanup_queued_frame = false;
    int status_code = 0;
    std::string method;
    std::string path;
    qore_http_header_pairs_t header_map;
    SimpleRefHolder<BinaryNode> body;
    SimpleRefHolder<InputStream> input_stream;
    Queue* queue = nullptr;
    bool end_stream = false;
    //! true if the data is the application's WebSocket close frame (see QuicSession::sendStreamCloseFrame())
    bool ws_close = false;
    bool use_first_session = false;
    bool wake_controller = true;
    int64 output = -1;
    bool done = false;
    std::atomic<bool> completed{false};
};

static int64_t qore_socket_object_get_content_length(const QoreHashNode* headers) {
    if (!headers) {
        return -1;
    }

    ConstHashIterator hi(headers);
    while (hi.next()) {
        if (!qore_ascii_strcasecmp(hi.getKey(), "content-length")) {
            QoreValue v = hi.get();
            if (v.getType() == NT_STRING) {
                QoreStringValueHelper str(v);
                const char* s = str->c_str();
                char* endptr = nullptr;
                long long cl = strtoll(s, &endptr, 10);
                if (endptr != s && cl >= 0) {
                    return cl;
                }
            } else if (v.getType() == NT_INT) {
                return v.getAsBigInt();
            }
            break;
        }
    }
    return -1;
}

class QoreSocketObjectAddressInfoPollOperation : public SocketPollOperationBase {
public:
    enum class Action {
        Peer,
        Socket,
    };

    DLLLOCAL QoreSocketObjectAddressInfoPollOperation(QoreSocketObject* sock, Action action, bool host_lookup)
            : sock(sock), action(action), host_lookup(host_lookup) {
    }

    DLLLOCAL void deref(ExceptionSink* xsink) override {
        if (ROdereference()) {
            sock->deref(xsink);
            delete this;
        }
    }

    DLLLOCAL virtual bool goalReached() const override {
        return done;
    }

    DLLLOCAL virtual void abort(ExceptionSink*) override {
        done = true;
    }

    DLLLOCAL virtual QoreHashNode* continuePoll(ExceptionSink* xsink) override {
        if (done) {
            return nullptr;
        }

        if (!success) {
            my_socket_priv* priv = my_socket_priv::getPriv(*sock);
            AutoLocker al(priv->m);
            if (priv->checkValid(xsink)) {
                done = true;
                return nullptr;
            }

            qore_socket_private* sp = qore_socket_private::get(*priv->socket);
            int rc = action == Action::Peer
                ? sp->getPeerSockAddr(xsink, addr, len)
                : sp->getSocketSockAddr(xsink, addr, len, &v6only);
            if (rc) {
                done = true;
                return nullptr;
            }
            socketname = sp->socketname;
            success = true;
            if (host_lookup && (addr.ss_family == AF_INET || addr.ss_family == AF_INET6)) {
                resolver = std::make_unique<QoreCaresNameInfoResolver>(addr, len);
            } else {
                done = true;
                return nullptr;
            }
        }

        assert(resolver);
        int rc = resolver->continuePoll(xsink);
        if (*xsink || rc < 0) {
            done = true;
            resolver.reset();
            return nullptr;
        }
        if (rc) {
            return getResolverPollInfo(xsink);
        }

        hostname = resolver->getHostname();
        resolver.reset();
        done = true;
        return nullptr;
    }

    DLLLOCAL virtual QoreValue getOutput() const override {
        return success ? qore_socket_object_make_sockaddr_output(addr, len, socketname, hostname, v6only) : QoreValue();
    }

    DLLLOCAL virtual const char* getStateImpl() const override {
        if (done) {
            return "done";
        }
        if (resolver) {
            return action == Action::Peer ? "resolving-peer-info" : "resolving-socket-info";
        }
        return action == Action::Peer ? "getting-peer-info" : "getting-socket-info";
    }

private:
    DLLLOCAL QoreHashNode* getResolverPollInfo(ExceptionSink* xsink) const {
        std::vector<std::pair<int, int>> extra_fds;
        resolver->getExtraFds(extra_fds);
        ReferenceHolder<QoreHashNode> rv(getSocketPollInfoHash(xsink, 0, extra_fds), xsink);
        if (*xsink) {
            return nullptr;
        }
        int poll_timeout_ms = resolver->getPollTimeoutMs();
        rv->setKeyValue("poll_timeout_ms", poll_timeout_ms >= 0 ? poll_timeout_ms : 1, xsink);
        return rv.release();
    }

    QoreSocketObject* sock;
    Action action;
    bool host_lookup;
    std::unique_ptr<QoreCaresNameInfoResolver> resolver;
    struct sockaddr_storage addr = {};
    socklen_t len = 0;
    std::string socketname;
    std::string hostname;
    int v6only = -1;
    bool done = false;
    bool success = false;
};

//! Returns the certificate of the peer of a TLS connection in DER format, or nullptr if there is none (qore#9702)
/** Called with the lock of the socket held
*/
static BinaryNode* qore_socket_get_peer_cert_der(const qore_socket_private::SslRef& ssl) {
    std::unique_ptr<X509, decltype(&X509_free)> cert(ssl ? ssl->getPeerCertificate() : nullptr, &X509_free);
    return qore_x509_get_der(cert.get());
}

class QoreSocketObjectTlsStatePollOperation : public SocketPollOperationBase {
public:
    enum class Action {
        GetCipherName,
        GetCipherVersion,
        IsSecure,
        SetAlpnProtocols,
        SetCaLocations,
        SetCaTrustStore,
        SetTrustStore,
        GetAlpnProtocol,
        IsHttp2,
        VerifyPeerCertificate,
        GetRemoteCertificate,
        //! the peer's certificate of the TLS connection, also if the socket does not capture it (qore#9702)
        GetPeerCertificate,
        SetPinnedCert,
        GetPinnedCert,
        //! an exporter value of the connection (qore#9152)
        GetTlsExporter,
    };

    DLLLOCAL QoreSocketObjectTlsStatePollOperation(QoreSocketObject* sock, Action action)
            : sock(sock), action(action) {
        sock->ref();
    }

    //! Returns an exporter value of the connection (qore#9152)
    DLLLOCAL QoreSocketObjectTlsStatePollOperation(QoreSocketObject* sock, QoreTlsExporterArgs&& args)
            : sock(sock), action(Action::GetTlsExporter), exporter_args(std::move(args)) {
        sock->ref();
    }

    //! Sets or clears (with an empty string) the certificate pinned for TLS client connections (qore#8723)
    DLLLOCAL QoreSocketObjectTlsStatePollOperation(QoreSocketObject* sock, std::string&& pinned_der)
            : sock(sock), action(Action::SetPinnedCert), pinned_der(std::move(pinned_der)) {
        sock->ref();
    }

    DLLLOCAL QoreSocketObjectTlsStatePollOperation(QoreSocketObject* sock, std::vector<std::string>&& protocols)
            : sock(sock), action(Action::SetAlpnProtocols), protocols(std::move(protocols)) {
        sock->ref();
    }

    DLLLOCAL QoreSocketObjectTlsStatePollOperation(QoreSocketObject* sock, std::string&& ca_file,
            std::string&& ca_path)
            : sock(sock), action(Action::SetCaLocations), ca_file(std::move(ca_file)), ca_path(std::move(ca_path)) {
        sock->ref();
    }

    //! Sets the trust store of CA locations read under a sandbox policy; takes a reference to it (qore#7518)
    DLLLOCAL QoreSocketObjectTlsStatePollOperation(QoreSocketObject* sock, QoreSSLTrustStore* ts,
            std::string&& ca_file, std::string&& ca_path)
            : sock(sock), action(Action::SetCaTrustStore), ca_file(std::move(ca_file)), ca_path(std::move(ca_path)),
            trust_store(ts) {
        sock->ref();
        if (ts) {
            ts->ref();
        }
    }

    //! Sets or clears the in-memory trust store; takes a reference to it (qoretechnologies/qore#7248)
    DLLLOCAL QoreSocketObjectTlsStatePollOperation(QoreSocketObject* sock, QoreSSLTrustStore* ts)
            : sock(sock), action(Action::SetTrustStore), trust_store(ts) {
        sock->ref();
        if (ts) {
            ts->ref();
        }
    }

    DLLLOCAL ~QoreSocketObjectTlsStatePollOperation() override {
        ExceptionSink xsink;
        output.discard(&xsink);
        if (xsink) {
            xsink.clear();
        }
        if (trust_store) {
            trust_store->deref();
        }
        sock->deref(&xsink);
        if (xsink) {
            xsink.clear();
        }
    }

    DLLLOCAL virtual bool goalReached() const override {
        return done;
    }

    DLLLOCAL virtual void abort(ExceptionSink* xsink) override {
        output.discard(xsink);
        output = defaultValue();
        done = true;
    }

    DLLLOCAL virtual QoreHashNode* continuePoll(ExceptionSink* xsink) override {
        if (done) {
            return nullptr;
        }

        my_socket_priv* priv = my_socket_priv::getPriv(*sock);
        AutoLocker al(priv->m);
        if (priv->checkValid(xsink)) {
            output.discard(xsink);
            output = defaultValue();
            done = true;
            return nullptr;
        }

        qore_socket_private* sp = qore_socket_private::get(*priv->socket);
        qore_socket_private::SslRef ssl = sp->getSsl();
        switch (action) {
            case Action::GetCipherName:
                // other threads read the cipher from the cache until the TLS state changes
                sp->cacheTlsCipher();
                setStringValue(ssl ? ssl->getCipherName() : nullptr);
                break;

            case Action::GetCipherVersion:
                sp->cacheTlsCipher();
                setStringValue(ssl ? ssl->getCipherVersion() : nullptr);
                break;

            case Action::IsSecure:
                output = static_cast<bool>(ssl);
                break;

            case Action::SetAlpnProtocols:
                sp->alpn_protocols = protocols;
                output = 0;
                break;

            case Action::SetCaLocations:
                // CA locations set again replace any read under a sandbox policy (qore#7518)
                sp->setSslCaTrustStore(nullptr, nullptr, nullptr);
                sp->ssl_ca_file = ca_file;
                sp->ssl_ca_path = ca_path;
                output = 0;
                break;

            case Action::SetCaTrustStore:
                sp->setSslCaTrustStore(trust_store, ca_file.c_str(), ca_path.c_str());
                output = 0;
                break;

            case Action::SetTrustStore:
                sp->setSslTrustStore(trust_store);
                output = 0;
                break;

            case Action::GetAlpnProtocol:
                setAlpnValue(sp);
                break;

            case Action::IsHttp2:
                output = ssl ? ssl->isHttp2() : false;
                break;

            case Action::VerifyPeerCertificate:
                output = ssl ? static_cast<int64>(ssl->verifyPeerCertificate()) : static_cast<int64>(-1);
                break;

            case Action::GetRemoteCertificate:
                if (sp->remote_cert) {
                    sp->remote_cert->ref();
                    output = sp->remote_cert;
                }
                break;

            case Action::GetPeerCertificate:
                // the DER bytes: the caller creates the certificate object in its own thread
                output = qore_socket_get_peer_cert_der(ssl);
                break;

            case Action::SetPinnedCert:
                sp->setSslPinnedCert(std::move(pinned_der));
                output = 0;
                break;

            case Action::GetPinnedCert:
                // the DER bytes: the caller creates the certificate object in its own thread
                if (sp->hasSslPinnedCert()) {
                    SimpleRefHolder<BinaryNode> b(new BinaryNode);
                    b->append(sp->ssl_pinned_cert_der.data(), sp->ssl_pinned_cert_der.size());
                    output = b.release();
                }
                break;

            case Action::GetTlsExporter: {
                BinaryNode* b = ssl ? ssl->exportKeyingMaterial(exporter_args, "Socket::getTlsExporter", xsink)
                    : qore_tls_export_keying_material(nullptr, exporter_args, "Socket::getTlsExporter", xsink);
                if (b) {
                    output = b;
                }
                break;
            }
        }

        done = true;
        return nullptr;
    }

    DLLLOCAL virtual QoreValue getOutput() const override {
        return output.refSelf();
    }

    DLLLOCAL virtual const char* getStateImpl() const override {
        return done ? "tls-state-done" : "querying-tls-state";
    }

private:
    DLLLOCAL QoreValue defaultValue() const {
        switch (action) {
            case Action::IsSecure:
            case Action::IsHttp2:
                return false;
            case Action::VerifyPeerCertificate:
                return static_cast<int64>(-1);
            case Action::SetAlpnProtocols:
            case Action::SetCaLocations:
            case Action::SetCaTrustStore:
            case Action::SetTrustStore:
            case Action::SetPinnedCert:
                return static_cast<int64>(-1);
            case Action::GetPinnedCert:
            case Action::GetCipherName:
            case Action::GetCipherVersion:
            case Action::GetAlpnProtocol:
            case Action::GetRemoteCertificate:
            case Action::GetPeerCertificate:
            case Action::GetTlsExporter:
                return QoreValue();
        }
        return QoreValue();
    }

    DLLLOCAL void setStringValue(const char* str) {
        if (str && *str) {
            output = new QoreStringNode(str);
        }
    }

    DLLLOCAL void setAlpnValue(qore_socket_private* sp) {
        qore_socket_private::SslRef ssl = sp->getSsl();
        if (!ssl) {
            return;
        }
        std::string proto = ssl->getAlpnProtocol();
        if (!proto.empty()) {
            output = new QoreStringNode(proto.c_str());
        }
    }

    QoreSocketObject* sock;
    QoreValue output;
    Action action;
    std::vector<std::string> protocols;
    //! the CA locations for Action::SetCaLocations
    std::string ca_file;
    std::string ca_path;
    //! the trust store for Action::SetTrustStore; a reference is held
    QoreSSLTrustStore* trust_store = nullptr;
    //! the DER bytes of the certificate for Action::SetPinnedCert
    std::string pinned_der;
    //! the arguments of Action::GetTlsExporter
    QoreTlsExporterArgs exporter_args;
    bool done = false;
};

// see QorePollStepRelease.h
thread_local constinit QorePollStepReleases* qore_poll_step_releases = nullptr;

//! One step of another native poll operation, handed to the I/O thread by a thread that waits for it
/** The operation claims nothing on the socket: the claim of the operation that it continues stays as it is.  Its
    result, its exceptions and the references that it gives up are kept here for the waiting thread; an abort before the
    step only means that there is none.

    If the caller has given up, the references are released with this object: by the caller, or by a callback worker if
    the controller drops its own reference later (see AsyncIoSyncRelease)
*/
class QoreSocketObjectStepPollOperation : public SocketPollOperationBase {
public:
    DLLLOCAL QoreSocketObjectStepPollOperation(SocketPollOperationBase* polled_op) : polled_op(polled_op) {
        polled_op->ref();
        // holds the exceptions of the I/O thread for the waiting thread, on which they are counted when it takes them
        step_xsink.markExternallyManaged();
    }

    DLLLOCAL ~QoreSocketObjectStepPollOperation() override {
        // a step whose caller has given up: nobody takes its result
        step_xsink.clear();
        ExceptionSink xsink;
        if (info) {
            info->deref(&xsink);
        }
        polled_op->deref(&xsink);
    }

    DLLLOCAL virtual bool goalReached() const override {
        return stepped;
    }

    DLLLOCAL virtual void abort(ExceptionSink*) override {
    }

    DLLLOCAL virtual QoreHashNode* continuePoll(ExceptionSink*) override {
        if (!stepped) {
            stepped = true;
            ExceptionSink xsink;
            {
                QorePollStepReleaseScope scope(releases);
                info = polled_op->continuePoll(&xsink);
            }
            step_xsink.assimilate(xsink);
        }
        return nullptr;
    }

    DLLLOCAL virtual const char* getStateImpl() const override {
        return stepped ? "stepped" : "waiting";
    }

    //! Returns the poll information of the step, raises its exceptions, and releases what the step gave up
    /** Called once, when the operation has ended, by the thread that waited, without a lock of the operation
    */
    DLLLOCAL QoreHashNode* takeResult(ExceptionSink* xsink) {
        assert(stepped);
        xsink->assimilate(step_xsink);
        QoreHashNode* rv = info;
        info = nullptr;
        releases.release(xsink);
        return rv;
    }

private:
    SocketPollOperationBase* polled_op;
    QorePollStepReleases releases;
    QoreHashNode* info = nullptr;
    ExceptionSink step_xsink;
    bool stepped = false;
};

static QoreObject* qore_socket_object_make_poll_op(QoreObject* sock_obj, SocketPollOperationBase* poller,
        const char* goal, ExceptionSink* xsink) {
    ReferenceHolder<SocketPollOperationBase> poller_holder(poller, xsink);
    if (*xsink) {
        return nullptr;
    }

    ReferenceHolder<QoreObject> op_obj(new QoreObject(QC_SOCKETPOLLOPERATION, getProgram(), *poller_holder),
        xsink);
    poller_holder->setSelf(*op_obj);
    poller_holder.release();

    if (!*xsink) {
        qore_poll_op_set_member(op_obj, "sock", new WeakReferenceNode(sock_obj), xsink);
        qore_poll_op_set_member(op_obj, "goal", new QoreStringNode(goal), xsink);
    }
    return *xsink ? nullptr : op_obj.release();
}

//! Runs a synchronous call's operation that has no output
/** @param closed_if_canceled true if a canceled operation that has not reached its goal raises SOCKET-CLOSED (see
    qore_socket_object_exec_check_canceled()), as for a connect, a TLS upgrade or a TLS shutdown
*/
static int qore_socket_object_exec_poll_no_output(QoreSocketObject* s, SocketPollOperationBase* poller,
        int timeout_ms, const char* owner_name, const char* goal, ExceptionSink* xsink,
        bool closed_if_canceled = false) {
    ReferenceHolder<QoreObject> sock_obj(qore_socket_object_make_pollable_wrapper(s), xsink);
    ReferenceHolder<QoreObject> op_obj(
        qore_socket_object_make_poll_op(*sock_obj, poller, goal, xsink), xsink);
    if (*xsink) {
        return -1;
    }

    const char* timeout_warn_op = nullptr;
    if (!strcmp(goal, "connect") || !strcmp(goal, "connect-ssl") || !strcmp(goal, "upgrade-client-ssl")) {
        timeout_warn_op = "connect";
    }
    ReferenceHolder<QoreHashNode> result(
        qore_socket_object_exec_poll_operation(s, *sock_obj, *op_obj, timeout_ms, owner_name, xsink, nullptr,
            timeout_warn_op), xsink);
    // the operation is held by its object until the end of the function
    if (*xsink || (closed_if_canceled && qore_socket_object_exec_check_canceled(*result, poller, owner_name,
            xsink))) {
        return -1;
    }
    return 0;
}

static QoreValue qore_socket_object_exec_poll_output(QoreSocketObject* s, SocketPollOperationBase* poller,
        int timeout_ms, const char* owner_name, const char* goal, ExceptionSink* xsink) {
    ReferenceHolder<QoreObject> sock_obj(qore_socket_object_make_pollable_wrapper(s), xsink);
    ReferenceHolder<QoreObject> op_obj(
        qore_socket_object_make_poll_op(*sock_obj, poller, goal, xsink), xsink);
    if (*xsink) {
        return QoreValue();
    }

    ReferenceHolder<QoreHashNode> result(
        qore_socket_object_exec_poll_operation(s, *sock_obj, *op_obj, timeout_ms, owner_name, xsink), xsink);
    if (*xsink) {
        return QoreValue();
    }
    return poller->getOutput();
}

//! Raises an exception and returns -1 if the socket has an HTTP/2 session, on which no HTTP/1 message may be sent
/** The session is read through its holder (H2SessionHolder), which any thread may read, so the check needs no
    controller round trip
*/
static int qore_socket_object_check_http1_allowed(QoreSocketObject* s, const char* mname, ExceptionSink* xsink) {
    if (my_socket_priv::getPriv(*s)->hasH2SessionForAsyncPoll()) {
        xsink->raiseException("HTTP2-ERROR", "HTTP/1 message attempted on HTTP/2 connection (Socket::%s)", mname);
        return -1;
    }
    return 0;
}

static QoreValue qore_socket_object_exec_http2_enqueue(QoreSocketObject* s,
        QoreSocketObjectHttp2EnqueuePollOperation* poller, const char* owner_name, ExceptionSink* xsink) {
    ReferenceHolder<QoreObject> sock_obj(qore_socket_object_make_pollable_wrapper(s), xsink);
    ReferenceHolder<QoreObject> op_obj(
        qore_socket_object_make_poll_op(*sock_obj, poller, "done", xsink), xsink);
    if (*xsink) {
        return QoreValue();
    }

    ReferenceHolder<QoreHashNode> result(
        qore_socket_object_exec_poll_operation(s, *sock_obj, *op_obj, -1, owner_name, xsink), xsink);
    if (*xsink) {
        return QoreValue();
    }
    if (!poller->canceledIsOk()
            && qore_socket_object_exec_check_canceled(*result, poller, owner_name, xsink)) {
        return QoreValue();
    }
    if (poller->canceledIsOk() && *result && result->getKeyValue("canceled").getAsBool()
            && !poller->goalReached()) {
        return 0;
    }
    return poller->getOutput();
}

static int64 qore_socket_object_exec_http2_enqueue_int(QoreSocketObject* s,
        QoreSocketObjectHttp2EnqueuePollOperation* poller, const char* owner_name, ExceptionSink* xsink) {
    ValueHolder rv(qore_socket_object_exec_http2_enqueue(s, poller, owner_name, xsink), xsink);
    if (*xsink) {
        return -1;
    }
    return rv->isNothing() ? -1 : rv->getAsBigInt();
}

//! Charges data that the I/O thread received to the call that takes it (qore#10368); \a b can be nullptr
static BinaryNode* qore_socket_object_adopted(BinaryNode* b) {
    if (b) {
        qore_sb_adopted(QoreValue(b));
    }
    return b;
}

static BinaryNode* qore_socket_object_exec_http2_stream_data(QoreSocketObject* s,
        QoreSocketObjectHttp2StreamDataPollOperation* stream_data_poller, int32_t stream_id,
        ExceptionSink* xsink) {
    ReferenceHolder<QoreObject> sock_obj(qore_socket_object_make_pollable_wrapper(s), xsink);
    ReferenceHolder<QoreObject> op_obj(
        qore_socket_object_make_poll_op(*sock_obj, stream_data_poller, "http2-stream-data", xsink), xsink);
    if (*xsink) {
        return nullptr;
    }

    std::string owner_name("readHttp2StreamData:");
    owner_name += std::to_string(stream_id);
    ReferenceHolder<QoreHashNode> result(qore_socket_object_exec_poll_operation(s, *sock_obj, *op_obj,
        -1, owner_name.c_str(), xsink), xsink);
    if (*xsink) {
        return nullptr;
    }
    return qore_socket_object_adopted(stream_data_poller->takeOutput());
}

static bool qore_socket_object_exec_http2_stream_state(QoreSocketObject* s,
        QoreSocketObjectHttp2StreamStatePollOperation* stream_state_poller, int32_t stream_id,
        const char* owner_prefix, ExceptionSink* xsink) {
    ReferenceHolder<QoreObject> sock_obj(qore_socket_object_make_pollable_wrapper(s), xsink);
    ReferenceHolder<QoreObject> op_obj(
        qore_socket_object_make_poll_op(*sock_obj, stream_state_poller, "http2-stream-state", xsink), xsink);
    if (*xsink) {
        return true;
    }

    std::string owner_name(owner_prefix);
    owner_name += ':';
    owner_name += std::to_string(stream_id);
    ReferenceHolder<QoreHashNode> result(qore_socket_object_exec_poll_operation(s, *sock_obj, *op_obj,
        -1, owner_name.c_str(), xsink), xsink);
    if (*xsink) {
        return true;
    }

    QoreValue output = stream_state_poller->getOutput();
    return output.getAsBool();
}

static QoreValue qore_socket_object_exec_quic_enqueue(QoreSocketObject* s,
        QoreSocketObjectQuicEnqueuePollOperation* poller, const char* owner_name, ExceptionSink* xsink) {
    ReferenceHolder<QoreObject> sock_obj(qore_socket_object_make_pollable_wrapper(s), xsink);
    ReferenceHolder<QoreObject> op_obj(
        qore_socket_object_make_poll_op(*sock_obj, poller, "done", xsink), xsink);
    if (*xsink) {
        return QoreValue();
    }

    ReferenceHolder<QoreHashNode> result(
        qore_socket_object_exec_poll_operation(s, *sock_obj, *op_obj, -1, owner_name, xsink), xsink);
    if (*xsink) {
        return QoreValue();
    }
    if (!poller->canceledIsOk()
            && qore_socket_object_exec_check_canceled(*result, poller, owner_name, xsink)) {
        return QoreValue();
    }
    if (poller->canceledIsOk() && *result && result->getKeyValue("canceled").getAsBool()
            && !poller->goalReached()) {
        return 0;
    }
    return poller->getOutput();
}

static int64 qore_socket_object_exec_quic_enqueue_int(QoreSocketObject* s,
        QoreSocketObjectQuicEnqueuePollOperation* poller, const char* owner_name, ExceptionSink* xsink) {
    ValueHolder rv(qore_socket_object_exec_quic_enqueue(s, poller, owner_name, xsink), xsink);
    if (*xsink) {
        return -1;
    }
    return rv->isNothing() ? -1 : rv->getAsBigInt();
}

static int qore_socket_object_exec_stream_drain(QoreSocketObject* s,
        QoreSocketObjectStreamDrainPollOperation* stream_drain_poller, int timeout_ms,
        const char* owner_name, ExceptionSink* xsink) {
    ReferenceHolder<QoreObject> sock_obj(qore_socket_object_make_pollable_wrapper(s), xsink);
    ReferenceHolder<QoreObject> op_obj(
        qore_socket_object_make_poll_op(*sock_obj, stream_drain_poller, "stream-drained", xsink), xsink);
    if (*xsink) {
        return -1;
    }

    QoreHashNode* ex = nullptr;
    ReferenceHolder<QoreHashNode> result(
        qore_socket_object_exec_poll_operation(s, *sock_obj, *op_obj, timeout_ms, owner_name, xsink, &ex), xsink);
    ReferenceHolder<QoreHashNode> ex_holder(ex, xsink);
    if (*xsink) {
        return -1;
    }
    if (ex_holder) {
        if (qore_socket_object_exec_exception_is(**ex_holder, "SOCKET-TIMEOUT")) {
            return 1;
        }
        qore_socket_object_raise_poll_result_exception(*ex_holder, xsink);
        return -1;
    }

    QoreValue output = stream_drain_poller->getOutput();
    return output.isNothing() ? -1 : static_cast<int>(output.getAsBigInt());
}

static BinaryNode* qore_socket_object_exec_quic_stream_data(QoreSocketObject* s,
        QoreSocketObjectQuicStreamDataPollOperation* stream_data_poller, int timeout_ms,
        int64_t session_id, int64_t stream_id, ExceptionSink* xsink) {
    ReferenceHolder<QoreObject> sock_obj(qore_socket_object_make_pollable_wrapper(s), xsink);
    ReferenceHolder<QoreObject> op_obj(
        qore_socket_object_make_poll_op(*sock_obj, stream_data_poller, "quic-stream-data", xsink), xsink);
    if (*xsink) {
        return nullptr;
    }

    QoreHashNode* ex = nullptr;
    std::string owner_name("readQuicStreamDataBlock:");
    owner_name += std::to_string(session_id);
    owner_name += ':';
    owner_name += std::to_string(stream_id);
    ReferenceHolder<QoreHashNode> result(qore_socket_object_exec_poll_operation(s, *sock_obj, *op_obj,
        timeout_ms, owner_name.c_str(), xsink, &ex), xsink);
    ReferenceHolder<QoreHashNode> ex_holder(ex, xsink);
    if (*xsink) {
        return nullptr;
    }
    if (ex_holder) {
        if (qore_socket_object_exec_exception_is(**ex_holder, "SOCKET-TIMEOUT")) {
            xsink->raiseException("QUIC-STREAM-TIMEOUT",
                "timeout reading QUIC stream data (session %lld, stream %lld)",
                (long long)session_id, (long long)stream_id);
            return nullptr;
        }
        qore_socket_object_raise_poll_result_exception(*ex_holder, xsink);
        return nullptr;
    }

    return qore_socket_object_adopted(stream_data_poller->takeOutput(xsink));
}

static QoreValue qore_socket_object_exec_quic_datagram(QoreSocketObject* s,
        QoreSocketObjectQuicDatagramPollOperation* datagram_poller, int timeout_ms, int64_t session_id,
        int64_t stream_id, ExceptionSink* xsink) {
    ReferenceHolder<QoreObject> sock_obj(qore_socket_object_make_pollable_wrapper(s), xsink);
    ReferenceHolder<QoreObject> op_obj(
        qore_socket_object_make_poll_op(*sock_obj, datagram_poller, "quic-datagram", xsink), xsink);
    if (*xsink) {
        return QoreValue();
    }

    QoreHashNode* ex = nullptr;
    std::string owner_name("readQuicDatagram:");
    owner_name += std::to_string(session_id);
    owner_name += ':';
    owner_name += std::to_string(stream_id);
    ReferenceHolder<QoreHashNode> result(qore_socket_object_exec_poll_operation(s, *sock_obj, *op_obj,
        timeout_ms, owner_name.c_str(), xsink, &ex), xsink);
    ReferenceHolder<QoreHashNode> ex_holder(ex, xsink);
    if (*xsink) {
        return QoreValue();
    }
    if (ex_holder) {
        if (qore_socket_object_exec_exception_is(**ex_holder, "SOCKET-TIMEOUT")) {
            return QoreValue();
        }
        qore_socket_object_raise_poll_result_exception(*ex_holder, xsink);
        return QoreValue();
    }

    return qore_sb_adopted(datagram_poller->takeOutput());
}

static QoreValue qore_socket_object_exec_quic_connect_stream_data(QoreSocketObject* s,
        QoreSocketObjectQuicConnectStreamDataPollOperation* connect_data_poller, int64_t session_id,
        int64_t stream_id, ExceptionSink* xsink) {
    ReferenceHolder<QoreObject> sock_obj(qore_socket_object_make_pollable_wrapper(s), xsink);
    ReferenceHolder<QoreObject> op_obj(
        qore_socket_object_make_poll_op(*sock_obj, connect_data_poller, "quic-connect-stream-data", xsink), xsink);
    if (*xsink) {
        return QoreValue();
    }

    std::string owner_name("readQuicConnectStreamData:");
    owner_name += std::to_string(session_id);
    owner_name += ':';
    owner_name += std::to_string(stream_id);
    ReferenceHolder<QoreHashNode> result(qore_socket_object_exec_poll_operation(s, *sock_obj, *op_obj,
        -1, owner_name.c_str(), xsink), xsink);
    if (*xsink) {
        return QoreValue();
    }
    return qore_sb_adopted(connect_data_poller->takeOutput());
}

static QoreValue qore_socket_object_exec_quic_query(QoreSocketObject* s,
        QoreSocketObjectQuicQueryPollOperation* query_poller, const char* owner_name, ExceptionSink* xsink) {
    ReferenceHolder<QoreObject> sock_obj(qore_socket_object_make_pollable_wrapper(s), xsink);
    ReferenceHolder<QoreObject> op_obj(
        qore_socket_object_make_poll_op(*sock_obj, query_poller, "quic-query", xsink), xsink);
    if (*xsink) {
        return QoreValue();
    }

    ReferenceHolder<QoreHashNode> result(
        qore_socket_object_exec_poll_operation(s, *sock_obj, *op_obj, -1, owner_name, xsink), xsink);
    if (*xsink) {
        return QoreValue();
    }
    return query_poller->getOutput();
}

class QoreSocketObjectAsyncIoGuard {
public:
    QoreSocketObjectAsyncIoGuard(my_socket_priv& priv, ExceptionSink* xsink, unsigned direction)
            : priv(priv), direction(direction) {
        SocketSyncPoll::assertNotOnIoThread("Socket", "sync", xsink);
        if (qore_on_async_io_thread() || (xsink && *xsink)) {
            return;
        }
        AutoLocker al(priv.m);
        active = !priv.startAsyncSequenceIo(xsink, direction);
    }

    ~QoreSocketObjectAsyncIoGuard() {
        if (active) {
            AutoLocker al(priv.m);
            priv.clearAsyncSequenceIo(direction);
        }
    }

    explicit operator bool() const {
        return active;
    }

private:
    my_socket_priv& priv;
    unsigned direction;
    bool active = false;
};

static int qore_socket_object_exec_connect(QoreSocketObject* s, const char* target, int timeout_ms, bool ssl,
        ExceptionSink* xsink) {
    s->ref();
    ReferenceHolder<SocketPollOperationBase> poller(new SocketConnectPollOperation(xsink, ssl, target, s, true),
        xsink);
    if (*xsink) {
        return -1;
    }

    my_socket_priv* priv = my_socket_priv::getPriv(*s);
    QoreSocketObjectAsyncIoGuard async_guard(*priv, xsink, NB_ALL);
    if (!async_guard) {
        return -1;
    }

    const char* goal = ssl ? "connect-ssl" : "connect";
    return qore_socket_object_exec_poll_no_output(s, poller.release(), timeout_ms, goal, goal, xsink, true);
}

static int qore_socket_object_exec_connect_inet(QoreSocketObject* s, const char* host, const char* service,
        int family, int socktype, int protocol, int timeout_ms, bool ssl, ExceptionSink* xsink) {
    s->ref();
    ReferenceHolder<SocketPollOperationBase> poller(
        new SocketConnectPollOperation(xsink, ssl, host, service, family, socktype, protocol, s, true), xsink);
    if (*xsink) {
        return -1;
    }

    my_socket_priv* priv = my_socket_priv::getPriv(*s);
    QoreSocketObjectAsyncIoGuard async_guard(*priv, xsink, NB_ALL);
    if (!async_guard) {
        return -1;
    }

    const char* goal = ssl ? "connect-ssl" : "connect";
    return qore_socket_object_exec_poll_no_output(s, poller.release(), timeout_ms, goal, goal, xsink, true);
}

static int qore_socket_object_exec_connect_unix(QoreSocketObject* s, const char* path, int socktype, int protocol,
        int timeout_ms, bool ssl, ExceptionSink* xsink) {
    s->ref();
    ReferenceHolder<SocketPollOperationBase> poller(
        new SocketConnectPollOperation(xsink, ssl, path, socktype, protocol, s, true), xsink);
    if (*xsink) {
        return -1;
    }

    my_socket_priv* priv = my_socket_priv::getPriv(*s);
    QoreSocketObjectAsyncIoGuard async_guard(*priv, xsink, NB_ALL);
    if (!async_guard) {
        return -1;
    }

    const char* goal = ssl ? "connect-ssl" : "connect";
    return qore_socket_object_exec_poll_no_output(s, poller.release(), timeout_ms, goal, goal, xsink, true);
}

static int qore_socket_object_exec_upgrade_ssl(QoreSocketObject* s, int timeout_ms, bool server,
        ExceptionSink* xsink) {
    s->ref();
    ReferenceHolder<SocketPollOperationBase> poller(
        server
            ? static_cast<SocketPollOperationBase*>(new SocketUpgradeServerSslPollOperation(xsink, s, true))
            : static_cast<SocketPollOperationBase*>(new SocketUpgradeClientSslPollOperation(xsink, s, true)),
        xsink);
    if (*xsink) {
        return -1;
    }

    my_socket_priv* priv = my_socket_priv::getPriv(*s);
    QoreSocketObjectAsyncIoGuard async_guard(*priv, xsink, NB_ALL);
    if (!async_guard) {
        return -1;
    }

    const char* goal = server ? "upgrade-server-ssl" : "upgrade-client-ssl";
    return qore_socket_object_exec_poll_no_output(s, poller.release(), timeout_ms, goal, goal, xsink, true);
}

static int qore_socket_object_exec_shutdown_ssl(QoreSocketObject* s, ExceptionSink* xsink) {
    s->ref();
    ReferenceHolder<SocketPollOperationBase> poller(new SocketShutdownSslPollOperation(xsink, s, true), xsink);
    if (*xsink) {
        return -1;
    }

    my_socket_priv* priv = my_socket_priv::getPriv(*s);
    QoreSocketObjectAsyncIoGuard async_guard(*priv, xsink, NB_ALL);
    if (!async_guard) {
        return -1;
    }

    return qore_socket_object_exec_poll_no_output(s, poller.release(), -1, "shutdownSSL", "shutdown-ssl", xsink,
        true);
}

static int qore_socket_object_exec_http2_flush(QoreSocketObject* s, const char* owner_name, ExceptionSink* xsink,
        bool submit_ping = false, bool missing_h2_ok = false) {
    s->ref();
    ReferenceHolder<SocketPollOperationBase> poller(
        new SocketHttp2FlushPollOperation(xsink, s, true, submit_ping, missing_h2_ok), xsink);
    if (*xsink) {
        return -1;
    }

    my_socket_priv* priv = my_socket_priv::getPriv(*s);
    QoreSocketObjectAsyncIoGuard async_guard(*priv, xsink, NB_ALL);
    if (!async_guard) {
        return -1;
    }

    return qore_socket_object_exec_poll_no_output(s, poller.release(), -1, owner_name, "done", xsink);
}

static int qore_socket_object_exec_quic_flush(QoreSocketObject* s, int64_t session_id,
        const char* owner_name, ExceptionSink* xsink) {
    ReferenceHolder<SocketPollOperationBase> poller(
        new QoreSocketObjectQuicFlushPollOperation(s, session_id), xsink);
    if (*xsink) {
        return -1;
    }

    my_socket_priv* priv = my_socket_priv::getPriv(*s);
    QoreSocketObjectAsyncIoGuard async_guard(*priv, xsink, NB_ALL);
    if (!async_guard) {
        return -1;
    }

    return qore_socket_object_exec_poll_no_output(s, poller.release(), -1, owner_name, "done", xsink);
}

static int qore_socket_object_exec_shutdown_write(QoreSocketObject* s, ExceptionSink* xsink) {
    s->ref();
    SocketShutdownWritePollOperation* shutdown_poller = new SocketShutdownWritePollOperation(s);
    ReferenceHolder<SocketPollOperationBase> poller(shutdown_poller, xsink);
    if (*xsink) {
        return -1;
    }

    my_socket_priv* priv = my_socket_priv::getPriv(*s);
    QoreSocketObjectAsyncIoGuard async_guard(*priv, xsink, NB_ALL);
    if (!async_guard) {
        return -1;
    }

    ReferenceHolder<QoreObject> sock_obj(qore_socket_object_make_pollable_wrapper(s), xsink);
    ReferenceHolder<QoreObject> op_obj(
        qore_socket_object_make_poll_op(*sock_obj, poller.release(), "shutdown", xsink), xsink);
    if (*xsink) {
        return -1;
    }

    ReferenceHolder<QoreHashNode> result(
        qore_socket_object_exec_poll_operation(s, *sock_obj, *op_obj, -1, "shutdown", xsink), xsink);
    return *xsink ? -1 : shutdown_poller->getRc();
}

static int qore_socket_object_exec_close(QoreSocketObject* s) {
    ExceptionSink xsink;

    ReferenceHolder<QoreObject> ctl_obj(qore_get_async_io_controller_obj(&xsink), &xsink);
    if (!ctl_obj) {
        return -1;
    }
    ReferenceHolder<AsyncIoControllerPriv> ctrl(
        static_cast<AsyncIoControllerPriv*>(
            (*ctl_obj)->getReferencedPrivateData(CID_ASYNCIOCONTROLLER, &xsink)), &xsink);
    if (xsink || !ctrl) {
        xsink.clear();
        return -1;
    }

    int rc = ctrl->close(s, &xsink);
    if (xsink) {
        xsink.clear();
        return -1;
    }
    return rc;
}

static int qore_socket_object_exec_setup(QoreSocketObject* s, SocketSetupPollOperation* setup_poller,
        const char* owner_name, const char* goal, ExceptionSink* xsink) {
    s->ref();
    ReferenceHolder<SocketSetupPollOperation> poller(setup_poller, xsink);
    if (*xsink) {
        return -1;
    }

    bool config_action = poller->isConfigAction();
    // the SSL actions reconfigure the live SSL object, so a thread that is not on an I/O execution path (where the
    // socket is not being driven by the controller) leaves them to the controller (they still skip the ownership
    // guard below, as every config action does)
    bool inline_config = config_action && (poller->isThreadSafeConfigAction() || SocketSyncPoll::onIoExecutionPath());

    // Config actions never block: each completes in a single continuePoll() call -- one
    // setsockopt()/getsockopt() or private-data update, all under the socket's mutex, which is the lock every
    // operation of the controller on this socket takes too -- and never waits for socket readiness, which is why
    // they skip the async I/O guard taken below.  Driving one inline therefore does exactly what the controller
    // would do minus the cross-thread hop (two thread switches), on any thread: that also keeps the sync config
    // APIs usable from async I/O execution paths instead of tripping assertNotOnIoThread() in
    // qore_socket_object_exec_poll_operation().
    //
    // This must live here rather than in each caller: libqore owns socket safety, so no
    // Qore-level or module-level caller has to know which thread it is running on.
    if (inline_config) {
        // config actions always return nullptr from continuePoll(); hold it anyway
        ReferenceHolder<QoreHashNode> unused(poller->continuePoll(xsink), xsink);
        return *xsink ? -1 : poller->getRc();
    }

    if (!config_action) {
        my_socket_priv* priv = my_socket_priv::getPriv(*s);
        QoreSocketObjectAsyncIoGuard async_guard(*priv, xsink, NB_ALL);
        if (!async_guard) {
            return -1;
        }

        ReferenceHolder<QoreObject> sock_obj(qore_socket_object_make_pollable_wrapper(s), xsink);
        ReferenceHolder<QoreObject> op_obj(
            qore_socket_object_make_poll_op(*sock_obj, poller.release(), goal, xsink), xsink);
        if (*xsink) {
            return -1;
        }

        ReferenceHolder<QoreHashNode> result(
            qore_socket_object_exec_poll_operation(s, *sock_obj, *op_obj, -1, owner_name, xsink), xsink);
        return *xsink ? -1 : setup_poller->getRc();
    }

    ReferenceHolder<QoreObject> sock_obj(qore_socket_object_make_pollable_wrapper(s), xsink);
    ReferenceHolder<QoreObject> op_obj(
        qore_socket_object_make_poll_op(*sock_obj, poller.release(), goal, xsink), xsink);
    if (*xsink) {
        return -1;
    }

    ReferenceHolder<QoreHashNode> result(
        qore_socket_object_exec_poll_operation(s, *sock_obj, *op_obj, -1, owner_name, xsink), xsink);
    return *xsink ? -1 : setup_poller->getRc();
}

//! Runs a setup operation that reports errors with a return code and the error number instead of an exception
/** The operation runs on an I/O thread, whose error number the calling thread cannot see, so the error number that
    the operation recorded is set in the calling thread when the operation fails.
*/
static int qore_socket_object_exec_setup_no_exception(QoreSocketObject* s, SocketSetupPollOperation* setup_poller,
        const char* owner_name, const char* goal, ExceptionSink& xsink) {
    // keep the operation to read its error number after it has run; held, so that it is released also when memory
    // cannot be allocated while it runs (std::bad_alloc, qore#8772)
    setup_poller->ref();
    int rc;
    int err;
    {
        ReferenceHolder<SocketSetupPollOperation> keep(setup_poller, &xsink);
        rc = qore_socket_object_exec_setup(s, setup_poller, owner_name, goal, &xsink);
        err = setup_poller->getErrorCode();
    }
    if (xsink || rc < 0) {
        bool failed = xsink;
        xsink.clear();
        sock_set_raw_error(err);
        return failed ? -1 : rc;
    }
    return rc;
}

static QoreHashNode* qore_socket_object_get_addr_info_from_output(const QoreValue output, const char* err,
        ExceptionSink* xsink) {
    if (output.getType() != NT_HASH) {
        xsink->raiseException(err, "expected address information from async socket operation, got '%s'",
            output.getFullTypeName());
        return nullptr;
    }

    const QoreHashNode* h = output.get<const QoreHashNode>();
    QoreValue addr_value = h->getKeyValue("addr");
    QoreValue len_value = h->getKeyValue("len");
    if (addr_value.getType() != NT_BINARY || len_value.getType() != NT_INT) {
        xsink->raiseException(err, "invalid address information from async socket operation");
        return nullptr;
    }

    const BinaryNode* bin = addr_value.get<const BinaryNode>();
    if (bin->size() != sizeof(struct sockaddr_storage)) {
        xsink->raiseException(err, "invalid socket address size from async socket operation: %zu", bin->size());
        return nullptr;
    }

    int64 raw_len = len_value.getAsBigInt();
    if (raw_len <= 0 || raw_len > static_cast<int64>(sizeof(struct sockaddr_storage))) {
        xsink->raiseException(err, "invalid socket address length from async socket operation: " QLLD, raw_len);
        return nullptr;
    }

    struct sockaddr_storage addr = {};
    memcpy(&addr, bin->getPtr(), sizeof(addr));

    // NT_STRING values may be inline (SSO) short strings with no QoreStringNode; access them safely
    std::string socketname;
    QoreValue socketname_value = h->getKeyValue("socketname");
    if (socketname_value.getType() == NT_STRING) {
        socketname = QoreStringDataHelper(socketname_value).c_str();
    }

    std::string hostname;
    QoreValue hostname_value = h->getKeyValue("hostname");
    if (hostname_value.getType() == NT_STRING) {
        hostname = QoreStringDataHelper(hostname_value).c_str();
    }

    int v6only = -1;
    QoreValue v6only_value = h->getKeyValue("v6only");
    if (v6only_value.getType() == NT_INT) {
        v6only = v6only_value.getAsBigInt() ? 1 : 0;
    }

    return qore_socket_private::makeAddrInfo(addr, static_cast<socklen_t>(raw_len), socketname,
        hostname.empty() ? nullptr : hostname.c_str(), v6only);
}

static QoreHashNode* qore_socket_object_exec_address_info(QoreSocketObject* s,
        QoreSocketObjectAddressInfoPollOperation::Action action, bool host_lookup, const char* owner_name,
        const char* err, ExceptionSink* xsink) {
    s->ref();
    ReferenceHolder<QoreSocketObjectAddressInfoPollOperation> poller(
        new QoreSocketObjectAddressInfoPollOperation(s, action, host_lookup), xsink);

    if (!host_lookup) {
        // without a host lookup the operation reads the addresses with getpeername() or getsockname() under the
        // socket's mutex in its first continuePoll() and is done, so there is no hop to the controller's I/O thread
        // (two thread switches) and no need for the Qore objects that submit it; with a lookup the operation waits
        // for the resolver and runs on the controller
        ReferenceHolder<QoreHashNode> unused(poller->continuePoll(xsink), xsink);
        assert(*xsink || poller->goalReached());
        if (*xsink) {
            return nullptr;
        }
        ValueHolder output(poller->getOutput(), xsink);
        return *xsink ? nullptr : qore_socket_object_get_addr_info_from_output(*output, err, xsink);
    }

    // the operation object takes over the reference to the poller
    QoreSocketObjectAddressInfoPollOperation* p = poller.release();
    ReferenceHolder<QoreObject> sock_obj(qore_socket_object_make_pollable_wrapper(s), xsink);
    ReferenceHolder<QoreObject> op_obj(
        qore_socket_object_make_poll_op(*sock_obj, p, "done", xsink), xsink);
    if (*xsink) {
        return nullptr;
    }

    ReferenceHolder<QoreHashNode> result(
        qore_socket_object_exec_poll_operation(s, *sock_obj, *op_obj, -1, owner_name, xsink), xsink);
    if (*xsink) {
        return nullptr;
    }

    ValueHolder output(p->getOutput(), xsink);
    return *xsink ? nullptr : qore_socket_object_get_addr_info_from_output(*output, err, xsink);
}

void my_socket_priv::setAccept(QoreSocketObject& sock, QoreObject* o, bool host_lookup) {
    ExceptionSink xsink;
    ReferenceHolder<QoreHashNode> info(qore_socket_object_exec_address_info(&sock,
        QoreSocketObjectAddressInfoPollOperation::Action::Peer, host_lookup, "setAccept",
        "SOCKET-GETPEERINFO-ERROR", &xsink), &xsink);
    if (!xsink && info) {
        qore_socket_private::setAccept(o, **info);
    }
    if (xsink) {
        xsink.clear();
    }
}

void qore_socket_raise_accept_without_connection(const QoreHashNode* result, const char* method,
        ExceptionSink* xsink) {
    // a cancellation of the thread that ended the accept first is reported as such (see
    // qore_socket_raise_pending_cancel())
    if (qore_socket_raise_pending_cancel(method, xsink)) {
        return;
    }
    if (result && result->getKeyValue("canceled").getAsBool()) {
        xsink->raiseException("SOCKET-CLOSED", "the listening socket was closed while Socket::%s() was waiting for "
            "a connection", method);
        return;
    }
    xsink->raiseException("SOCKET-ACCEPT-ERROR", "Socket::%s() ended without a connection", method);
}

static QoreSocketObject* qore_socket_object_exec_accept(QoreSocketObject* s, int timeout_ms, bool ssl,
        ExceptionSink* xsink, SocketSource* source = nullptr) {
    s->ref();
    SocketAcceptPollOperation* accept_poller = new SocketAcceptPollOperation(xsink, s, ssl, source, true);
    ReferenceHolder<SocketPollOperationBase> poller(accept_poller, xsink);
    if (*xsink) {
        return nullptr;
    }
    // the caller gets the accepted socket itself, not a Socket object, whose release would invalidate it
    accept_poller->setNativeOutput();

    my_socket_priv* priv = my_socket_priv::getPriv(*s);
    QoreSocketObjectAsyncIoGuard async_guard(*priv, xsink, NB_ALL);
    if (!async_guard) {
        return nullptr;
    }

    ReferenceHolder<QoreObject> sock_obj(qore_socket_object_make_pollable_wrapper(s), xsink);
    const char* goal = ssl ? "accept-ssl" : "accept";
    ReferenceHolder<QoreObject> op_obj(
        qore_socket_object_make_poll_op(*sock_obj, poller.release(), goal, xsink), xsink);
    if (*xsink) {
        return nullptr;
    }

    QoreHashNode* ex = nullptr;
    ReferenceHolder<QoreHashNode> result(
        qore_socket_object_exec_poll_operation(s, *sock_obj, *op_obj, timeout_ms, goal, xsink, &ex), xsink);
    ReferenceHolder<QoreHashNode> ex_holder(ex, xsink);
    if (*xsink) {
        return nullptr;
    }
    if (ex_holder) {
        if (qore_socket_object_exec_exception_is(**ex_holder, "SOCKET-TIMEOUT")
                && !strcmp(static_cast<SocketPollOperationBase*>(accept_poller)->getStateImpl(), "accepting")) {
            return nullptr;
        }
        qore_socket_object_raise_poll_result_exception(*ex_holder, xsink);
        return nullptr;
    }

    QoreSocketObject* accepted = accept_poller->takeAcceptedSocket(xsink);
    if (*xsink) {
        if (accepted) {
            accepted->deref(xsink);
        }
        return nullptr;
    }
    if (!accepted) {
        // no connection and no timeout: the operation was canceled
        qore_socket_raise_accept_without_connection(*result, ssl ? "acceptSSL" : "accept", xsink);
        return nullptr;
    }
    return accepted;
}

static int qore_socket_object_exec_send_poll(QoreSocketObject* s, SocketPollOperationBase* poller,
        int timeout_ms, ExceptionSink* xsink, unsigned async_direction = NB_SEND) {
    ReferenceHolder<SocketPollOperationBase> poller_holder(poller, xsink);
    if (*xsink) {
        return -1;
    }

    my_socket_priv* priv = my_socket_priv::getPriv(*s);
    QoreSocketObjectAsyncIoGuard async_guard(*priv, xsink, async_direction);
    if (!async_guard) {
        return -1;
    }

    ReferenceHolder<QoreObject> sock_obj(qore_socket_object_make_pollable_wrapper(s), xsink);
    ReferenceHolder<QoreObject> op_obj(
        qore_socket_object_make_poll_op(*sock_obj, poller_holder.release(), "send", xsink), xsink);
    if (*xsink) {
        return -1;
    }

    ReferenceHolder<QoreHashNode> result(
        qore_socket_object_exec_poll_operation(s, *sock_obj, *op_obj, timeout_ms, "send", xsink, nullptr, "send"),
        xsink);
    if (*xsink || qore_socket_object_exec_check_canceled(*result, poller, "send", xsink)) {
        return -1;
    }
    return 0;
}

static int qore_socket_object_exec_send_binary(QoreSocketObject* s, BinaryNode* data,
        int timeout_ms, ExceptionSink* xsink) {
    s->ref();
    return qore_socket_object_exec_send_poll(s, new SocketSendPollOperation(xsink, data, s, true), timeout_ms, xsink);
}

static int qore_socket_object_exec_send_bytes(QoreSocketObject* s, const void* data, size_t size,
        int timeout_ms, ExceptionSink* xsink) {
    SimpleRefHolder<BinaryNode> bin(new BinaryNode());
    bin->append(data, size);
    return qore_socket_object_exec_send_binary(s, bin.release(), timeout_ms, xsink);
}

struct SocketObjectInputStreamRefGuard {
    SocketObjectInputStreamRefGuard(InputStream* is, ExceptionSink* xsink, bool active)
            : is(active ? is : nullptr), xsink(xsink) {
        if (this->is) {
            this->is->ref();
        }
    }

    ~SocketObjectInputStreamRefGuard() {
        if (is) {
            is->deref(xsink);
        }
    }

private:
    InputStream* is;
    ExceptionSink* xsink;
};

struct SocketObjectOutputStreamRefGuard {
    SocketObjectOutputStreamRefGuard(OutputStream* os, ExceptionSink* xsink, bool active)
            : os(active ? os : nullptr), xsink(xsink) {
        if (this->os) {
            this->os->ref();
        }
    }

    ~SocketObjectOutputStreamRefGuard() {
        if (os) {
            os->deref(xsink);
        }
    }

private:
    OutputStream* os;
    ExceptionSink* xsink;
};

static int qore_socket_object_exec_send_input_stream_poll(QoreSocketObject* s, InputStream* is,
        QoreObject* is_obj, int64 size, int timeout_ms, ExceptionSink* xsink, bool reassign_after) {
    if (!size) {
        return 0;
    }
    if (!is->isIoThreadSafe()) {
        xsink->raiseException("SOCKET-SEND-ERROR", "InputStream is not I/O thread safe");
        return -1;
    }

    my_socket_priv* priv = my_socket_priv::getPriv(*s);
    QoreSocketObjectAsyncIoGuard async_guard(*priv, xsink, NB_SEND);
    if (!async_guard) {
        return -1;
    }

    SocketObjectInputStreamRefGuard caller_ref(is, xsink, reassign_after);
    s->ref();
    is->ref();
    if (is_obj) {
        is_obj->ref();
    }
    ReferenceHolder<SocketPollOperationBase> poller(
        new SocketSendInputStreamPollOperation(xsink, s, is, is_obj, size, timeout_ms, true, true), xsink);
    if (*xsink) {
        return -1;
    }

    is->unassignThread(xsink);
    if (*xsink) {
        return -1;
    }

    int rc = qore_socket_object_exec_send_poll(s, poller.release(), -1, xsink);
    if (reassign_after) {
        if (!*xsink) {
            is->reassignThread(xsink);
        } else {
            ExceptionSink reassign_xsink;
            is->reassignThread(&reassign_xsink);
            if (reassign_xsink) {
                reassign_xsink.clear();
            }
        }
    }
    return rc;
}

static int qore_socket_object_exec_send_http_chunked_body_input_stream_poll(QoreSocketObject* s,
        InputStream* is, QoreObject* is_obj, size_t max_chunk_size, int timeout_ms, bool send_terminal_chunk,
        ExceptionSink* xsink, bool reassign_after) {
    if (!is->isIoThreadSafe()) {
        xsink->raiseException("SOCKET-SEND-ERROR", "InputStream is not I/O thread safe");
        return -1;
    }

    SocketObjectInputStreamRefGuard caller_ref(is, xsink, reassign_after);
    s->ref();
    is->ref();
    if (is_obj) {
        is_obj->ref();
    }
    ReferenceHolder<SocketPollOperationBase> poller(
        new SocketSendHttpChunkedInputStreamPollOperation(xsink, s, is, is_obj, max_chunk_size, timeout_ms,
            send_terminal_chunk, QORE_SOURCE_SOCKET, true),
        xsink);
    if (*xsink) {
        return -1;
    }

    is->unassignThread(xsink);
    if (*xsink) {
        return -1;
    }

    int rc = qore_socket_object_exec_send_poll(s, poller.release(), -1, xsink);
    if (reassign_after) {
        if (!*xsink) {
            is->reassignThread(xsink);
        } else {
            ExceptionSink reassign_xsink;
            is->reassignThread(&reassign_xsink);
            if (reassign_xsink) {
                reassign_xsink.clear();
            }
        }
    }
    return rc;
}

static int qore_socket_object_exec_recv_output_stream_poll(QoreSocketObject* s, OutputStream* os,
        QoreObject* os_obj, int64 size, int timeout_ms, ExceptionSink* xsink, bool reassign_after,
        bool emit_data_events) {
    if (!size) {
        return 0;
    }
    if (!os->isIoThreadSafe()) {
        xsink->raiseException("SOCKET-RECV-ERROR", "OutputStream is not I/O thread safe");
        return -1;
    }

    my_socket_priv* priv = my_socket_priv::getPriv(*s);
    QoreSocketObjectAsyncIoGuard async_guard(*priv, xsink, NB_RECV);
    if (!async_guard) {
        return -1;
    }

    SocketObjectOutputStreamRefGuard caller_ref(os, xsink, reassign_after);
    s->ref();
    os->ref();
    if (os_obj) {
        os_obj->ref();
    }
    ReferenceHolder<SocketPollOperationBase> poller(
        new SocketRecvOutputStreamPollOperation(xsink, s, os, os_obj, size, timeout_ms, emit_data_events, true),
        xsink);
    if (*xsink) {
        return -1;
    }

    // the operation is held by its object until the end of the function
    SocketPollOperationBase* stream_poller = *poller;
    ReferenceHolder<QoreObject> sock_obj(qore_socket_object_make_pollable_wrapper(s), xsink);
    ReferenceHolder<QoreObject> op_obj(
        qore_socket_object_make_poll_op(*sock_obj, poller.release(), "received", xsink), xsink);
    if (*xsink) {
        return -1;
    }

    os->unassignThread(xsink);
    if (*xsink) {
        return -1;
    }

    ReferenceHolder<QoreHashNode> result(
        qore_socket_object_exec_poll_operation(s, *sock_obj, *op_obj, -1, "recvToOutputStream", xsink), xsink);
    if (!*xsink) {
        qore_socket_object_exec_check_canceled(*result, stream_poller, "recvToOutputStream", xsink);
    }
    if (reassign_after) {
        if (!*xsink) {
            os->reassignThread(xsink);
        } else {
            ExceptionSink reassign_xsink;
            os->reassignThread(&reassign_xsink);
            if (reassign_xsink) {
                reassign_xsink.clear();
            }
        }
        qore_sb_adopt_stream(os);
    }
    return *xsink ? -1 : 0;
}

static int qore_socket_object_exec_write_output_stream_poll(QoreSocketObject* s, OutputStream* os,
        QoreObject* os_obj, const BinaryNode& data, int timeout_ms, ExceptionSink* xsink, bool reassign_after) {
    if (!data.size()) {
        return 0;
    }
    if (!os->isIoThreadSafe()) {
        xsink->raiseException("SOCKET-WRITE-ERROR", "OutputStream is not I/O thread safe");
        return -1;
    }

    SocketObjectOutputStreamRefGuard caller_ref(os, xsink, reassign_after);
    s->ref();
    os->ref();
    if (os_obj) {
        os_obj->ref();
    }
    ReferenceHolder<SocketPollOperationBase> poller(
        new SocketWriteOutputStreamPollOperation(xsink, s, os, os_obj,
            static_cast<BinaryNode*>(data.refSelf()), timeout_ms), xsink);
    if (*xsink) {
        return -1;
    }

    // the operation is held by its object until the end of the function
    SocketPollOperationBase* stream_poller = *poller;
    ReferenceHolder<QoreObject> sock_obj(qore_socket_object_make_pollable_wrapper(s), xsink);
    ReferenceHolder<QoreObject> op_obj(
        qore_socket_object_make_poll_op(*sock_obj, poller.release(), "written", xsink), xsink);
    if (*xsink) {
        return -1;
    }

    os->unassignThread(xsink);
    if (*xsink) {
        return -1;
    }

    ReferenceHolder<QoreHashNode> result(
        qore_socket_object_exec_poll_operation(s, *sock_obj, *op_obj, -1, "writeOutputStream", xsink), xsink);
    if (!*xsink) {
        qore_socket_object_exec_check_canceled(*result, stream_poller, "writeOutputStream", xsink);
    }
    if (reassign_after) {
        if (!*xsink) {
            os->reassignThread(xsink);
        } else {
            ExceptionSink reassign_xsink;
            os->reassignThread(&reassign_xsink);
            if (reassign_xsink) {
                reassign_xsink.clear();
            }
        }
        qore_sb_adopt_stream(os);
    }
    return *xsink ? -1 : 0;
}

static int qore_socket_object_exec_send_string(QoreSocketObject* s, const QoreStringNode& data,
        int timeout_ms, ExceptionSink* xsink, QoreStringNode** sent_data = nullptr) {
    SimpleRefHolder<QoreStringNode> tmp;
    if (data.getEncoding() != s->getEncoding()) {
        tmp = data.convertEncoding(s->getEncoding(), xsink);
        if (*xsink) {
            return -1;
        }
    }

    if (sent_data) {
        *sent_data = tmp ? tmp->stringRefSelf() : data.stringRefSelf();
    }

    s->ref();
    return qore_socket_object_exec_send_poll(s,
        new SocketSendPollOperation(xsink, tmp ? tmp.release() : data.stringRefSelf(), s, true), timeout_ms, xsink);
}

static QoreValue qore_socket_object_exec_recv_poll(QoreSocketObject* s, SocketRecvPollOperationBase* poller,
        int timeout_ms, const char* owner_name, ExceptionSink* xsink) {
    SocketRecvPollOperationBase* recv_poller = poller;
    ReferenceHolder<SocketPollOperationBase> poller_holder(poller, xsink);
    if (*xsink) {
        return QoreValue();
    }

    my_socket_priv* priv = my_socket_priv::getPriv(*s);
    QoreSocketObjectAsyncIoGuard async_guard(*priv, xsink, NB_RECV);
    if (!async_guard) {
        return QoreValue();
    }

    ReferenceHolder<QoreObject> sock_obj(qore_socket_object_make_pollable_wrapper(s), xsink);
    ReferenceHolder<QoreObject> op_obj(
        qore_socket_object_make_poll_op(*sock_obj, poller_holder.release(), "received", xsink), xsink);
    if (*xsink) {
        return QoreValue();
    }

    ReferenceHolder<QoreHashNode> result(
        qore_socket_object_exec_poll_operation(s, *sock_obj, *op_obj, timeout_ms, owner_name, xsink, nullptr, "recv"),
        xsink);
    if (*xsink || qore_socket_object_exec_check_canceled(*result, recv_poller, owner_name, xsink)) {
        return QoreValue();
    }
    return qore_sb_adopted(recv_poller->getOutput());
}

static QoreValue qore_socket_object_exec_recv_value(QoreSocketObject* s, int64 size, int timeout_ms,
        bool to_string, ExceptionSink* xsink) {
    s->ref();
    if (size > 0) {
        if (size > std::numeric_limits<ssize_t>::max()) {
            xsink->raiseException("SOCKET-RECV-ERROR",
                "requested receive size " QLLD " exceeds the maximum supported size",
                size);
            s->deref(xsink);
            return QoreValue();
        }
        return qore_socket_object_exec_recv_poll(s,
            new SocketRecvPollOperation(xsink, static_cast<ssize_t>(size), s, to_string, true),
            timeout_ms, "recv", xsink);
    }
    return qore_socket_object_exec_recv_poll(s, new SocketRecvDataPollOperation(xsink, s, to_string, true),
        timeout_ms, "recv", xsink);
}

static QoreStringNode* qore_socket_object_exec_recv_string(QoreSocketObject* s, int64 size,
        int timeout_ms, ExceptionSink* xsink) {
    ValueHolder result(qore_socket_object_exec_recv_value(s, size, timeout_ms, true, xsink), xsink);
    if (*xsink) {
        return nullptr;
    }
    if (result->isNothing()) {
        return new QoreStringNode;
    }
    if (result->getType() != NT_STRING) {
        xsink->raiseException("SOCKET-RECV-ERROR", "expected string data from async receive operation, got '%s'",
            result->getFullTypeName());
        return nullptr;
    }
    // the received NT_STRING value may be an inline (SSO) short string; materialize a node safely
    return QoreStringNodeValueHelper(*result).getReferencedValue();
}

static BinaryNode* qore_socket_object_exec_recv_binary(QoreSocketObject* s, int64 size,
        int timeout_ms, ExceptionSink* xsink) {
    ValueHolder result(qore_socket_object_exec_recv_value(s, size, timeout_ms, false, xsink), xsink);
    if (*xsink) {
        return nullptr;
    }
    if (result->isNothing()) {
        return new BinaryNode;
    }
    if (result->getType() != NT_BINARY) {
        xsink->raiseException("SOCKET-RECV-ERROR", "expected binary data from async receive operation, got '%s'",
            result->getFullTypeName());
        return nullptr;
    }
    return result.release().get<BinaryNode>();
}

static BinaryNode* qore_socket_object_exec_recv_bytes(QoreSocketObject* s, size_t size,
        int timeout_ms, ExceptionSink* xsink) {
    SimpleRefHolder<BinaryNode> bin(qore_socket_object_exec_recv_binary(s, size, timeout_ms, xsink));
    if (*xsink) {
        return nullptr;
    }
    if (bin->size() != size) {
        xsink->raiseException("SOCKET-RECV-ERROR",
            "expected " QLLD " byte(s) from async receive operation, got " QLLD,
            static_cast<int64>(size), static_cast<int64>(bin->size()));
        return nullptr;
    }
    return bin.release();
}

static QoreHashNode* qore_socket_object_exec_read_http_header(QoreSocketObject* s, QoreHashNode* info,
        int timeout_ms, ExceptionSink* xsink) {
    s->ref();
    SocketReadHttpHeaderPollOperation* header_poller = new SocketReadHttpHeaderPollOperation(xsink, s, true);
    ReferenceHolder<SocketPollOperationBase> poller(header_poller, xsink);
    if (*xsink) {
        return nullptr;
    }

    my_socket_priv* priv = my_socket_priv::getPriv(*s);
    QoreSocketObjectAsyncIoGuard async_guard(*priv, xsink, NB_RECV);
    if (!async_guard) {
        return nullptr;
    }

    ReferenceHolder<QoreObject> sock_obj(qore_socket_object_make_pollable_wrapper(s), xsink);
    ReferenceHolder<QoreObject> op_obj(
        qore_socket_object_make_poll_op(*sock_obj, poller.release(), "received", xsink), xsink);
    if (*xsink) {
        return nullptr;
    }

    ReferenceHolder<QoreHashNode> result(
        qore_socket_object_exec_poll_operation(s, *sock_obj, *op_obj, timeout_ms, "readHTTPHeader", xsink, nullptr,
            "recv"), xsink);
    if (*xsink || qore_socket_object_exec_check_canceled(*result, header_poller, "readHTTPHeader", xsink)) {
        return nullptr;
    }

    ValueHolder output(header_poller->getOutput(), xsink);
    if (*xsink) {
        return nullptr;
    }
    if (output->getType() != NT_HASH) {
        xsink->raiseException("SOCKET-HTTP-ERROR",
            "expected hash output from async HTTP header operation, got '%s'",
            output->getFullTypeName());
        return nullptr;
    }

    QoreHashNode* output_hash = output->get<QoreHashNode>();
    QoreValue hdr_val = output_hash->getKeyValue("hdr");
    if (hdr_val.getType() != NT_HASH) {
        xsink->raiseException("SOCKET-HTTP-ERROR",
            "expected 'hdr' hash output from async HTTP header operation, got '%s'",
            hdr_val.getFullTypeName());
        return nullptr;
    }

    ReferenceHolder<QoreHashNode> hdr(hdr_val.get<const QoreHashNode>()->hashRefSelf(), xsink);
    if (info) {
        QoreValue info_val = output_hash->getKeyValue("info");
        if (info_val.getType() != NT_HASH) {
            xsink->raiseException("SOCKET-HTTP-ERROR",
                "expected 'info' hash output from async HTTP header operation, got '%s'",
                info_val.getFullTypeName());
            return nullptr;
        }
        info->merge(info_val.get<const QoreHashNode>(), xsink);
    }
    return *xsink ? nullptr : hdr.release();
}

static QoreStringNode* qore_socket_object_exec_read_http_header_string(QoreSocketObject* s,
        int timeout_ms, ExceptionSink* xsink) {
    // the rest of a chunked body that was not read to its end would be taken for the header (issue 7417)
    if (my_socket_priv::getPriv(*s)->checkHttpChunkedBodyFinished(xsink)) {
        return nullptr;
    }
    SimpleRefHolder<QoreStringNode> pattern(new QoreStringNode("\r\n\r\n"));
    s->ref();
    ValueHolder result(qore_socket_object_exec_recv_poll(s,
        new SocketRecvHttpLinePollOperation(xsink, *pattern, s, true, true, "header"),
        timeout_ms, "readHTTPHeaderString", xsink), xsink);
    if (*xsink) {
        return nullptr;
    }
    if (result->getType() != NT_STRING) {
        xsink->raiseException("SOCKET-HTTP-ERROR",
            "expected string output from async HTTP header string operation, got '%s'",
            result->getFullTypeName());
        return nullptr;
    }

    // the received NT_STRING value may be an inline (SSO) short string; materialize a node safely
    QoreStringNodeValueHelper raw_holder(*result);
    const QoreStringNode* raw = *raw_holder;
    const size_t len = raw->size();
    SimpleRefHolder<QoreStringNode> hdr;
    // the header is given without the empty line that ends it, whatever its line ends (qore#7491), and its last
    // line ends with LF
    size_t text_size = qore_socket_private::getHttpHeaderTextSize(raw->c_str(), len);
    if (text_size < len) {
        hdr = new QoreStringNode(raw->c_str(), text_size, raw->getEncoding());
        hdr->concat('\n');
    } else {
        hdr = raw->stringRefSelf();
    }

    my_socket_priv::getPriv(*s)->doDataEvent(QORE_EVENT_HTTP_HEADERS_READ, QORE_SOURCE_SOCKET, **hdr);
    return hdr.release();
}

static size_t qore_socket_object_exec_http_line_payload_size(const QoreStringNode& line) {
    // the line is taken as every reader of a chunked body takes it (issue 7417)
    return my_socket_priv::httpLinePayloadSize(line.c_str(), line.size());
}

static bool qore_socket_object_exec_http_blank_line(const QoreStringNode& line) {
    return !qore_socket_object_exec_http_line_payload_size(line);
}

static int qore_socket_object_exec_run_http_recv_data_callback(
        const ResolvedCallReferenceNode* recv_callback, const AbstractQoreNode& data, ExceptionSink* xsink) {
    ReferenceHolder<QoreListNode> args(new QoreListNode(autoTypeInfo), xsink);
    ReferenceHolder<QoreHashNode> arg(new QoreHashNode(autoTypeInfo), xsink);
    arg->setKeyValue("data", data.realCopy(), xsink);
    arg->setKeyValue("chunked", true, xsink);
    args->push(arg.release(), nullptr);
    if (*xsink) {
        return -1;
    }

    ValueHolder rv(recv_callback->invoke(*args, xsink), xsink);
    return *xsink ? -1 : 0;
}

static int qore_socket_object_exec_run_http_recv_header_callback(QoreObject* obj,
        const ResolvedCallReferenceNode* recv_callback, const QoreHashNode* hdr, QoreHashNode* info,
        ExceptionSink* xsink) {
    ReferenceHolder<QoreListNode> args(new QoreListNode(autoTypeInfo), xsink);
    ReferenceHolder<QoreHashNode> arg(new QoreHashNode(autoTypeInfo), xsink);
    arg->setKeyValue("hdr", hdr ? hdr->refSelf() : nullptr, xsink);
    arg->setKeyValue("info", info, xsink);
    if (obj) {
        arg->setKeyValue("obj", obj->objectRefSelf(), xsink);
    }
    arg->setKeyValue("send_aborted", false, xsink);
    args->push(arg.release(), nullptr);
    if (*xsink) {
        return -1;
    }

    ValueHolder rv(recv_callback->invoke(*args, xsink), xsink);
    return *xsink ? -1 : 0;
}

//! reads a chunk size line or a line of a trailer section, within the size limit of the socket (qore#6867)
/** @param what \c "chunk size line" or \c "chunked body trailer"
    @param used the size of the part of the trailer section read before this line, which counts against the limit
*/
static QoreStringNode* qore_socket_object_exec_recv_http_line(QoreSocketObject* s, int timeout_ms,
        const char* owner_name, ExceptionSink* xsink, const char* what, size_t used = 0) {
    SimpleRefHolder<QoreStringNode> pattern(new QoreStringNode("\r\n"));
    s->ref();
    ValueHolder result(qore_socket_object_exec_recv_poll(s,
        new SocketRecvHttpLinePollOperation(xsink, *pattern, s, true, true, what, used),
        timeout_ms, owner_name, xsink), xsink);
    if (*xsink) {
        return nullptr;
    }
    if (result->getType() != NT_STRING) {
        xsink->raiseException("SOCKET-RECV-ERROR", "expected string data from async receive operation, got '%s'",
            result->getFullTypeName());
        return nullptr;
    }
    // the received NT_STRING value may be an inline (SSO) short string; materialize a node safely
    return QoreStringNodeValueHelper(*result).getReferencedValue();
}

static int qore_socket_object_exec_read_http_chunked_trailers(QoreSocketObject* s, QoreHashNode& output,
        int timeout_ms, const char* owner_name, ExceptionSink* xsink, QoreHashNode* info = nullptr,
        bool* has_trailers = nullptr) {
    QoreString trailers(s->getEncoding());
    // the timeout is the time for the whole section: a peer that sends its lines one by one gets no more
    int64 end_us = timeout_ms >= 0 ? q_clock_getmicros_monotonic() + static_cast<int64>(timeout_ms) * 1000 : 0;
    int line_timeout_ms = timeout_ms;
    unsigned cancel_check = 0;
    while (true) {
        if (!(cancel_check++ % 100) && qore_check_cancel(xsink, "socket chunked trailer read")) {
            return -1;
        }
        // a line that is there is taken also without time left for the first one (a timeout of 0)
        if (timeout_ms >= 0 && !trailers.empty()) {
            int64 left_us = end_us - q_clock_getmicros_monotonic();
            if (left_us <= 0) {
                xsink->raiseException("SOCKET-TIMEOUT", "timed out after %d ms reading the trailer section of a "
                    "chunked body", timeout_ms);
                return -1;
            }
            line_timeout_ms = static_cast<int>((left_us + 999) / 1000);
        }

        // the lines of the trailer section count together against the limit
        SimpleRefHolder<QoreStringNode> line(
            qore_socket_object_exec_recv_http_line(s, line_timeout_ms, owner_name, xsink, "chunked body trailer",
                trailers.size()));
        if (*xsink) {
            return -1;
        }
        if (qore_socket_object_exec_http_blank_line(**line)) {
            break;
        }
        trailers.concat(line->c_str(), line->size());
    }

    if (has_trailers) {
        *has_trailers = !trailers.empty();
    }
    if (!trailers.empty()) {
        my_socket_priv* priv = my_socket_priv::getPriv(*s);
        if (priv->convertHeaderToHash(output, trailers, xsink, info)) {
            return -1;
        }
        priv->doReadHttpHeaderEvent(QORE_EVENT_HTTP_FOOTERS_RECEIVED, output, QORE_SOURCE_SOCKET);
    }
    return 0;
}

static QoreHashNode* qore_socket_object_exec_read_http_chunked_body(QoreSocketObject* s, int timeout_ms,
        bool binary_body, bool read_once, const char* owner_name, ExceptionSink* xsink, OutputStream* os = nullptr,
        const ResolvedCallReferenceNode* recv_callback = nullptr, QoreObject* obj = nullptr) {
    assert(!os || (binary_body && !read_once && !recv_callback));
    assert(!recv_callback || !read_once);

    SocketSyncPoll::assertNotOnIoThread("Socket", owner_name, xsink);
    if (*xsink) {
        return nullptr;
    }

    if (!os && !recv_callback) {
        s->ref();
        ValueHolder rv(qore_socket_object_exec_recv_poll(s,
            new SocketReadHttpChunkedBodyPollOperation(xsink, s, binary_body, read_once, QORE_SOURCE_SOCKET),
            timeout_ms, owner_name, xsink), xsink);
        if (*xsink) {
            return nullptr;
        }
        if (rv->getType() != NT_HASH) {
            xsink->raiseException("READ-HTTP-CHUNK-ERROR",
                "expected hash output from async chunked body read operation, got '%s'", rv->getFullTypeName());
            return nullptr;
        }
        return rv.releaseAs<QoreHashNode>();
    }

    my_socket_priv* priv = my_socket_priv::getPriv(*s);
    QoreSocketObjectAsyncIoGuard async_guard(*priv, xsink, NB_RECV);
    if (!async_guard) {
        return nullptr;
    }

    // the body is unfinished until the read reaches its end (issue 7417)
    priv->startHttpChunkedBodyRead();

    SimpleRefHolder<BinaryNode> body_bin(binary_body && !os && !recv_callback ? new BinaryNode : nullptr);
    SimpleRefHolder<QoreStringNode> body_str(binary_body || recv_callback
        ? nullptr
        : new QoreStringNode(s->getEncoding()));

    // the total size of the chunk data read; the body is not accumulated in callback or output stream mode, so
    // the limit is applied to this total
    int64 body_size = 0;
    bool chunk_text_started = false;
    const QoreEncoding* chunk_text_enc = nullptr;
    unsigned cancel_check = 0;
    while (true) {
        if (!(cancel_check++ % 100) && qore_check_cancel(xsink, "socket chunked body read")) {
            return nullptr;
        }

        SimpleRefHolder<QoreStringNode> line(
            qore_socket_object_exec_recv_http_line(s, timeout_ms, owner_name, xsink, "chunk size line"));
        if (*xsink) {
            return nullptr;
        }

        size_t line_len = qore_socket_object_exec_http_line_payload_size(**line);
        // the size is parsed as the other readers of a chunked body parse it (issue 7417)
        int64_t chunk_size = 0;
        if (my_socket_priv::parseHttpChunkSize(line->c_str(), line_len, chunk_size, xsink)) {
            return nullptr;
        }

        priv->doChunkedReadEvent(QORE_EVENT_HTTP_CHUNK_SIZE, static_cast<size_t>(chunk_size), line_len,
            QORE_SOURCE_SOCKET);

        if (!chunk_size) {
            ReferenceHolder<QoreHashNode> output(new QoreHashNode(autoTypeInfo), xsink);
            if (!os && !recv_callback) {
                if (binary_body) {
                    output->setKeyValue("body", body_bin.release(), xsink);
                } else {
                    output->setKeyValue("body", body_str.release(), xsink);
                }
            }
            ReferenceHolder<QoreHashNode> info(recv_callback ? new QoreHashNode(autoTypeInfo) : nullptr, xsink);
            bool has_trailers = false;
            if (*xsink || qore_socket_object_exec_read_http_chunked_trailers(s, **output, timeout_ms, owner_name,
                    xsink, *info, &has_trailers)) {
                return nullptr;
            }
            // the whole body has been read
            priv->finishHttpChunkedBodyRead();
            if (recv_callback) {
                if (qore_socket_object_exec_run_http_recv_header_callback(obj, recv_callback,
                        has_trailers ? *output : nullptr, info.release(), xsink)) {
                    return nullptr;
                }
                return nullptr;
            }
            return output.release();
        }

        // apply the limit before the chunk is read, so no data over the limit is read, written, or delivered
        int64 max_chunked_body_size = priv->getMaxChunkedBodySize();
        if (max_chunked_body_size > 0 && chunk_size > max_chunked_body_size - body_size) {
            xsink->raiseException("HTTP-BODY-TOO-LARGE", "chunked body size " QLLD " exceeds maximum " QLLD,
                body_size + static_cast<int64>(chunk_size), max_chunked_body_size);
            return nullptr;
        }
        body_size += chunk_size;

        SimpleRefHolder<BinaryNode> chunk(qore_socket_object_exec_recv_bytes(s, static_cast<size_t>(chunk_size),
            timeout_ms, xsink));
        if (*xsink) {
            return nullptr;
        }

        priv->doDataEvent(QORE_EVENT_HTTP_CHUNKED_DATA_READ, QORE_SOURCE_SOCKET, chunk->getPtr(), chunk->size());
        if (os) {
            int write_rc = qore_socket_object_exec_write_output_stream_poll(s, os, nullptr, **chunk, timeout_ms,
                xsink, true);
            if (write_rc == -1 || *xsink) {
                return nullptr;
            }
        } else if (!recv_callback && qore_socket_append_http_body(xsink, *body_bin,
                binary_body ? nullptr : *body_str, chunk->getPtr(), chunk->size())) {
            return nullptr;
        }

        SimpleRefHolder<BinaryNode> crlf(qore_socket_object_exec_recv_bytes(s, 2, timeout_ms, xsink));
        if (*xsink) {
            return nullptr;
        }
        // the chunk data ends with a line end (RFC 9112 section 7.1)
        if (crlf->size() != 2 || memcmp(crlf->getPtr(), "\r\n", 2)) {
            xsink->raiseException("READ-HTTP-CHUNK-ERROR", "the data of a chunk of " QLLD " bytes is not followed by "
                "a line end", static_cast<int64>(chunk_size));
            return nullptr;
        }
        priv->doChunkedReadEvent(QORE_EVENT_HTTP_CHUNKED_DATA_RECEIVED, static_cast<size_t>(chunk_size),
            static_cast<size_t>(chunk_size) + 2, QORE_SOURCE_SOCKET);

        if (recv_callback) {
            if (binary_body) {
                if (qore_socket_object_exec_run_http_recv_data_callback(recv_callback, **chunk, xsink)) {
                    return nullptr;
                }
            } else {
                const QoreEncoding* str_enc = qore_socket_resolve_text_encoding(s->getEncoding(),
                    chunk_text_started, chunk_text_enc, static_cast<const char*>(chunk->getPtr()), chunk->size());
                SimpleRefHolder<QoreStringNode> chunk_str(new QoreStringNode(
                    static_cast<const char*>(chunk->getPtr()), chunk->size(), str_enc));
                if (qore_socket_object_exec_run_http_recv_data_callback(recv_callback, **chunk_str, xsink)) {
                    return nullptr;
                }
            }
        }

        if (read_once) {
            ReferenceHolder<QoreHashNode> output(new QoreHashNode(autoTypeInfo), xsink);
            assert(binary_body);
            output->setKeyValue("body", body_bin.release(), xsink);
            return *xsink ? nullptr : output.release();
        }
    }
}

static QoreHashNode* qore_socket_object_exec_read_server_sent_event(QoreSocketObject* s,
        const QoreStringNode* content_encoding, int64 max_event_size, int timeout_ms, ExceptionSink* xsink) {
    s->ref();
    ValueHolder rv(qore_socket_object_exec_recv_poll(s,
        new SocketReadServerSentEventPollOperation(xsink, s, content_encoding, max_event_size, true), timeout_ms,
        "readServerSentEvent", xsink), xsink);
    if (*xsink) {
        return nullptr;
    }
    if (rv->getType() != NT_HASH) {
        xsink->raiseException("SOCKET-SSE-ERROR",
            "expected hash output from async SSE read operation, got '%s'", rv->getFullTypeName());
        return nullptr;
    }
    return rv.releaseAs<QoreHashNode>();
}

static int qore_socket_object_exec_send_http_message(QoreSocketObject* s, QoreHashNode* info,
        const char* method, const char* path, const char* http_version, const QoreHashNode* headers,
        const void* data, size_t size, const QoreStringNode* body_event, int source, int timeout_ms,
        ExceptionSink* xsink) {
    my_socket_priv* priv = my_socket_priv::getPriv(*s);
    QoreSocketObjectAsyncIoGuard async_guard(*priv, xsink, NB_SEND);
    if (!async_guard) {
        return -1;
    }

    if (qore_socket_object_check_http1_allowed(s, "sendHTTPMessage", xsink)) {
        return -1;
    }

    QoreString hdr(s->getEncoding());
    if (priv->getSendHttpMessageHeaders(xsink, hdr, info, method, path, http_version, headers, size, source)) {
        return -1;
    }

    SimpleRefHolder<BinaryNode> msg(new BinaryNode());
    msg->append(hdr.c_str(), hdr.size());
    if (size && data) {
        msg->append(data, size);
    }

    int rc = qore_socket_object_exec_send_binary(s, msg.release(), timeout_ms, xsink);
    if (!rc && size && data) {
        if (body_event) {
            my_socket_priv::getPriv(*s)->doDataEvent(QORE_EVENT_SOCKET_DATA_SENT, source, *body_event);
        } else {
            my_socket_priv::getPriv(*s)->doDataEvent(QORE_EVENT_SOCKET_DATA_SENT, source, data, size);
        }
    }
    return rc;
}

static int qore_socket_object_exec_send_http_response(QoreSocketObject* s, QoreHashNode* info,
        int code, const char* desc, const char* http_version, const QoreHashNode* headers,
        const void* data, size_t size, const QoreStringNode* body_event, int source, int timeout_ms,
        ExceptionSink* xsink) {
    my_socket_priv* priv = my_socket_priv::getPriv(*s);
    QoreSocketObjectAsyncIoGuard async_guard(*priv, xsink, NB_SEND);
    if (!async_guard) {
        return -1;
    }

    if (qore_socket_object_check_http1_allowed(s, "sendHTTPResponse", xsink)) {
        return -1;
    }

    QoreString hdr(s->getEncoding());
    if (priv->getSendHttpResponseHeaders(xsink, hdr, info, code, desc, http_version, headers, size, source)) {
        return -1;
    }

    SimpleRefHolder<BinaryNode> msg(new BinaryNode());
    msg->append(hdr.c_str(), hdr.size());
    if (size && data) {
        msg->append(data, size);
    }

    int rc = qore_socket_object_exec_send_binary(s, msg.release(), timeout_ms, xsink);
    if (!rc && size && data) {
        if (body_event) {
            priv->doDataEvent(QORE_EVENT_SOCKET_DATA_SENT, source, *body_event);
        } else {
            priv->doDataEvent(QORE_EVENT_SOCKET_DATA_SENT, source, data, size);
        }
    }
    return rc;
}

static int qore_socket_object_exec_send_http_chunked_body_trailer(QoreSocketObject* s,
        const QoreHashNode* trailer, int source, int timeout_ms, ExceptionSink* xsink) {
    // a trailer section is checked as over HTTP/2 and HTTP/3 (q_check_http_trailers()): a name that is not a token
    // or a value with a CR or LF would end it and start another message, and a field that frames or routes the
    // message, is specific to the connection, or is processed before the content cannot be in it
    if (q_check_http_trailers(trailer, "SOCKET-SEND-ERROR", xsink)) {
        return -1;
    }
    my_socket_priv* priv = my_socket_priv::getPriv(*s);
    QoreSocketObjectAsyncIoGuard async_guard(*priv, xsink, NB_SEND);
    if (!async_guard) {
        return -1;
    }

    QoreString hdr(s->getEncoding());
    hdr.concat("0\r\n");
    qore_socket_private::do_headers(hdr, trailer, 0, false);

    int rc = qore_socket_object_exec_send_bytes(s, hdr.c_str(), hdr.size(), timeout_ms, xsink);
    if (!rc && trailer) {
        priv->doHeaderEvent(QORE_EVENT_HTTP_FOOTERS_SENT, source, *trailer);
    }
    return rc;
}

static void qore_socket_object_exec_set_http_chunk_prefix(QoreString& prefix, size_t size) {
    prefix.sprintf(QLLX "\r\n", static_cast<unsigned long long>(size));
}

static int qore_socket_object_exec_run_http_trailer_callback(
        const ResolvedCallReferenceNode* trailer_callback, ReferenceHolder<QoreHashNode>& trailer,
        ExceptionSink* xsink) {
    if (!trailer_callback) {
        return 0;
    }

    ValueHolder rv(trailer_callback->invoke(nullptr, xsink), xsink);
    if (*xsink) {
        return -1;
    }

    switch (rv->getType()) {
        case NT_NOTHING:
            break;
        case NT_HASH:
            trailer = rv.releaseAs<QoreHashNode>();
            break;
        default:
            xsink->raiseException("HTTP-TRAILER-ERROR", "chunked callback returned type '%s'; expecting 'hash' "
                "or 'NOTHING'", rv->getTypeName());
            return -1;
    }
    return 0;
}

static int qore_socket_object_exec_send_http_chunked_body_input_stream(QoreSocketObject* s,
        InputStream* input_stream, size_t max_chunk_size, const ResolvedCallReferenceNode* trailer_callback,
        int timeout_ms, ExceptionSink* xsink) {
    SocketSyncPoll::assertNotOnIoThread("Socket", "sendHTTPChunkedBodyFromInputStream", xsink);
    if (*xsink) {
        return -1;
    }

    my_socket_priv* priv = my_socket_priv::getPriv(*s);
    QoreSocketObjectAsyncIoGuard async_guard(*priv, xsink, NB_SEND);
    if (!async_guard) {
        return -1;
    }

    int rc = qore_socket_object_exec_send_http_chunked_body_input_stream_poll(s, input_stream, nullptr,
        max_chunk_size, timeout_ms, !trailer_callback, xsink, true);
    if (rc) {
        return -1;
    }
    if (!trailer_callback) {
        return 0;
    }

    ReferenceHolder<QoreHashNode> trailer(xsink);
    if (qore_socket_object_exec_run_http_trailer_callback(trailer_callback, trailer, xsink)) {
        return -1;
    }
    if (trailer) {
        return qore_socket_object_exec_send_http_chunked_body_trailer(s, *trailer, QORE_SOURCE_SOCKET,
            timeout_ms, xsink);
    }
    return qore_socket_object_exec_send_bytes(s, "0\r\n\r\n", 5, timeout_ms, xsink);
}

static bool qore_socket_object_exec_is_data_available(QoreSocketObject* s, int timeout_ms, ExceptionSink* xsink);

static bool qore_socket_object_exec_check_send_aborted(QoreSocketObject* s, bool* aborted, ExceptionSink* xsink) {
    if (!aborted) {
        return false;
    }

    bool data_available = qore_socket_object_exec_is_data_available(s, 0, xsink);
    if (data_available || *xsink) {
        *aborted = true;
        return true;
    }
    return false;
}

static bool qore_socket_object_exec_try_clear_send_error_as_aborted(QoreSocketObject* s, bool* aborted,
        ExceptionSink* xsink) {
    if (!aborted || !*xsink) {
        return false;
    }

    ExceptionSink aborted_xsink;
    bool data_available = qore_socket_object_exec_is_data_available(s, 0, &aborted_xsink);
    if (aborted_xsink) {
        aborted_xsink.clear();
        return false;
    }
    if (!data_available) {
        return false;
    }

    xsink->clear();
    *aborted = true;
    return true;
}

static int qore_socket_object_exec_send_http_chunked_body_callback(QoreSocketObject* s,
        const ResolvedCallReferenceNode* send_callback, int source, int timeout_ms, bool* aborted,
        ExceptionSink* xsink) {
    assert(!aborted || !(*aborted));

    my_socket_priv* priv = my_socket_priv::getPriv(*s);
    QoreSocketObjectAsyncIoGuard async_guard(*priv, xsink, NB_SEND);
    if (!async_guard) {
        return -1;
    }

    unsigned cancel_check = 0;
    while (true) {
        if (!(cancel_check++ % 100) && qore_check_cancel(xsink, "socket chunked callback send")) {
            return -1;
        }

        if (qore_socket_object_exec_check_send_aborted(s, aborted, xsink)) {
            return *xsink ? -1 : 0;
        }

        ValueHolder res(send_callback->invoke(nullptr, xsink), xsink);
        if (*xsink) {
            return -1;
        }

        const void* data = nullptr;
        size_t size = 0;
        const QoreStringNode* body_event = nullptr;
        bool done = false;
        // keeps a referenced string node alive past the switch when the callback returns a string
        // (a NT_STRING value may be an inline SSO short string with no QoreStringNode of its own)
        SimpleRefHolder<QoreStringNode> str_holder;

        switch (res->getType()) {
            case NT_STRING: {
                str_holder = QoreStringNodeValueHelper(*res).getReferencedValue();
                if (str_holder->empty()) {
                    done = true;
                    break;
                }
                data = str_holder->c_str();
                size = str_holder->size();
                body_event = *str_holder;
                break;
            }
            case NT_BINARY: {
                const BinaryNode* bin = res->get<const BinaryNode>();
                if (bin->empty()) {
                    done = true;
                    break;
                }
                data = bin->getPtr();
                size = bin->size();
                break;
            }
            case NT_HASH:
                if (qore_socket_object_exec_send_http_chunked_body_trailer(s, res->get<const QoreHashNode>(),
                        source, timeout_ms, xsink)
                        && !qore_socket_object_exec_try_clear_send_error_as_aborted(s, aborted, xsink)) {
                    return -1;
                }
                return 0;
            case NT_NOTHING:
            case NT_NULL:
                done = true;
                break;
            default:
                xsink->raiseException("SOCKET-CALLBACK-ERROR", "HTTP chunked data callback returned type '%s'; "
                    "expecting one of: 'string', 'binary', 'hash', 'nothing' (or 'NULL')", res->getTypeName());
                return -1;
        }

        if (done) {
            if (qore_socket_object_exec_send_bytes(s, "0\r\n\r\n", 5, timeout_ms, xsink)
                    && !qore_socket_object_exec_try_clear_send_error_as_aborted(s, aborted, xsink)) {
                return -1;
            }
            return 0;
        }

        QoreString prefix;
        qore_socket_object_exec_set_http_chunk_prefix(prefix, size);
        if (qore_socket_object_exec_send_bytes(s, prefix.c_str(), prefix.size(), timeout_ms, xsink)
                || qore_socket_object_exec_send_bytes(s, data, size, timeout_ms, xsink)
                || qore_socket_object_exec_send_bytes(s, "\r\n", 2, timeout_ms, xsink)) {
            return qore_socket_object_exec_try_clear_send_error_as_aborted(s, aborted, xsink) ? 0 : -1;
        }

        if (body_event) {
            priv->doDataEvent(QORE_EVENT_HTTP_CHUNKED_DATA_SENT, source, *body_event);
        } else {
            priv->doDataEvent(QORE_EVENT_HTTP_CHUNKED_DATA_SENT, source, data, size);
        }
    }
}

static int qore_socket_object_exec_send_http_message_callback(QoreSocketObject* s, QoreHashNode* info,
        const char* method, const char* path, const char* http_version, const QoreHashNode* headers,
        const ResolvedCallReferenceNode* send_callback, int source, int timeout_ms, bool* aborted,
        ExceptionSink* xsink) {
    my_socket_priv* priv = my_socket_priv::getPriv(*s);
    QoreSocketObjectAsyncIoGuard async_guard(*priv, xsink, NB_SEND);
    if (!async_guard) {
        return -1;
    }

    if (qore_socket_object_check_http1_allowed(s, "sendHTTPMessageWithCallback", xsink)) {
        return -1;
    }

    QoreString hdr(s->getEncoding());
    if (priv->getSendHttpMessageChunkedHeaders(xsink, hdr, info, method, path, http_version, headers, source)) {
        return -1;
    }

    if (qore_socket_object_exec_send_bytes(s, hdr.c_str(), hdr.size(), timeout_ms, xsink)) {
        return -1;
    }
    return qore_socket_object_exec_send_http_chunked_body_callback(s, send_callback, source, timeout_ms, aborted,
        xsink);
}

static int qore_socket_object_exec_send_http_response_callback(QoreSocketObject* s, QoreHashNode* info,
        int code, const char* desc, const char* http_version, const QoreHashNode* headers,
        const ResolvedCallReferenceNode* send_callback, int source, int timeout_ms, bool* aborted,
        ExceptionSink* xsink) {
    my_socket_priv* priv = my_socket_priv::getPriv(*s);
    QoreSocketObjectAsyncIoGuard async_guard(*priv, xsink, NB_SEND);
    if (!async_guard) {
        return -1;
    }

    if (qore_socket_object_check_http1_allowed(s, "sendHTTPResponseWithCallback", xsink)) {
        return -1;
    }

    QoreString hdr(s->getEncoding());
    if (priv->getSendHttpResponseChunkedHeaders(xsink, hdr, info, code, desc, http_version, headers, source)) {
        return -1;
    }

    if (qore_socket_object_exec_send_bytes(s, hdr.c_str(), hdr.size(), timeout_ms, xsink)) {
        return -1;
    }
    return qore_socket_object_exec_send_http_chunked_body_callback(s, send_callback, source, timeout_ms, aborted,
        xsink);
}

static int qore_socket_object_exec_send_http_response_input_stream(QoreSocketObject* s, QoreHashNode* info,
        int code, const char* desc, const char* http_version, const QoreHashNode* headers, InputStream* input_stream,
        size_t max_chunk_size, const ResolvedCallReferenceNode* trailer_callback, int source, int timeout_ms,
        ExceptionSink* xsink) {
    if (!input_stream->isIoThreadSafe()) {
        xsink->raiseException("SOCKET-SEND-ERROR", "InputStream is not I/O thread safe");
        return -1;
    }

    my_socket_priv* priv = my_socket_priv::getPriv(*s);
    QoreSocketObjectAsyncIoGuard async_guard(*priv, xsink, NB_SEND);
    if (!async_guard) {
        return -1;
    }

    if (qore_socket_object_check_http1_allowed(s, "sendHTTPResponse", xsink)) {
        return -1;
    }

    QoreString hdr(s->getEncoding());
    if (priv->getSendHttpResponseHeaders(xsink, hdr, info, code, desc, http_version, headers, 0, source)) {
        return -1;
    }

    if (qore_socket_object_exec_send_bytes(s, hdr.c_str(), hdr.size(), timeout_ms, xsink)) {
        return -1;
    }
    return qore_socket_object_exec_send_http_chunked_body_input_stream(s, input_stream, max_chunk_size,
        trailer_callback, timeout_ms, xsink);
}

static int qore_socket_object_exec_recv_fd(QoreSocketObject* s, int fd, int size, int timeout_ms) {
    if (!size) {
        return 0;
    }

    ExceptionSink xsink;
    SimpleRefHolder<FileOutputStream> os(new FileOutputStream(fd));
    int rc = qore_socket_object_exec_recv_output_stream_poll(s, *os, nullptr, size, timeout_ms, &xsink, false, false);
    if (xsink) {
        xsink.clear();
        return -1;
    }
    return rc;
}

static bool qore_socket_object_exec_wait_readiness(QoreSocketObject* s, int timeout_ms, unsigned direction,
        int events, const char* owner_name, const char* waiting_state, const char* ready_state,
        ExceptionSink* xsink) {
    s->ref();
    QoreSocketObjectReadinessPollOperation* readiness_poller = new QoreSocketObjectReadinessPollOperation(xsink, s,
        direction, events, waiting_state, ready_state);
    ReferenceHolder<SocketPollOperationBase> poller(readiness_poller, xsink);
    if (*xsink) {
        return false;
    }

    my_socket_priv* priv = my_socket_priv::getPriv(*s);
    QoreSocketObjectAsyncIoGuard async_guard(*priv, xsink, direction);
    if (!async_guard) {
        return false;
    }

    ReferenceHolder<QoreObject> sock_obj(qore_socket_object_make_pollable_wrapper(s), xsink);
    ReferenceHolder<QoreObject> op_obj(
        qore_socket_object_make_poll_op(*sock_obj, poller.release(), owner_name, xsink), xsink);
    if (*xsink) {
        return false;
    }

    QoreHashNode* ex = nullptr;
    ReferenceHolder<QoreHashNode> result(qore_socket_object_exec_poll_operation(s, *sock_obj, *op_obj, timeout_ms,
        owner_name, xsink, &ex), xsink);
    ReferenceHolder<QoreHashNode> ex_holder(ex, xsink);
    if (*xsink) {
        return false;
    }
    if (ex_holder) {
        if (qore_socket_object_exec_exception_is(**ex_holder, "SOCKET-TIMEOUT")) {
            return false;
        }
        qore_socket_object_raise_poll_result_exception(*ex_holder, xsink);
        return false;
    }

    return readiness_poller->goalReached();
}

static bool qore_socket_object_exec_is_data_available(QoreSocketObject* s, int timeout_ms,
        ExceptionSink* xsink) {
    s->ref();
    SocketDataAvailablePollOperation* data_available_poller = new SocketDataAvailablePollOperation(xsink, s, true);
    ReferenceHolder<SocketPollOperationBase> poller(data_available_poller, xsink);
    if (*xsink) {
        return false;
    }

    my_socket_priv* priv = my_socket_priv::getPriv(*s);
    QoreSocketObjectAsyncIoGuard async_guard(*priv, xsink, NB_RECV);
    if (!async_guard) {
        return false;
    }

    ReferenceHolder<QoreObject> sock_obj(qore_socket_object_make_pollable_wrapper(s), xsink);
    ReferenceHolder<QoreObject> op_obj(
        qore_socket_object_make_poll_op(*sock_obj, poller.release(), "isDataAvailable", xsink), xsink);
    if (*xsink) {
        return false;
    }

    QoreHashNode* ex = nullptr;
    ReferenceHolder<QoreHashNode> result(qore_socket_object_exec_poll_operation(s, *sock_obj, *op_obj, timeout_ms,
        "isDataAvailable", xsink, &ex), xsink);
    ReferenceHolder<QoreHashNode> ex_holder(ex, xsink);
    if (*xsink) {
        return false;
    }
    if (ex_holder) {
        if (qore_socket_object_exec_exception_is(**ex_holder, "SOCKET-TIMEOUT")) {
            return false;
        }
        qore_socket_object_raise_poll_result_exception(*ex_holder, xsink);
        return false;
    }

    return data_available_poller->goalReached();
}

static int qore_socket_object_exec_check_idle_data(QoreSocketObject* s, ExceptionSink* xsink) {
    s->ref();
    QoreSocketObjectIdleDataPollOperation* idle_poller = new QoreSocketObjectIdleDataPollOperation(xsink, s);
    ReferenceHolder<SocketPollOperationBase> poller(idle_poller, xsink);
    if (*xsink) {
        return -1;
    }

    my_socket_priv* priv = my_socket_priv::getPriv(*s);
    QoreSocketObjectAsyncIoGuard async_guard(*priv, xsink, NB_RECV);
    if (!async_guard) {
        return -1;
    }

    ReferenceHolder<QoreObject> sock_obj(qore_socket_object_make_pollable_wrapper(s), xsink);
    ReferenceHolder<QoreObject> op_obj(
        qore_socket_object_make_poll_op(*sock_obj, poller.release(), "check-idle-data", xsink), xsink);
    if (*xsink) {
        return -1;
    }

    ReferenceHolder<QoreHashNode> result(qore_socket_object_exec_poll_operation(s, *sock_obj, *op_obj, 0,
        "checkIdleData", xsink), xsink);
    if (*xsink) {
        return -1;
    }

    return idle_poller->getOutput().getAsBigInt();
}

QoreSocketObject::QoreSocketObject(QoreSocket* s, QoreSSLCertificate* cert, QoreSSLPrivateKey* pk)
        : priv(new my_socket_priv(s, cert, pk)) {
    priv->socket->priv->async_io_route_key = getIoIdentityHash();
}

QoreSocketObject::QoreSocketObject(QoreSocketObject& orig, int descriptor)
        : priv(new my_socket_priv(new QoreSocket(descriptor, orig.priv->socket->priv->sfamily,
            orig.priv->socket->priv->stype,
            orig.priv->socket->priv->sprot, orig.priv->socket->priv->enc),
            orig.priv->cert ? orig.priv->cert->certRefSelf() : nullptr,
            orig.priv->pk ? orig.priv->pk->pkRefSelf() : nullptr)) {
    qore_socket_private* src = orig.priv->socket->priv;
    qore_socket_private* dst = priv->socket->priv;

    if (!src->socketname.empty()) {
        dst->socketname = src->socketname;
    }
    // a mode that the listening socket does not set stays unset (qore#8721)
    dst->copySslVerifySettings(*src);
    if (src->ssl_capture_remote_cert) {
        dst->ssl_capture_remote_cert = true;
    }
    // the placement of the fields of the HTTP messages read (qore#6761)
    dst->http_fields_at_top_level.store(src->http_fields_at_top_level.load(std::memory_order_relaxed),
        std::memory_order_relaxed);
    // Copy ALPN protocols from the listener socket to the accepted socket so that
    // SSL handshakes on the accepted socket correctly negotiate HTTP/2 via ALPN
    if (!src->alpn_protocols.empty()) {
        dst->alpn_protocols = src->alpn_protocols;
    }
    dst->ssl_ca_file = src->ssl_ca_file;
    dst->ssl_ca_path = src->ssl_ca_path;
    dst->setSslTrustStore(src->ssl_trust_store);
    dst->setSslCaTrustStore(src->ssl_ca_trust_store, src->ssl_ca_file_read.c_str(), src->ssl_ca_path_read.c_str());
    dst->async_io_route_key = getIoIdentityHash();
    // the connections accepted from a listener share its HTTP fast context (routes and extra headers): a change
    // reaches the connections that are already open
    dst->setFastContext(src->getOrCreateFastContext());
}

QoreSocketObject* qore_socket_object_private::createConnected(int fd, int family, int type, int protocol) {
    QoreSocket* sock;
    try {
        sock = new QoreSocket(fd, family, type, protocol, QCS_DEFAULT);
    } catch (...) {
        ::close(fd);
        throw;
    }
    // the descriptor is born non-blocking (qore_socketpair_cloexec_nonblock()); record that so blocking calls and
    // async I/O do not toggle O_NONBLOCK back off (qore#9151)
    qore_socket_private::get(*sock)->fd_nonblocking.store(true, std::memory_order_relaxed);
    // a failure here deletes the socket, which closes the descriptor
    try {
        return new QoreSocketObject(sock);
    } catch (...) {
        delete sock;
        throw;
    }
}

QoreSocketObject::QoreSocketObject() : priv(new my_socket_priv) {
    priv->socket->priv->async_io_route_key = getIoIdentityHash();
}

QoreSocketObject::~QoreSocketObject() {
    delete priv;
}

void QoreSocketObject::deref(ExceptionSink* xsink) {
    if (ROdereference()) {
        priv->socket->priv->cleanup(xsink, true);
        delete this;
    }
}

void QoreSocketObject::deref() {
    if (ROdereference()) {
        ExceptionSink xsink;
        priv->socket->priv->cleanup(&xsink, true);
        delete this;
    }
}

void QoreSocketObject::closeIo(ExceptionSink* xsink) {
    // releases what the registrations of the QUIC sessions held once the lock of the socket is free (qore#9742)
    QuicReleaseScope release_scope;
    priv->socket->priv->prepareForClose();
    AutoLocker al(priv->m);
    // a socket with no descriptor gets none from a connection being made (ex: resolving its host) (qore#7003)
    if (!priv->socket->priv->endConnectIfNoDescriptor()) {
        qore_socket_private::get(*priv->socket)->shutdownForClose();
        priv->socket->priv->close();
    }
}

bool QoreSocketObject::hasPendingData() const {
    // Check the socket's internal read buffer for unread data left over from
    // a previous read operation.  This handles protocol upgrades (HTTP→WS)
    // where SSL_read() reads a full TLS record containing both HTTP headers
    // and the first WebSocket frame; the header reader consumes only headers,
    // leaving frame data in rbuf that the next poll op must process.
    //
    // buflen is the LENGTH of unread data starting at bufoffset (see brecv()
    // and readByteFromBuffer() in qore_socket_private.h) — comparing it to
    // bufoffset as if it were an end-index silently drops leftover bytes
    // whenever a previous reader has advanced bufoffset.
    if (priv->socket->priv->buflen) {
        return true;
    }
    // Check the SSL buffer without syscalls; the reference keeps the TLS connection valid if another thread closes
    // the socket
    if (qore_socket_private::SslRef ssl = priv->socket->priv->getSsl()) {
        if (ssl->pending() > 0) {
            return true;
        }
    }
    // Check H2/H3 session for pending data at the protocol level:
    // - hasStreamData(): CONNECT stream DATA received in a previous read cycle
    //   but not yet drained by the poll operation
    // - wantWriteNow(): nghttp2 has outgoing frames (SETTINGS_ACK, WINDOW_UPDATE) and no earlier output in our
    //   send_buffer waits for the socket; output that the socket refused waits for the socket to become writable,
    //   which the operation waits for (SOCK_POLLOUT), so running it at once would only repeat the refused write
    //   while the peer does not read (qoretechnologies/qore#7641)
    // Without these checks, the SSL/TCP buffers appear empty so epoll never
    // triggers a re-poll, but the H2 session has actionable work.
    //
    // IMPORTANT: do NOT check nghttp2_session_want_read() here.  That API
    // returns non-zero for any alive H2 session (the default state when the
    // session is open and not closing), so treating it as "pending data"
    // causes a tight polling loop on every idle H2 connection.  Actual
    // inbound data waiting to be processed shows up in SSL_pending() /
    // buflen (checked above) — not in nghttp2's internal state.
    Http2SessionPtr h2 = qore_socket_object_get_h2_session(this);
    if (h2 && (h2->hasStreamData() || h2->wantWriteNow())) {
        return true;
    }
    return false;
}

BinaryNode* QoreSocketObject::drainPendingBuffer() {
    qore_socket_private* sp = priv->socket->priv;
    // buflen is the LENGTH of unread data starting at bufoffset (see brecv()
    // and readByteFromBuffer() in qore_socket_private.h).  Earlier code here
    // computed avail = buflen - bufoffset which silently dropped leftover
    // bytes whenever the previous reader had advanced bufoffset, e.g. an
    // HTTP/1.1 client that consumed a 101 response and left WS frame bytes
    // in the buffer for the WebSocket poll op to pick up.
    if (!sp->buflen) {
        return nullptr;
    }
    // BinaryNode takes ownership of its pointer, so we must allocate a copy
    // — sp->rbuf is owned by the socket and cannot be free()d by the node.
    SimpleRefHolder<BinaryNode> result(new BinaryNode());
    result->append(sp->rbuf + sp->bufoffset, sp->buflen);
    sp->bufoffset = 0;
    sp->buflen = 0;
    return result.release();
}

void QoreSocketObject::invalidate(ExceptionSink* xsink) {
    {
        AutoLocker al(priv->m);
        priv->invalidate();
    }
    priv->socket->priv->cleanup(xsink, is_unique());
}

AbstractPollState* QoreSocketObject::startConnect(ExceptionSink* xsink, const char* name) {
    AutoLocker al(priv->m);
    if (priv->checkValid(xsink)) {
        return nullptr;
    }
    return priv->socket->startConnect(xsink, name);
}

AbstractPollState* QoreSocketObject::startSslConnect(ExceptionSink* xsink) {
    AutoLocker al(priv->m);
    if (priv->checkValid(xsink)) {
        return nullptr;
    }
    return priv->socket->startSslConnect(xsink, priv->cert, priv->pk);
}

AbstractPollState* QoreSocketObject::startSend(ExceptionSink* xsink, const char* data, size_t size) {
    AutoLocker al(priv->m);
    if (priv->checkValid(xsink)) {
        return nullptr;
    }
    return priv->socket->startSend(xsink, data, size);
}

AbstractPollState* QoreSocketObject::startSslAccept(ExceptionSink* xsink) {
    AutoLocker al(priv->m);
    if (priv->checkValid(xsink)) {
        return nullptr;
    }
    return priv->socket->startSslAccept(xsink, priv->cert, priv->pk);
}

AbstractPollState* QoreSocketObject::startRecv(ExceptionSink* xsink, size_t size) {
    AutoLocker al(priv->m);
    if (priv->checkValid(xsink)) {
        return nullptr;
    }
    return priv->socket->startRecv(xsink, size);
}

AbstractPollState* QoreSocketObject::startRecvUntilBytes(ExceptionSink* xsink, const char* pattern, size_t size) {
    AutoLocker al(priv->m);
    if (priv->checkValid(xsink)) {
        return nullptr;
    }
    return priv->socket->startRecvUntilBytes(xsink, pattern, size);
}

AbstractPollState* QoreSocketObject::startRecvPacket(ExceptionSink* xsink) {
    AutoLocker al(priv->m);
    if (priv->checkValid(xsink)) {
        return nullptr;
    }
    return priv->socket->startRecvPacket(xsink);
}

AbstractPollState* QoreSocketObject::startAccept(ExceptionSink* xsink) {
    AutoLocker al(priv->m);
    if (priv->checkValid(xsink)) {
        return nullptr;
    }
    return priv->socket->startAccept(xsink);
}

int QoreSocketObject::connect(const char* name, int timeout_ms, ExceptionSink* xsink) {
    return qore_socket_object_exec_connect(this, name, timeout_ms, false, xsink);
}

int QoreSocketObject::connectINET(const char* host, int port, int timeout_ms, ExceptionSink* xsink) {
    QoreString service;
    service.sprintf("%d", port);
    return qore_socket_object_exec_connect_inet(this, host, service.c_str(), AF_UNSPEC, SOCK_STREAM, 0, timeout_ms,
        false, xsink);
}

int QoreSocketObject::connectINET2(const char* name, const char* service, int family, int sock_type, int protocol,
        int timeout_ms, ExceptionSink* xsink) {
    return qore_socket_object_exec_connect_inet(this, name, service, family, sock_type, protocol, timeout_ms, false,
        xsink);
}

int QoreSocketObject::connectUNIX(const char* p, int sock_type, int protocol, ExceptionSink* xsink) {
    return qore_socket_object_exec_connect_unix(this, p, sock_type, protocol, -1, false, xsink);
}

// to bind to either a UNIX socket or an INET interface:port
int QoreSocketObject::bind(const char* name, bool reuseaddr) {
    ExceptionSink xsink;
    return qore_socket_object_exec_setup_no_exception(this,
        new SocketSetupPollOperation(&xsink, this, name, reuseaddr), "bind", "bind", xsink);
}

// to bind to an INET tcp port on all interfaces
int QoreSocketObject::bind(int port, bool reuseaddr) {
    ExceptionSink xsink;
    return qore_socket_object_exec_setup_no_exception(this,
        new SocketSetupPollOperation(&xsink, this, port, reuseaddr), "bind", "bind", xsink);
}

// to bind an open socket to an INET tcp port on a specific interface
int QoreSocketObject::bind(const char* iface, int port, bool reuseaddr) {
    ExceptionSink xsink;
    return qore_socket_object_exec_setup_no_exception(this,
        new SocketSetupPollOperation(&xsink, this, iface, port, reuseaddr), "bind", "bind", xsink);
}

int QoreSocketObject::bindUNIX(const char* name, int socktype, int protocol, ExceptionSink* xsink) {
    return qore_socket_object_exec_setup(this, new SocketSetupPollOperation(xsink, this, name, socktype, protocol),
        "bind", "bind", xsink);
}

int QoreSocketObject::bindINET(const char* name, const char* service, bool reuseaddr, int family, int socktype,
        int protocol, ExceptionSink* xsink) {
    return qore_socket_object_exec_setup(this, new SocketSetupPollOperation(xsink, this, name, service, reuseaddr,
        family, socktype, protocol), "bind", "bind", xsink);
}

// get port number for INET sockets
int QoreSocketObject::getPort() {
    ExceptionSink xsink;
    int rc = qore_socket_object_exec_setup(this, new SocketSetupPollOperation(&xsink, this,
        SocketSetupPollOperation::ConfigAction::GetPort), "getPort", "done", &xsink);
    if (xsink) {
        xsink.clear();
        return -1;
    }
    return rc;
}

int QoreSocketObject::listen(int backlog) {
    ExceptionSink xsink;
    return qore_socket_object_exec_setup_no_exception(this, new SocketSetupPollOperation(&xsink, this, backlog),
        "listen", "listen", xsink);
}

// send a buffer of a particular size
int QoreSocketObject::send(const char* buf, int size) {
    ExceptionSink xsink;
    int rc = qore_socket_object_exec_send_bytes(this, buf, size, -1, &xsink);
    if (xsink) {
        xsink.clear();
        return -1;
    }
    return rc;
}

int QoreSocketObject::send(const char* buf, int size, int timeout_ms, ExceptionSink* xsink) {
    return qore_socket_object_exec_send_bytes(this, buf, size, timeout_ms, xsink);
}

// send a null-terminated string
int QoreSocketObject::send(const QoreStringNode& msg, int timeout_ms, ExceptionSink* xsink) {
    QoreStringNode* sent_data = nullptr;
    int rc = qore_socket_object_exec_send_string(this, msg, timeout_ms, xsink, &sent_data);
    SimpleRefHolder<QoreStringNode> sent_data_holder(sent_data);
    if (!rc) {
        priv->socket->priv->do_data_event(QORE_EVENT_SOCKET_DATA_SENT, QORE_SOURCE_SOCKET, **sent_data_holder);
    }
    return rc;
}

// send a binary object
int QoreSocketObject::send(const BinaryNode* b, int timeout_ms, ExceptionSink* xsink) {
    int rc = qore_socket_object_exec_send_binary(this, b->binRefSelf(), timeout_ms, xsink);
    if (!rc) {
        priv->socket->priv->do_data_event(QORE_EVENT_SOCKET_DATA_SENT, QORE_SOURCE_SOCKET, *b);
    }
    return rc;
}

int QoreSocketObject::send(const BinaryNode* b) {
    ExceptionSink xsink;
    int rc = send(b, -1, &xsink);
    if (xsink) {
        xsink.clear();
        return -1;
    }
    return rc;
}

void QoreSocketObject::sendFromInputStream(InputStream *is, int64 size, int64 timeout_ms, ExceptionSink *xsink) {
    SocketSyncPoll::assertNotOnIoThread("Socket", "sendFromInputStream", xsink);
    if (*xsink) {
        return;
    }

    qore_socket_object_exec_send_input_stream_poll(this, is, nullptr, size, static_cast<int>(timeout_ms), xsink,
        true);
}

// send from a file descriptor
int QoreSocketObject::send(int fd, int size) {
    ExceptionSink xsink;
    SimpleRefHolder<FileInputStream> is(new FileInputStream(fd));
    int rc = qore_socket_object_exec_send_input_stream_poll(this, *is, nullptr, size, -1, &xsink, false);
    if (xsink) {
        xsink.clear();
        return -1;
    }
    return rc;
}

// send bytes and convert to network order
int QoreSocketObject::sendi1(char b, int timeout_ms, ExceptionSink* xsink) {
    return qore_socket_object_exec_send_bytes(this, &b, sizeof(b), timeout_ms, xsink);
}

int QoreSocketObject::sendi2(short b, int timeout_ms, ExceptionSink* xsink) {
    b = htons(b);
    return qore_socket_object_exec_send_bytes(this, &b, sizeof(b), timeout_ms, xsink);
}

int QoreSocketObject::sendi4(int b, int timeout_ms, ExceptionSink* xsink) {
    b = htonl(b);
    return qore_socket_object_exec_send_bytes(this, &b, sizeof(b), timeout_ms, xsink);
}

int QoreSocketObject::sendi8(int64 b, int timeout_ms, ExceptionSink* xsink) {
    b = i8MSB(b);
    return qore_socket_object_exec_send_bytes(this, &b, sizeof(b), timeout_ms, xsink);
}

int QoreSocketObject::sendi2LSB(short b, int timeout_ms, ExceptionSink* xsink) {
    b = i2LSB(b);
    return qore_socket_object_exec_send_bytes(this, &b, sizeof(b), timeout_ms, xsink);
}

int QoreSocketObject::sendi4LSB(int b, int timeout_ms, ExceptionSink* xsink) {
    b = i4LSB(b);
    return qore_socket_object_exec_send_bytes(this, &b, sizeof(b), timeout_ms, xsink);
}

int QoreSocketObject::sendi8LSB(int64 b, int timeout_ms, ExceptionSink* xsink) {
    b = i8LSB(b);
    return qore_socket_object_exec_send_bytes(this, &b, sizeof(b), timeout_ms, xsink);
}

// receive a packet of bytes as a string
QoreStringNode* QoreSocketObject::recv(int timeout_ms, ExceptionSink* xsink) {
    SimpleRefHolder<QoreStringNode> str(qore_socket_object_exec_recv_string(this, 0, timeout_ms, xsink));
    if (*xsink) {
        return nullptr;
    }
    priv->socket->priv->do_data_event(QORE_EVENT_SOCKET_DATA_READ, QORE_SOURCE_SOCKET, **str);
    return str.release();
}

// receive a certain number of bytes as a string
QoreStringNode* QoreSocketObject::recv(qore_offset_t bufsize, int timeout_ms, ExceptionSink* xsink) {
    SimpleRefHolder<QoreStringNode> str(qore_socket_object_exec_recv_string(this, bufsize, timeout_ms, xsink));
    if (*xsink) {
        return nullptr;
    }
    priv->socket->priv->do_data_event(QORE_EVENT_SOCKET_DATA_READ, QORE_SOURCE_SOCKET, **str);
    return str.release();
}

// receive a packet of bytes as a binary
BinaryNode* QoreSocketObject::recvBinary(int timeout_ms, ExceptionSink* xsink) {
    SimpleRefHolder<BinaryNode> bin(qore_socket_object_exec_recv_binary(this, 0, timeout_ms, xsink));
    if (*xsink) {
        return nullptr;
    }
    priv->socket->priv->do_data_event(QORE_EVENT_SOCKET_DATA_READ, QORE_SOURCE_SOCKET, **bin);
    return bin.release();
}

// receive a certain number of bytes as a binary object
BinaryNode* QoreSocketObject::recvBinary(int bufsize, int timeout_ms, ExceptionSink* xsink) {
    SimpleRefHolder<BinaryNode> bin(qore_socket_object_exec_recv_binary(this, bufsize, timeout_ms, xsink));
    if (*xsink) {
        return nullptr;
    }
    priv->socket->priv->do_data_event(QORE_EVENT_SOCKET_DATA_READ, QORE_SOURCE_SOCKET, **bin);
    return bin.release();
}

void QoreSocketObject::recvToOutputStream(OutputStream *os, int64 size, int64 timeout_ms, ExceptionSink *xsink) {
    SocketSyncPoll::assertNotOnIoThread("Socket", "recvToOutputStream", xsink);
    if (*xsink) {
        return;
    }

    qore_socket_object_exec_recv_output_stream_poll(this, os, nullptr, size, static_cast<int>(timeout_ms), xsink,
        true, true);
}

// receive and write data to a file descriptor
int QoreSocketObject::recv(int fd, int size, int timeout_ms) {
    return qore_socket_object_exec_recv_fd(this, fd, size, timeout_ms);
}

// receive integers and convert from network byte order
int64 QoreSocketObject::recvi1(int timeout_ms, char* b, ExceptionSink* xsink) {
    SimpleRefHolder<BinaryNode> data(qore_socket_object_exec_recv_bytes(this, sizeof(*b), timeout_ms, xsink));
    if (*xsink) {
        return -1;
    }
    memcpy(b, data->getPtr(), sizeof(*b));
    priv->socket->priv->do_data_event(QORE_EVENT_SOCKET_DATA_READ, QORE_SOURCE_SOCKET, **data);
    return sizeof(*b);
}

int64 QoreSocketObject::recvi2(int timeout_ms, short* b, ExceptionSink* xsink) {
    SimpleRefHolder<BinaryNode> data(qore_socket_object_exec_recv_bytes(this, sizeof(*b), timeout_ms, xsink));
    if (*xsink) {
        return -1;
    }
    memcpy(b, data->getPtr(), sizeof(*b));
    priv->socket->priv->do_data_event(QORE_EVENT_SOCKET_DATA_READ, QORE_SOURCE_SOCKET, **data);
    *b = ntohs(*b);
    return sizeof(*b);
}

int64 QoreSocketObject::recvi4(int timeout_ms, int* b, ExceptionSink* xsink) {
    SimpleRefHolder<BinaryNode> data(qore_socket_object_exec_recv_bytes(this, sizeof(*b), timeout_ms, xsink));
    if (*xsink) {
        return -1;
    }
    memcpy(b, data->getPtr(), sizeof(*b));
    priv->socket->priv->do_data_event(QORE_EVENT_SOCKET_DATA_READ, QORE_SOURCE_SOCKET, **data);
    *b = ntohl(*b);
    return sizeof(*b);
}

int64 QoreSocketObject::recvi8(int timeout_ms, int64* b, ExceptionSink* xsink) {
    SimpleRefHolder<BinaryNode> data(qore_socket_object_exec_recv_bytes(this, sizeof(*b), timeout_ms, xsink));
    if (*xsink) {
        return -1;
    }
    memcpy(b, data->getPtr(), sizeof(*b));
    priv->socket->priv->do_data_event(QORE_EVENT_SOCKET_DATA_READ, QORE_SOURCE_SOCKET, **data);
    *b = MSBi8(*b);
    return sizeof(*b);
}

int64 QoreSocketObject::recvi2LSB(int timeout_ms, short* b, ExceptionSink* xsink) {
    SimpleRefHolder<BinaryNode> data(qore_socket_object_exec_recv_bytes(this, sizeof(*b), timeout_ms, xsink));
    if (*xsink) {
        return -1;
    }
    memcpy(b, data->getPtr(), sizeof(*b));
    priv->socket->priv->do_data_event(QORE_EVENT_SOCKET_DATA_READ, QORE_SOURCE_SOCKET, **data);
    *b = LSBi2(*b);
    return sizeof(*b);
}

int64 QoreSocketObject::recvi4LSB(int timeout_ms, int* b, ExceptionSink* xsink) {
    SimpleRefHolder<BinaryNode> data(qore_socket_object_exec_recv_bytes(this, sizeof(*b), timeout_ms, xsink));
    if (*xsink) {
        return -1;
    }
    memcpy(b, data->getPtr(), sizeof(*b));
    priv->socket->priv->do_data_event(QORE_EVENT_SOCKET_DATA_READ, QORE_SOURCE_SOCKET, **data);
    *b = LSBi4(*b);
    return sizeof(*b);
}

int64 QoreSocketObject::recvi8LSB(int timeout_ms, int64* b, ExceptionSink* xsink) {
    SimpleRefHolder<BinaryNode> data(qore_socket_object_exec_recv_bytes(this, sizeof(*b), timeout_ms, xsink));
    if (*xsink) {
        return -1;
    }
    memcpy(b, data->getPtr(), sizeof(*b));
    priv->socket->priv->do_data_event(QORE_EVENT_SOCKET_DATA_READ, QORE_SOURCE_SOCKET, **data);
    *b = LSBi8(*b);
    return sizeof(*b);
}

// receive integers and convert from network byte order
int64 QoreSocketObject::recvu1(int timeout_ms, unsigned char* b, ExceptionSink* xsink) {
    SimpleRefHolder<BinaryNode> data(qore_socket_object_exec_recv_bytes(this, sizeof(*b), timeout_ms, xsink));
    if (*xsink) {
        return -1;
    }
    memcpy(b, data->getPtr(), sizeof(*b));
    priv->socket->priv->do_data_event(QORE_EVENT_SOCKET_DATA_READ, QORE_SOURCE_SOCKET, **data);
    return sizeof(*b);
}

int64 QoreSocketObject::recvu2(int timeout_ms, unsigned short* b, ExceptionSink* xsink) {
    SimpleRefHolder<BinaryNode> data(qore_socket_object_exec_recv_bytes(this, sizeof(*b), timeout_ms, xsink));
    if (*xsink) {
        return -1;
    }
    memcpy(b, data->getPtr(), sizeof(*b));
    priv->socket->priv->do_data_event(QORE_EVENT_SOCKET_DATA_READ, QORE_SOURCE_SOCKET, **data);
    *b = ntohs(*b);
    return sizeof(*b);
}

int64 QoreSocketObject::recvu4(int timeout_ms, unsigned int* b, ExceptionSink* xsink) {
    SimpleRefHolder<BinaryNode> data(qore_socket_object_exec_recv_bytes(this, sizeof(*b), timeout_ms, xsink));
    if (*xsink) {
        return -1;
    }
    memcpy(b, data->getPtr(), sizeof(*b));
    priv->socket->priv->do_data_event(QORE_EVENT_SOCKET_DATA_READ, QORE_SOURCE_SOCKET, **data);
    *b = ntohl(*b);
    return sizeof(*b);
}

int64 QoreSocketObject::recvu2LSB(int timeout_ms, unsigned short* b, ExceptionSink* xsink) {
    SimpleRefHolder<BinaryNode> data(qore_socket_object_exec_recv_bytes(this, sizeof(*b), timeout_ms, xsink));
    if (*xsink) {
        return -1;
    }
    memcpy(b, data->getPtr(), sizeof(*b));
    priv->socket->priv->do_data_event(QORE_EVENT_SOCKET_DATA_READ, QORE_SOURCE_SOCKET, **data);
    *b = LSBi2(*b);
    return sizeof(*b);
}

int64 QoreSocketObject::recvu4LSB(int timeout_ms, unsigned int* b, ExceptionSink* xsink) {
    SimpleRefHolder<BinaryNode> data(qore_socket_object_exec_recv_bytes(this, sizeof(*b), timeout_ms, xsink));
    if (*xsink) {
        return -1;
    }
    memcpy(b, data->getPtr(), sizeof(*b));
    priv->socket->priv->do_data_event(QORE_EVENT_SOCKET_DATA_READ, QORE_SOURCE_SOCKET, **data);
    *b = LSBi4(*b);
    return sizeof(*b);
}

// send HTTP message
int QoreSocketObject::sendHTTPMessage(ExceptionSink* xsink, QoreHashNode* info, const char* method, const char* path,
        const char* http_version, const QoreHashNode* headers, const void* ptr, int size, int source,
        int timeout_ms) {
    return qore_socket_object_exec_send_http_message(this, info, method, path, http_version, headers, ptr, size,
        nullptr, source, timeout_ms, xsink);
}

int QoreSocketObject::sendHTTPMessage(ExceptionSink* xsink, QoreHashNode* info, const char* method, const char* path,
        const char* http_version, const QoreHashNode* headers, const QoreStringNode& body, int source,
        int timeout_ms) {
    QoreStringNodeValueHelper tstr(&body, priv->socket->getEncoding(), xsink);
    if (*xsink) {
        return -1;
    }
    return qore_socket_object_exec_send_http_message(this, info, method, path, http_version, headers, tstr->c_str(),
        tstr->size(), *tstr, source, timeout_ms, xsink);
}

int QoreSocketObject::sendHTTPMessageWithCallback(ExceptionSink* xsink, QoreHashNode* info, const char* method,
        const char* path, const char* http_version, const QoreHashNode* headers,
        const ResolvedCallReferenceNode& send_callback, int source, int timeout_ms, bool* aborted) {
    return qore_socket_object_exec_send_http_message_callback(this, info, method, path, http_version, headers,
        &send_callback, source, timeout_ms, aborted, xsink);
}

// send HTTP response
int QoreSocketObject::sendHTTPResponse(ExceptionSink* xsink, QoreHashNode* info, int code, const char* desc,
        const char* http_version, const QoreHashNode* headers, const void* ptr, size_t size, int source,
        int timeout_ms) {
    return qore_socket_object_exec_send_http_response(this, info, code, desc, http_version, headers, ptr, size,
        nullptr, source, timeout_ms, xsink);
}

int QoreSocketObject::sendHTTPResponse(ExceptionSink* xsink, QoreHashNode* info, int code, const char* desc,
        const char* http_version, const QoreHashNode* headers, const QoreStringNode& body, int source,
        int timeout_ms) {
    QoreStringNodeValueHelper tstr(&body, priv->socket->getEncoding(), xsink);
    if (*xsink) {
        return -1;
    }
    return qore_socket_object_exec_send_http_response(this, info, code, desc, http_version, headers, tstr->c_str(),
        tstr->size(), *tstr, source, timeout_ms, xsink);
}

int QoreSocketObject::sendHTTPResponse(ExceptionSink* xsink, QoreHashNode* info, int code, const char* desc,
        const char* http_version, const QoreHashNode* headers, InputStream *input_stream, size_t max_chunked_size,
        const ResolvedCallReferenceNode* trailer_callback, int source, int timeout_ms) {
    return qore_socket_object_exec_send_http_response_input_stream(this, info, code, desc, http_version, headers,
        input_stream, max_chunked_size, trailer_callback, source, timeout_ms, xsink);
}

int QoreSocketObject::sendHTTPResponseWithCallback(ExceptionSink* xsink, QoreHashNode* info, int code,
        const char* desc, const char* http_version, const QoreHashNode* headers,
    const ResolvedCallReferenceNode& send_callback, int source, int timeout_ms, bool* aborted) {
    return qore_socket_object_exec_send_http_response_callback(this, info, code, desc, http_version, headers,
        &send_callback, source, timeout_ms, aborted, xsink);
}

// send data in HTTP chunked format
void QoreSocketObject::sendHTTPChunkedBodyFromInputStream(InputStream* is, size_t max_chunked_size,
        const int timeout_ms, const ResolvedCallReferenceNode* trailer_callback, ExceptionSink* xsink) {
    qore_socket_object_exec_send_http_chunked_body_input_stream(this, is, max_chunked_size, trailer_callback,
        timeout_ms, xsink);
}

void QoreSocketObject::sendHTTPChunkedBodyTrailer(const QoreHashNode* headers, int timeout_ms, ExceptionSink* xsink) {
    qore_socket_object_exec_send_http_chunked_body_trailer(this, headers, QORE_SOURCE_SOCKET, timeout_ms, xsink);
}

QoreHashNode* QoreSocketObject::readHttpChunk(int timeout_ms, ExceptionSink* xsink) {
    return qore_socket_object_exec_read_http_chunked_body(this, timeout_ms, true, true, "readHTTPChunk", xsink);
}

// receive a binary message in HTTP chunked format
QoreHashNode* QoreSocketObject::readHTTPChunkedBodyBinary(int timeout_ms, ExceptionSink* xsink) {
    return qore_socket_object_exec_read_http_chunked_body(this, timeout_ms, true, false,
        "readHTTPChunkedBodyBinary", xsink);
}

// receive a binary message in HTTP chunked format
QoreHashNode* QoreSocketObject::readHTTPChunkedBodyToOutputStream(OutputStream* os, int timeout_ms, ExceptionSink* xsink) {
    return qore_socket_object_exec_read_http_chunked_body(this, timeout_ms, true, false,
        "readHTTPChunkedBodyToOutputStream", xsink, os);
}

// receive a string message in HTTP chunked format
QoreHashNode* QoreSocketObject::readHTTPChunkedBody(int timeout_ms, ExceptionSink* xsink) {
    return qore_socket_object_exec_read_http_chunked_body(this, timeout_ms, false, false,
        "readHTTPChunkedBody", xsink);
}

void QoreSocketObject::readHTTPChunkedBodyBinaryWithCallback(const ResolvedCallReferenceNode& recv_callback,
        QoreObject* obj, int timeout_ms, ExceptionSink* xsink) {
    qore_socket_object_exec_read_http_chunked_body(this, timeout_ms, true, false,
        "readHTTPChunkedBodyBinaryWithCallback", xsink, nullptr, &recv_callback, obj);
}

// receive a string message in HTTP chunked format
void QoreSocketObject::readHTTPChunkedBodyWithCallback(const ResolvedCallReferenceNode& recv_callback,
        QoreObject* obj, int timeout_ms, ExceptionSink* xsink) {
    qore_socket_object_exec_read_http_chunked_body(this, timeout_ms, false, false,
        "readHTTPChunkedBodyWithCallback", xsink, nullptr, &recv_callback, obj);
}

// read and parse HTTP header
AbstractQoreNode* QoreSocketObject::readHTTPHeader(ExceptionSink* xsink, QoreHashNode* info, int timeout_ms) {
    return qore_socket_object_exec_read_http_header(this, info, timeout_ms, xsink);
}

QoreStringNode* QoreSocketObject::readHTTPHeaderString(ExceptionSink* xsink, int timeout_ms) {
    return qore_socket_object_exec_read_http_header_string(this, timeout_ms, xsink);
}

QoreHashNode* QoreSocketObject::readServerSentEvent(ExceptionSink* xsink, const QoreStringNode* content_encoding,
        int timeout_ms) {
    return readServerSentEvent(xsink, content_encoding, timeout_ms, 0);
}

QoreHashNode* QoreSocketObject::readServerSentEvent(ExceptionSink* xsink, const QoreStringNode* content_encoding,
        int timeout_ms, int64 max_event_size) {
    return qore_socket_object_exec_read_server_sent_event(this, content_encoding, max_event_size, timeout_ms,
        xsink);
}

int QoreSocketObject::setSendTimeout(int ms) {
    ExceptionSink xsink;
    int rc = qore_socket_object_exec_setup(this, new SocketSetupPollOperation(&xsink, this,
        SocketSetupPollOperation::ConfigAction::SetSendTimeout, ms), "setSendTimeout", "done", &xsink);
    if (xsink) {
        xsink.clear();
        return -1;
    }
    return rc;
}

int QoreSocketObject::setRecvTimeout(int ms) {
    ExceptionSink xsink;
    int rc = qore_socket_object_exec_setup(this, new SocketSetupPollOperation(&xsink, this,
        SocketSetupPollOperation::ConfigAction::SetRecvTimeout, ms), "setRecvTimeout", "done", &xsink);
    if (xsink) {
        xsink.clear();
        return -1;
    }
    return rc;
}

int QoreSocketObject::getSendTimeout() {
    ExceptionSink xsink;
    int rc = qore_socket_object_exec_setup(this, new SocketSetupPollOperation(&xsink, this,
        SocketSetupPollOperation::ConfigAction::GetSendTimeout), "getSendTimeout", "done", &xsink);
    if (xsink) {
        xsink.clear();
        return -1;
    }
    return rc;
}

int QoreSocketObject::getRecvTimeout() {
    ExceptionSink xsink;
    int rc = qore_socket_object_exec_setup(this, new SocketSetupPollOperation(&xsink, this,
        SocketSetupPollOperation::ConfigAction::GetRecvTimeout), "getRecvTimeout", "done", &xsink);
    if (xsink) {
        xsink.clear();
        return -1;
    }
    return rc;
}

int QoreSocketObject::close() {
    return qore_socket_object_exec_close(this);
}

int QoreSocketObject::shutdown() {
    // the lock of this object is not taken: another thread can hold it in a call that the shutdown ends (see
    // QoreSocket::shutdown())
    return priv->socket->shutdown();
}

int qore_socket_object_private::shutdownWrite(ExceptionSink* xsink) {
    return qore_socket_object_exec_shutdown_write(so, xsink);
}

int QoreSocketObject::shutdownSSL(ExceptionSink* xsink) {
    return qore_socket_object_exec_shutdown_ssl(this, xsink);
}

const char* QoreSocketObject::getSSLCipherName() {
    ExceptionSink xsink;
    SimpleRefHolder<QoreStringNode> str(qore_socket_object_private(this).getSSLCipherNameString(&xsink));
    AutoLocker al(priv->m);
    if (xsink || !str) {
        xsink.clear();
        priv->ssl_cipher_name_cache.clear();
        return nullptr;
    }
    priv->ssl_cipher_name_cache = str->c_str();
    return priv->ssl_cipher_name_cache.c_str();
}

const char* QoreSocketObject::getSSLCipherVersion() {
    ExceptionSink xsink;
    SimpleRefHolder<QoreStringNode> str(qore_socket_object_private(this).getSSLCipherVersionString(&xsink));
    AutoLocker al(priv->m);
    if (xsink || !str) {
        xsink.clear();
        priv->ssl_cipher_version_cache.clear();
        return nullptr;
    }
    priv->ssl_cipher_version_cache = str->c_str();
    return priv->ssl_cipher_version_cache.c_str();
}

bool QoreSocketObject::isSecure() {
    ExceptionSink xsink;
    bool rv = qore_socket_object_private(this).isSecure(&xsink);
    if (xsink) {
        xsink.clear();
        return false;
    }
    return rv;
}

QoreStringNode* qore_socket_object_private::getSSLCipherNameString(ExceptionSink* xsink) {
    if (qore_on_async_io_thread()) {
        AutoLocker al(priv->m);
        const char* str = priv->socket->getSSLCipherName();
        return str ? new QoreStringNode(str) : nullptr;
    }

    // the cipher can only change with the socket's TLS state, so it is read on the socket's I/O thread once per
    // state (see qore_socket_private::tls_state_gen)
    {
        bool found;
        QoreStringNode* cached = qore_socket_private::get(*priv->socket)->getCachedTlsCipher(false, found);
        if (found) {
            return cached;
        }
    }

    ValueHolder rv(qore_socket_object_exec_poll_output(so,
        new QoreSocketObjectTlsStatePollOperation(so,
            QoreSocketObjectTlsStatePollOperation::Action::GetCipherName),
        -1, "getSSLCipherName", "tls-state", xsink), xsink);
    if (*xsink || rv->isNothing()) {
        return nullptr;
    }
    return rv->take<QoreStringNode>();
}

QoreStringNode* qore_socket_object_private::getSSLCipherVersionString(ExceptionSink* xsink) {
    if (qore_on_async_io_thread()) {
        AutoLocker al(priv->m);
        const char* str = priv->socket->getSSLCipherVersion();
        return str ? new QoreStringNode(str) : nullptr;
    }

    // see getSSLCipherNameString()
    {
        bool found;
        QoreStringNode* cached = qore_socket_private::get(*priv->socket)->getCachedTlsCipher(true, found);
        if (found) {
            return cached;
        }
    }

    ValueHolder rv(qore_socket_object_exec_poll_output(so,
        new QoreSocketObjectTlsStatePollOperation(so,
            QoreSocketObjectTlsStatePollOperation::Action::GetCipherVersion),
        -1, "getSSLCipherVersion", "tls-state", xsink), xsink);
    if (*xsink || rv->isNothing()) {
        return nullptr;
    }
    return rv->take<QoreStringNode>();
}

bool qore_socket_object_private::isSecure(ExceptionSink* xsink) {
    if (qore_on_async_io_thread()) {
        return isSecureForAsyncPoll();
    }

    ValueHolder rv(qore_socket_object_exec_poll_output(so,
        new QoreSocketObjectTlsStatePollOperation(so,
            QoreSocketObjectTlsStatePollOperation::Action::IsSecure),
        -1, "isSecure", "tls-state", xsink), xsink);
    return *xsink ? false : rv->getAsBool();
}

bool qore_socket_object_private::isSecureForAsyncPoll() const {
    AutoLocker al(priv->m);
    return priv->socket->isSecure();
}

int QoreSocketObject::checkIdleData(ExceptionSink* xsink) {
    return qore_socket_object_exec_check_idle_data(this, xsink);
}

int qore_socket_object_private::checkIdleDataForAsyncPoll(ExceptionSink* xsink, bool buffered_is_data) {
    AutoLocker al(priv->m);
    return checkIdleDataForAsyncPollLocked(xsink, buffered_is_data);
}

size_t qore_socket_object_private::getBufferedReadBytes() const {
    AutoLocker al(priv->m);
    qore_socket_private* p = qore_socket_private::get(*priv->socket);
    return p->buflen > 0 ? (size_t)p->buflen : 0;
}

int qore_socket_object_private::checkIdleDataForAsyncPollLocked(ExceptionSink* xsink, bool buffered_is_data) {
    assert(priv->m.trylock());

    qore_socket_private* p = qore_socket_private::get(*priv->socket);
    if (!p->isOpen()) {
        return -1;
    }
    // bytes that the socket has already read from the descriptor are not seen by a peek of the descriptor: a client
    // that sent its next request before the response to the previous one (pipelining) has it here, and an HTTP client
    // has bytes here that follow the response it read, which keep the connection from being reused (qore#7471): the
    // client checks for them when a response ends, which closes such a connection, and again before it sends its
    // next request on the connection
    if (buffered_is_data && p->buflen > 0) {
        return 1;
    }
    // the connection has failed (qore#9962)
    if (p->deferred_recv_error) {
        return -1;
    }
    if (p->ssl) {
        // TLS connection: use SSL_peek to drain TLS post-handshake records
        // (for example TLS 1.3 NewSessionTicket). SSL_peek consumes such
        // records from the TCP socket into OpenSSL's internal buffer and
        // reports only application data availability.
        bool ready = p->peekSslApplicationData("checkIdleData", xsink);
        if (*xsink) {
            return -1;
        }
        if (!p->isOpen()) {
            return -1;
        }
        return ready ? 1 : 0;
    }
    // Plain TCP: raw non-blocking peek. Callers are async poll operations
    // already running under AsyncIoController ownership.
    qore_socket_private::IoUseHelper io_use(*p);
    char peek_buf;
    ssize_t rc = ::recv(io_use.getDescriptor(), &peek_buf, 1, MSG_PEEK | MSG_DONTWAIT);
    if (rc > 0) {
        return 1;
    }
    if (rc == 0) {
        return -1;
    }
    int e = sock_get_error();
    if (e == EAGAIN
#ifdef EWOULDBLOCK
            || e == EWOULDBLOCK
#endif
            || e == EINTR) {
        return 0;
    }
    // Fatal idle-probe errors (for example ECONNRESET) mean the connection
    // is no longer usable.  Idle monitors close the socket without surfacing
    // a noisy request error.
    return -1;
}

void QoreSocketObject::setAlpnProtocols(const QoreListNode* protocols, ExceptionSink* xsink) {
    if (qore_on_async_io_thread() || qore_in_async_io_continue_poll_worker()) {
        qore_socket_object_private(this).setAlpnProtocolsForAsyncPoll(protocols, xsink);
        return;
    }

    std::vector<std::string> proto_list;
    if (my_socket_priv::parseAlpnProtocols(protocols, proto_list, xsink)) {
        return;
    }
    ValueHolder rv(qore_socket_object_exec_poll_output(this,
        new QoreSocketObjectTlsStatePollOperation(this, std::move(proto_list)),
        -1, "setAlpnProtocols", "tls-state", xsink), xsink);
}

void QoreSocketObject::setSslCaLocations(const char* ca_file, const char* ca_path, ExceptionSink* xsink) {
    if (qore_on_async_io_thread() || qore_in_async_io_continue_poll_worker()) {
        qore_socket_object_private(this).setSslCaLocationsForAsyncPoll(ca_file, ca_path, xsink);
        return;
    }

    ValueHolder rv(qore_socket_object_exec_poll_output(this,
        new QoreSocketObjectTlsStatePollOperation(this, std::string(ca_file ? ca_file : ""),
            std::string(ca_path ? ca_path : "")),
        -1, "setSslCaLocations", "tls-state", xsink), xsink);
}

void qore_socket_object_private::setSslTrustStore(QoreSSLTrustStore* ts, ExceptionSink* xsink) {
    if (qore_on_async_io_thread() || qore_in_async_io_continue_poll_worker()) {
        setSslTrustStoreForAsyncPoll(ts, xsink);
        return;
    }

    ValueHolder rv(qore_socket_object_exec_poll_output(so, new QoreSocketObjectTlsStatePollOperation(so, ts),
        -1, "setSslTrustStore", "tls-state", xsink), xsink);
}

void qore_socket_object_private::setSslCaTrustStore(QoreSSLTrustStore* ts, const char* ca_file, const char* ca_path,
        ExceptionSink* xsink) {
    if (qore_on_async_io_thread() || qore_in_async_io_continue_poll_worker()) {
        AutoLocker al(priv->m);
        if (priv->checkValid(xsink)) {
            return;
        }
        qore_socket_private::get(*priv->socket)->setSslCaTrustStore(ts, ca_file, ca_path);
        return;
    }

    ValueHolder rv(qore_socket_object_exec_poll_output(so, new QoreSocketObjectTlsStatePollOperation(so, ts,
        std::string(ca_file ? ca_file : ""), std::string(ca_path ? ca_path : "")),
        -1, "setSslCaLocations", "tls-state", xsink), xsink);
}

void qore_socket_object_private::setSslPinnedCert(std::string der, ExceptionSink* xsink) {
    if (qore_on_async_io_thread() || qore_in_async_io_continue_poll_worker()) {
        setSslPinnedCertForAsyncPoll(std::move(der), xsink);
        return;
    }

    ValueHolder rv(qore_socket_object_exec_poll_output(so, new QoreSocketObjectTlsStatePollOperation(so,
        std::move(der)), -1, "setSslPinnedCertificate", "tls-state", xsink), xsink);
}

void qore_socket_object_private::setSslPinnedCertForAsyncPoll(std::string der, ExceptionSink* xsink) {
    AutoLocker al(priv->m);
    if (priv->checkValid(xsink)) {
        return;
    }
    qore_socket_private::get(*priv->socket)->setSslPinnedCert(std::move(der));
}

BinaryNode* qore_socket_object_private::getSslPinnedCertDer(ExceptionSink* xsink) const {
    if (qore_on_async_io_thread() || qore_in_async_io_continue_poll_worker()) {
        AutoLocker al(priv->m);
        const qore_socket_private* sp = qore_socket_private::get(*priv->socket);
        if (!sp->hasSslPinnedCert()) {
            return nullptr;
        }
        SimpleRefHolder<BinaryNode> b(new BinaryNode);
        b->append(sp->ssl_pinned_cert_der.data(), sp->ssl_pinned_cert_der.size());
        return b.release();
    }

    ValueHolder rv(qore_socket_object_exec_poll_output(const_cast<QoreSocketObject*>(so),
        new QoreSocketObjectTlsStatePollOperation(const_cast<QoreSocketObject*>(so),
            QoreSocketObjectTlsStatePollOperation::Action::GetPinnedCert),
        -1, "getSslPinnedCertificate", "tls-state", xsink), xsink);
    if (*xsink || rv->getType() != NT_BINARY) {
        return nullptr;
    }
    return rv->take<BinaryNode>();
}

void qore_socket_object_private::setSslTrustStoreForAsyncPoll(QoreSSLTrustStore* ts, ExceptionSink* xsink) {
    AutoLocker al(priv->m);
    if (priv->checkValid(xsink)) {
        return;
    }
    qore_socket_private::get(*priv->socket)->setSslTrustStore(ts);
}

void qore_socket_object_private::setSslCaLocationsForAsyncPoll(const char* ca_file, const char* ca_path,
        ExceptionSink* xsink) {
    AutoLocker al(priv->m);
    if (priv->checkValid(xsink)) {
        return;
    }
    qore_socket_private* sp = qore_socket_private::get(*priv->socket);
    // CA locations set again replace any read under a sandbox policy (qore#7518)
    sp->setSslCaTrustStore(nullptr, nullptr, nullptr);
    sp->ssl_ca_file = ca_file ? ca_file : "";
    sp->ssl_ca_path = ca_path ? ca_path : "";
    sp->tls_settings_gen.fetch_add(1, std::memory_order_acq_rel);
}

void qore_socket_object_private::setAlpnProtocolsForAsyncPoll(const QoreListNode* protocols, ExceptionSink* xsink) {
    std::vector<std::string> proto_list;
    if (my_socket_priv::parseAlpnProtocols(protocols, proto_list, xsink)) {
        return;
    }
    AutoLocker al(priv->m);
    qore_socket_private::get(*priv->socket)->alpn_protocols = std::move(proto_list);
}

QoreStringNode* QoreSocketObject::getAlpnProtocol() const {
    ExceptionSink xsink;
    QoreStringNode* rv = qore_socket_object_private(this).getAlpnProtocol(&xsink);
    if (xsink) {
        xsink.clear();
        return nullptr;
    }
    return rv;
}

QoreStringNode* qore_socket_object_private::getAlpnProtocol(ExceptionSink* xsink) const {
    if (qore_on_async_io_thread()) {
        return getAlpnProtocolForAsyncPoll();
    }

    ValueHolder rv(qore_socket_object_exec_poll_output(const_cast<QoreSocketObject*>(so),
        new QoreSocketObjectTlsStatePollOperation(const_cast<QoreSocketObject*>(so),
            QoreSocketObjectTlsStatePollOperation::Action::GetAlpnProtocol),
        -1, "getAlpnProtocol", "tls-state", xsink), xsink);
    if (*xsink || rv->isNothing()) {
        return nullptr;
    }
    return rv->take<QoreStringNode>();
}

QoreStringNode* qore_socket_object_private::getAlpnProtocolForAsyncPoll() const {
    AutoLocker al(priv->m);
    return priv->socket->getAlpnProtocol();
}

bool qore_socket_object_private::hasAlpnProtocolsForAsyncPoll() const {
    AutoLocker al(priv->m);
    return qore_socket_private::get(*priv->socket)->hasAlpnProtocols();
}

qore_socket_object_private::ServerKeyPair qore_socket_object_private::checkServerKeyPairForAsyncPoll(
        const QoreSSLCertificate* c, const QoreSSLPrivateKey* p) const {
    // the socket's own objects are used only with the lock
    AutoLocker al(priv->m);
    if (!c) {
        c = priv->cert;
    }
    if (!p) {
        p = priv->pk;
    }
    if (!c || !p) {
        return ServerKeyPair::Missing;
    }
    // a mismatch is no error of the next OpenSSL call in this thread
    ERR_set_mark();
    const bool ok = X509_check_private_key(c->getData(), p->getData()) == 1;
    ERR_pop_to_mark();
    return ok ? ServerKeyPair::Usable : ServerKeyPair::Mismatch;
}

bool QoreSocketObject::isHttp2() const {
    ExceptionSink xsink;
    bool rv = qore_socket_object_private(this).isHttp2(&xsink);
    if (xsink) {
        xsink.clear();
        return false;
    }
    return rv;
}

bool qore_socket_object_private::isHttp2(ExceptionSink* xsink) const {
    if (qore_on_async_io_thread()) {
        AutoLocker al(priv->m);
        return priv->socket->isHttp2();
    }

    // the protocol negotiated in a completed handshake is recorded, and is read without the TLS state and without a
    // poll operation (qore#7223); only a handshake that has not completed is queried on the I/O thread
    {
        // -2: the connection has no TLS, and has negotiated nothing
        int rec;
        {
            AutoLocker al(priv->m);
            qore_socket_private::SslRef ssl = qore_socket_private::get(*priv->socket)->getSsl();
            rec = ssl ? ssl->recordedHttp2() : -2;
        }
        if (rec == -2) {
            return false;
        }
        if (rec >= 0) {
            return rec;
        }
    }

#ifdef DEBUG
    qore_dbg_note_is_http2_poll();
#endif
    ValueHolder rv(qore_socket_object_exec_poll_output(const_cast<QoreSocketObject*>(so),
        new QoreSocketObjectTlsStatePollOperation(const_cast<QoreSocketObject*>(so),
            QoreSocketObjectTlsStatePollOperation::Action::IsHttp2),
        -1, "isHttp2", "tls-state", xsink), xsink);
    return *xsink ? false : rv->getAsBool();
}

int32_t QoreSocketObject::submitHttp2PushPromise(int32_t stream_id, const char* path,
        const QoreHashNode* headers, ExceptionSink* xsink) {
    return static_cast<int32_t>(qore_socket_object_exec_http2_enqueue_int(this,
        new QoreSocketObjectHttp2EnqueuePollOperation(this,
            QoreSocketObjectHttp2EnqueuePollOperation::Action::PushPromise, stream_id, path, headers),
        "submitHttp2PushPromise", xsink));
}

int QoreSocketObject::submitHttp2Response(int32_t stream_id, int status_code,
        const QoreHashNode* headers, const void* body, size_t body_len,
        ExceptionSink* xsink) {
    return static_cast<int>(qore_socket_object_exec_http2_enqueue_int(this,
        new QoreSocketObjectHttp2EnqueuePollOperation(this,
            QoreSocketObjectHttp2EnqueuePollOperation::Action::Response, stream_id, status_code, headers, body,
            body_len),
        "submitHttp2Response", xsink));
}

int QoreSocketObject::submitHttp2ConnectResponse(int32_t stream_id, int status_code,
        const QoreHashNode* headers, ExceptionSink* xsink) {
    return static_cast<int>(qore_socket_object_exec_http2_enqueue_int(this,
        new QoreSocketObjectHttp2EnqueuePollOperation(this,
            QoreSocketObjectHttp2EnqueuePollOperation::Action::ConnectResponse, stream_id, status_code, headers),
        "submitHttp2ConnectResponse", xsink));
}

static int32_t qore_socket_object_submit_http2_request(QoreSocketObject* s, const QoreHashNode* headers,
        const void* body, size_t body_len, ExceptionSink* xsink, bool streaming, bool whole_response,
        bool wake_controller, std::shared_ptr<HttpClientProgress> http_progress = nullptr) {
    // Fast path: if the caller is already running on the async I/O
    // controller's I/O thread or in a controller-owned continuePoll worker,
    // dispatching through the synchronous controller-backed Socket API would
    // either deadlock or create a nested poll wait.  The underlying
    // h2->submitRequest() is only a non-blocking nghttp2 enqueue (no socket I/O
    // happens here), so direct submission is the correct async path.
    bool on_io_thread = qore_on_async_io_thread();
    if (on_io_thread || qore_in_async_io_continue_poll_worker()) {
        std::string method;
        std::string path;
        std::vector<std::pair<std::string, std::string>> request_headers;
        if (qore_get_http2_request_headers(headers, method, path, request_headers, xsink)) {
            return -1;
        }
        Http2SessionPtr h2 = qore_socket_object_get_h2_session(s);
        if (!h2) {
            xsink->raiseException("HTTP2-ERROR", "no HTTP/2 session active");
            return -1;
        }
        int32_t stream_id = h2->submitRequest(method.c_str(), path.c_str(), request_headers,
            body, body_len, xsink, streaming, whole_response, std::move(http_progress));
        if (*xsink || stream_id < 0) {
            return stream_id;
        }
        if (wake_controller && !on_io_thread) {
            qore_socket_object_wake_async_controller(s, xsink);
            if (*xsink) {
                return -1;
            }
        }
        return stream_id;
    }

    QoreSocketObjectHttp2EnqueuePollOperation* poller =
        new QoreSocketObjectHttp2EnqueuePollOperation(s, headers, body, body_len, streaming, whole_response,
            wake_controller, std::move(http_progress), xsink);
    if (*xsink) {
        poller->deref(xsink);
        return -1;
    }
    return static_cast<int32_t>(qore_socket_object_exec_http2_enqueue_int(s, poller, "submitHttp2Request",
        xsink));
}

int32_t QoreSocketObject::submitHttp2Request(const QoreHashNode* headers, const void* body,
        size_t body_len, ExceptionSink* xsink, bool streaming) {
    return qore_socket_object_submit_http2_request(this, headers, body, body_len, xsink, streaming, false, true);
}

int32_t qore_socket_object_private::submitHttp2RequestNoWake(const QoreHashNode* headers, const void* body,
        size_t body_len, ExceptionSink* xsink, bool streaming, bool whole_response,
        std::shared_ptr<HttpClientProgress> http_progress) {
    return qore_socket_object_submit_http2_request(so, headers, body, body_len, xsink, streaming, whole_response,
        false, std::move(http_progress));
}

void QoreSocketObject::cancelHttp2Stream(int32_t stream_id, ExceptionSink* xsink) {
    // Fast path off the blocking controller facade; see
    // qore_socket_object_submit_http2_rst_stream_direct().  Without this, cancelling a client
    // stream from a continuePoll worker raised SOCKET-SYNC-ON-IO-THREAD-ERROR and no RST_STREAM
    // was ever sent, so the peer kept streaming into a stream nobody was reading.
    if (qore_on_async_io_thread() || qore_in_async_io_continue_poll_worker()) {
        qore_socket_object_submit_http2_rst_stream_direct(this, stream_id, NGHTTP2_CANCEL,
            xsink);
        return;
    }

    qore_socket_object_exec_http2_enqueue_int(this,
        new QoreSocketObjectHttp2EnqueuePollOperation(this,
            QoreSocketObjectHttp2EnqueuePollOperation::Action::Cancel, stream_id),
        "cancelHttp2Stream", xsink);
}

void qore_socket_object_private::setHttp2StreamStreamingDirect(int32_t stream_id) {
    Http2SessionPtr h2 = qore_socket_object_get_h2_session(so);
    if (h2) {
        h2->setStreamStreaming(stream_id);
    }
}

void qore_socket_object_private::setHttp2RecordResponseHeaderEvents(bool v) {
    Http2SessionPtr h2 = qore_socket_object_get_h2_session(so);
    if (h2) {
        h2->setRecordResponseHeaderEvents(v);
    }
}

void qore_socket_object_private::setHttp2TrackClientSendProgress(bool v) {
    Http2SessionPtr h2 = qore_socket_object_get_h2_session(so);
    if (h2) {
        h2->setTrackClientSendProgress(v);
    }
}

bool qore_socket_object_private::getHttp2ClientStreamSendProgress(int32_t stream_id, bool& headers_sent,
        int64_t& body_bytes_sent, bool& end_stream_sent, int64_t& end_stream_us, bool erase,
        int64_t* rx_bytes) {
    Http2SessionPtr h2 = qore_socket_object_get_h2_session(so);
    if (!h2) {
        headers_sent = false;
        body_bytes_sent = 0;
        end_stream_sent = false;
        end_stream_us = 0;
        if (rx_bytes) {
            *rx_bytes = 0;
        }
        return false;
    }
    return h2->getClientStreamSendProgress(stream_id, headers_sent, body_bytes_sent,
        end_stream_sent, end_stream_us, erase, rx_bytes);
}

void qore_socket_object_private::setQuicRecordResponseHeaderEvents(bool v) {
    std::shared_ptr<QuicSession> quic = qore_socket_object_get_first_quic_session(so);
    if (quic) {
        quic->setRecordResponseHeaderEvents(v);
    }
}

void qore_socket_object_private::setQuicTrackClientSendProgress(bool v) {
    std::shared_ptr<QuicSession> quic = qore_socket_object_get_first_quic_session(so);
    if (quic) {
        quic->setTrackClientSendProgress(v);
    }
}

void QoreSocketObject::setHttp2ConnectProtocolEnabled(bool enable) {
    AutoLocker al(priv->m);
    priv->socket->setHttp2ConnectProtocolEnabled(enable);
}

void QoreSocketObject::setHttp3ConnectProtocolEnabled(bool enable) {
    AutoLocker al(priv->m);
    priv->socket->setHttp3ConnectProtocolEnabled(enable);
}

int QoreSocketObject::sendHttp2StreamData(int32_t stream_id, const BinaryNode* data,
        bool end_stream, ExceptionSink* xsink) {
    // Fast path off the blocking controller facade; see
    // qore_socket_object_send_http2_stream_data_direct().  Ordinary threads keep the facade,
    // which flushes synchronously from the I/O thread (required by the SSE per-chunk latency
    // fix in QoreSocketObjectHttp2EnqueuePollOperation::continuePoll()).
    bool on_io_thread = qore_on_async_io_thread();
    if (on_io_thread || qore_in_async_io_continue_poll_worker()) {
        return qore_socket_object_send_http2_stream_data_direct(this, on_io_thread, stream_id, data,
            end_stream, xsink);
    }

    return static_cast<int>(qore_socket_object_exec_http2_enqueue_int(this,
        new QoreSocketObjectHttp2EnqueuePollOperation(this, stream_id, data, end_stream),
        "sendHttp2StreamData", xsink));
}

int qore_socket_object_private::sendHttp2StreamWebSocketClose(int32_t stream_id, const BinaryNode* data, bool end_stream,
        ExceptionSink* xsink) {
    // as sendHttp2StreamData()
    bool on_io_thread = qore_on_async_io_thread();
    if (on_io_thread || qore_in_async_io_continue_poll_worker()) {
        return qore_socket_object_send_http2_stream_data_direct(so, on_io_thread, stream_id, data, end_stream,
            xsink, true);
    }

    return static_cast<int>(qore_socket_object_exec_http2_enqueue_int(so,
        new QoreSocketObjectHttp2EnqueuePollOperation(so, stream_id, data, end_stream, true),
        "sendHttp2StreamWebSocketClose", xsink));
}

int qore_socket_object_private::sendHttp2StreamDataForAsyncPoll(int32_t stream_id, const BinaryNode* data,
        bool end_stream, ExceptionSink* xsink) {
    // Installing a WebSocket decoder also feeds buffered frames on the application thread, under the
    // ChannelAction lock. A pong or close must never wait for the controller: its I/O thread can be waiting
    // for that same lock to deliver the next frame. Enqueue on the locked session and wake the controller;
    // only the I/O thread flushes the bytes. Public synchronous callers keep sendHttp2StreamData().
    return qore_socket_object_send_http2_stream_data_direct(so, qore_on_async_io_thread(), stream_id, data,
        end_stream, xsink);
}

int qore_socket_object_private::sendHttp2StreamControlFrameForAsyncPoll(int32_t stream_id, const BinaryNode* data,
        ExceptionSink* xsink) {
    // as sendHttp2StreamDataForAsyncPoll(): only enqueues on the locked session and wakes the controller
    Http2SessionPtr h2 = qore_socket_object_get_h2_session(so);
    if (!h2) {
        xsink->raiseException("HTTP2-ERROR", "no HTTP/2 session active");
        return -1;
    }
    int rv = h2->sendStreamControlFrame(stream_id, data ? data->getPtr() : nullptr, data ? data->size() : 0,
        xsink);
    if (*xsink || rv < 0) {
        return -1;
    }
    if (!rv && !qore_on_async_io_thread()) {
        qore_socket_object_wake_async_controller(so, xsink);
        if (*xsink) {
            return -1;
        }
    }
    return rv;
}

BinaryNode* QoreSocketObject::readHttp2StreamData(int32_t stream_id, size_t max_bytes, ExceptionSink* xsink) {
    return qore_socket_object_exec_http2_stream_data(this,
        new QoreSocketObjectHttp2StreamDataPollOperation(this, stream_id, max_bytes), stream_id, xsink);
}

BinaryNode* qore_socket_object_private::readHttp2StreamDataForAsyncPoll(int32_t stream_id, size_t max_bytes,
        ExceptionSink* xsink) {
    if (!qore_on_async_io_thread()) {
        return so->readHttp2StreamData(stream_id, max_bytes, xsink);
    }

    Http2SessionPtr h2 = qore_socket_object_get_h2_session(so);
    if (!h2) {
        xsink->raiseException("HTTP2-ERROR", "no HTTP/2 session active");
        return nullptr;
    }
    bool credit_due;
    BinaryNode* rv = h2->takeStreamData(stream_id, max_bytes, xsink, true, &credit_due);
    // the stream credit granted for the data taken (issue #5820) is sent by the session's poll operation; so is
    // called on the I/O thread and on the thread that registers a stream queue
    if (credit_due) {
        h2->sendStreamCredit(so->getIoIdentityHash());
    }
    return rv;
}

int QoreSocketObject::sendHttp2Trailers(int32_t stream_id, const QoreHashNode* trailers,
        ExceptionSink* xsink) {
    return static_cast<int>(qore_socket_object_exec_http2_enqueue_int(this,
        new QoreSocketObjectHttp2EnqueuePollOperation(this,
            QoreSocketObjectHttp2EnqueuePollOperation::Action::Trailers, stream_id, 0, trailers),
        "sendHttp2Trailers", xsink));
}

int QoreSocketObject::flushHttp2PendingData(ExceptionSink* xsink) {
    SocketSyncPoll::assertNotOnIoThread("Socket", "flushHttp2PendingData", xsink);
    if (*xsink) {
        return -1;
    }
    return qore_socket_object_exec_http2_flush(this, "flushHttp2PendingData", xsink, false, true);
}

int qore_socket_object_private::flushHttp2PendingDataForAsyncPoll(ExceptionSink* xsink) {
    if (!qore_on_async_io_thread()) {
        return so->flushHttp2PendingData(xsink);
    }

    Http2SessionPtr h2 = qore_socket_object_get_h2_session(so);
    return h2 ? h2->sendPendingData(0, xsink) : 0;
}

QoreHashNode* qore_socket_object_private::continuePollOnIoThread(SocketPollOperationBase* polled_op,
        bool (*closed)(const SocketPollOperationBase* polled_op), const char* cname, ExceptionSink* xsink) {
    assert(!qore_on_async_io_thread());
    if (SocketSyncPoll::onIoExecutionPath()) {
        xsink->raiseException("SOCKET-SYNC-ON-IO-THREAD-ERROR", "%s::continuePoll() called in the step of an operation "
            "that a worker thread of the async I/O controller continues: a worker cannot wait for the I/O thread, "
            "which makes the step; call it from another thread, or submit the operation to the controller with "
            "AsyncIoController::submit() or AsyncIoController::exec(), which makes its steps", cname);
        // an operation that wraps this one stays usable too: the refusal does not end the operation
        qore_socket_poll_step_report_rejected(false);
        return nullptr;
    }

    QoreSocketObjectStepPollOperation* step = new QoreSocketObjectStepPollOperation(polled_op);
    ReferenceHolder<SocketPollOperationBase> step_holder(step, xsink);
    ReferenceHolder<QoreObject> sock_obj(qore_socket_object_make_pollable_wrapper(so), xsink);
    // the object of the operation has a reference of its own
    step->ref();
    ReferenceHolder<QoreObject> op_obj(
        qore_socket_object_make_poll_op(*sock_obj, step, "continue-poll", xsink), xsink);
    if (*xsink) {
        return nullptr;
    }

    QoreHashNode* ex = nullptr;
    ReferenceHolder<QoreHashNode> result(
        qore_socket_object_exec_poll_operation(so, *sock_obj, *op_obj, -1, "continuePoll", xsink, &ex), xsink);
    ReferenceHolder<QoreHashNode> ex_holder(ex, xsink);
    if (*xsink) {
        // the thread or its Program was canceled, or the controller did not take the step: the I/O thread does not use
        // the step any more
        return nullptr;
    }
    if (step->goalReached()) {
        return step->takeResult(xsink);
    }

    // the step was canceled before the I/O thread made it; an operation that has ended has no more steps
    if (closed(polled_op) || qore_socket_raise_pending_cancel("poll operation step", xsink)) {
        return nullptr;
    }
    if (ex_holder) {
        qore_socket_object_raise_poll_result_exception(*ex_holder, xsink);
    } else {
        // as for every other synchronous call; the descriptor does not tell a close from another cancel, as the I/O
        // thread closes the socket only after it has canceled its operations
        xsink->raiseException("SOCKET-CLOSED", "%s::continuePoll(): the step was canceled before the I/O thread made "
            "it; a close of the socket by another thread cancels it, as does the stop of the I/O thread", cname);
    }
    return nullptr;
}

int qore_socket_object_private::flushHttp2PendingDataOnClose(ExceptionSink* xsink) {
    Http2SessionPtr h2 = qore_socket_object_get_h2_session(so);
    if (!h2 || h2->isInherited() || !h2->wantWrite()) {
        return 0;
    }
    return h2->sendPendingData(0, xsink);
}

//! Lightweight I/O-thread flush operation for pending HTTP/2 server output (qore#9967)
/** Submitted when Http2PollOperationPriv completes a request (REQUEST_READY) while nghttp2 still has output
    that the socket did not accept (SOCK_POLLOUT / SOCK_POLLIN).  Runs on the same I/O thread as the connection
    without claiming Socket non-blocking ownership, and ends as soon as the socket has accepted all pending
    output, the owning Http2PollOperation is aborted/closed (shared cancellation flag), or the session/socket closes.

    Note: this helper has no send-rate or stall limit of its own; it waits on the socket until the pending output is
    accepted, the socket or session closes, or the owning operation aborts it.
*/
class QoreSocketObjectHttp2SessionFlushPollOperation : public SocketPollOperationBase {
public:
    DLLLOCAL QoreSocketObjectHttp2SessionFlushPollOperation(QoreSocketObject* s, int initial_events,
            std::shared_ptr<std::atomic<bool>> cancelled)
            : sock(s), initial_events(initial_events), cancelled(std::move(cancelled)) {
        sock->ref();
    }

    DLLLOCAL ~QoreSocketObjectHttp2SessionFlushPollOperation() {
        if (sock) {
            ExceptionSink xsink;
            sock->deref(&xsink);
        }
    }

    DLLLOCAL bool goalReached() const override {
        return done;
    }

    DLLLOCAL QoreHashNode* continuePoll(ExceptionSink* xsink) override {
        if (done || (cancelled && cancelled->load(std::memory_order_acquire))) {
            done = true;
            return nullptr;
        }
        if (initial_events) {
            int ev = initial_events | SOCK_POLLIN;
            initial_events = 0;
            return getSocketPollInfoHash(xsink, ev);
        }
        Http2SessionPtr h2 = qore_socket_object_get_h2_session(sock);
        if (!h2 || (!h2->hasPendingData() && !h2->wantWrite())) {
            done = true;
            return nullptr;
        }
        int srv = h2->sendPendingData(0, xsink);
        if (*xsink || srv < 0) {
            // The connection's main Http2PollOperation owns connection error reporting; record the error on the
            // session so resuming the main operation surfaces it immediately without hanging (qore#9967).
            if (*xsink) {
                h2->recordDeferredIoError(xsink);
                xsink->clear();
            }
            done = true;
            return nullptr;
        }
        if (srv > 0) {
            int write_events = srv & (SOCK_POLLIN | SOCK_POLLOUT);
            // Drain incoming HTTP/2 frames (WINDOW_UPDATE, PING, RST_STREAM, GOAWAY, etc.) until the socket and
            // OpenSSL's decrypted buffer would block, so unread peer traffic cannot fill the TCP receive buffer and
            // stall writes (qore#9967). Temporarily enable keep_open_on_eof (8e4f24ffa6) so a clean half-close
            // (TCP FIN / TLS close_notify) still receives the remaining pending output; record deferred peer EOF
            // so the main op closes cleanly on resume, and always restore keep_open_on_eof via RAII.
            int read_events = 0;
            if (!peer_eof) {
                Http2Session::KeepOpenOnPeerEofGuard keep_open(h2->getSocketPriv());
                constexpr int max_drain_reads = 64;
                for (int reads = 0; reads < max_drain_reads || h2->hasSocketBufferedData(); ++reads) {
                    if (cancelled && cancelled->load(std::memory_order_acquire)) {
                        done = true;
                        return nullptr;
                    }
                    read_events = 0;
                    int rrv = h2->receiveData(0, xsink, &read_events);
                    if (*xsink || rrv < 0) {
                        if (*xsink) {
                            h2->recordDeferredIoError(xsink);
                            xsink->clear();
                        }
                        done = true;
                        return nullptr;
                    }
                    if (rrv == 1) {
                        h2->recordDeferredPeerEof();
                        peer_eof = true;
                        break;
                    }
                    if (read_events) {
                        break;
                    }
                }
            }
            // Output whose TLS write waited for a TLS read (SOCK_POLLIN) is retried now that the read has run
            // (qore#8058).
            if (write_events == SOCK_POLLIN) {
                if (cancelled && cancelled->load(std::memory_order_acquire)) {
                    done = true;
                    return nullptr;
                }
                srv = h2->sendPendingData(0, xsink);
                if (*xsink || srv < 0) {
                    if (*xsink) {
                        h2->recordDeferredIoError(xsink);
                        xsink->clear();
                    }
                    done = true;
                    return nullptr;
                }
                write_events = srv > 0 ? (srv & (SOCK_POLLIN | SOCK_POLLOUT)) : 0;
            }
            if (!h2->hasPendingData() && !h2->wantWrite()) {
                done = true;
                return nullptr;
            }
            if (write_events) {
                return getSocketPollInfoHash(xsink,
                    peer_eof ? write_events : (write_events | (read_events ? read_events : SOCK_POLLIN)));
            }
        }
        // sendPendingData() may return 0 after writing a bounded batch while more output remains in send_buffer
        // or nghttp2 (e.g., streaming responses); keep waiting for writability (and input unless peer half-closed)
        // until all pending output is taken.
        if (h2->hasPendingData() || h2->wantWrite()) {
            return getSocketPollInfoHash(xsink, peer_eof ? SOCK_POLLOUT : (SOCK_POLLOUT | SOCK_POLLIN));
        }
        done = true;
        return nullptr;
    }

    DLLLOCAL void abort(ExceptionSink* xsink) override {
        done = true;
    }

    DLLLOCAL QoreValue getOutput() const override {
        return QoreValue();
    }

    DLLLOCAL bool handleCompletion(bool canceled, const QoreHashNode* ex_hash, ExceptionSink* xsink) override {
        return true;
    }

    DLLLOCAL const char* getStateImpl() const override {
        return done ? "flushed" : "flushing";
    }

private:
    QoreSocketObject* sock;
    int initial_events;
    std::shared_ptr<std::atomic<bool>> cancelled;
    bool done = false;
    bool peer_eof = false;
};

void qore_socket_object_private::submitHttp2SessionFlushOnIoThread(int initial_events,
        std::shared_ptr<std::atomic<bool>> cancelled) {
    initial_events &= (SOCK_POLLIN | SOCK_POLLOUT);
    if (!initial_events || (cancelled && cancelled->load(std::memory_order_acquire))) {
        return;
    }
    AsyncIoControllerPriv* ctrl = qore_current_async_io_controller();
    if (!ctrl) {
        return;
    }

    ExceptionSink flush_xsink;
    ReferenceHolder<QoreObject> sock_obj(qore_socket_object_make_pollable_wrapper(so), &flush_xsink);
    if (flush_xsink || !sock_obj) {
        flush_xsink.clear();
        return;
    }
    ReferenceHolder<QoreObject> op_obj(
        qore_socket_object_make_poll_op(*sock_obj,
            new QoreSocketObjectHttp2SessionFlushPollOperation(so, initial_events, std::move(cancelled)),
            "flushed", &flush_xsink),
        &flush_xsink);
    if (flush_xsink || !op_obj) {
        flush_xsink.clear();
        return;
    }

    std::string key("Http2Session::flush:");
    key += so->getUniqueHash();

    ReferenceHolder<QoreHashNode> info(new QoreHashNode(hashdeclSocketPollOperationInfo, &flush_xsink),
        &flush_xsink);
    qore_hash_private::setKeyValueAsStored(**info, "sock", sock_obj->objectRefSelf(), &flush_xsink);
    qore_hash_private::setKeyValueAsStored(**info, "spop", op_obj->objectRefSelf(), &flush_xsink);
    info->setKeyValue("owner", new QoreStringNode(key), &flush_xsink);
    info->setKeyValue("key", new QoreStringNode(key), &flush_xsink);
    info->setKeyValue("to", -1, &flush_xsink);
    if (flush_xsink) {
        flush_xsink.clear();
        return;
    }

    ReferenceHolder<QoreObject> rq(ctrl->submit(nullptr, info.release(), true, &flush_xsink), &flush_xsink);
    if (flush_xsink) {
        flush_xsink.clear();
    }
}

int QoreSocketObject::submitHttp2Ping(ExceptionSink* xsink) {
    SocketSyncPoll::assertNotOnIoThread("Socket", "submitHttp2Ping", xsink);
    if (*xsink) {
        return -1;
    }
    return qore_socket_object_exec_http2_flush(this, "submitHttp2Ping", xsink, true, true);
}

int qore_socket_object_private::submitHttp2PingForAsyncPoll(ExceptionSink* xsink) {
    if (!qore_on_async_io_thread()) {
        return so->submitHttp2Ping(xsink);
    }

    Http2SessionPtr h2 = qore_socket_object_get_h2_session(so);
    if (!h2) {
        return 0;
    }

    int rv = h2->submitPing(nullptr, xsink);
    if (rv < 0 || *xsink) {
        return -1;
    }
    return h2->sendPendingData(0, xsink);
}

// Async-path H2 server write methods. Non-I/O-thread callers delegate session
// mutation to the async I/O controller; callbacks already running inside the
// owning poll operation use explicit ForAsyncPoll helpers instead of recursing
// through the blocking controller path.
int QoreSocketObject::submitHttp2StreamingResponseHeadersAsync(int32_t stream_id, int status_code,
        const QoreHashNode* headers, ExceptionSink* xsink) {
    return static_cast<int>(qore_socket_object_exec_http2_enqueue_int(this,
        new QoreSocketObjectHttp2EnqueuePollOperation(this,
            QoreSocketObjectHttp2EnqueuePollOperation::Action::StreamingResponseHeaders, stream_id, status_code,
            headers),
        "submitHttp2StreamingResponseHeaders", xsink));
}

int QoreSocketObject::sendHttp2StreamDataAsync(int32_t stream_id, const BinaryNode* data,
        bool end_stream, ExceptionSink* xsink) {
    // identical to sendHttp2StreamData(); kept as a separate symbol for the server-side write
    // API (Socket::sendHttp2StreamData()) but delegated so the two cannot drift
    return sendHttp2StreamData(stream_id, data, end_stream, xsink);
}

int QoreSocketObject::sendHttp2TrailersAsync(int32_t stream_id, const QoreHashNode* trailers,
        ExceptionSink* xsink) {
    return static_cast<int>(qore_socket_object_exec_http2_enqueue_int(this,
        new QoreSocketObjectHttp2EnqueuePollOperation(this,
            QoreSocketObjectHttp2EnqueuePollOperation::Action::Trailers, stream_id, 0, trailers),
        "sendHttp2Trailers", xsink));
}

int qore_socket_object_private::watchHttp2ResponseSend(int32_t stream_id, ExceptionSink* xsink) {
    // serialized with the stream's frames on the async I/O execution path, so a stream already closed is reported
    // at once; there is no socket I/O and nothing to flush, so no controller wake is needed
    if (qore_on_async_io_thread() || qore_in_async_io_continue_poll_worker()) {
        Http2SessionPtr h2 = qore_socket_object_get_h2_session(so);
        if (!h2) {
            xsink->raiseException("HTTP2-ERROR", "no HTTP/2 session active");
            return -1;
        }
        h2->watchResponseSend(stream_id);
        return 0;
    }
    return static_cast<int>(qore_socket_object_exec_http2_enqueue_int(so,
        new QoreSocketObjectHttp2EnqueuePollOperation(so,
            QoreSocketObjectHttp2EnqueuePollOperation::Action::WatchResponseSend, stream_id, false),
        "watchHttp2ResponseSend", xsink));
}

// sends the GOAWAY of a stopping server (drain false) or starts a drain (drain true) on the I/O thread of the socket
static int qore_socket_object_http2_shutdown(QoreSocketObject* s, bool drain, ExceptionSink* xsink) {
    // only the socket's I/O thread writes server session data (design/async-socket-io.md), so a caller on another
    // thread has the frame written there and waits for it
    if (qore_on_async_io_thread() || qore_in_async_io_continue_poll_worker()) {
        // the controller facade cannot be used here (it would deadlock or nest a poll wait), and this thread may not
        // own the socket: the frame is only submitted, and the connection's poll operation writes it, as it flushes
        // the session's pending data at the top of every cycle
        Http2SessionPtr h2 = qore_socket_object_get_h2_session(s);
        if (!h2 || !h2->isServer()) {
            return 0;
        }
        if (drain ? h2->startDrain(xsink) : h2->submitShutdownGoaway(xsink)) {
            return -1;
        }
        qore_socket_object_wake_async_controller(s, xsink);
        return *xsink ? -1 : 0;
    }
    return static_cast<int>(qore_socket_object_exec_http2_enqueue_int(s,
        new QoreSocketObjectHttp2EnqueuePollOperation(s, drain
            ? QoreSocketObjectHttp2EnqueuePollOperation::Action::Drain
            : QoreSocketObjectHttp2EnqueuePollOperation::Action::Goaway, 0),
        drain ? "startHttp2Drain" : "sendHttp2ShutdownGoaway", xsink));
}

int qore_socket_object_private::sendHttp2ShutdownGoaway(ExceptionSink* xsink) {
    return qore_socket_object_http2_shutdown(so, false, xsink);
}

int qore_socket_object_private::startHttp2Drain(ExceptionSink* xsink) {
    return qore_socket_object_http2_shutdown(so, true, xsink);
}

bool qore_socket_object_private::isHttpDraining() const {
    return priv->http_draining.load(std::memory_order_acquire);
}

bool qore_socket_object_private::isHttp2DrainComplete() const {
    Http2SessionPtr h2 = qore_socket_object_get_h2_session(so);
    return h2 && h2->isDrainComplete();
}

bool qore_socket_object_private::isHttp2SessionDone() const {
    Http2SessionPtr h2 = qore_socket_object_get_h2_session(so);
    return h2 && h2->isSessionDone();
}

int64_t qore_socket_object_private::getHttp2GoawayErrorSent() const {
    Http2SessionPtr h2 = qore_socket_object_get_h2_session(so);
    return h2 ? h2->getGoawayErrorSent() : -1;
}

std::vector<std::pair<int32_t, bool>> qore_socket_object_private::takeHttp2ResponseSendResultsForAsyncPoll() {
    Http2SessionPtr h2 = qore_socket_object_get_h2_session(so);
    if (!h2) {
        return {};
    }
    return h2->takeResponseSendResults();
}

std::shared_ptr<Http2SentResponses> qore_socket_object_private::getHttp2SentResponses() {
    Http2SessionPtr h2 = qore_socket_object_get_h2_session(so);
    return h2 ? h2->getSentResponses() : nullptr;
}

void QoreSocketObject::cleanupHttp2StreamAsync(int32_t stream_id) {
    // Http2Session::cleanupStream() only drops per-stream local state under the session mutex;
    // no socket I/O and nothing to flush, so no controller wake is needed from a worker either
    if (qore_on_async_io_thread() || qore_in_async_io_continue_poll_worker()) {
        Http2SessionPtr h2 = qore_socket_object_get_h2_session(this);
        if (h2) {
            h2->cleanupStream(stream_id);
            // the end of the last stream of a draining connection, or of a session that has ended after a GOAWAY:
            // its poll operation must run to close it (qore#5899, qore#7770)
            if ((h2->isDraining() && h2->isDrainComplete()) || h2->isSessionDone()) {
                ExceptionSink wake_xsink;
                qore_socket_object_wake_async_controller(this, &wake_xsink);
                wake_xsink.clear();
            }
        }
        return;
    }

    ExceptionSink xsink;
    qore_socket_object_exec_http2_enqueue_int(this,
        new QoreSocketObjectHttp2EnqueuePollOperation(this,
            QoreSocketObjectHttp2EnqueuePollOperation::Action::Cleanup, stream_id, false),
        "cleanupHttp2Stream", &xsink);
    if (xsink) {
        xsink.clear();
    }
}

int QoreSocketObject::resetHttp2StreamAsync(int32_t stream_id, ExceptionSink* xsink) {
    return qore_socket_object_private(this).resetHttp2StreamAsync(stream_id, NGHTTP2_CANCEL, xsink);
}

int qore_socket_object_private::resetHttp2StreamAsync(int32_t stream_id, uint32_t error_code, ExceptionSink* xsink) {
    bool on_io_thread = qore_on_async_io_thread();
    if (on_io_thread || qore_in_async_io_continue_poll_worker()) {
        Http2SessionPtr h2 = qore_socket_object_get_h2_session(so);
        if (!h2) {
            return 0;
        }
        int rv = h2->submitRstStream(stream_id, error_code, xsink);
        if (rv != 0) {
            printd(2, "resetHttp2StreamAsync() submitRstStream failed for stream %d (rv=%d), "
                "cleaning up local state anyway\n", stream_id, rv);
        } else {
            // the stream is gone when the reset returns, also if its RST_STREAM stays unsent (qore#7532)
            h2->releaseResetStream(stream_id, error_code);
        }
        if (!rv && !*xsink) {
            if (on_io_thread) {
                // an I/O thread can write the RST_STREAM immediately
                (void)h2->sendPendingData(0, xsink);
            }
            // a continuePoll worker does not write to the socket, and the socket may not take the whole frame here: the
            // next round of the socket's I/O thread writes what is left
            if (!*xsink) {
                qore_socket_object_wake_async_controller(so, xsink);
            }
        }
        h2->cleanupStream(stream_id);
        return rv;
    }

    return static_cast<int>(qore_socket_object_exec_http2_enqueue_int(so,
        new QoreSocketObjectHttp2EnqueuePollOperation(so,
            QoreSocketObjectHttp2EnqueuePollOperation::Action::Reset, stream_id, error_code),
        "resetHttp2Stream", xsink));
}

int QoreSocketObject::submitHttp2StreamingResponseWithStream(int32_t stream_id, int status_code,
        const QoreHashNode* headers, InputStream* body, ExceptionSink* xsink) {
    // C++ vtable is the sole authority on I/O thread eligibility.
    // Return 1 (not accepted) so the caller can fall back to handler-thread streaming.
    // No exception — the caller handles the fallback path.
    if (!body->isIoThreadSafe()) {
        return 1;
    }

    // The session gets a reference of its own for reading in the I/O thread, also if the wait of this thread for the
    // operation is canceled after that; the I/O thread assigns the stream to itself with its first read
    body->unassignThread(xsink);
    if (*xsink) {
        return -1;
    }

    return static_cast<int>(qore_socket_object_exec_http2_enqueue_int(this,
        new QoreSocketObjectHttp2EnqueuePollOperation(this, stream_id, status_code, headers, body,
            qore_socket_object_get_content_length(headers)),
        "submitHttp2StreamingResponseWithStream", xsink));
}

bool QoreSocketObject::isHttp2StreamClosed(int32_t stream_id) const {
    ExceptionSink xsink;
    bool rv = qore_socket_object_exec_http2_stream_state(const_cast<QoreSocketObject*>(this),
        new QoreSocketObjectHttp2StreamStatePollOperation(const_cast<QoreSocketObject*>(this), stream_id,
            QoreSocketObjectHttp2StreamStatePollOperation::Action::Closed),
        stream_id, "isHttp2StreamClosed", &xsink);
    if (xsink) {
        xsink.clear();
        return true;
    }
    return rv;
}

bool qore_socket_object_private::isHttp2StreamClosedForAsyncPoll(int32_t stream_id) const {
    if (!qore_on_async_io_thread()) {
        return so->isHttp2StreamClosed(stream_id);
    }

    Http2SessionPtr h2 = qore_socket_object_get_h2_session(so);
    return !h2 || h2->isStreamClosed(stream_id);
}

bool QoreSocketObject::isHttp2StreamRemoteClosed(int32_t stream_id) const {
    ExceptionSink xsink;
    bool rv = qore_socket_object_exec_http2_stream_state(const_cast<QoreSocketObject*>(this),
        new QoreSocketObjectHttp2StreamStatePollOperation(const_cast<QoreSocketObject*>(this), stream_id,
            QoreSocketObjectHttp2StreamStatePollOperation::Action::RemoteClosed),
        stream_id, "isHttp2StreamRemoteClosed", &xsink);
    if (xsink) {
        xsink.clear();
        return true;
    }
    return rv;
}

bool qore_socket_object_private::isHttp2StreamBodyReceived(int32_t stream_id) const {
    Http2SessionPtr h2 = qore_socket_object_get_h2_session(so);
    // a stream that was reset has no remote end: it is closed or gone
    return !h2 || h2->isStreamRemoteClosed(stream_id) || h2->isStreamClosed(stream_id);
}

bool qore_socket_object_private::isHttp2StreamPeerReset(int32_t stream_id) const {
    Http2SessionPtr h2 = qore_socket_object_get_h2_session(so);
    return h2 && h2->isStreamPeerReset(stream_id);
}

bool qore_socket_object_private::isHttp2StreamGone(int32_t stream_id) const {
    Http2SessionPtr h2 = qore_socket_object_get_h2_session(so);
    return h2 && (h2->isStreamPeerReset(stream_id) || h2->isRequestStreamGone(stream_id));
}

bool qore_socket_object_private::isHttp2StreamRemoteClosedForAsyncPoll(int32_t stream_id) const {
    if (!qore_on_async_io_thread()) {
        return so->isHttp2StreamRemoteClosed(stream_id);
    }

    Http2SessionPtr h2 = qore_socket_object_get_h2_session(so);
    return !h2 || h2->isStreamRemoteClosed(stream_id);
}

qore_socket_object_private::Http2StreamEnd qore_socket_object_private::getHttp2StreamEndForAsyncPoll(
        int32_t stream_id) const {
    if (!qore_on_async_io_thread()) {
        return so->isHttp2StreamRemoteClosed(stream_id) || so->isHttp2StreamClosed(stream_id)
            ? Http2StreamEnd::Ended
            : Http2StreamEnd::Open;
    }

    // the session is taken once: the reference keeps the session, and the state of its streams, when the socket is
    // closed on another thread meanwhile (issue #7699)
    Http2SessionPtr h2 = qore_socket_object_get_h2_session(so);
    if (!h2) {
        return Http2StreamEnd::ConnectionClosed;
    }
    return h2->isStreamRemoteClosed(stream_id) || h2->isStreamClosed(stream_id)
        ? Http2StreamEnd::Ended
        : Http2StreamEnd::Open;
}

bool qore_socket_object_private::isHttp2StreamBodyTooLargeForAsyncPoll(int32_t stream_id) const {
    Http2SessionPtr h2 = qore_socket_object_get_h2_session(so);
    return h2 && h2->isStreamBodyTooLarge(stream_id);
}

void qore_socket_object_private::setSslTargetHostForAsyncPoll(const char* host) {
    AutoLocker al(priv->m);
    priv->socket->priv->client_target = host;
}

std::shared_ptr<const QoreConnectionDestinations> qore_socket_object_private::getConnectedDestinations() const {
    // the socket is created with the object and destroyed with it; the record has its own leaf lock, so the I/O
    // thread can read it while it holds other locks
    return priv->socket->priv->getConnectedDestinations();
}

QoreHashNode* qore_socket_object_private::getHttp2StreamTrailers(int32_t stream_id) const {
    Http2SessionPtr h2 = qore_socket_object_get_h2_session(so);
    return h2 ? h2->getStreamTrailers(stream_id) : nullptr;
}

bool qore_socket_object_private::isHttp2StreamEndStreamReceivedForAsyncPoll(int32_t stream_id) const {
    Http2SessionPtr h2 = qore_socket_object_get_h2_session(so);
    return h2 && h2->isStreamEndStreamReceived(stream_id);
}

bool qore_socket_object_private::isHttp2StreamLocalOpen(int32_t stream_id) const {
    Http2SessionPtr h2 = qore_socket_object_get_h2_session(so);
    return h2 && h2->isStreamLocalOpen(stream_id);
}

bool qore_socket_object_private::isHttp2StreamResetForAsyncPoll(int32_t stream_id) const {
    Http2SessionPtr h2 = qore_socket_object_get_h2_session(so);
    return h2 && h2->isStreamReset(stream_id);
}

std::vector<int32_t> qore_socket_object_private::takeHttp2PeerResetReportsForAsyncPoll() {
    Http2SessionPtr h2 = qore_socket_object_get_h2_session(so);
    if (!h2) {
        return {};
    }
    return h2->takePendingPeerResetReports();
}

void qore_socket_object_private::releaseHttp2Stream(int32_t stream_id) {
    Http2SessionPtr h2 = qore_socket_object_get_h2_session(so);
    if (h2) {
        h2->releaseStream(stream_id);
    }
}

std::string qore_socket_object_private::describeHttp2Stream(int32_t stream_id) {
    Http2SessionPtr h2 = qore_socket_object_get_h2_session(so);
    if (!h2) {
        return std::string();
    }
    std::string rv = h2->describeStream(stream_id);
    qore_socket_private* sp;
    {
        my_socket_priv* priv = my_socket_priv::getPriv(*so);
        AutoLocker al(priv->m);
        sp = qore_socket_private::get(*priv->socket);
    }
    QoreString str;
    sp->describeTransport(str);
    rv.append(str.c_str(), str.size());
    return rv;
}

void qore_socket_object_private::setHttp2StreamBodyConsumer(int32_t stream_id) {
    Http2SessionPtr h2 = qore_socket_object_get_h2_session(so);
    if (h2) {
        h2->setStreamBodyConsumer(stream_id);
    }
}

void qore_socket_object_private::releaseHttp2StreamBodyConsumer(int32_t stream_id) {
    Http2SessionPtr h2 = qore_socket_object_get_h2_session(so);
    if (h2) {
        h2->releaseStreamBodyConsumer(stream_id);
    }
}

void qore_socket_object_private::releaseHttp2TunnelConsumer(int32_t stream_id) {
    Http2SessionPtr h2 = qore_socket_object_get_h2_session(so);
    if (h2) {
        h2->releaseTunnelConsumer(stream_id);
    }
}

void qore_socket_object_private::releaseQuicStream(int64_t session_id, int64_t stream_id, bool application) {
    std::shared_ptr<QuicSession> session = qore_socket_object_get_quic_session(so, session_id);
    if (!session) {
        return;
    }
    if (application) {
        session->releaseStream(stream_id);
    } else {
        session->releaseStreamRecords(stream_id);
    }
}

bool qore_socket_object_private::isQuicBidiStreamOpen(int64_t session_id, int64_t stream_id) const {
    std::shared_ptr<QuicSession> session = qore_socket_object_get_quic_session(so, session_id);
    return session && session->isBidiStreamOpen(stream_id);
}

int QoreSocketObject::waitForHttp2StreamDrain(int32_t stream_id, int timeout_ms) {
    ExceptionSink xsink;
    int rc = waitForHttp2StreamDrain(stream_id, timeout_ms, &xsink);
    if (xsink) {
        xsink.clear();
        return -1;
    }
    return rc;
}

int QoreSocketObject::waitForHttp2StreamDrain(int32_t stream_id, int timeout_ms, ExceptionSink* xsink) {
    SocketSyncPoll::assertNotOnIoThread("Socket", "waitForHttp2StreamDrain", xsink);
    if (*xsink) {
        return -1;
    }
    std::string owner_name("waitForHttp2StreamDrain:");
    owner_name += std::to_string(stream_id);
    return qore_socket_object_exec_stream_drain(this,
        new QoreSocketObjectStreamDrainPollOperation(this, stream_id, true), timeout_ms, owner_name.c_str(),
        xsink);
}

long QoreSocketObject::verifyPeerCertificate() {
    ExceptionSink xsink;
    // see getSslVerifyMode()
    QoreCancelDeferralHelper cdh;
    long rv = qore_socket_object_private(this).verifyPeerCertificate(&xsink);
    if (xsink) {
        xsink.clear();
        return -1;
    }
    return rv;
}

long qore_socket_object_private::verifyPeerCertificate(ExceptionSink* xsink) {
    if (qore_on_async_io_thread()) {
        AutoLocker al(priv->m);
        return priv->socket->verifyPeerCertificate();
    }

    ValueHolder rv(qore_socket_object_exec_poll_output(so,
        new QoreSocketObjectTlsStatePollOperation(so,
            QoreSocketObjectTlsStatePollOperation::Action::VerifyPeerCertificate),
        -1, "verifyPeerCertificate", "tls-state", xsink), xsink);
    return *xsink ? -1 : static_cast<long>(rv->getAsBigInt());
}

int QoreSocketObject::getPollableDescriptor() const {
    return qore_socket_ops(priv->socket).getDescriptor();
}

int QoreSocketObject::holdPollableDescriptor(int fd, std::shared_ptr<void>& hold) const {
    // an HTTP client can exchange its socket for another one (see QoreHttpClientObject): the hold references the
    // socket read here until it is released; the object's lock is not taken, as the I/O thread calls this, and a
    // blocking I/O call can hold the lock
    std::shared_ptr<qore_socket_private::DescriptorHold> h
        = qore_socket_private::DescriptorHold::take(*qore_socket_private::get(*priv->socket), fd);
    if (!h) {
        return -1;
    }
    hold = std::move(h);
    return 0;
}

#ifdef DEBUG
void qore_socket_object_private::dbgForceFdSwapNextWait() {
    AutoLocker al(priv->m);
    qore_socket_private::get(*priv->socket)->debug_force_fd_swap_next_wait = true;
}

void qore_socket_object_private::dbgCloseAtNextSslIo() {
    AutoLocker al(priv->m);
    qore_socket_private* sp = qore_socket_private::get(*priv->socket);
    sp->dbgSetBeforeSslIo([sp]() {
        // the socket is closed by another thread, and the I/O call continues once the close is complete; the I/O
        // call's poll state holds a reference to the socket
        try {
            std::thread closer([sp]() {
                sp->prepareForClose();
                sp->close_internal();
            });
            closer.join();
        } catch (const std::system_error& e) {
            // the socket stays open, so the test's I/O call does not fail
            fprintf(stderr, "dbgCloseAtNextSslIo(): cannot start the closing thread: %s\n", e.what());
        }
    });
}

void qore_socket_object_private::dbgResetOnClose() {
    qore_socket_private::get(*priv->socket)->dbg_abortive_close.store(true, std::memory_order_release);
}

void qore_socket_object_private::dbgForceSslErrorSslAtNextWrite() {
    qore_socket_private::get(*priv->socket)->dbg_force_ssl_error_ssl.store(true, std::memory_order_release);
}

void qore_socket_object_private::dbgForceSslReadRefused() {
    qore_socket_private::get(*priv->socket)->dbg_force_ssl_read_refused.store(true, std::memory_order_release);
}

void qore_socket_object_private::dbgForceAcceptError(int err) {
    qore_socket_private::get(*priv->socket)->dbg_accept_errno.store(err, std::memory_order_release);
}

void qore_socket_object_private::dbgForceAcceptSetupError(int count) {
    qore_socket_private::get(*priv->socket)->dbg_accept_setup_failures.store(count, std::memory_order_release);
}

bool qore_socket_object_private::dbgTakeAcceptSetupError() {
    std::atomic<int>& failures = qore_socket_private::get(*priv->socket)->dbg_accept_setup_failures;
    int n = failures.load(std::memory_order_acquire);
    while (n > 0) {
        if (failures.compare_exchange_weak(n, n - 1, std::memory_order_acq_rel)) {
            return true;
        }
    }
    return false;
}

void qore_socket_object_private::dbgForceTlsTransportWriteError(int err) {
    qore_socket_private::get(*priv->socket)->dbg_tls_transport_write_error.store(err, std::memory_order_release);
}

void qore_socket_object_private::dbgForceTlsTicketWriteError(int err) {
    qore_socket_private::get(*priv->socket)->dbg_tls_ticket_write_error.store(err, std::memory_order_release);
}

void qore_socket_object_private::dbgForceStagedWriteFailure() {
    qore_socket_private::get(*priv->socket)->dbg_force_staged_write_failure.store(true, std::memory_order_release);
}

void qore_socket_object_private::dbgTlsWriteWaitsRead() {
    qore_socket_private::get(*priv->socket)->dbg_tls_write_waits_read.store(true, std::memory_order_release);
}

QoreHashNode* qore_socket_object_private::dbgGetStreamRecordCounts(int64_t session_id, ExceptionSink* xsink) {
    if (session_id) {
        std::shared_ptr<QuicSession> session = qore_socket_object_get_quic_session(so, session_id);
        if (!session) {
            xsink->raiseException("DBG-ARGUMENT-ERROR", "the socket has no QUIC session " QLLD,
                static_cast<int64>(session_id));
            return nullptr;
        }
        return session->dbgGetStreamRecordCounts();
    }
    Http2SessionPtr h2 = qore_socket_object_get_h2_session(so);
    if (!h2) {
        xsink->raiseException("DBG-ARGUMENT-ERROR", "the socket has no HTTP/2 session");
        return nullptr;
    }
    return h2->dbgGetStreamRecordCounts();
}

QoreHashNode* qore_socket_object_private::dbgQuicQueryAbortValues(ExceptionSink* xsink) {
    typedef QoreSocketObjectQuicQueryPollOperation::Action Action;
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    for (int i = 0; i < static_cast<int>(Action::Count); ++i) {
        Action action = static_cast<Action>(i);
        ReferenceHolder<QoreSocketObjectQuicQueryPollOperation> op(
            new QoreSocketObjectQuicQueryPollOperation(so, action), xsink);
        // as the controller aborts an operation
        op->abort(xsink);
        if (*xsink) {
            return nullptr;
        }
        rv->setKeyValue(QoreSocketObjectQuicQueryPollOperation::actionName(action), op->getOutput(), xsink);
        if (*xsink) {
            return nullptr;
        }
    }
    return rv.release();
}

int qore_socket_object_private::dbgHoldH2Writes(bool hold, ExceptionSink* xsink, bool serialize) {
    Http2SessionPtr h2 = qore_socket_object_get_h2_session(so);
    if (!h2) {
        xsink->raiseException("DBG-ARGUMENT-ERROR", "the socket has no HTTP/2 session");
        return -1;
    }
    h2->dbgHoldWrites(hold);
    if (hold && serialize) {
        return h2->sendPendingData(0, xsink);
    }
    return 0;
}

int qore_socket_object_private::dbgAllowH2Writes(int64_t bytes, ExceptionSink* xsink) {
    Http2SessionPtr h2 = qore_socket_object_get_h2_session(so);
    if (!h2) {
        xsink->raiseException("DBG-ARGUMENT-ERROR", "the socket has no HTTP/2 session");
        return -1;
    }
    h2->dbgAllowHeldWrites(bytes);
    // written now on the calling thread, as dbgHoldH2Writes() serializes, so that the caller knows they are written
    return h2->sendPendingData(0, xsink);
}

int qore_socket_object_private::dbgTlsWriteNow(const char* data, size_t size, int timeout_ms, int& fd,
        ExceptionSink* xsink) {
    AutoLocker al(priv->m);
    qore_socket_private* sp = qore_socket_private::get(*priv->socket);
    qore_socket_private::IoUseHelper io_use(*sp);
    SSLSocketHelper* ssl = io_use.getSsl();
    fd = io_use.getDescriptor();
    if (!ssl || fd == QORE_INVALID_SOCKET) {
        xsink->raiseException("DBG-ARGUMENT-ERROR", "the socket has no TLS connection");
        return -1;
    }
    OptionalNonBlockingHelper nbh(*sp, true, xsink);
    if (*xsink) {
        return -1;
    }
    int64 deadline_us = q_get_monotonic_us() + static_cast<int64>(timeout_ms) * 1000;
    size_t sent = 0;
    size_t awaiting_drain = 0;
    while (sent < size) {
        size_t real_io = 0;
        int rc = ssl->sendNonBlocking(xsink, "dbg_tls_answer_and_reset", const_cast<char*>(data + sent),
            size - sent, real_io, awaiting_drain);
        if (*xsink) {
            return -1;
        }
        sent += real_io;
        if (sent == size) {
            break;
        }
        int64 left_ms = (deadline_us - q_get_monotonic_us()) / 1000;
        if (left_ms <= 0) {
            xsink->raiseException("DBG-TLS-WRITE-ERROR", "timeout writing on the TLS connection: " QLLD " of " QLLD
                " bytes written", static_cast<int64>(sent), static_cast<int64>(size));
            return -1;
        }
        if (!rc) {
            continue;
        }
        assert(rc == SOCK_POLLIN || rc == SOCK_POLLOUT);
        pollfd p = {fd, static_cast<short>(rc == SOCK_POLLIN ? POLLIN : POLLOUT), 0};
        if (::poll(&p, 1, static_cast<int>(left_ms)) < 0 && errno != EINTR) {
            xsink->raiseErrnoException("DBG-TLS-WRITE-ERROR", errno, "poll() failed");
            return -1;
        }
    }
    return 0;
}
#endif

void QoreSocketObject::setEncoding(const QoreEncoding* id) {
    priv->socket->setEncoding(id);
}

const QoreEncoding* QoreSocketObject::getEncoding() const {
    return priv->socket->getEncoding();
}

bool QoreSocketObject::isDataAvailable(ExceptionSink* xsink, int timeout_ms) {
    return qore_socket_object_exec_is_data_available(this, timeout_ms, xsink);
}

bool QoreSocketObject::isWriteFinished(ExceptionSink* xsink, int timeout_ms) {
    return qore_socket_object_exec_wait_readiness(this, timeout_ms, NB_SEND, SOCK_POLLOUT, "isWriteFinished",
        "waiting-write", "write-ready", xsink);
}

bool QoreSocketObject::isOpen() const {
    return priv->socket->isOpen();
}

int qore_socket_object_private::setNoDelayForAsyncPoll(int nodelay, ExceptionSink* xsink) {
    // qore_socket_object_exec_setup() picks the async-I/O-path-safe route itself, so so
    // is now only an xsink-reporting variant of setNoDelay(): identical behavior, but
    // failures are raised on the caller's sink instead of being flattened into -1.
    return qore_socket_object_exec_setup(so, new SocketSetupPollOperation(xsink, so,
        SocketSetupPollOperation::ConfigAction::SetNoDelay, nodelay), "setNoDelay", "done", xsink);
}

int qore_socket_object_private::setUserTimeoutForAsyncPoll(int ms, ExceptionSink* xsink) {
    // qore_socket_object_exec_setup() picks the async-I/O-path-safe route itself, so so
    // is now only an xsink-reporting variant of setUserTimeout(): identical behavior, but
    // failures are raised on the caller's sink instead of being flattened into -1.
    return qore_socket_object_exec_setup(so, new SocketSetupPollOperation(xsink, so,
        SocketSetupPollOperation::ConfigAction::SetUserTimeout, ms), "setUserTimeout", "done", xsink);
}

int QoreSocketObject::connectINETSSL(ExceptionSink* xsink, const char* host, int port, int timeout_ms) {
    QoreString service;
    service.sprintf("%d", port);
    return qore_socket_object_exec_connect_inet(this, host, service.c_str(), AF_UNSPEC, SOCK_STREAM, 0, timeout_ms,
        true, xsink);
}

int QoreSocketObject::connectINET2SSL(ExceptionSink* xsink, const char* name, const char* service, int family,
        int sock_type, int protocol, int timeout_ms) {
    return qore_socket_object_exec_connect_inet(this, name, service, family, sock_type, protocol, timeout_ms, true,
        xsink);
}

int QoreSocketObject::connectUNIXSSL(ExceptionSink* xsink, const char* p, int sock_type, int protocol) {
    return qore_socket_object_exec_connect_unix(this, p, sock_type, protocol, -1, true, xsink);
}

int QoreSocketObject::connectSSL(ExceptionSink* xsink, const char* name, int timeout_ms) {
    return qore_socket_object_exec_connect(this, name, timeout_ms, true, xsink);
}

QoreSocketObject* QoreSocketObject::accept(SocketSource* source, ExceptionSink* xsink) {
    return qore_socket_object_exec_accept(this, -1, false, xsink, source);
}

QoreSocketObject* QoreSocketObject::acceptSSL(ExceptionSink* xsink, SocketSource* source) {
    return qore_socket_object_exec_accept(this, -1, true, xsink, source);
}

QoreSocketObject* QoreSocketObject::accept(int timeout_ms, ExceptionSink* xsink) {
    return qore_socket_object_exec_accept(this, timeout_ms, false, xsink);
}

QoreSocketObject* QoreSocketObject::acceptSSL(ExceptionSink* xsink, int timeout_ms) {
    return qore_socket_object_exec_accept(this, timeout_ms, true, xsink);
}

// c must be already referenced before this call
void QoreSocketObject::setCertificate(QoreSSLCertificate* c) {
    AutoLocker al(priv->m);
    if (priv->cert) {
        priv->cert->deref();
    }
    priv->cert = c;
    priv->opaque_cert = false;
    priv->socket->priv->tls_settings_gen.fetch_add(1, std::memory_order_acq_rel);
}

// p must be already referenced before this call
void QoreSocketObject::setPrivateKey(QoreSSLPrivateKey* p) {
    AutoLocker al(priv->m);
    if (priv->pk) {
        priv->pk->deref();
    }
    priv->pk = p;
    priv->opaque_key = false;
    priv->socket->priv->tls_settings_gen.fetch_add(1, std::memory_order_acq_rel);
}

void QoreSocketObject::setCertificateAndPrivateKey(QoreSSLCertificate* c, QoreSSLPrivateKey* p) {
    AutoLocker al(priv->m);
    if (priv->cert) {
        priv->cert->deref();
    }
    priv->cert = c;
    priv->opaque_cert = false;
    if (priv->pk) {
        priv->pk->deref();
    }
    priv->pk = p;
    priv->opaque_key = false;
    priv->socket->priv->tls_settings_gen.fetch_add(1, std::memory_order_acq_rel);
}

void QoreSocketObject::freeQuicServerSslCtx() {
    // Uses the socket's dedicated quic_server_ssl_ctx_lock_ — does not take priv->m
    priv->socket->priv->freeQuicServerSslCtx();
}

void QoreSocketObject::upgradeClientToSSL(ExceptionSink* xsink, int timeout_ms) {
    qore_socket_object_exec_upgrade_ssl(this, timeout_ms, false, xsink);
}

void QoreSocketObject::upgradeServerToSSL(ExceptionSink* xsink, int timeout_ms) {
    qore_socket_object_exec_upgrade_ssl(this, timeout_ms, true, xsink);
}

void QoreSocketObject::setEventQueue(ExceptionSink* xsink, Queue* q, QoreValue arg, bool with_data) {
    AutoLocker al(priv->m);
    qore_socket_ops(priv->socket).setEventQueue(xsink, q, arg, with_data);
}

void QoreSocketObject::setEventQueue(Queue* cbq, ExceptionSink* xsink) {
    AutoLocker al(priv->m);
    qore_socket_ops(priv->socket).setEventQueue(xsink, cbq, QoreValue(), false);
}

int QoreSocketObject::setNoDelay(int nodelay) {
    ExceptionSink xsink;
    int rc = qore_socket_object_exec_setup(this, new SocketSetupPollOperation(&xsink, this,
        SocketSetupPollOperation::ConfigAction::SetNoDelay, nodelay), "setNoDelay", "done", &xsink);
    if (xsink) {
        xsink.clear();
        return -1;
    }
    return rc;
}

int QoreSocketObject::getNoDelay() {
    ExceptionSink xsink;
    int rc = qore_socket_object_exec_setup(this, new SocketSetupPollOperation(&xsink, this,
        SocketSetupPollOperation::ConfigAction::GetNoDelay), "getNoDelay", "done", &xsink);
    if (xsink) {
        xsink.clear();
        return -1;
    }
    return rc;
}

int QoreSocketObject::setUserTimeout(int ms) {
    ExceptionSink xsink;
    int rc = qore_socket_object_exec_setup(this, new SocketSetupPollOperation(&xsink, this,
        SocketSetupPollOperation::ConfigAction::SetUserTimeout, ms), "setUserTimeout", "done", &xsink);
    if (xsink) {
        xsink.clear();
        return -1;
    }
    return rc;
}

int QoreSocketObject::getUserTimeout() {
    ExceptionSink xsink;
    int rc = qore_socket_object_exec_setup(this, new SocketSetupPollOperation(&xsink, this,
        SocketSetupPollOperation::ConfigAction::GetUserTimeout), "getUserTimeout", "done", &xsink);
    if (xsink) {
        xsink.clear();
        return -1;
    }
    return rc;
}

QoreHashNode* QoreSocketObject::getPeerInfo(ExceptionSink* xsink, bool host_lookup) const {
    return qore_socket_object_exec_address_info(const_cast<QoreSocketObject*>(this),
        QoreSocketObjectAddressInfoPollOperation::Action::Peer, host_lookup, "getPeerInfo",
        "SOCKET-GETPEERINFO-ERROR", xsink);
}

QoreHashNode* QoreSocketObject::getSocketInfo(ExceptionSink* xsink, bool host_lookup) const {
    return qore_socket_object_exec_address_info(const_cast<QoreSocketObject*>(this),
        QoreSocketObjectAddressInfoPollOperation::Action::Socket, host_lookup, "getSocketInfo",
        "SOCKET-GETSOCKETINFO-ERROR", xsink);
}

void QoreSocketObject::clearWarningQueue(ExceptionSink* xsink) {
    AutoLocker al(priv->m);
    priv->socket->clearWarningQueue(xsink);
}

void QoreSocketObject::setWarningQueue(ExceptionSink* xsink, int64 warning_ms, int64 warning_bs, Queue* wq,
        QoreValue arg, int64 min_ms) {
    AutoLocker al(priv->m);
    priv->socket->setWarningQueue(xsink, warning_ms, warning_bs, wq, arg, min_ms);
}

QoreHashNode* QoreSocketObject::getUsageInfo() const {
    AutoLocker al(priv->m);
    return priv->socket->getUsageInfo();
}

void QoreSocketObject::clearStats() {
    AutoLocker al(priv->m);
    priv->socket->clearStats();
}

bool QoreSocketObject::pendingHttpChunkedBody() const {
    AutoLocker al(priv->m);
    return priv->socket->pendingHttpChunkedBody();
}

void QoreSocketObject::setSslVerifyMode(int mode) {
    ExceptionSink xsink;
    // the caller cannot see that the setting was not made (see QoreSocket::setSslVerifyMode())
    QoreCancelDeferralHelper cdh;
    qore_socket_object_private(this).setSslVerifyMode(mode, &xsink);
    if (xsink) {
        xsink.clear();
    }
}

void qore_socket_object_private::setSslVerifyMode(int mode, ExceptionSink* xsink) {
    if (qore_on_async_io_thread() || qore_in_async_io_continue_poll_worker()) {
        AutoLocker al(priv->m);
        if (!priv->checkValid(xsink)) {
            qore_socket_private::get(*priv->socket)->setSslVerifyMode(mode, xsink);
        }
        return;
    }

    qore_socket_object_exec_setup(so, new SocketSetupPollOperation(xsink, so,
        SocketSetupPollOperation::ConfigAction::SetSslVerifyMode, mode), "setSslVerifyMode", "done", xsink);
}

int QoreSocketObject::getSslVerifyMode() const {
    ExceptionSink xsink;
    // the caller cannot see that the setting was not read (see QoreSocket::setSslVerifyMode())
    QoreCancelDeferralHelper cdh;
    int rc = qore_socket_object_private(this).getSslVerifyMode(&xsink);
    if (xsink) {
        xsink.clear();
        return -1;
    }
    return rc;
}

int qore_socket_object_private::getSslVerifyMode(ExceptionSink* xsink) const {
    QoreSocketObject* s = const_cast<QoreSocketObject*>(so);
    return qore_socket_object_exec_setup(s, new SocketSetupPollOperation(xsink, s,
        SocketSetupPollOperation::ConfigAction::GetSslVerifyMode), "getSslVerifyMode", "done", xsink);
}

int qore_socket_object_private::setSslVerificationForAsyncPoll(const int* mode, std::optional<bool> accept_all,
        ExceptionSink* xsink) {
    AutoLocker al(priv->m);
    if (priv->checkValid(xsink)) {
        return -1;
    }
    qore_socket_private* sp = qore_socket_private::get(*priv->socket);
    // each has an error only with a TLS session, which is reported in the exception
    if ((mode && sp->setSslVerifyMode(*mode, xsink))
            || (accept_all && sp->acceptAllCertificates(*accept_all, xsink))) {
        assert(*xsink);
        return -1;
    }
    return 0;
}

int qore_socket_object_private::getSslVerifyModeSetting(ExceptionSink* xsink) {
    if (qore_on_async_io_thread() || qore_in_async_io_continue_poll_worker()) {
        AutoLocker al(priv->m);
        return qore_socket_private::get(*priv->socket)->getSslVerifyModeSetting();
    }

    return qore_socket_object_exec_setup(so, new SocketSetupPollOperation(xsink, so,
        SocketSetupPollOperation::ConfigAction::GetSslVerifyModeSetting), "getSslVerifyModeSetting", "done", xsink);
}

void QoreSocketObject::acceptAllCertificates(bool accept_all) {
    ExceptionSink xsink;
    QoreCancelDeferralHelper cdh;
    qore_socket_object_private(this).acceptAllCertificates(accept_all, &xsink);
    if (xsink) {
        xsink.clear();
    }
}

void qore_socket_object_private::acceptAllCertificates(bool accept_all, ExceptionSink* xsink) {
    if (qore_on_async_io_thread() || qore_in_async_io_continue_poll_worker()) {
        AutoLocker al(priv->m);
        if (!priv->checkValid(xsink)) {
            qore_socket_private::get(*priv->socket)->acceptAllCertificates(accept_all, xsink);
        }
        return;
    }

    qore_socket_object_exec_setup(so, new SocketSetupPollOperation(xsink, so,
        SocketSetupPollOperation::ConfigAction::SetAcceptAllCertificates, accept_all), "acceptAllCertificates",
        "done", xsink);
}

bool QoreSocketObject::getAcceptAllCertificates() const {
    ExceptionSink xsink;
    // see getSslVerifyMode()
    QoreCancelDeferralHelper cdh;
    bool rv = qore_socket_object_private(this).getAcceptAllCertificates(&xsink);
    if (xsink) {
        xsink.clear();
        return false;
    }
    return rv;
}

bool qore_socket_object_private::getAcceptAllCertificates(ExceptionSink* xsink) const {
    QoreSocketObject* s = const_cast<QoreSocketObject*>(so);
    int rc = qore_socket_object_exec_setup(s, new SocketSetupPollOperation(xsink, s,
        SocketSetupPollOperation::ConfigAction::GetAcceptAllCertificates), "getAcceptAllCertificates", "done", xsink);
    return !*xsink && rc > 0;
}

bool QoreSocketObject::captureRemoteCertificates(bool set) {
    ExceptionSink xsink;
    QoreCancelDeferralHelper cdh;
    int rc = qore_socket_object_exec_setup(this, new SocketSetupPollOperation(&xsink, this,
        SocketSetupPollOperation::ConfigAction::CaptureRemoteCertificates, set), "captureRemoteCertificates",
        "done", &xsink);
    if (xsink) {
        xsink.clear();
        return false;
    }
    return rc > 0;
}

QoreObject* QoreSocketObject::getRemoteCertificate() const {
    ExceptionSink xsink;
    QoreObject* rv = qore_socket_object_private(this).getRemoteCertificate(&xsink);
    if (xsink) {
        xsink.clear();
        return nullptr;
    }
    return rv;
}

QoreObject* qore_socket_object_private::getRemoteCertificate(ExceptionSink* xsink) const {
    if (qore_on_async_io_thread()) {
        AutoLocker al(priv->m);
        return priv->socket->getRemoteCertificate();
    }

    ValueHolder rv(qore_socket_object_exec_poll_output(const_cast<QoreSocketObject*>(so),
        new QoreSocketObjectTlsStatePollOperation(const_cast<QoreSocketObject*>(so),
            QoreSocketObjectTlsStatePollOperation::Action::GetRemoteCertificate),
        -1, "getRemoteCertificate", "tls-state", xsink), xsink);
    if (*xsink || rv->isNothing()) {
        return nullptr;
    }
    return rv->take<QoreObject>();
}

BinaryNode* qore_socket_object_private::getTlsExporter(QoreTlsExporterArgs&& args, ExceptionSink* xsink) {
    if (qore_on_async_io_thread()) {
        AutoLocker al(priv->m);
        qore_socket_private::SslRef ssl = qore_socket_private::get(*priv->socket)->getSsl();
        return ssl ? ssl->exportKeyingMaterial(args, "Socket::getTlsExporter", xsink)
            : qore_tls_export_keying_material(nullptr, args, "Socket::getTlsExporter", xsink);
    }

    ValueHolder rv(qore_socket_object_exec_poll_output(so,
        new QoreSocketObjectTlsStatePollOperation(so, std::move(args)), -1, "getTlsExporter", "tls-state", xsink),
        xsink);
    if (*xsink) {
        return nullptr;
    }
    if (rv->getType() != NT_BINARY) {
        // the operation was aborted, as the socket was closed
        xsink->raiseException("TLS-EXPORTER-ERROR", "Socket::getTlsExporter(): the socket has no TLS connection");
        return nullptr;
    }
    return rv.release().get<BinaryNode>();
}

BinaryNode* qore_socket_object_private::getQuicTlsExporter(int64_t session_id, QoreTlsExporterArgs&& args,
        ExceptionSink* xsink) {
    QoreSocketObjectQuicQueryPollOperation* op = new QoreSocketObjectQuicQueryPollOperation(so,
        QoreSocketObjectQuicQueryPollOperation::Action::TlsExporter, session_id);
    op->setExporterArgs(std::move(args));
    ValueHolder rv(qore_socket_object_exec_quic_query(so, op, "getQuicTlsExporter", xsink), xsink);
    if (*xsink) {
        return nullptr;
    }
    if (rv->getType() != NT_BINARY) {
        // the operation was aborted, as the socket was closed
        xsink->raiseException("TLS-EXPORTER-ERROR", "Socket::getQuicTlsExporter(): the QUIC session %lld has no "
            "TLS connection", static_cast<long long>(session_id));
        return nullptr;
    }
    return rv.release().get<BinaryNode>();
}

int64 QoreSocketObject::getConnectionId() const {
    AutoLocker al(priv->m);
    return priv->socket->getConnectionId();
}

void qore_socket_object_private::setMaxResponseBodySize(int64 size) {
    priv->socket->priv->max_response_body_size.store(size, std::memory_order_relaxed);
}

int64 qore_socket_object_private::getDataIdleUs() const {
    return priv->socket->priv->getDataIdleUs();
}

void qore_socket_object_private::setHttpAssumedEncoding(const QoreEncoding* enc) {
    priv->socket->priv->http_assumed_encoding.store(enc, std::memory_order_relaxed);
}

void qore_socket_object_private::setHttpDecodeBody(bool decode) {
    priv->socket->priv->http_decode_body.store(decode, std::memory_order_relaxed);
}

void QoreSocketObject::setMaxChunkedBodySize(int64 size) {
    // the limit is only read by the socket's operations, so setting the value it has changes nothing and needs no
    // round trip to the socket's I/O thread
    if (priv->socket->getMaxChunkedBodySize() == size) {
        return;
    }
    ExceptionSink xsink;
    qore_socket_object_exec_setup(this, new SocketSetupPollOperation(&xsink, this,
        SocketSetupPollOperation::ConfigAction::SetMaxChunkedBodySize, size), "setMaxChunkedBodySize",
        "done", &xsink);
    if (xsink) {
        xsink.clear();
    }
}

int64 QoreSocketObject::getMaxChunkedBodySize() const {
    AutoLocker al(priv->m);
    return priv->socket->getMaxChunkedBodySize();
}

void QoreSocketObject::setMaxHeaderSize(size_t size) {
    // an atomic value that is only read when a section is read: no lock and no round trip to the I/O thread
    priv->socket->setMaxHeaderSize(size);
}

size_t QoreSocketObject::getMaxHeaderSize() const {
    return priv->socket->getMaxHeaderSize();
}

void QoreSocketObject::setMaxLineSize(size_t size) {
    // an atomic value that is only read when a line is read: no lock and no round trip to the I/O thread
    priv->socket->setMaxLineSize(size);
}

size_t QoreSocketObject::getMaxLineSize() const {
    return priv->socket->getMaxLineSize();
}

void QoreSocketObject::setHttp2MaxRequestBodySize(int64 size) {
    // the limit of the socket's HTTP/2 session, if any, always has the effect of the socket's limit (see
    // qore_socket_private::max_http2_body_size), so setting the value the socket has changes nothing and needs no
    // round trip to the socket's I/O thread
    if (priv->socket->getHttp2MaxRequestBodySize() == size) {
        return;
    }
    ExceptionSink xsink;
    qore_socket_object_exec_setup(this, new SocketSetupPollOperation(&xsink, this,
        SocketSetupPollOperation::ConfigAction::SetHttp2MaxRequestBodySize, size), "setHttp2MaxRequestBodySize",
        "done", &xsink);
    if (xsink) {
        xsink.clear();
    }
}

int64 QoreSocketObject::getHttp2MaxRequestBodySize() const {
    AutoLocker al(priv->m);
    return priv->socket->getHttp2MaxRequestBodySize();
}

int QoreSocketObject::setNonBlock(ExceptionSink* xsink) {
    AutoLocker al(priv->m);
    return priv->setNonBlock(xsink);
}

int QoreSocketObject::setNonBlock(ExceptionSink* xsink, unsigned direction) {
    AutoLocker al(priv->m);
    return priv->setNonBlock(xsink, direction);
}

void QoreSocketObject::clearNonBlock() {
    AutoLocker al(priv->m);
    priv->clearNonBlock();
}

void QoreSocketObject::clearNonBlock(unsigned direction) {
    AutoLocker al(priv->m);
    priv->clearNonBlock(direction);
}

int qore_socket_object_wait_for_quic_settings(QoreSocketObject* s, int64 timeout_ms, ExceptionSink* xsink) {
    std::shared_ptr<QuicSession> session = qore_socket_object_get_first_quic_session(s);
    if (!session) {
        xsink->raiseException("HTTP3-ERROR", "no HTTP/3 session active");
        return -1;
    }
    if (session->isRemoteSettingsReceived()) {
        return 1;
    }
    // the I/O thread reads the SETTINGS, and a continuePoll() worker holds up the operation that it runs
    if (qore_on_async_io_thread() || qore_in_async_io_continue_poll_worker()) {
        xsink->raiseException("HTTP3-STATE-ERROR", "cannot wait for the server's HTTP/3 SETTINGS in the async I/O "
            "thread or in a continuePoll() worker, which read them");
        return -1;
    }
    switch (session->waitForRemoteSettings(timeout_ms, xsink)) {
        case QuicSession::SettingsWait::Received:
            return 1;
        case QuicSession::SettingsWait::Timeout:
            return 0;
        case QuicSession::SettingsWait::Interrupted:
            return -1;
        case QuicSession::SettingsWait::Closed:
            break;
    }
    session->raiseSettingsWaitCloseError(xsink);
    return -1;
}

bool QoreSocketObject::isQuic() const {
    AutoLocker al(priv->m);
    return priv->hasQuicSession();
}

void QoreSocketObject::shutdownAllQuicStreamReads() {
    // No priv->m here: shutdownStreamReads only touches per-session state
    // (streams_ map under each session's mtx_, plus the stream-data waiter
    // wake), and we deliberately don't want to serialize the broadcast
    // behind every other socket-method caller.  my_socket_priv::quic_sessions
    // is itself protected by its own quic_sessions_lock.
    priv->shutdownAllQuicStreamReads();
}

static int64_t qore_socket_object_submit_quic_request(QoreSocketObject* s, const char* method, const char* path,
        const QoreHashNode* headers, const void* body, size_t body_len, ExceptionSink* xsink,
        bool streaming, bool wake_controller, const char* owner_name) {
    // Fast path: see qore_socket_object_submit_http2_request for the full
    // rationale.  QuicSession::submitRequest* only enqueues protocol data; it
    // does not perform socket I/O, so it is safe in the async I/O execution
    // path and avoids nested synchronous Socket polling.
    bool on_io_thread = qore_on_async_io_thread();
    if (on_io_thread || qore_in_async_io_continue_poll_worker()) {
        std::shared_ptr<QuicSession> session = qore_socket_object_get_first_quic_session(s);
        if (!session) {
            xsink->raiseException("HTTP3-ERROR", "no HTTP/3 session active");
            return -1;
        }
        qore_http_header_pairs_t header_map;
        // a header value that cannot be converted to UTF-8 is refused before anything is sent
        if (qore_get_http_header_pairs(headers, header_map, xsink)) {
            return -1;
        }
        int64_t stream_id;
        if (streaming) {
            stream_id = session->submitRequestStreaming(method, path, header_map, xsink);
        } else {
            stream_id = session->submitRequest(method, path, header_map, body, body_len, xsink);
        }
        if (*xsink || stream_id < 0) {
            return stream_id;
        }
        if (wake_controller && !on_io_thread) {
            qore_socket_object_wake_async_controller(s, xsink);
            if (*xsink) {
                return -1;
            }
        }
        return stream_id;
    }

    return qore_socket_object_exec_quic_enqueue_int(s,
        new QoreSocketObjectQuicEnqueuePollOperation(s, method, path, headers, body, body_len, streaming,
            wake_controller),
        owner_name, xsink);
}

int64_t QoreSocketObject::submitQuicRequest(const char* method, const char* path,
        const QoreHashNode* headers, const void* body, size_t body_len, ExceptionSink* xsink) {
    return qore_socket_object_submit_quic_request(this, method, path, headers, body, body_len, xsink, false, true,
        "submitQuicRequest");
}

int64_t qore_socket_object_private::submitQuicRequestNoWake(const char* method, const char* path,
        const QoreHashNode* headers, const void* body, size_t body_len, ExceptionSink* xsink) {
    return qore_socket_object_submit_quic_request(so, method, path, headers, body, body_len, xsink, false, false,
        "submitQuicRequest");
}

int64_t QoreSocketObject::submitQuicRequestStreaming(const char* method, const char* path,
        const QoreHashNode* headers, ExceptionSink* xsink) {
    return qore_socket_object_submit_quic_request(this, method, path, headers, nullptr, 0, xsink, true, true,
        "submitQuicRequestStreaming");
}

int64_t qore_socket_object_private::submitQuicRequestStreamingNoWake(const char* method, const char* path,
        const QoreHashNode* headers, ExceptionSink* xsink) {
    return qore_socket_object_submit_quic_request(so, method, path, headers, nullptr, 0, xsink, true, false,
        "submitQuicRequestStreaming");
}

int QoreSocketObject::sendQuicClientStreamData(int64_t stream_id, const void* data,
        size_t len, bool end_stream, ExceptionSink* xsink) {
    return static_cast<int>(qore_socket_object_exec_quic_enqueue_int(this,
        new QoreSocketObjectQuicEnqueuePollOperation(this,
            QoreSocketObjectQuicEnqueuePollOperation::Action::ClientStreamData, 0, stream_id, data, len,
            end_stream),
        "sendQuicClientStreamData", xsink));
}

int qore_socket_object_private::sendQuicClientStreamDataForAsyncPoll(int64_t stream_id, const void* data,
        size_t len, bool end_stream, ExceptionSink* xsink) {
    // Like the HTTP/2 frame callback, so can run under the ChannelAction lock on the application thread
    // while installing the decoder. sendStreamData() only queues bytes under the session's mutex; it does
    // no socket I/O, and must not be replaced here with the synchronous controller facade.
    std::shared_ptr<QuicSession> session = qore_socket_object_get_first_quic_session(so);
    if (!session) {
        xsink->raiseException("QUIC-ERROR", "no active QUIC session on so socket");
        return -1;
    }
    int rv = session->sendStreamData(stream_id, data, len, end_stream, xsink);
    if (!*xsink && rv == 0 && !qore_on_async_io_thread()) {
        qore_socket_object_wake_async_controller(so, xsink);
    }
    return *xsink ? -1 : rv;
}

int qore_socket_object_private::sendQuicClientStreamControlFrameForAsyncPoll(int64_t stream_id, const void* data,
        size_t len, ExceptionSink* xsink) {
    // as sendQuicClientStreamDataForAsyncPoll(): only stages under the session's mutex and wakes the controller
    std::shared_ptr<QuicSession> session = qore_socket_object_get_first_quic_session(so);
    if (!session) {
        xsink->raiseException("QUIC-ERROR", "no active QUIC session on so socket");
        return -1;
    }
    int rv = session->sendStreamControlFrame(stream_id, data, len, xsink);
    if (!*xsink && rv == 0 && !qore_on_async_io_thread()) {
        qore_socket_object_wake_async_controller(so, xsink);
    }
    return *xsink ? -1 : rv;
}

void qore_socket_object_private::setQuicClientStreamStreamingDirect(int64_t stream_id) {
    std::shared_ptr<QuicSession> session = qore_socket_object_get_first_quic_session(so);
    if (session) {
#ifdef DEBUG
        // a test holds the thread here, so that the stream is marked during a pass of the I/O thread
        qore_dbg_http_hold(QoreDbgHttpHoldPoint::Http3MarkStreaming);
#endif
        session->setStreamStreaming(stream_id);
    }
}

void qore_socket_object_private::setQuicClientStreamHttpProgress(int64_t stream_id,
        std::shared_ptr<HttpClientProgress> progress) {
    std::shared_ptr<QuicSession> session = qore_socket_object_get_first_quic_session(so);
    if (session) {
        session->setStreamHttpProgress(stream_id, std::move(progress));
    }
}

int qore_socket_object_private::submitQuicClientTrailers(int64_t stream_id, const QoreHashNode* trailers,
        ExceptionSink* xsink) {
    return static_cast<int>(qore_socket_object_exec_quic_enqueue_int(so,
        new QoreSocketObjectQuicEnqueuePollOperation(so,
            QoreSocketObjectQuicEnqueuePollOperation::Action::Trailers, 0, stream_id, 0, trailers),
        "submitQuicClientTrailers", xsink));
}

bool QoreSocketObject::isQuicSessionClosed() const {
    // read directly, as by isQuicSessionClosedOrGone(), under the locks of the socket and the session: a query made on
    // the I/O thread is a wait, whose error (as when the thread is cancelled) is not a closed session (qore#9738)
    std::shared_ptr<QuicSession> session = qore_socket_object_get_first_quic_session(this);
    return !session || session->isClosed();
}

int QoreSocketObject::waitForQuicClientStreamDrain(int64_t stream_id, int timeout_ms,
        ExceptionSink* xsink) {
    SocketSyncPoll::assertNotOnIoThread("Socket", "waitForQuicClientStreamDrain", xsink);
    if (*xsink) {
        return -1;
    }

#ifdef DEBUG
    // tests close the connection while a send loop waits here (qore#8432)
    qore_dbg_http_hold(QoreDbgHttpHoldPoint::QuicClientDrainWait);
#endif
    std::string owner_name("waitForQuicClientStreamDrain:");
    owner_name += std::to_string(stream_id);
    return qore_socket_object_exec_stream_drain(this,
        new QoreSocketObjectStreamDrainPollOperation(this, stream_id), timeout_ms,
        owner_name.c_str(), xsink);
}

int qore_socket_object_h2_set_input_stream_send_bound(QoreSocketObject* s, int64_t min_rate, int64_t window_ms,
        int64_t stall_ms, ExceptionSink* xsink) {
    Http2SessionPtr h2;
    {
        my_socket_priv* priv = my_socket_priv::getPriv(*s);
        AutoLocker al(priv->m);
        qore_socket_private* sp = qore_socket_private::get(*priv->socket);
        h2 = sp->h2_session;
        // the session that the socket gets later takes the bounds (qore#7653); the first bounds set apply, as with a
        // session
        if (!h2 && !sp->h2_send_bound_set.load(std::memory_order_relaxed)) {
            sp->h2_send_bound_min_rate.store(min_rate, std::memory_order_relaxed);
            sp->h2_send_bound_window_ms.store(window_ms, std::memory_order_relaxed);
            sp->h2_send_bound_stall_ms.store(stall_ms, std::memory_order_relaxed);
            sp->h2_send_bound_set.store(true, std::memory_order_release);
        }
    }
    if (h2) {
        h2->setInputStreamSendBound(min_rate, window_ms, stall_ms);
    }
    return 0;
}

int qore_socket_object_h2_check_stream_send_rate(QoreSocketObject* s, int64_t stream_id, bool waiting,
        int64_t min_rate, int64_t window_ms, ExceptionSink* xsink) {
    Http2SessionPtr h2 = qore_socket_object_get_h2_session(s);
    if (!h2) {
        xsink->raiseException("HTTP2-ERROR", "no HTTP/2 session active");
        return -1;
    }
    bool verdict;
    bool rv = h2->checkStreamSendRate(static_cast<int32_t>(stream_id), waiting, min_rate, window_ms, verdict);
    // the other bodies that the verdict ended are reset by the I/O thread
    if (verdict) {
        qore_socket_object_wake_async_controller(s, xsink);
        if (*xsink) {
            return -1;
        }
    }
    return rv ? 1 : 0;
}

int64_t qore_socket_object_h2_send_rate_info(QoreSocketObject* s, bool check_interval, ExceptionSink* xsink) {
    Http2SessionPtr h2 = qore_socket_object_get_h2_session(s);
    if (!h2) {
        xsink->raiseException("HTTP2-ERROR", "no HTTP/2 session active");
        return -1;
    }
    return check_interval ? h2->getSendRateCheckIntervalMs() : h2->getSendMinRate();
}

int64_t qore_socket_object_quic_send_rate_info(QoreSocketObject* s, int64_t session_id, bool check_interval,
        ExceptionSink* xsink) {
    // the session's own lock serializes the read with the checks of the I/O thread
    std::shared_ptr<QuicSession> session = qore_socket_object_get_quic_session(s, session_id);
    if (!session) {
        xsink->raiseException("QUIC-SESSION-ERROR", "no QUIC session %lld", (long long)session_id);
        return -1;
    }
    return check_interval ? session->getSendRateCheckIntervalMs() : session->getSendMinRate();
}

int64_t qore_socket_object_h2_stream_taken(QoreSocketObject* s, int64_t stream_id, ExceptionSink* xsink) {
    Http2SessionPtr h2 = qore_socket_object_get_h2_session(s);
    if (!h2) {
        xsink->raiseException("HTTP2-ERROR", "no HTTP/2 session active");
        return -1;
    }
#ifdef DEBUG
    int64_t rv = h2->streamTakenBytes(static_cast<int32_t>(stream_id));
    // the hold of dbg_http2_hold_stream_reset() ends once the count of the stream, reset and its RST_STREAM held, has
    // been read: the I/O thread is woken to send the RST_STREAM (qore#7532)
    if (h2->dbgStreamResetHeld() && qore_dbg_h2_stream_reset_release(static_cast<int32_t>(stream_id))) {
        qore_socket_object_wake_async_controller(s, xsink);
    }
    return rv;
#else
    return h2->streamTakenBytes(static_cast<int32_t>(stream_id));
#endif
}

//! Checks a server's stream with the time of its last data (-1: no more data can come) and wakes the connection
static QoreValue qore_socket_object_check_stream_idle(QoreSocketObject* s, int64_t empty_time, int64_t last_data_us,
        int64_t since_us, int64_t idle_us, ExceptionSink* xsink) {
    HttpClientIdleCheck::Result rv = my_socket_priv::getPriv(*s)->idle_check.check(empty_time,
        std::max(since_us, last_data_us), idle_us, last_data_us >= 0);
    if (rv == HttpClientIdleCheck::Result::Unknown) {
        qore_socket_object_wake_async_controller(s, xsink);
    }
    return HttpClientIdleCheck::getValue(rv);
}

QoreValue qore_socket_object_h2_stream_idle(QoreSocketObject* s, int64_t stream_id, int64_t since_us,
        int64_t idle_us, ExceptionSink* xsink) {
    SocketSyncPoll::assertNotOnIoThread("Socket", "isHttp2StreamIdle", xsink);
    if (*xsink) {
        return QoreValue();
    }
    // read before the time of the last data (see HttpClientIdleCheck::check())
    int64_t empty_time = my_socket_priv::getPriv(*s)->idle_check.getEmptyUs();
    Http2SessionPtr h2 = qore_socket_object_get_h2_session(s);
    return qore_socket_object_check_stream_idle(s, empty_time,
        h2 ? h2->streamLastDataUs(static_cast<int32_t>(stream_id)) : -1, since_us, idle_us, xsink);
}

QoreValue qore_socket_object_quic_stream_idle(QoreSocketObject* s, int64_t session_id, int64_t stream_id,
        int64_t since_us, int64_t idle_us, ExceptionSink* xsink) {
    SocketSyncPoll::assertNotOnIoThread("Socket", "isQuicStreamIdle", xsink);
    if (*xsink) {
        return QoreValue();
    }
    // read before the time of the last data (see HttpClientIdleCheck::check())
    int64_t empty_time = my_socket_priv::getPriv(*s)->idle_check.getEmptyUs();
    std::shared_ptr<QuicSession> session = qore_socket_object_get_quic_session(s, session_id);
    return qore_socket_object_check_stream_idle(s, empty_time,
        session ? session->getStreamWebSocketLastDataUs(stream_id) : -1, since_us, idle_us, xsink);
}

int64_t qore_socket_object_h2_stream_buffered(QoreSocketObject* s, int64_t stream_id, ExceptionSink* xsink) {
    Http2SessionPtr h2 = qore_socket_object_get_h2_session(s);
    if (!h2) {
        xsink->raiseException("HTTP2-ERROR", "no HTTP/2 session active");
        return -1;
    }
    return h2->streamBufferedBytes(static_cast<int32_t>(stream_id));
}

int64_t qore_socket_object_quic_client_stream_acked(QoreSocketObject* s, int64_t stream_id, ExceptionSink* xsink) {
    ValueHolder rv(qore_socket_object_exec_quic_query(s,
        new QoreSocketObjectQuicQueryPollOperation(s,
            QoreSocketObjectQuicQueryPollOperation::Action::FirstSessionStreamAcked, 0, stream_id),
        "getQuicClientStreamAckedBytes", xsink), xsink);
    if (*xsink) {
        return -1;
    }
    return rv->getAsBigInt();
}

int qore_socket_object_quic_set_input_stream_send_bound(QoreSocketObject* s, int64_t session_id, int64_t min_rate,
        int64_t window_ms, int64_t stall_ms, ExceptionSink* xsink) {
    QoreSocketObjectQuicQueryPollOperation* op = new QoreSocketObjectQuicQueryPollOperation(s,
        QoreSocketObjectQuicQueryPollOperation::Action::SetInputStreamSendBound, session_id, 0);
    op->setSendBound(min_rate, window_ms, stall_ms);
    ValueHolder rv(qore_socket_object_exec_quic_query(s, op, "setQuicInputStreamSendBound", xsink), xsink);
    if (*xsink) {
        return -1;
    }
    if (!rv->getAsBool()) {
        xsink->raiseException("QUIC-SESSION-ERROR", "no QUIC session %lld", (long long)session_id);
        return -1;
    }
    return 0;
}

int qore_socket_object_quic_check_stream_send_rate(QoreSocketObject* s, int64_t session_id, int64_t stream_id,
        bool waiting, int64_t min_rate, int64_t window_ms, ExceptionSink* xsink) {
    QoreSocketObjectQuicQueryPollOperation* op = new QoreSocketObjectQuicQueryPollOperation(s,
        QoreSocketObjectQuicQueryPollOperation::Action::CheckStreamSendRate, session_id, stream_id);
    op->setSendRateCheck(waiting, min_rate, window_ms);
    ValueHolder rv(qore_socket_object_exec_quic_query(s, op, "checkQuicStreamSendRate", xsink), xsink);
    if (*xsink) {
        return -1;
    }
    int64_t result = rv->getAsBigInt();
    if (result < 0) {
        xsink->raiseException("QUIC-SESSION-ERROR", "no QUIC session %lld", (long long)session_id);
        return -1;
    }
    // the other bodies that the verdict ended are cancelled; the I/O thread sends their frames
    if (result & 2) {
        qore_socket_object_wake_async_controller(s, xsink);
        if (*xsink) {
            return -1;
        }
    }
    return (result & 1) ? 1 : 0;
}

int64_t qore_socket_object_quic_stream_acked(QoreSocketObject* s, int64_t session_id, int64_t stream_id,
        ExceptionSink* xsink) {
    ValueHolder rv(qore_socket_object_exec_quic_query(s,
        new QoreSocketObjectQuicQueryPollOperation(s,
            QoreSocketObjectQuicQueryPollOperation::Action::StreamAcked, session_id, stream_id),
        "getQuicStreamAckedBytes", xsink), xsink);
    if (*xsink) {
        return -1;
    }
    return rv->getAsBigInt();
}

int64_t qore_socket_object_quic_stream_buffered(QoreSocketObject* s, int64_t session_id, int64_t stream_id,
        ExceptionSink* xsink) {
    ValueHolder rv(qore_socket_object_exec_quic_query(s,
        new QoreSocketObjectQuicQueryPollOperation(s,
            QoreSocketObjectQuicQueryPollOperation::Action::StreamBuffered, session_id, stream_id),
        "getQuicStreamBufferedBytes", xsink), xsink);
    if (*xsink) {
        return -1;
    }
    return rv->getAsBigInt();
}

int qore_socket_object_wait_stream_flushed(QoreSocketObject* s, bool http2, int64_t stream_id, int timeout_ms,
        ExceptionSink* xsink) {
    const char* method = http2 ? "waitForHttp2StreamFlushed" : "waitForQuicClientStreamFlushed";
    SocketSyncPoll::assertNotOnIoThread("Socket", method, xsink);
    if (*xsink) {
        return -1;
    }
    std::string owner_name(method);
    owner_name += ":";
    owner_name += std::to_string(stream_id);
    QoreSocketObjectStreamDrainPollOperation* op = http2
        ? new QoreSocketObjectStreamDrainPollOperation(s, static_cast<int32_t>(stream_id), true)
        : new QoreSocketObjectStreamDrainPollOperation(s, stream_id);
    op->setFlush();
    return qore_socket_object_exec_stream_drain(s, op, timeout_ms, owner_name.c_str(), xsink);
}

int qore_socket_object_private::setHttp2StreamSendLimit(int32_t stream_id, int64_t limit, ExceptionSink* xsink) {
    // the session's own lock serializes the limit with the sends and the I/O thread, so so needs no controller
    // round trip
    Http2SessionPtr h2 = qore_socket_object_get_h2_session(so);
    if (!h2) {
        xsink->raiseException("HTTP2-ERROR", "no HTTP/2 session active");
        return -1;
    }
    return h2->setStreamSendLimit(stream_id, limit, xsink);
}

int qore_socket_object_private::setQuicStreamSendLimit(int64_t session_id, int64_t stream_id, int64_t limit,
        ExceptionSink* xsink) {
    // the session's own lock serializes the limit with the sends and the I/O thread
    std::shared_ptr<QuicSession> session = qore_socket_object_get_quic_session(so, session_id);
    if (!session) {
        xsink->raiseException("QUIC-ERROR", "no QUIC session with ID %lld is active", (long long)session_id);
        return -1;
    }
    return session->setStreamSendLimit(stream_id, limit, xsink);
}

//! Installs the consume hook on a client streaming action; returns false if the action takes none
bool qore_http_action_set_consume_hook(AbstractAsyncAction* action,
        const std::shared_ptr<QoreConsumeHook>& hook) {
    // a WebSocket frame state installed on the ChannelAction later (installFrameState()) takes over its hook
    if (ChannelAction* a = dynamic_cast<ChannelAction*>(action)) {
        a->setConsumeHook(hook);
        return true;
    }
    if (StreamingHeadersPromiseNotifierAction* a = dynamic_cast<StreamingHeadersPromiseNotifierAction*>(action)) {
        a->setConsumeHook(hook);
        return true;
    }
    // startSseStreaming(): the events are taken from the action's Queue
    if (SseAction* a = dynamic_cast<SseAction*>(action)) {
        return a->setConsumeHook(hook);
    }
    // the AWS binary event stream (qore#7247): installed in a ChannelAction, which takes the hook above; an action of
    // its own takes it as SseAction does
    if (EventStreamAction* a = dynamic_cast<EventStreamAction*>(action)) {
        return a->setConsumeHook(hook);
    }
    return false;
}

void qore_socket_object_private::installHttp2StreamConsumeHook(int32_t stream_id, AbstractAsyncAction* action) {
    Http2SessionPtr h2 = qore_socket_object_get_h2_session(so);
    if (!h2) {
        return;
    }
    std::shared_ptr<QoreConsumeHook> hook = std::make_shared<HttpStreamConsumeHook<Http2Session, int32_t>>(h2,
        stream_id, so->getIoIdentityHash());
    // the hook reports everything that the action delivers before the stream's credit is deferred
    if (qore_http_action_set_consume_hook(action, hook)) {
        h2->setStreamCreditOnConsume(stream_id);
    }
}

void qore_socket_object_private::setHttp2StreamCreditOnConsume(int32_t stream_id) {
    Http2SessionPtr h2 = qore_socket_object_get_h2_session(so);
    if (h2) {
        h2->setStreamCreditOnConsume(stream_id);
    }
}

bool qore_socket_object_private::failHttp2Stream(int32_t stream_id, const char* err, const char* desc) {
    Http2SessionPtr h2 = qore_socket_object_get_h2_session(so);
    return h2 ? h2->failStream(stream_id, err, desc) : false;
}

void qore_socket_object_private::installQuicStreamConsumeHook(int64_t session_id, int64_t stream_id,
        AbstractAsyncAction* action) {
    std::shared_ptr<QuicSession> session = qore_socket_object_get_quic_session(so, session_id);
    if (!session) {
        return;
    }
    std::shared_ptr<QoreConsumeHook> hook = std::make_shared<HttpStreamConsumeHook<QuicSession, int64_t>>(session,
        stream_id, so->getIoIdentityHash());
    if (qore_http_action_set_consume_hook(action, hook)) {
        session->setStreamCreditOnConsume(stream_id);
    }
}

static int qore_cancel_quic_stream(QoreSocketObject* so, int64_t session_id, int64_t stream_id, bool refuse,
        bool need_session, ExceptionSink* xsink) {
    // a thread that runs continuePoll() for the controller must not wait for it either; the session's own lock
    // serializes the cancel with the I/O thread, which sends it (as QoreSocketObject::cancelHttp2Stream(); qore#9723)
    if (SocketSyncPoll::onIoExecutionPath()) {
        std::shared_ptr<QuicSession> session = qore_socket_object_get_quic_session(so, session_id);
        if (!session) {
            if (!need_session) {
                return 0;
            }
            qore_socket_object_raise_no_quic_session(session_id, xsink);
            return -1;
        }
        const int rv = session->cancelStream(stream_id,
            refuse ? NGHTTP3_H3_REQUEST_REJECTED : NGHTTP3_H3_REQUEST_CANCELLED, xsink);
        // also if the stream was gone already or the cancel failed, and before the I/O thread is woken, which removes a
        // closed session that no handler uses (qore#9740)
        session->noteHandlerDone(stream_id);
        if (rv) {
            return -1;
        }
        qore_socket_object_wake_async_controller(so, xsink);
        return *xsink ? -1 : 0;
    }

    return static_cast<int>(qore_socket_object_exec_quic_enqueue_int(so,
        new QoreSocketObjectQuicEnqueuePollOperation(so,
            refuse ? QoreSocketObjectQuicEnqueuePollOperation::Action::Refuse
                : QoreSocketObjectQuicEnqueuePollOperation::Action::Cancel, session_id, stream_id),
        "cancelQuicStream", xsink));
}

void QoreSocketObject::cancelQuicStream(int64_t session_id, int64_t stream_id, ExceptionSink* xsink) {
    // cancelQuicStreamAsync() takes a session that is gone as success; this call raises the documented exception in
    // every thread
    qore_cancel_quic_stream(this, session_id, stream_id, false, true, xsink);
}

int qore_socket_object_private::cancelQuicStreamAsync(int64_t session_id, int64_t stream_id, ExceptionSink* xsink) {
    return qore_cancel_quic_stream(so, session_id, stream_id, false, false, xsink);
}

int qore_socket_object_private::refuseQuicStreamAsync(int64_t session_id, int64_t stream_id, ExceptionSink* xsink) {
    return qore_cancel_quic_stream(so, session_id, stream_id, true, false, xsink);
}

void QoreSocketObject::cancelQuicStreamRead(int64_t session_id, int64_t stream_id, ExceptionSink* xsink) {
    // Resolve the session under the socket lock; missing session is a no-op
    // (idempotency for racing callers — e.g. service stop arriving after the
    // stream completed naturally).
    std::shared_ptr<QuicSession> session = qore_socket_object_get_quic_session(this, session_id);
    if (!session) {
        return;
    }
    // shutdownStreamRead() is cross-thread safe: the per-stream flag write is
    // mutex-protected and the wake-up broadcast is delivered through the
    // standard async-I/O notifier path that any qore_on_async_io_thread()
    // poll-op observes.  No need to route through the async controller cmdq.
    session->shutdownStreamRead(stream_id);
    (void)xsink;
}

int QoreSocketObject::submitQuicResponse(int64_t session_id, int64_t stream_id, int status_code,
        const QoreHashNode* headers, const void* body, size_t body_len, ExceptionSink* xsink) {
    return static_cast<int>(qore_socket_object_exec_quic_enqueue_int(this,
        new QoreSocketObjectQuicEnqueuePollOperation(this,
            QoreSocketObjectQuicEnqueuePollOperation::Action::Response, session_id, stream_id, status_code,
            headers, body, body_len),
        "submitQuicResponse", xsink));
}

int64_t QoreSocketObject::getFirstQuicSessionId(ExceptionSink* xsink) const {
    ExceptionSink tmp_xsink;
    ExceptionSink* sink = xsink ? xsink : &tmp_xsink;
    ValueHolder rv(qore_socket_object_exec_quic_query(const_cast<QoreSocketObject*>(this),
        new QoreSocketObjectQuicQueryPollOperation(const_cast<QoreSocketObject*>(this),
            QoreSocketObjectQuicQueryPollOperation::Action::FirstSessionId),
        "getFirstQuicSessionId", sink), sink);
    if (*sink) {
        if (!xsink) {
            tmp_xsink.clear();
        }
        return 0;
    }
    return rv->getAsBigInt();
}

//! Submits the notice of a shutdown or the final GOAWAY of a session
static void qore_submit_quic_shutdown(QoreSocketObject* so, int64_t session_id, bool notice, const char* name,
        ExceptionSink* xsink) {
    // the step of an operation, such as the end of a server's drain, cannot wait for the controller; the session's own
    // lock serializes the call with the I/O thread, which sends the frame (as qore_cancel_quic_stream())
    if (SocketSyncPoll::onIoExecutionPath()) {
        std::shared_ptr<QuicSession> session = qore_socket_object_get_quic_session(so, session_id);
        if (!session) {
            xsink->raiseException("QUIC-SESSION-ERROR", "session %lld not found", (long long)session_id);
            return;
        }
        if (!(notice ? session->submitShutdownNotice(xsink) : session->submitShutdown(xsink))) {
            qore_socket_object_wake_async_controller(so, xsink);
        }
        return;
    }

    qore_socket_object_exec_quic_enqueue_int(so,
        new QoreSocketObjectQuicEnqueuePollOperation(so,
            notice ? QoreSocketObjectQuicEnqueuePollOperation::Action::ShutdownNotice
                : QoreSocketObjectQuicEnqueuePollOperation::Action::Shutdown, session_id), name, xsink);
}

void QoreSocketObject::submitQuicShutdownNotice(int64_t session_id, ExceptionSink* xsink) {
    qore_submit_quic_shutdown(this, session_id, true, "submitQuicShutdownNotice", xsink);
}

void QoreSocketObject::submitQuicShutdown(int64_t session_id, ExceptionSink* xsink) {
    qore_submit_quic_shutdown(this, session_id, false, "submitQuicShutdown", xsink);
}

QoreHashNode* QoreSocketObject::getQuicSessionGoawayState(int64_t session_id, ExceptionSink* xsink) {
    ValueHolder h(qore_socket_object_exec_quic_query(this,
        new QoreSocketObjectQuicQueryPollOperation(this,
            QoreSocketObjectQuicQueryPollOperation::Action::GoawayState, session_id),
        "getQuicSessionGoawayState", xsink), xsink);
    if (*xsink) {
        return nullptr;
    }
    return h->getType() == NT_HASH ? h.releaseAs<QoreHashNode>() : nullptr;
}

bool QoreSocketObject::isQuicGoawayReceived(int64_t session_id, ExceptionSink* xsink) {
    ValueHolder rv(qore_socket_object_exec_quic_query(this,
        new QoreSocketObjectQuicQueryPollOperation(this,
            QoreSocketObjectQuicQueryPollOperation::Action::GoawayReceived, session_id),
        "isQuicGoawayReceived", xsink), xsink);
    if (*xsink) {
        return false;
    }
    return rv->getAsBool();
}

BinaryNode* qore_socket_object_private::getPeerCertificateDer(ExceptionSink* xsink) const {
    if (qore_on_async_io_thread()) {
        AutoLocker al(priv->m);
        return qore_socket_get_peer_cert_der(qore_socket_private::get(*priv->socket)->getSsl());
    }

    ValueHolder rv(qore_socket_object_exec_poll_output(const_cast<QoreSocketObject*>(so),
        new QoreSocketObjectTlsStatePollOperation(const_cast<QoreSocketObject*>(so),
            QoreSocketObjectTlsStatePollOperation::Action::GetPeerCertificate),
        -1, "getRemoteCertificate", "tls-state", xsink), xsink);
    return *xsink || rv->getType() != NT_BINARY ? nullptr : rv->take<BinaryNode>();
}

BinaryNode* qore_socket_object_private::getQuicPeerCertificateDer(int64_t session_id, ExceptionSink* xsink) {
    ValueHolder rv(qore_socket_object_exec_quic_query(so,
        new QoreSocketObjectQuicQueryPollOperation(so,
            QoreSocketObjectQuicQueryPollOperation::Action::PeerCertificateDer, session_id),
        "getRemoteCertificate", xsink), xsink);
    return *xsink || rv->getType() != NT_BINARY ? nullptr : rv->take<BinaryNode>();
}

long qore_socket_object_private::verifyQuicPeerCertificate(int64_t session_id, ExceptionSink* xsink) {
    ValueHolder rv(qore_socket_object_exec_quic_query(so,
        new QoreSocketObjectQuicQueryPollOperation(so,
            QoreSocketObjectQuicQueryPollOperation::Action::VerifyPeerCertificate, session_id),
        "verifyPeerCertificate", xsink), xsink);
    return *xsink ? -1 : static_cast<long>(rv->getAsBigInt());
}

QoreObject* QoreSocketObject::getQuicPeerCertificate(int64_t session_id, ExceptionSink* xsink) {
    ValueHolder cert(qore_socket_object_exec_quic_query(this,
        new QoreSocketObjectQuicQueryPollOperation(this,
            QoreSocketObjectQuicQueryPollOperation::Action::PeerCertificate, session_id),
        "getQuicPeerCertificate", xsink), xsink);
    if (*xsink || cert->isNothing()) {
        return nullptr;
    }
    return cert->getType() == NT_OBJECT ? cert.releaseAs<QoreObject>() : nullptr;
}

QoreStringNode* QoreSocketObject::getQuicSSLCipherName(int64_t session_id, ExceptionSink* xsink) {
    ValueHolder str(qore_socket_object_exec_quic_query(this,
        new QoreSocketObjectQuicQueryPollOperation(this,
            QoreSocketObjectQuicQueryPollOperation::Action::CipherName, session_id),
        "getQuicSSLCipherName", xsink), xsink);
    if (*xsink || str->isNothing()) {
        return nullptr;
    }
    // a NT_STRING value may be an inline (SSO) short string; materialize a referenced node safely
    return str->getType() == NT_STRING ? QoreStringNodeValueHelper(*str).getReferencedValue() : nullptr;
}

QoreStringNode* QoreSocketObject::getQuicSSLCipherVersion(int64_t session_id, ExceptionSink* xsink) {
    ValueHolder str(qore_socket_object_exec_quic_query(this,
        new QoreSocketObjectQuicQueryPollOperation(this,
            QoreSocketObjectQuicQueryPollOperation::Action::CipherVersion, session_id),
        "getQuicSSLCipherVersion", xsink), xsink);
    if (*xsink || str->isNothing()) {
        return nullptr;
    }
    // a NT_STRING value may be an inline (SSO) short string; materialize a referenced node safely
    return str->getType() == NT_STRING ? QoreStringNodeValueHelper(*str).getReferencedValue() : nullptr;
}

int QoreSocketObject::submitQuicResponseStreaming(int64_t session_id, int64_t stream_id,
        int status_code, const QoreHashNode* headers, ExceptionSink* xsink) {
    return static_cast<int>(qore_socket_object_exec_quic_enqueue_int(this,
        new QoreSocketObjectQuicEnqueuePollOperation(this,
            QoreSocketObjectQuicEnqueuePollOperation::Action::ResponseStreaming, session_id, stream_id,
            status_code, headers),
        "submitQuicResponseStreaming", xsink));
}

int QoreSocketObject::submitQuicStreamData(int64_t session_id, int64_t stream_id,
        const void* data, size_t len, bool end_stream, ExceptionSink* xsink) {
    return static_cast<int>(qore_socket_object_exec_quic_enqueue_int(this,
        new QoreSocketObjectQuicEnqueuePollOperation(this,
            QoreSocketObjectQuicEnqueuePollOperation::Action::StreamData, session_id, stream_id, data, len,
            end_stream),
        "submitQuicStreamData", xsink));
}

int qore_socket_object_private::submitQuicStreamWebSocketClose(int64_t session_id, int64_t stream_id, const void* data,
        size_t len, bool end_stream, ExceptionSink* xsink) {
    return static_cast<int>(qore_socket_object_exec_quic_enqueue_int(so,
        new QoreSocketObjectQuicEnqueuePollOperation(so,
            QoreSocketObjectQuicEnqueuePollOperation::Action::StreamData, session_id, stream_id, data, len,
            end_stream, true),
        "submitQuicStreamWebSocketClose", xsink));
}

void QoreSocketObject::setQuicStreamInputStream(int64_t session_id, int64_t stream_id,
        InputStream* body, ExceptionSink* xsink) {
    SimpleRefHolder<InputStream> body_holder(body);

    if (!body->isIoThreadSafe()) {
        xsink->raiseException("QUIC-ERROR", "InputStream is not I/O thread safe");
        return;
    }

    body->unassignThread(xsink);
    if (*xsink) {
        return;
    }

    qore_socket_object_exec_quic_enqueue_int(this,
        new QoreSocketObjectQuicEnqueuePollOperation(this, session_id, stream_id, body_holder.release(), false),
        "setQuicStreamInputStream", xsink);
}

int QoreSocketObject::submitQuicStreamingResponseWithStream(int64_t session_id, int64_t stream_id,
        int status_code, const QoreHashNode* headers, InputStream* body, ExceptionSink* xsink) {
    if (!body->isIoThreadSafe()) {
        return 1;
    }

    body->unassignThread(xsink);
    if (*xsink) {
        return -1;
    }

    return static_cast<int>(qore_socket_object_exec_quic_enqueue_int(this,
        new QoreSocketObjectQuicEnqueuePollOperation(this, session_id, stream_id, status_code, headers, body,
            true),
        "submitQuicStreamingResponseWithStream", xsink));
}

int QoreSocketObject::waitForQuicStreamDrain(int64_t session_id, int64_t stream_id,
        int timeout_ms, ExceptionSink* xsink) {
    SocketSyncPoll::assertNotOnIoThread("Socket", "waitForQuicStreamDrain", xsink);
    if (*xsink) {
        return -1;
    }
    std::string owner_name("waitForQuicStreamDrain:");
    owner_name += std::to_string(session_id);
    owner_name += ':';
    owner_name += std::to_string(stream_id);
    return qore_socket_object_exec_stream_drain(this,
        new QoreSocketObjectStreamDrainPollOperation(this, session_id, stream_id), timeout_ms,
        owner_name.c_str(), xsink);
}

int QoreSocketObject::flushQuicPendingData(int64_t session_id, ExceptionSink* xsink) {
    SocketSyncPoll::assertNotOnIoThread("Socket", "flushQuicPendingData", xsink);
    if (*xsink) {
        return -1;
    }
    return qore_socket_object_exec_quic_flush(this, session_id, "flushQuicPendingData", xsink);
}

int QoreSocketObject::submitQuicConnectResponse(int64_t session_id, int64_t stream_id,
        int status_code, const QoreHashNode* headers, ExceptionSink* xsink) {
    return static_cast<int>(qore_socket_object_exec_quic_enqueue_int(this,
        new QoreSocketObjectQuicEnqueuePollOperation(this,
            QoreSocketObjectQuicEnqueuePollOperation::Action::ConnectResponse, session_id, stream_id,
            status_code, headers),
        "submitQuicConnectResponse", xsink));
}

QoreValue QoreSocketObject::readQuicConnectStreamData(int64_t session_id, int64_t stream_id,
        ExceptionSink* xsink) {
    return qore_socket_object_exec_quic_connect_stream_data(this,
        new QoreSocketObjectQuicConnectStreamDataPollOperation(this, session_id, stream_id),
        session_id, stream_id, xsink);
}

void QoreSocketObject::registerQuicConnectStreamQueue(int64_t session_id, int64_t stream_id,
        Queue* queue, ExceptionSink* xsink) {
    qore_socket_object_exec_quic_enqueue_int(this,
        new QoreSocketObjectQuicEnqueuePollOperation(this,
            QoreSocketObjectQuicEnqueuePollOperation::Action::RegisterConnectQueue, session_id, stream_id, queue),
        "registerQuicConnectStreamQueue", xsink);
}

void QoreSocketObject::deregisterQuicConnectStreamQueue(int64_t session_id, int64_t stream_id,
        ExceptionSink* xsink) {
    qore_socket_object_exec_quic_enqueue_int(this,
        new QoreSocketObjectQuicEnqueuePollOperation(this,
            QoreSocketObjectQuicEnqueuePollOperation::Action::DeregisterConnectQueue, session_id, stream_id),
        "deregisterQuicConnectStreamQueue", xsink);
}

void QoreSocketObject::registerQuicConnectStreamFrameState(int64_t session_id, int64_t stream_id,
        Queue* msg_queue, ExceptionSink* xsink) {
    qore_socket_object_exec_quic_enqueue_int(this,
        new QoreSocketObjectQuicEnqueuePollOperation(this,
            QoreSocketObjectQuicEnqueuePollOperation::Action::RegisterConnectFrameState, session_id, stream_id,
            msg_queue),
        "registerQuicConnectStreamFrameState", xsink);
}

void QoreSocketObject::deregisterQuicConnectStreamFrameState(int64_t session_id, int64_t stream_id,
        ExceptionSink* xsink) {
    qore_socket_object_exec_quic_enqueue_int(this,
        new QoreSocketObjectQuicEnqueuePollOperation(this,
            QoreSocketObjectQuicEnqueuePollOperation::Action::DeregisterConnectFrameState, session_id, stream_id),
        "deregisterQuicConnectStreamFrameState", xsink);
}

BinaryNode* QoreSocketObject::readQuicStreamDataBlock(int64_t session_id, int64_t stream_id,
        int timeout_ms, ExceptionSink* xsink) {
    return qore_socket_object_exec_quic_stream_data(this,
        new QoreSocketObjectQuicStreamDataPollOperation(this, session_id, stream_id), timeout_ms,
        session_id, stream_id, xsink);
}

bool QoreSocketObject::isQuicStreamComplete(int64_t session_id, int64_t stream_id) const {
    // read directly, as by isQuicSessionClosed() (qore#9738)
    std::shared_ptr<QuicSession> session = qore_socket_object_get_quic_session(this, session_id);
    return !session || session->isStreamComplete(stream_id);
}

QoreHashNode* qore_socket_object_private::getQuicStreamTrailers(int64_t session_id, int64_t stream_id,
        ExceptionSink* xsink) const {
    ValueHolder rv(qore_socket_object_exec_quic_query(const_cast<QoreSocketObject*>(so),
        new QoreSocketObjectQuicQueryPollOperation(const_cast<QoreSocketObject*>(so),
            QoreSocketObjectQuicQueryPollOperation::Action::StreamTrailers, session_id, stream_id),
        "getQuicStreamTrailers", xsink), xsink);
    if (*xsink || rv->getType() != NT_HASH) {
        return nullptr;
    }
    return rv.releaseAs<QoreHashNode>();
}

void QoreSocketObject::cleanupQuicStream(int64_t session_id, int64_t stream_id,
        ExceptionSink* xsink) {
    // the step of an operation cannot wait for the controller (as cancelQuicStream(), cleanupHttp2StreamAsync())
    if (SocketSyncPoll::onIoExecutionPath()) {
        std::shared_ptr<QuicSession> session = qore_socket_object_get_quic_session(this, session_id);
        if (!session) {
            qore_socket_object_raise_no_quic_session(session_id, xsink);
            return;
        }
        // the I/O thread sends the STOP_SENDING of an unfinished request, and ends a drain with the last stream
        if (session->cleanupStream(stream_id) || qore_socket_object_private(this).isHttpDraining()) {
            qore_socket_object_wake_async_controller(this, xsink);
        }
        return;
    }

    qore_socket_object_exec_quic_enqueue_int(this,
        new QoreSocketObjectQuicEnqueuePollOperation(this,
            QoreSocketObjectQuicEnqueuePollOperation::Action::Cleanup, session_id, stream_id),
        "cleanupQuicStream", xsink);
}

void qore_socket_object_private::setQuicWebSocketMessageLimit(int64_t session_id, int64_t stream_id, size_t size) {
    if (auto session = qore_socket_object_get_quic_session(so, session_id)) {
        session->setStreamWebSocketMessageLimit(stream_id, size);
    }
}

int64_t qore_socket_object_private::getQuicHeldStreamCount(int64_t session_id) const {
    std::shared_ptr<QuicSession> session = qore_socket_object_get_quic_session(so, session_id);
    return session ? static_cast<int64_t>(session->getHeldStreamCount()) : 0;
}

void qore_socket_object_private::creditQuicWaitingStream(int64_t session_id, int64_t stream_id,
        ExceptionSink* xsink) {
    if (auto session = qore_socket_object_get_quic_session(so, session_id)) {
        if (session->creditWaitingStream(stream_id)) {
            qore_socket_object_wake_async_controller(so, xsink);
        }
    }
}

bool qore_socket_object_private::isQuicSessionClosedOrGone(int64_t session_id) const {
    // a stream's session is in the map from before the stream exists until it is reaped after its close
    std::shared_ptr<QuicSession> session = qore_socket_object_get_quic_session(so, session_id);
    return !session || session->isClosed();
}

bool qore_socket_object_private::isQuicStreamPeerClosed(int64_t session_id, int64_t stream_id) const {
    std::shared_ptr<QuicSession> session = qore_socket_object_get_quic_session(so, session_id);
    return !session || session->isClosed() || session->isStreamPeerReset(stream_id);
}

bool qore_socket_object_private::isQuicStreamGone(int64_t session_id, int64_t stream_id) const {
    std::shared_ptr<QuicSession> session = qore_socket_object_get_quic_session(so, session_id);
    return !session || session->isClosed() || session->isStreamPeerReset(stream_id)
        || session->isStreamFullyAcked(stream_id);
}

int qore_socket_object_private::watchQuicResponseSend(int64_t session_id, int64_t stream_id, ExceptionSink* xsink) {
    return static_cast<int>(qore_socket_object_exec_quic_enqueue_int(so,
        new QoreSocketObjectQuicEnqueuePollOperation(so,
            QoreSocketObjectQuicEnqueuePollOperation::Action::WatchResponseSend, session_id, stream_id),
        "watchQuicResponseSend", xsink));
}

int QoreSocketObject::resetQuicStream(int64_t session_id, int64_t stream_id,
        ExceptionSink* xsink) {
    // the step of an operation cannot wait for the controller (as cancelQuicStream(), resetHttp2StreamAsync())
    if (SocketSyncPoll::onIoExecutionPath()) {
        std::shared_ptr<QuicSession> session = qore_socket_object_get_quic_session(this, session_id);
        if (!session) {
            qore_socket_object_raise_no_quic_session(session_id, xsink);
            return -1;
        }
        // an ordinary reset sets no pending write: the round of the socket that the wake brings writes its STOP_SENDING
        const int rv = session->resetStream(stream_id);
        // before the I/O thread is woken, which removes a closed session that no handler uses (qore#9740)
        session->noteHandlerDone(stream_id);
        // also after a failed reset: a read that waits for the datagrams of the stream runs again
        qore_socket_object_wake_async_controller(this, xsink);
        return *xsink ? -1 : rv;
    }

    return static_cast<int>(qore_socket_object_exec_quic_enqueue_int(this,
        new QoreSocketObjectQuicEnqueuePollOperation(this,
            QoreSocketObjectQuicEnqueuePollOperation::Action::Reset, session_id, stream_id),
        "resetQuicStream", xsink));
}

int QoreSocketObject::submitQuicDatagram(int64_t session_id, int64_t stream_id,
        const BinaryNode* data, ExceptionSink* xsink) {
    return static_cast<int>(qore_socket_object_exec_quic_enqueue_int(this,
        new QoreSocketObjectQuicEnqueuePollOperation(this,
            QoreSocketObjectQuicEnqueuePollOperation::Action::Datagram, session_id, stream_id,
            data ? data->getPtr() : nullptr, data ? data->size() : 0, false),
        "submitQuicDatagram", xsink));
}

QoreValue QoreSocketObject::readQuicDatagram(int64_t session_id, int64_t stream_id,
        int timeout_ms, ExceptionSink* xsink) {
    return qore_socket_object_exec_quic_datagram(this,
        new QoreSocketObjectQuicDatagramPollOperation(this, session_id, stream_id), timeout_ms, session_id, stream_id,
        xsink);
}

void QoreSocketObject::registerQuicDatagramQueue(int64_t session_id, int64_t stream_id,
        Queue* queue, ExceptionSink* xsink) {
    qore_socket_object_exec_quic_enqueue_int(this,
        new QoreSocketObjectQuicEnqueuePollOperation(this,
            QoreSocketObjectQuicEnqueuePollOperation::Action::RegisterDatagramQueue, session_id, stream_id, queue),
        "registerQuicDatagramQueue", xsink);
}

void QoreSocketObject::unregisterQuicDatagramQueue(int64_t session_id, int64_t stream_id,
        ExceptionSink* xsink) {
    qore_socket_object_exec_quic_enqueue_int(this,
        new QoreSocketObjectQuicEnqueuePollOperation(this,
            QoreSocketObjectQuicEnqueuePollOperation::Action::UnregisterDatagramQueue, session_id, stream_id),
        "unregisterQuicDatagramQueue", xsink);
}

int64_t QoreSocketObject::getQuicMaxDatagramSize(int64_t session_id, int64_t stream_id,
        ExceptionSink* xsink) {
    ValueHolder rv(qore_socket_object_exec_quic_query(this,
        new QoreSocketObjectQuicQueryPollOperation(this,
            QoreSocketObjectQuicQueryPollOperation::Action::MaxDatagramSize, session_id, stream_id),
        "getQuicMaxDatagramSize", xsink), xsink);
    if (*xsink) {
        return 0;
    }
    return rv->getAsBigInt();
}

bool QoreSocketObject::isQuicDatagramSupported(int64_t session_id, ExceptionSink* xsink) {
    ValueHolder rv(qore_socket_object_exec_quic_query(this,
        new QoreSocketObjectQuicQueryPollOperation(this,
            QoreSocketObjectQuicQueryPollOperation::Action::DatagramSupported, session_id),
        "isQuicDatagramSupported", xsink), xsink);
    if (*xsink) {
        return false;
    }
    return rv->getAsBool();
}

bool my_socket_priv::hasQuicSession() const {
    qore_socket_private* sp = qore_socket_private::get(*socket);
    AutoLocker al(sp->quic_sessions_lock);
    return !sp->quic_sessions.empty();
}

void my_socket_priv::shutdownAllQuicStreamReads() {
    // Snapshot the live sessions under the map lock, then call
    // shutdownStreamReads() on each without holding the map lock — the call
    // takes the per-session mtx_ to set per-stream flags and broadcasts the
    // stream-data wake, and we don't want to block the map for that.
    std::vector<std::shared_ptr<QuicSession>> sessions;
    qore_socket_private* sp = qore_socket_private::get(*socket);
    {
        AutoLocker al(sp->quic_sessions_lock);
        sessions.reserve(sp->quic_sessions.size());
        for (auto& [id, sess] : sp->quic_sessions) {
            (void)id;
            sessions.push_back(sess);
        }
    }
    for (auto& sess : sessions) {
        sess->shutdownStreamReads();
    }
}

int64 qore_socket_object_private::getUnacknowledgedSendBytes() const {
    // the lock keeps another thread from closing the descriptor, or from its number being reused, during the query
    AutoLocker al(priv->m);
    return qore_socket_private::getUnacknowledgedBytes(qore_socket_private::get(*priv->socket)->sock);
}

int qore_socket_private::getQuicValuesForCheck(QoreListNode& values) const {
    // The lock is held while the sessions are read, without a reference to one: the last reference destroys the
    // session, with the values in its queues, which this thread must not do, as it can hold other locks.  No code that
    // waits for this lock runs under the locks of the sessions that are taken here, and no thread that holds this lock
    // waits for the lock of a session, under which such code can run (see quic_sessions_lock)
    QorePollOperationValueLock l(quic_sessions_lock);
    if (!l) {
        return -1;
    }
#ifdef DEBUG
    qore_dbg_http_hold(QoreDbgHttpHoldPoint::QuicSessionsCheckLock);
#endif
    // the marking walk leaves out what a queue holds, as for a queue that a value holds directly (qore#7882)
    bool marks = qore_private_data_visit_marks();
    for (const auto& [id, session] : quic_sessions) {
        if (session->hasUnknownStreamValues() || (!marks && session->getValuesForCheck(values))) {
            return -1;
        }
    }
    return 0;
}

QoreListNode* qore_socket_private::getValuesForCheck() const {
    ExceptionSink xs;
    ON_BLOCK_EXIT_OBJ(xs, &ExceptionSink::clear);
    // the streams that an HTTP/2 session sends: those of the library hold no values
    if (h2_session.test([](const Http2Session& h2) { return h2.hasUnknownStreamValues(); })) {
        return nullptr;
    }
    ReferenceHolder<QoreListNode> rv(&xs);
    try {
        rv = new QoreListNode(autoTypeInfo);
        // event_queue_m and warning_queue_m are leaf locks (only ordering into Queue::l), never held across user
        // callbacks; wait on them so concurrent socket events do not cause spurious refusals.
        auto add = [&](QoreThreadLock& m, const QoreValue& arg, Queue* const& queue) -> bool {
            AutoLocker al(m);
            if (arg) {
                rv->push(arg.refSelf(), nullptr);
            }
            if (queue) {
                ReferenceHolder<QoreListNode> qv(qore_queue_check_values(queue), &xs);
                if (!qv) {
                    return false;
                }
                ConstListIterator i(*qv);
                while (i.next()) {
                    rv->push(i.getReferencedValue(), nullptr);
                }
            }
            return true;
        };
        if (!getQuicValuesForCheck(**rv) && add(event_queue_m, event_arg, event_queue)
                && add(warning_queue_m, warn_callback_arg, warn_queue)) {
            return rv.release();
        }
    } catch (std::bad_alloc&) {
    }
    // the values that were read before a refusal are released with the walk, as its caller can hold a lock
    QoreDeclarationValuesForCheck::releaseAfterWalk(rv.release());
    return nullptr;
}

QoreListNode* qore_socket_check_values(AbstractPrivateData* pd) {
    my_socket_priv* priv = my_socket_priv::getPriv(*static_cast<QoreSocketObject*>(pd));
    return qore_socket_private::get(*priv->socket)->getValuesForCheck();
}
