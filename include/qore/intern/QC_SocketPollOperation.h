/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QC_SocketPollOperation.h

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

#ifndef _QORE_CLASS_SOCKETPOLLOPERATION_H

#define _QORE_CLASS_SOCKETPOLLOPERATION_H

// Public API — exported poll operation classes
#include "qore/SocketPollOperation.h"

// Internal-only includes
#include "qore/intern/qore_socket_private.h"
#include "qore/intern/QC_Socket.h"
#include "qore/InputStream.h"
#include "qore/OutputStream.h"
#include "qore/intern/QuicSession.h"
#include "qore/intern/QoreSocketObjectPrivate.h"
#include "qore/intern/QoreIoClassesOps.h"
#include "qore/intern/QoreLastAttemptPollOperation.h"
#include "qore/intern/QorePollOperationValues.h"
#include "qore/intern/QorePollOutput.h"
#include "qore/intern/QorePollStepGate.h"

#include <memory>

//! The release of a socket poll operation's claim on its socket (qore#8298)
/** Internal: SocketPollSocketOperationBase names it as a friend, so that the public header declares no method that
    the library keeps hidden.  The flag of the socket and the operation's ownership bit (\c set_non_block) change in
    one transition under the socket's lock: an operation that has released its claim never clears that of a later
    operation on the socket.
*/
class qore_socket_poll_claim {
public:
    //! releases the claim once; the caller holds the socket's lock
    DLLLOCAL static void releaseLocked(SocketPollSocketOperationBase* b) {
        assert(b->sock);
        my_socket_priv* priv = my_socket_priv::getPriv(*b->sock);
        assert(priv->m.trylock());
        if (priv->socket) {
            qore_socket_private::get(*priv->socket)->cancelAllOpScopes(b);
        }
        if (b->set_non_block) {
            priv->clearNonBlock(b->non_block_direction);
            b->set_non_block = false;
        }
    }

    //! releaseLocked() with the socket's lock taken here; nothing for a Qore-language operation, which has no socket
    //! of its own
    DLLLOCAL static void release(SocketPollSocketOperationBase* b) {
        if (!b->sock) {
            return;
        }
        AutoLocker al(my_socket_priv::getPriv(*b->sock)->m);
        releaseLocked(b);
    }

    //! the socket of the operation, which it holds until it is destroyed; nullptr for a Qore-language operation
    DLLLOCAL static QoreSocketObject* getSocket(const SocketPollSocketOperationBase* b) {
        return b->sock;
    }
};

class QoreEventNotifier;

#include <atomic>
#include <mutex>
#include <deque>
#include <string>
#include <vector>

//! The assignment of a stream to the thread that runs the steps of a poll operation (qore#8512)
/** The creator of a poll operation that reads or writes a stream unassigns the stream from its thread; the first step
    of the operation assigns it to the thread that runs the step (claim()), and the operation releases it for that
    thread when it no longer uses it (release()): when it is done or fails, in the thread of its step, and when it is
    aborted or destroyed, in the thread that aborts or releases it, which need not be the thread of the step.  That
    is safe because an abort and a step of an operation never overlap (qore_socket_poll_op_abort(), qore#8311): the
    stream is released by the abort only once no step runs, and is not used by the operation afterwards.
*/
class PollOperationStreamClaim {
public:
    //! Returns true once, for the first step, which then assigns the stream with claim()
    DLLLOCAL bool startClaim() {
        bool rv = need_claim;
        need_claim = false;
        return rv;
    }

    //! Assigns @p stream to the current thread; returns -1 if it could not be (an exception is raised)
    /** Called by the first step (see startClaim()); the stream is released for this thread by release()
    */
    DLLLOCAL int claim(StreamBase* stream, ExceptionSink* xsink) {
        assert(!need_claim);
        assert(claim_tid < 0);
        stream->reassignThread(xsink);
        if (*xsink) {
            return -1;
        }
        claim_tid = q_gettid();
        return 0;
    }

    //! Releases @p stream for the thread that claim() assigned it to, if it did; can be called from any thread
    DLLLOCAL void release(StreamBase* stream, ExceptionSink* xsink) {
        if (claim_tid < 0) {
            return;
        }
        int tid = claim_tid;
        claim_tid = -1;
        if (stream) {
            stream->unassignThreadOf(tid, xsink);
        }
    }

private:
    //! the thread that the stream is assigned to by claim(), or -1
    int claim_tid = -1;
    //! true until startClaim()
    bool need_claim = true;
};

//! Max single QUIC UDP datagram receive buffer (1500 typical MTU + headroom for jumbo frames)
//! @note Assumes GSO/GRO is not used; if Generic Segmentation Offload is enabled in the future,
//! this must be increased to handle coalesced datagrams (e.g., 64KB for GRO).
constexpr size_t QUIC_RECV_BUF_SIZE = 2048;

//! The clock of the keep-alive idle deadlines of HTTP/1 connections, on the monotonic clock in milliseconds
/** The deadline of the idle time after a response (\c idle_timeout of the fused send-and-read-header operations) and
    the checks against it read this clock; a debug build can move it forward with dbg_http_idle_clock_offset(), so
    that a test can let the idle time pass without waiting (qore#7855)
*/
DLLLOCAL int64 qore_http_idle_clock_ms();

#ifdef DEBUG
//! Debug-only: sets the offset in milliseconds that qore_http_idle_clock_ms() adds to the monotonic clock (qore#7855)
DLLLOCAL void qore_dbg_set_http_idle_clock_offset(int64 offset_ms);
//! Debug-only: the number of times an HTTP/1 connection started its keep-alive idle time after a response
/** Counted when the fused send-and-read-header operation has sent the last byte of a response and set the idle
    deadline (enterIdle()), so that a test moves the idle clock (qore_dbg_set_http_idle_clock_offset()) only once the
    deadline is set from the clock before the move (qore#7855)
*/
DLLLOCAL int64 qore_dbg_http_idle_entries();
//! Debug-only: waits until qore_dbg_http_idle_entries() is at least \a count; false if \a timeout_ms passed first
DLLLOCAL bool qore_dbg_wait_http_idle_entries(int64 count, int64 timeout_ms);
#endif

//! Creates the target TLS handshake of an HTTP operation, using credentials private to that operation.
DLLLOCAL SocketUpgradeClientSslPollOperation* qore_http_client_ssl_upgrade(ExceptionSink* xsink,
        QoreSocketObject* sock, SslUpgradeMode mode, QoreSSLCertificate* certificate, QoreSSLPrivateKey* private_key,
        int64 credential_connection_id);

//! Returns the type of the operations that qore_http_client_ssl_upgrade() creates with private credentials
/** They hold no more than SocketUpgradeClientSslPollOperation: the handshake has its own references to the credentials
*/
DLLLOCAL const std::type_info& qore_http_client_ssl_upgrade_type();

//! Reads the body of an HTTP message: Socket::startPollReadHttpBody()
/** The layout of the exported base class cannot change
*/
class QoreSocketReadHttpBodyPollOperation final : public SocketReadHttpBodyPollOperation, public QorePollStepGate {
public:
    using SocketReadHttpBodyPollOperation::SocketReadHttpBodyPollOperation;
};

//! Takes the data that has arrived on an HTTP/3 stream, or waits for it: Socket::startPollReadQuicStreamData()
class QoreSocketObjectQuicStreamDataPollOperation : public SocketPollOperationBase, public QorePollStepGate {
public:
    DLLLOCAL QoreSocketObjectQuicStreamDataPollOperation(QoreSocketObject* sock, int64_t session_id,
            int64_t stream_id)
            : sock(sock), session_id(session_id), stream_id(stream_id) {
        sock->ref();
    }

    DLLLOCAL ~QoreSocketObjectQuicStreamDataPollOperation() override {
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

    //! Ends the operation; data that a step has read stays its result, as the stream does not have it any more
    DLLLOCAL virtual void abort(ExceptionSink*) override {
        // without data, takeOutput() tests the stream (again): the end that a step has reached is found again, also
        // the one whose exception was not delivered.  That includes a read whose last step found the regular end of the
        // body: if its stream was cleaned up between this step and the abort, a complete body would be reported as
        // incomplete.  The controller aborts no operation between its last step and the delivery of its result; a change
        // of this must keep the end that the step has found
        if (!data) {
            aborted = true;
        }
        done = true;
        cleanup();
    }

    DLLLOCAL virtual QoreHashNode* continuePoll(ExceptionSink* xsink) override;

    DLLLOCAL virtual QoreValue getOutput() const override {
        QorePollOutputLocker ol(this);
        return data ? data->refSelf() : QoreValue();
    }

    DLLLOCAL virtual const char* getStateImpl() const override {
        return done ? "quic-stream-data-read" : "waiting-quic-stream-data";
    }

    //! Returns the data that was read, or nullptr if the stream is complete; for the thread that waited for the result
    /** An operation that was aborted without data, as its socket was closed under it, has delivered no end: the stream
        is tested here then, and an exception is raised if it is not complete, so that a body that was cut off is not
        taken for a complete one
    */
    DLLLOCAL BinaryNode* takeOutput(ExceptionSink* xsink);

private:
    DLLLOCAL bool ensureSession(ExceptionSink* xsink);

    //! returns 0 if the operation is done, 1 if it must wait, -1 if an exception was raised
    DLLLOCAL int checkData(ExceptionSink* xsink);

    //! returns 0 if the body ended with the client's FIN, -1 if not, after raising the exception that says why
    DLLLOCAL int checkEnd(ExceptionSink* xsink);

    //! raises HTTP-BODY-INCOMPLETE; \a ended_by can be nullptr
    DLLLOCAL void raiseIncomplete(const char* ended_by, const char* reason, ExceptionSink* xsink);

    //! raises the exception for a connection that was closed during the read
    DLLLOCAL void raiseSessionClosed(ExceptionSink* xsink);

    DLLLOCAL int registerWaiter(ExceptionSink* xsink) {
        if (!ensureSession(xsink)) {
            return -1;
        }
        session->registerStreamDataWaiter(sock->getIoIdentityHash());
        registered = true;
        return 0;
    }

    DLLLOCAL void cleanup() {
        if (registered) {
            session->unregisterStreamDataWaiter(sock->getIoIdentityHash());
            registered = false;
        }
    }

    QoreSocketObject* sock;
    std::shared_ptr<QuicSession> session;
    SimpleRefHolder<BinaryNode> data;
    int64_t session_id;
    int64_t stream_id;
    bool done = false;
    //! the operation was aborted before it had data
    bool aborted = false;
    bool registered = false;
    bool wake_requested = false;
};

//! Non-blocking reader of the HTTP header of a response, as an HTTP client reads it (qore#7485)
/** The first line of the header must be a valid status line (RFC 9112 section 4), whatever it starts with
    (qore_socket_private::checkHttpStatusLine()); SocketReadHttpHeaderPollOperation reads a header as a response only if
    it starts with \c "HTTP/", and as a request if not.

    The class is the mark of a response read: SocketReadHttpHeaderPollOperation::continuePoll() checks for it, so that
    the layout of the public class does not change (design/module-api-version.md).
*/
class DLLLOCAL SocketReadHttpResponseHeaderPollOperation final : public SocketReadHttpHeaderPollOperation {
public:
    //! Creates the operation; see SocketReadHttpHeaderPollOperation
    DLLLOCAL SocketReadHttpResponseHeaderPollOperation(ExceptionSink* xsink, QoreSocketObject* sock)
            : SocketReadHttpHeaderPollOperation(xsink, sock) {
    }

    DLLLOCAL void setRawHeaderBytes(size_t n) {
        raw_header_bytes = n;
    }

    DLLLOCAL size_t getRawHeaderBytes() const {
        return raw_header_bytes;
    }

private:
    size_t raw_header_bytes = 0;
};

class SocketUpgradeServerSslPollOperation : public SocketPollSocketOperationBase {
public:
    DLLLOCAL SocketUpgradeServerSslPollOperation(ExceptionSink* xsink, QoreSocketObject* sock);
    DLLLOCAL SocketUpgradeServerSslPollOperation(ExceptionSink* xsink, QoreSocketObject* sock, bool defer_init);

    DLLLOCAL void deref(ExceptionSink* xsink) override {
        if (ROdereference()) {
            poll_state.reset();
            qore_socket_poll_claim::release(this);
            sock->deref(xsink);
            delete this;
        }
    }

    DLLLOCAL virtual bool goalReached() const override {
        return done;
    }

    DLLLOCAL virtual QoreHashNode* continuePoll(ExceptionSink* xsink) override;

    DLLLOCAL virtual QoreValue getOutput() const override;

    DLLLOCAL virtual const char* getStateImpl() const override {
        return "accepting-ssl";
    }

private:
    DLLLOCAL void init(ExceptionSink* xsink, bool defer_init);
    DLLLOCAL void initLocked(ExceptionSink* xsink);

    bool done = false;
    bool initialized = false;
    bool controller_deferred_init = false;
    int controller_deferred_tid = -1;
};

class SocketShutdownSslPollOperation : public SocketPollSocketOperationBase {
public:
    DLLLOCAL SocketShutdownSslPollOperation(ExceptionSink* xsink, QoreSocketObject* sock);
    DLLLOCAL SocketShutdownSslPollOperation(ExceptionSink* xsink, QoreSocketObject* sock, bool defer_init);

    DLLLOCAL void deref(ExceptionSink* xsink) override {
        if (ROdereference()) {
            qore_socket_poll_claim::release(this);
            poll_state.reset();
            sock->deref(xsink);
            delete this;
        }
    }

    DLLLOCAL virtual bool goalReached() const override {
        return done;
    }

    DLLLOCAL virtual QoreHashNode* continuePoll(ExceptionSink* xsink) override;

    DLLLOCAL virtual const char* getStateImpl() const override {
        return done ? "done" : "shutting-down-ssl";
    }

private:
    DLLLOCAL void init(ExceptionSink* xsink, bool defer_init);
    DLLLOCAL void initLocked(ExceptionSink* xsink);

    bool done = false;
    bool initialized = false;
    bool controller_deferred_init = false;
    int controller_deferred_tid = -1;
};

//! Closes a connection so that the peer can read everything sent before the close (a "lingering close")
/** Closing a TCP socket that still has unread data from the peer makes the system reset the connection, and a
    reset can make the peer discard data it has received but not yet read, such as a final error response.  This
    operation instead:
    - sends a TLS close_notify alert on a secure connection,
    - shuts down the sending side, so the peer receives the end of the stream after all data sent,
    - reads and discards everything the peer sends until the peer closes its side, an error occurs, or
      @p max_discard bytes have been discarded,
    - closes the socket.

    The time spent waiting is bounded by the caller (the async I/O controller timeout or a Socket::poll() loop);
    when the operation is aborted, the socket is closed.

    @since %Qore 3.0
*/
class SocketLingeringClosePollOperation : public SocketPollSocketOperationBase {
public:
    DLLLOCAL SocketLingeringClosePollOperation(ExceptionSink* xsink, QoreSocketObject* sock, int64 max_discard);

    DLLLOCAL void deref(ExceptionSink* xsink) override {
        if (ROdereference()) {
            qore_socket_poll_claim::release(this);
            poll_state.reset();
            sock->deref(xsink);
            delete this;
        }
    }

    DLLLOCAL virtual bool goalReached() const override {
        return phase == Phase::Closed;
    }

    DLLLOCAL virtual QoreHashNode* continuePoll(ExceptionSink* xsink) override;

    DLLLOCAL virtual QoreValue getOutput() const override;

    DLLLOCAL virtual const char* getStateImpl() const override;

    //! the purpose of the operation is to close the socket, so it is closed in every terminal state
    DLLLOCAL virtual bool needsCloseOnComplete() const override {
        return true;
    }

private:
    enum class Phase {
        //! sending the TLS close_notify alert
        TlsShutdown,
        //! the sending side is shut down; discarding the data received from the peer
        Drain,
        //! the socket is closed
        Closed,
    };

    Phase phase = Phase::TlsShutdown;
    //! the maximum number of bytes to discard before closing; 0 = no limit
    int64 max_discard;
    //! the number of bytes discarded
    int64 discarded = 0;
    //! true if the peer closed its side of the connection
    bool peer_closed = false;
    //! true if the operation closed the socket because it reached @ref max_discard
    bool max_discard_reached = false;

    //! shuts down the sending side and starts discarding data; the socket lock must be held
    DLLLOCAL void startDrain();

    //! discards the data received; returns SOCK_POLLIN to wait for more or 0 when done; the socket lock must be held
    DLLLOCAL int drain();

    //! closes the socket; the socket lock must be held
    DLLLOCAL void closeSocket();
};

//! Shuts down the sending side of a connection only (a half-close)
class SocketShutdownWritePollOperation : public SocketPollSocketOperationBase {
public:
    DLLLOCAL SocketShutdownWritePollOperation(QoreSocketObject* sock);

    DLLLOCAL void deref(ExceptionSink* xsink) override {
        if (ROdereference()) {
            poll_state.reset();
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

    DLLLOCAL virtual QoreHashNode* continuePoll(ExceptionSink* xsink) override;

    DLLLOCAL virtual QoreValue getOutput() const override {
        return rc;
    }

    DLLLOCAL virtual const char* getStateImpl() const override {
        return done ? "done" : "shutting-down";
    }

    DLLLOCAL int getRc() const {
        return rc;
    }

private:
    int rc = 0;
    bool done = false;
};

class SocketSetupPollOperation : public SocketPollSocketOperationBase {
private:
    enum class Action {
        BindPort,
        BindInterfacePort,
        BindUnix,
        BindInet,
        Listen,
        SetNoDelay,
        GetNoDelay,
        SetUserTimeout,
        GetUserTimeout,
        SetSendTimeout,
        SetRecvTimeout,
        GetSendTimeout,
        GetRecvTimeout,
        GetPort,
        SetMaxChunkedBodySize,
        SetSslVerifyMode,
        GetSslVerifyMode,
        GetSslVerifyModeSetting,
        SetAcceptAllCertificates,
        GetAcceptAllCertificates,
        CaptureRemoteCertificates,
        SetHttp2MaxRequestBodySize,
    };

public:
    enum class ConfigAction {
        SetNoDelay,
        GetNoDelay,
        SetUserTimeout,
        GetUserTimeout,
        SetSendTimeout,
        SetRecvTimeout,
        GetSendTimeout,
        GetRecvTimeout,
        GetPort,
        SetMaxChunkedBodySize,
        SetSslVerifyMode,
        GetSslVerifyMode,
        GetSslVerifyModeSetting,
        SetAcceptAllCertificates,
        GetAcceptAllCertificates,
        CaptureRemoteCertificates,
        SetHttp2MaxRequestBodySize,
    };

    DLLLOCAL SocketSetupPollOperation(ExceptionSink* xsink, QoreSocketObject* sock, const char* name,
        bool reuseaddr);
    DLLLOCAL SocketSetupPollOperation(ExceptionSink* xsink, QoreSocketObject* sock, int port, bool reuseaddr);
    DLLLOCAL SocketSetupPollOperation(ExceptionSink* xsink, QoreSocketObject* sock, const char* iface, int port,
        bool reuseaddr);
    DLLLOCAL SocketSetupPollOperation(ExceptionSink* xsink, QoreSocketObject* sock, const char* name, int socktype,
        int protocol);
    DLLLOCAL SocketSetupPollOperation(ExceptionSink* xsink, QoreSocketObject* sock, const char* name,
        const char* service, bool reuseaddr, int family, int socktype, int protocol);
    DLLLOCAL SocketSetupPollOperation(ExceptionSink* xsink, QoreSocketObject* sock, int backlog);
    DLLLOCAL SocketSetupPollOperation(ExceptionSink* xsink, QoreSocketObject* sock, ConfigAction config_action,
        int64 value = 0);
    DLLLOCAL ~SocketSetupPollOperation() override;

    DLLLOCAL void deref(ExceptionSink* xsink) override {
        if (ROdereference()) {
            qore_socket_poll_claim::release(this);
            poll_state.reset();
            sock->deref(xsink);
            delete this;
        }
    }

    DLLLOCAL virtual bool goalReached() const override {
        return done;
    }

    DLLLOCAL virtual QoreHashNode* continuePoll(ExceptionSink* xsink) override;

    DLLLOCAL virtual QoreValue getOutput() const override {
        return rc;
    }

    DLLLOCAL virtual const char* getStateImpl() const override {
        return done ? "done" : action == Action::Listen ? "listening" : isConfigAction() ? "configuring"
            : resolver ? "resolving" : "binding";
    }

    DLLLOCAL int getRc() const {
        return rc;
    }

    //! Returns the system error number of a failed operation, 0 if the operation did not fail with one
    /** The operation runs on an I/O thread, whose error number the requesting thread cannot see.
    */
    DLLLOCAL int getErrorCode() const {
        return error_code;
    }

    DLLLOCAL bool isConfigAction() const;

    //! Returns true if the action can run on any thread while the controller works on the socket
    /** These actions are one system call (setsockopt()/getsockopt()/getsockname()) or a store to an atomic, so they
        need no serialization with the operations of the controller; the SSL actions reconfigure the live SSL object
        and must be serialized with them.
    */
    DLLLOCAL bool isThreadSafeConfigAction() const;

private:
    DLLLOCAL QoreHashNode* continuePollIntern(ExceptionSink* xsink);
    DLLLOCAL static Action getAction(ConfigAction config_action);
    DLLLOCAL void init(ExceptionSink* xsink, bool defer_init);
    DLLLOCAL int initLocked(ExceptionSink* xsink);
    DLLLOCAL void clearNonBlockLocked();
    DLLLOCAL QoreHashNode* continueBindInet(ExceptionSink* xsink);
    DLLLOCAL QoreHashNode* getResolverPollInfo(ExceptionSink* xsink) const;

    Action action;
    std::string name;
    std::string service;
    bool has_name = false;
    bool has_service = false;
    bool reuseaddr = false;
    int port = 0;
    int family = 0;
    int socktype = 0;
    int protocol = 0;
    int backlog = 0;
    int64 value = 0;
    int rc = -1;
    //! the system error number of a failed operation, recorded on the I/O thread for the requesting thread
    int error_code = 0;
    std::unique_ptr<QoreCaresAddrInfoResolver> resolver;
    std::vector<SocketResolvedAddrInfo> bind_inet_addrs;
    bool done = false;
    bool initialized = false;
    bool bind_inet_resolved = false;
    //! true once the socket is bound and the name is resolved in all address families to hold the port on them
    bool bind_inet_reserving = false;
    //! the bound address, while the name is resolved to hold the port on its other addresses
    SocketResolvedAddrInfo bind_inet_bound;
    //! true if the bound port was assigned by the system
    bool bind_inet_ephemeral = false;
    int controller_deferred_tid = -1;
    //! The sandbox that governs a bind, resolved on the thread that requests it (the bind runs on an I/O thread)
    SimpleRefHolder<QoreSandboxManager> sandbox_manager;
};

class SocketDataAvailablePollOperation : public SocketPollSocketOperationBase {
public:
    DLLLOCAL SocketDataAvailablePollOperation(ExceptionSink* xsink, QoreSocketObject* sock);
    DLLLOCAL SocketDataAvailablePollOperation(ExceptionSink* xsink, QoreSocketObject* sock, bool defer_init);

    DLLLOCAL void deref(ExceptionSink* xsink) override;

    DLLLOCAL virtual bool goalReached() const override {
        return ready;
    }

    DLLLOCAL virtual void abort(ExceptionSink* xsink) override {
        clearNonBlock();
    }

    DLLLOCAL virtual QoreHashNode* continuePoll(ExceptionSink* xsink) override;

    DLLLOCAL virtual QoreValue getOutput() const override {
        return ready;
    }

    DLLLOCAL virtual const char* getStateImpl() const override {
        return ready ? "data-available" : "waiting-read";
    }

private:
    DLLLOCAL void init(ExceptionSink* xsink, bool defer_init);
    DLLLOCAL int initLocked(ExceptionSink* xsink);
    DLLLOCAL void clearNonBlock();
    DLLLOCAL bool complete(bool value);

    bool waiting = false;
    bool ready = false;
    bool initialized = false;
    bool controller_deferred_init = false;
    int controller_deferred_tid = -1;
};

// goals: accept, accept-ssl
constexpr int SPG_ACCEPT = 1;
constexpr int SPG_ACCEPT_SSL = 2;

// states: none -> accepting -> [accepting-ssl ->] accepted
constexpr int SPS_ACCEPTING = 1;
constexpr int SPS_ACCEPTING_SSL = 2;
constexpr int SPS_ACCEPTED = 3;

//! the refusals of the begin of a step (beginStep() of a socket poll operation; 0: the step is admitted; qore#8311)
enum : int {
    //! the operation has ended, or an abort is pending or runs: it is never continued again
    QORE_POLL_BEGIN_ENDED = -1,
    //! another caller runs a step of the operation
    QORE_POLL_BEGIN_BUSY = -2,
};

//! the outcome bits of the end of a step (endStep() of a socket poll operation; qore#8311)
enum : int {
    //! the operation was marked ended while the step ran
    QORE_POLL_STEP_ENDED = 1,
    //! an abort waits for the step: the step's end makes it
    QORE_POLL_STEP_ABORT = 2,
};

class SocketAcceptPollSocketOperationBase : public SocketPollOperationBase, public SocketPollOperationMembers {
public:
    DLLLOCAL SocketAcceptPollSocketOperationBase(QoreObject* self) : SocketPollOperationBase(self) {
    }

    DLLLOCAL SocketAcceptPollSocketOperationBase(QoreSocketObject* sock) : sock(sock) {
    }

    DLLLOCAL ~SocketAcceptPollSocketOperationBase() {
    }

    DLLLOCAL virtual void abort(ExceptionSink* xsink) override {
        // NOTE: we do not close the socket here in any case
        if (!sock) {
            return;
        }
        // the flag and the ownership bit in one transition under the lock (qore#8298)
        AutoLocker al(sock->priv->m);
        if (set_non_block_accept) {
            releaseAcceptClaimLocked();
            state = SPS_NONE;
        }
    }

    //! Releases the operation's claim on the listening socket once; the caller holds the socket's lock
    /** The socket's accept flag and the operation's ownership bit change in one transition, so that an operation that
        has released its claim never clears that of a later operation on the socket (qore#8298)
    */
    DLLLOCAL void releaseAcceptClaimLocked() {
        if (set_non_block_accept) {
            sock->priv->clearNonBlockAccept();
            set_non_block_accept = false;
        }
    }

    //! releases the claim if the operation has ended (an error, or its goal reached), deciding under the socket's lock;
    //! marks an operation that ended with an error (see qore_socket_poll_op_release_claim_if_ended(); qore#8298)
    DLLLOCAL void releaseClaimIfEnded(bool error) {
        if (!sock) {
            return;
        }
        AutoLocker al(sock->priv->m);
        // a step that runs in another thread decides for itself, and a pending abort disposes of the claim
        if (step_active || abort_pending || (!error && !goalReached())) {
            return;
        }
        releaseAcceptClaimLocked();
        if (error) {
            ended_with_error = true;
        }
    }

    //! begins a step under the socket's lock (see qore_socket_poll_socket_operation_base_ops::beginStepImpl();
    //! qore#8298)
    DLLLOCAL int beginStep(ExceptionSink* xsink) {
        if (!sock) {
            return 0;
        }
        AutoLocker al(sock->priv->m);
        if (ended_with_error || abort_pending) {
            raiseEnded(xsink);
            return QORE_POLL_BEGIN_ENDED;
        }
        if (step_active) {
            raiseStepActive(xsink);
            return QORE_POLL_BEGIN_BUSY;
        }
        step_active = true;
        return 0;
    }

    //! checks under the socket's lock whether the accept operation was marked ended after step admission (qore#8311)
    DLLLOCAL int checkEnded(ExceptionSink* xsink) {
        if (!sock) {
            return 0;
        }
        AutoLocker al(sock->priv->m);
        if (ended_with_error || abort_pending) {
            raiseEnded(xsink);
            return -1;
        }
        return 0;
    }

    //! ends a step under the socket's lock: an accept releases its claim when its step ends it or when
    //! endWithError() marked it ended while the step was active, unless an abort waits for the step, which releases
    //! it; returns the QORE_POLL_STEP_* outcome bits (qore#8298, qore#8311)
    DLLLOCAL int endStep(bool error) {
        if (!sock) {
            return 0;
        }
        AutoLocker al(sock->priv->m);
        step_active = false;
        int outcome = 0;
        if (error) {
            ended_with_error = true;
            if (!abort_pending) {
                releaseAcceptClaimLocked();
            }
        } else if (ended_with_error) {
            if (!abort_pending) {
                releaseAcceptClaimLocked();
            }
            outcome |= QORE_POLL_STEP_ENDED;
        } else if (!abort_pending && goalReached()) {
            releaseAcceptClaimLocked();
        }
        if (abort_pending) {
            outcome |= QORE_POLL_STEP_ABORT;
        }
        return outcome;
    }

    //! takes an abort for the shared abort entry: returns a QORE_POLL_ABORT_* outcome (see
    //! qore_socket_poll_socket_operation_base_ops::requestAbortImpl(); qore#8311)
    DLLLOCAL int requestAbort() {
        if (!sock) {
            return QORE_POLL_ABORT_NOW;
        }
        AutoLocker al(sock->priv->m);
        if (abort_pending) {
            return QORE_POLL_ABORT_COALESCED;
        }
        abort_pending = true;
        return step_active ? QORE_POLL_ABORT_DEFERRED : QORE_POLL_ABORT_NOW;
    }

    //! ends an abort that requestAbort() took: the operation has ended (qore#8311)
    DLLLOCAL void finishAbort() {
        if (!sock) {
            return;
        }
        AutoLocker al(sock->priv->m);
        // the claim that the abort did not release is released now
        releaseAcceptClaimLocked();
        abort_pending = false;
        ended_with_error = true;
    }

    //! ends the operation with an error without using the socket's descriptor; defers claim release to endStep()
    //! if a step is currently active (qore#8298, qore#8311)
    DLLLOCAL void endWithError() {
        if (!sock) {
            return;
        }
        AutoLocker al(sock->priv->m);
        ended_with_error = true;
        // an active step's end releases the claim, and a pending abort disposes of it
        if (!step_active && !abort_pending) {
            releaseAcceptClaimLocked();
        }
    }

    //! releaseAcceptClaimLocked() with the socket's lock taken here
    DLLLOCAL void releaseAcceptClaim() {
        if (sock) {
            AutoLocker al(sock->priv->m);
            releaseAcceptClaimLocked();
        }
    }

    //! true once the operation has ended with an error, whose step released its claim (see
    //! qore_socket_poll_op_release_claim_if_ended()); with the socket's lock held (qore#8298)
    bool ended_with_error = false;
    //! true while a step of the operation runs (qore_socket_poll_op_continue()); with the socket's lock held
    //! (qore#8298)
    bool step_active = false;
    //! true from an abort that qore_socket_poll_op_abort() took until it has ended (qore#8311)
    bool abort_pending = false;

    //! raises SOCKET-POLL-OPERATION-ENDED (qore#8298)
    DLLLOCAL static void raiseEnded(ExceptionSink* xsink) {
        xsink->raiseException("SOCKET-POLL-OPERATION-ENDED", "the socket poll operation has ended (with an error or "
            "by an abort) and cannot be continued; start a new operation");
    }

    //! raises SOCKET-POLL-OPERATION-ERROR for a step made while another thread runs one (qore#8298)
    DLLLOCAL static void raiseStepActive(ExceptionSink* xsink) {
        xsink->raiseException("SOCKET-POLL-OPERATION-ERROR", "the socket poll operation is being continued in "
            "another thread");
    }

    //! Releases the operation's claim on the listening socket when the controller completes the operation
    /** Called on the I/O thread before the result is delivered: the code that gets the result can use the socket at
        once, although the operation object is released only later (its last references can be released on a callback
        worker).  The claim is otherwise released when the accept ends or the operation is aborted, but the controller
        ends a wait whose descriptor was closed or replaced without either.  abort() never closes the socket, so the
        claim can be released here whatever the order.
    */
    DLLLOCAL virtual bool handleCompletion(bool canceled, const QoreHashNode* ex_hash, ExceptionSink* xsink) override {
        // a step that another caller runs now decides for itself when it ends (qore#8298)
        if (sock) {
            AutoLocker al(sock->priv->m);
            if (!step_active && !abort_pending) {
                releaseAcceptClaimLocked();
            }
        }
        return false;
    }

protected:
    QoreSocketObject* sock = nullptr;
    int state = SPS_NONE;
    bool set_non_block_accept = false;

    DLLLOCAL virtual bool abortNeedsClose() const {
        return true;
    }
};

// final: qore_poll_output_creator_for_caller() compares the exact type of an operation with this class (qore#9565)
class SocketAcceptPollOperation final : public SocketAcceptPollSocketOperationBase, public QoreLastAttemptPollOperation,
        public QorePollOperationValues {
public:
    DLLLOCAL SocketAcceptPollOperation(ExceptionSink* xsink, QoreSocketObject* sock);
    DLLLOCAL SocketAcceptPollOperation(ExceptionSink* xsink, QoreSocketObject* sock, bool ssl);
    DLLLOCAL SocketAcceptPollOperation(ExceptionSink* xsink, QoreSocketObject* sock, bool ssl, bool defer_init);
    DLLLOCAL SocketAcceptPollOperation(ExceptionSink* xsink, QoreSocketObject* sock, bool ssl,
            SocketSource* source);
    DLLLOCAL SocketAcceptPollOperation(ExceptionSink* xsink, QoreSocketObject* sock, bool ssl,
            SocketSource* source, bool defer_init);

    DLLLOCAL void deref(ExceptionSink* xsink) override {
        if (ROdereference()) {
            releaseAcceptClaim();
            // If an accept completed but the caller never collected the
            // socket via getOutput() (e.g. the controller was cancelled before
            // the FtpPortAcceptPollOperationPriv could extract the accepted
            // socket), the QoreSocketObject we built in checkContinuePoll
            // would otherwise leak here: the SimpleRefHolder dtor runs as
            // part of the implicit ~SocketAcceptPollOperation, but only when
            // this object actually reaches delete — and we're that path.
            // An explicit discard() before delete makes the release explicit
            // and survives any future reordering in the destructor chain.
            poll_state.reset();
            // Deref the cached accepted-socket QoreObject with the CURRENT (valid)
            // xsink, not the one stored in the ReferenceHolder at construction
            // time.  accepted_socket_obj is a long-lived member, so its stored
            // ExceptionSink* (the constructor's transient stack sink) is dangling
            // by the time this poll op is destroyed — often on a different thread
            // (an async I/O worker / the controller's deferred-deref drain).  The
            // accepted socket QoreObject can run a Qore-level destructor, which
            // assimilates exceptions into that sink; using the stale sink is the
            // root cause of the Alpine/musl SIGSEGV in ExceptionSink::assimilate.
            // release() detaches the pointer without using the stored sink.
            if (QoreObject* o = accepted_socket_obj.release()) {
                o->deref(xsink);
            }
            accepted_socket.discard();
            sock->deref(xsink);
            delete this;
        }
    }

    DLLLOCAL virtual void abort(ExceptionSink* xsink) override {
        aborted_before_accept = state == SPS_ACCEPTING;
        // Clear poll_state and accepted_socket to prevent memory accumulation on timeout
        poll_state.reset();
        // taken under the lock, as a registration check can read them in another thread (getValuesForCheck())
        QoreSocketObject* s;
        QoreObject* o;
        {
            AutoLocker al(sock->priv->m);
            s = accepted_socket.release();
            o = accepted_socket_obj.release();
        }
        // See deref(): deref with the current valid xsink, not the stale stored one.
        if (o) {
            o->deref(xsink);
        }
        if (s) {
            s->deref(xsink);
        }
        SocketAcceptPollSocketOperationBase::abort(xsink);
    }

    //! Accepts the TCP connection only, without the TLS handshake that a listening socket with a certificate starts
    /** For a caller that runs the handshake of the accepted socket itself, as an operation with its own deadline
        (see HttpAcceptPollOperationBase with \c perform_ssl_handshake = @ref False): a handshake run in this
        operation is bound to no deadline of its own, and a peer that never completes it holds the operation
        (qore#9470).

        Call it before the operation is submitted: completesInLastAttempt() reads the goal without the lock, which is
        safe only as long as no I/O thread runs the operation yet.

        @return 0 if the operation accepts without TLS, -1 if it has already accepted a connection or started its
        handshake, so its goal is unchanged
    */
    DLLLOCAL int acceptWithoutTls() {
        AutoLocker al(sock->priv->m);
        if (accepted_socket || state == SPS_ACCEPTING_SSL || state == SPS_ACCEPTED) {
            return -1;
        }
        sgoal = SPG_ACCEPT;
        return 0;
    }

    //! Returns true if the operation runs the TLS handshake of the connection that it accepts
    DLLLOCAL bool acceptsWithTls() const {
        AutoLocker al(sock->priv->m);
        return sgoal == SPG_ACCEPT_SSL;
    }

    DLLLOCAL virtual bool goalReached() const override {
        return state == SPS_ACCEPTED;
    }

    DLLLOCAL virtual QoreHashNode* continuePoll(ExceptionSink* xsink) override;

    DLLLOCAL virtual QoreValue getOutput() const override;

    //! A plain TCP accept completes in one step: its step accepts a connection in the backlog or asks to wait again
    /** An accept that negotiates TLS does not opt in: its step would accept the connection and start the TLS
        handshake, and the timeout would then discard the accepted connection (qore#7480)
    */
    DLLLOCAL virtual bool completesInLastAttempt() const override {
        return sgoal == SPG_ACCEPT;
    }

    DLLLOCAL bool timeoutBeforeAccept() const {
        return aborted_before_accept || state == SPS_ACCEPTING;
    }

    //! Makes the accepted socket available to C++ callers with takeAcceptedSocket() instead of getOutput()
    /** The TLS handshake of the accepted connection is then polled with a pollable wrapper of the accepted socket
        instead of a Socket object: releasing a Socket object invalidates its socket, which the caller gets.  Call
        before the operation is submitted.
    */
    DLLLOCAL void setNativeOutput() {
        native_output = true;
    }

    //! Returns true once the operation has accepted a connection from the backlog
    /** It stays true when the TLS handshake of the connection then fails, and after the socket was taken or released:
        a failure of the operation with it is a failure of the accepted connection, not of the listening socket
        (qore#9470)
    */
    DLLLOCAL bool connectionAccepted() const {
        AutoLocker al(sock->priv->m);
        return connection_accepted;
    }

    //! gives the accepted socket (qore#9732)
    DLLLOCAL int getValuesForCheck(QoreListNode& values) const override;

    //! Returns the accepted socket, which the caller then owns (one reference), or nullptr if none was accepted
    DLLLOCAL QoreSocketObject* takeAcceptedSocket(ExceptionSink* xsink) {
        QoreObject* wrapper;
        QoreSocketObject* rv;
        {
            AutoLocker al(sock->priv->m);
            rv = accepted_socket.release();
            wrapper = accepted_socket_obj.release();
        }
        // the pollable wrapper of the TLS handshake holds a reference of its own; releasing it does not invalidate
        // the socket
        if (wrapper) {
            assert(native_output);
            wrapper->deref(xsink);
        }
        return rv;
    }

protected:
    mutable SimpleRefHolder<QoreSocketObject> accepted_socket;
    //! Cached QoreObject wrapper for the accepted socket during SSL handshake
    mutable ReferenceHolder<QoreObject> accepted_socket_obj;
    SocketSource* source = nullptr;
    //! True if the accepted socket is taken with takeAcceptedSocket(); see setNativeOutput()
    bool native_output = false;
    //! True once a connection was accepted from the backlog (see connectionAccepted()); with the socket's lock held
    bool connection_accepted = false;

    //! Called in the constructor
    DLLLOCAL virtual int preVerify(ExceptionSink* xsink) {
        return 0;
    }

    //! Called when the connection is established
    DLLLOCAL virtual void accepted();

    //! Called to switch to the connect-ssl state
    DLLLOCAL int startSslAccept(ExceptionSink* xsink);

    //! Returns the correct socket for poll info based on current state
    /** During SSL handshake, returns the accepted client socket instead of the listener socket.
        The accepted_socket_obj cache is used to avoid creating a new QoreObject wrapper on each call.
        Cache lifecycle: cleared in abort() and ownership transferred in getOutput().
    */
    DLLLOCAL QoreHashNode* getSocketPollInfoHash(ExceptionSink* xsink, int events) const {
        ReferenceHolder<QoreHashNode> info(new QoreHashNode(hashdeclSocketPollInfo, xsink), xsink);
        info->setKeyValue("events", events, xsink);
        if (state == SPS_ACCEPTING_SSL && accepted_socket) {
            // During SSL handshake, poll the accepted client socket, not the listener
            // Cache the QoreObject wrapper to avoid creating a new one each time
            if (!accepted_socket_obj) {
                accepted_socket->ref();
                accepted_socket_obj = new QoreObject(native_output ? QC_ABSTRACTPOLLABLEIOOBJECTBASE : QC_SOCKET,
                    getProgram(), *accepted_socket);
            }
            accepted_socket_obj->ref();
            info->setKeyValue("socket", *accepted_socket_obj, xsink);
        } else {
            QoreObject* sock = getReferencedSocketObject(xsink);
            if (!sock) {
                // no poll info is returned with an exception: a step returns one or the other (#6525)
                return nullptr;
            }
            // a socket deleted while it is polled is kept as it is: the operation sees it closed (qore#7779)
            qore_hash_private::setKeyValueAsStored(**info, "socket", sock, xsink);
        }
        if (*xsink) {
            return nullptr;
        }
        return info.release();
    }

private:
    DLLLOCAL void init(ExceptionSink* xsink, bool defer_init);
    DLLLOCAL void initLocked(ExceptionSink* xsink);

    std::unique_ptr<AbstractPollState> poll_state;
    std::string target;

    int sgoal = 0;
    bool initialized = false;
    bool controller_deferred_init = false;
    bool aborted_before_accept = false;
    int controller_deferred_tid = -1;

    DLLLOCAL virtual const char* getStateImpl() const override {
        switch (state) {
            case SPS_NONE:
                return "none";
            case SPS_ACCEPTING:
                return "accepting";
            case SPS_ACCEPTING_SSL:
                return "accepting-ssl";
            case SPS_ACCEPTED:
                return "accepted";
            default:
                assert(false);
        }
        return "";
    }

    DLLLOCAL int checkContinuePoll(ExceptionSink* xsink);
};

class Http2Session;

// HTTP/2 poll operation states
constexpr int H2S_NONE = 0;
constexpr int H2S_SEND_PREFACE = 1;
constexpr int H2S_RECV_PREFACE = 2;
constexpr int H2S_READING = 3;
constexpr int H2S_REQUEST_READY = 4;
constexpr int H2S_SENDING = 5;
constexpr int H2S_FLUSHING = 6;  // Poll for POLLOUT to ensure data is flushed
constexpr int H2S_SENT = 7;
constexpr int H2S_HEADERS_READY = 8;  // Headers received (headers-only mode)

//! Poll operation for reading HTTP/2 requests on a server connection
/** This poll operation handles HTTP/2 server-side request reading:
    1. Exchange connection preface (SETTINGS frames)
    2. Read frames until a complete request stream is available

    The output is a hash with request information:
    - method: HTTP method
    - path: request path
    - headers: request headers hash
    - body: request body (binary)
    - stream_id: HTTP/2 stream ID for sending response
    - session: the Http2Session for sending responses
*/
class SocketHttp2ServerPollOperation : public SocketPollSocketOperationBase {
public:
    DLLLOCAL SocketHttp2ServerPollOperation(ExceptionSink* xsink, QoreSocketObject* sock);

    DLLLOCAL ~SocketHttp2ServerPollOperation();

    DLLLOCAL void deref(ExceptionSink* xsink) override {
        if (ROdereference()) {
            qore_socket_poll_claim::release(this);
            poll_state.reset();
            sock->deref(xsink);
            delete this;
        }
    }

    DLLLOCAL virtual bool goalReached() const override {
        return ((h2_state == H2S_REQUEST_READY || h2_state == H2S_HEADERS_READY) && !peer_closed);
    }

    //! Set headers-only mode: poll completes when HEADERS arrive (before END_STREAM)
    DLLLOCAL void setHeadersOnly(bool v) {
        headers_only = v;
        Http2SessionPtr session;
        {
            AutoLocker al(sock->priv->m);
            session = h2_session;
        }
        if (session) {
            session->setHeadersOnlyMode(v);
        }
    }

    DLLLOCAL virtual QoreHashNode* continuePoll(ExceptionSink* xsink) override;

    DLLLOCAL virtual QoreValue getOutput() const override;

    DLLLOCAL virtual const char* getStateImpl() const override {
        switch (h2_state) {
            case H2S_NONE: return "none";
            case H2S_SEND_PREFACE: return "sending-preface";
            case H2S_RECV_PREFACE: return "receiving-preface";
            case H2S_READING: return "reading-frames";
            case H2S_REQUEST_READY: return "request-ready";
            case H2S_HEADERS_READY: return "headers-ready";
            default: return "unknown";
        }
    }

    //! Returns nullptr - session is managed by socket
    DLLLOCAL Http2SessionPtr takeSession();

    //! Returns the session of the operation, which it keeps after the client closed the connection
    DLLLOCAL Http2SessionPtr getSession() const {
        AutoLocker al(sock->priv->m);
        return h2_session;
    }

    //! Returns the stream ID of the completed request
    DLLLOCAL int32_t getStreamId() const { return stream_id; }

    DLLLOCAL virtual void abort(ExceptionSink* xsink) override {
        Http2SessionPtr session_to_cleanup;
        {
            AutoLocker al(sock->priv->m);
            // Clear cached stream and detach the session under priv->m to serialize
            // against I/O-thread continuePoll() and ensure half-read body
            // InputStreams are released immediately even if this poll op outlives
            // abort() via deferred dispatcher release (qore#9115).
            setCachedStream(nullptr);
            session_to_cleanup = std::move(h2_session);
            SocketPollSocketOperationBase::abortLocked(xsink);
        }
        if (session_to_cleanup) {
            session_to_cleanup->markClosed();
            session_to_cleanup->cleanupStreamInputStreams();
        }
    }

private:
    Http2SessionPtr h2_session;
    int h2_state = H2S_NONE;
    int32_t stream_id = 0;
    bool peer_closed = false;
    bool headers_only = false;  //!< If true, goal is reached on HEADERS (before END_STREAM)
    //! The completed stream that getOutput() gives: it is not changed any more, and a getter keeps it with a reference
    std::shared_ptr<const Http2StreamInfo> cached_stream;
    //! True if \ref cached_stream has only the header of the request; set together with it, as the state is not
    bool cached_only_header = false;

    //! Sets \ref cached_stream; the old one is released without the lock
    DLLLOCAL void setCachedStream(std::shared_ptr<const Http2StreamInfo> stream, bool only_header = false) {
        QorePollOutputLocker ol(this);
        cached_stream.swap(stream);
        cached_only_header = only_header;
    }

    DLLLOCAL virtual bool abortNeedsClose() const override { return true; }

    //! Initialize HTTP/2 session
    DLLLOCAL int initSession(ExceptionSink* xsink);

    //! Check for headers-only dispatch in continuePoll()
    /** @param handled set to true if the check produced a result (caller should return rv)
        @param session active HTTP/2 session
        @param xsink exception sink
        @return poll info hash if polling needed, nullptr if headers dispatched or not applicable
    */
    DLLLOCAL QoreHashNode* checkHeadersOnlyDispatch(bool& handled, Http2Session& session, ExceptionSink* xsink);
};

//! Poll operation for sending HTTP/2 responses
/** This poll operation sends an HTTP/2 response:
    - Submits response headers and body
    - Sends all pending frames

    The HTTP/2 session is retrieved from the socket (stored by a previous
    read operation).
*/
class SocketHttp2SendResponsePollOperation : public SocketPollSocketOperationBase {
public:
    //! Creates the poll operation
    /** @param xsink exception sink
        @param sock the socket (must have an active HTTP/2 session from a previous read)
        @param h2_session unused, session is retrieved from socket
        @param stream_id the stream ID to respond on
        @param status_code HTTP status code
        @param headers response headers
        @param body response body (can be nullptr)
        @param is_connect if true, use submitConnectResponse for RFC 8441 WebSocket
    */
    DLLLOCAL SocketHttp2SendResponsePollOperation(ExceptionSink* xsink, QoreSocketObject* sock,
        const Http2SessionPtr& h2_session, int32_t stream_id, int status_code,
        const QoreHashNode* headers, const BinaryNode* body, bool is_connect = false, bool defer_init = false);

    DLLLOCAL ~SocketHttp2SendResponsePollOperation();

    DLLLOCAL void deref(ExceptionSink* xsink) override {
        if (ROdereference()) {
            qore_socket_poll_claim::release(this);
            poll_state.reset();
            sock->deref(xsink);
            delete this;
        }
    }

    DLLLOCAL virtual bool goalReached() const override {
        return h2_state == H2S_SENT;
    }

    DLLLOCAL virtual QoreHashNode* continuePoll(ExceptionSink* xsink) override;

    DLLLOCAL void init(ExceptionSink* xsink, bool defer_init);

    DLLLOCAL int initLocked(ExceptionSink* xsink);

    DLLLOCAL virtual const char* getStateImpl() const override {
        switch (h2_state) {
            case H2S_NONE: return "none";
            case H2S_SENDING: return "sending";
            case H2S_FLUSHING: return "flushing";
            case H2S_SENT: return "sent";
            default: return "unknown";
        }
    }

    //! Returns nullptr - session is managed by socket
    DLLLOCAL Http2SessionPtr takeSession();

    DLLLOCAL virtual void abort(ExceptionSink* xsink) override {
        Http2SessionPtr session_to_cleanup;
        bool closed_socket = false;
        {
            AutoLocker al(sock->priv->m);
            // Only tear down the shared session if this abort actually owned the
            // socket's non-blocking claim and closed it (abortLocked() leaves the
            // socket open when set_non_block is false: e.g. after a failed submit,
            // a completed send, or an uninitialized deferred op) (qore#9115).
            closed_socket = set_non_block && abortNeedsClose() && (h2_state != H2S_SENT);
            session_to_cleanup = std::move(h2_session);
            SocketPollSocketOperationBase::abortLocked(xsink);
        }
        if (closed_socket && session_to_cleanup) {
            session_to_cleanup->markClosed();
            session_to_cleanup->cleanupStreamInputStreams();
        }
    }

private:
    Http2SessionPtr h2_session;
    int h2_state = H2S_NONE;
    int32_t stream_id = 0;
    int status_code = 0;
    std::vector<std::pair<std::string, std::string>> hdr_pairs;
    SimpleRefHolder<BinaryNode> body;
    bool is_connect = false;
    bool initialized = false;
    bool peer_eof = false;
    bool controller_deferred_init = false;
    int controller_deferred_tid = -1;

    DLLLOCAL virtual bool abortNeedsClose() const override { return true; }
};

//! Poll operation for sending HTTP/2 streaming responses from an InputStream
/** This poll operation reads from an InputStream in chunks and sends them as HTTP/2
    DATA frames without buffering the entire body in memory.

    State machine:
    - SS_SUBMIT_HEADERS: Submit HTTP/2 response headers with deferred data provider
    - SS_READ_CHUNK: Read a chunk from the InputStream
    - SS_SEND_CHUNK: Send the chunk as HTTP/2 DATA frames
    - SS_FLUSH: Flush pending data to socket
    - SS_DONE: Goal reached

    @since Qore 3.0
*/
class SocketHttp2SendStreamingResponsePollOperation final : public SocketPollSocketOperationBase,
        public QorePollOperationValues {
public:
    DLLLOCAL SocketHttp2SendStreamingResponsePollOperation(ExceptionSink* xsink, QoreSocketObject* sock,
        int32_t stream_id, int status_code, const QoreHashNode* headers,
        InputStream* input_stream, QoreObject* input_stream_obj, int64 chunk_size = 16384);

    DLLLOCAL ~SocketHttp2SendStreamingResponsePollOperation();

    DLLLOCAL void deref(ExceptionSink* xsink) override {
        if (ROdereference()) {
            endRateWaitOnRelease();
            qore_socket_poll_claim::release(this);
            poll_state.reset();
            if (input_stream) {
                stream_claim.release(*input_stream, xsink);
            }
            input_stream_obj.release(xsink);
            sock->deref(xsink);
            delete this;
        }
    }

    DLLLOCAL virtual bool goalReached() const override {
        return ss_state == SS_DONE;
    }

    DLLLOCAL virtual QoreHashNode* continuePoll(ExceptionSink* xsink) override;

    //! True once after the response made progress while the connection's bounds are set: the controller's timeout
    //! then bounds the time without progress, and the connection's minimum rate the progress (qore#7280)
    DLLLOCAL virtual bool renewsTimeout() override {
        bool rv = timeout_renewal;
        timeout_renewal = false;
        return rv;
    }

    DLLLOCAL virtual const char* getStateImpl() const override {
        switch (ss_state) {
            case SS_SUBMIT_HEADERS: return "submitting-headers";
            case SS_READ_CHUNK: return "reading-chunk";
            case SS_SEND_CHUNK: return "sending-chunk";
            case SS_FLUSH: return "flushing";
            case SS_RECV_WINDOW: return "receiving-window-update";
            case SS_DONE: return "done";
            default: return "unknown";
        }
    }

    DLLLOCAL virtual void abort(ExceptionSink* xsink) override {
        if (input_stream) {
            stream_claim.release(*input_stream, xsink);
        }
        input_stream = nullptr;
        input_stream_obj.release(xsink);
        current_chunk = nullptr;
        endRateWaitOnRelease();
        // Notify the peer and clean up the stream through the socket's
        // async-aware reset path; the stream of an inherited session is the parent process's (qore#10143)
        if (!hasInheritedSession()) {
            ExceptionSink rst_xsink;
            sock->resetHttp2StreamAsync(stream_id, &rst_xsink);
            rst_xsink.clear();
        }
        qore_socket_poll_claim::release(this);
        SocketPollSocketOperationBase::abort(xsink);
    }

    //! gives the object of the stream (qore#9732)
    DLLLOCAL int getValuesForCheck(QoreListNode& values) const override {
        return input_stream_obj.getValuesForCheck(values);
    }

private:
    //! Continues the operation; see continuePoll()
    DLLLOCAL QoreHashNode* continuePollIntern(ExceptionSink* xsink);
    enum StreamingState { SS_SUBMIT_HEADERS, SS_READ_CHUNK, SS_SEND_CHUNK, SS_FLUSH, SS_RECV_WINDOW, SS_DONE };
    Http2SessionPtr h2_session;
    StreamingState ss_state = SS_SUBMIT_HEADERS;
    int32_t stream_id = 0;
    int status_code = 0;
    std::vector<std::pair<std::string, std::string>> header_pairs;
    SimpleRefHolder<InputStream> input_stream;
    PollOperationStreamObject input_stream_obj;  //!< Strong ref to InputStream QoreObject (prevents GC)
    int64 chunk_size;
    //! Declared Content-Length from response headers (-1 = not declared).  Used to
    //! detect short-stream bugs (InputStream EOFs before Content-Length) so the
    //! server can send RST_STREAM instead of an END_STREAM with partial data,
    //! matching the H1 behavior (HTTP-STREAM-ERROR + connection close).
    int64_t content_length = -1;
    int64_t bytes_sent = 0;
    bool eof = false;
    bool is_pollable;
    PollOperationStreamClaim stream_claim;
    int stream_fd = -1;
    SimpleRefHolder<BinaryNode> current_chunk;
    //! true while the operation is registered with the session as a send that waits for the client (qore#7280)
    bool rate_waiting = false;
    //! set when the response made progress, for renewsTimeout()
    bool timeout_renewal = false;
    //! the progress of the response at the last check: the bytes of the stream that nghttp2 has taken within the
    //! client's credit, and the bytes read from the InputStream
    uint64_t last_progress = 0;

    //! Applies the connection's bounds to a poll for the client: returns @p rv, or nullptr after ending the response
    //! for the connection's minimum rate (qore#7280)
    DLLLOCAL QoreHashNode* waitForClient(QoreHashNode* rv, Http2Session& session, ExceptionSink* xsink);
    //! Ends the operation's wait for the client; returns true if the connection was found below its minimum rate
    //! while the operation waited
    DLLLOCAL bool endClientWait(Http2Session& session);
    //! Ends the connection's other bodies that a verdict of this operation ended and whose end is not buffered yet,
    //! and sends their RST_STREAM frames; raises no error (qore#7280)
    DLLLOCAL void endRateEndedBodies(Http2Session& session);
    //! Resets the stream and raises STREAM-SEND-TIMEOUT for the connection's minimum rate
    DLLLOCAL void endForRate(Http2Session& session, ExceptionSink* xsink);
    //! Returns true if the session was made by a parent process, before fork()
    DLLLOCAL bool hasInheritedSession() const;

    //! Ends the operation's wait for the client without a verdict when it is aborted or released
    DLLLOCAL void endRateWaitOnRelease();
    //! Records the response's progress for renewsTimeout() while the connection's bounds are set
    DLLLOCAL void checkProgress(Http2Session& session);

    DLLLOCAL virtual bool abortNeedsClose() const override { return true; }
};

//! Poll operation for flushing pending HTTP/2 data
/** This poll operation flushes all pending HTTP/2 data that has been queued
    via submitHttp2StreamingResponseHeaders(), sendHttp2StreamData(), and/or
    sendHttp2Trailers(). It calls sendPendingData() until no more data remains.

    State machine:
    - H2F_FLUSHING: Calling sendPendingData() to write pending data to socket
    - H2F_DONE: All pending data has been written

    @since %Qore 3.0
*/
class SocketHttp2FlushPollOperation : public SocketPollSocketOperationBase {
public:
    DLLLOCAL SocketHttp2FlushPollOperation(ExceptionSink* xsink, QoreSocketObject* sock,
        bool defer_init = false, bool submit_ping = false, bool missing_h2_ok = false);

    DLLLOCAL void init(ExceptionSink* xsink, bool defer_init);

    DLLLOCAL int initLocked(ExceptionSink* xsink);

    DLLLOCAL void deref(ExceptionSink* xsink) override {
        if (ROdereference()) {
            stream_data_hold.release();
            qore_socket_poll_claim::release(this);
            poll_state.reset();
            sock->deref(xsink);
            delete this;
        }
    }

    DLLLOCAL virtual bool goalReached() const override {
        return h2f_state == H2F_DONE;
    }

    DLLLOCAL virtual QoreHashNode* continuePoll(ExceptionSink* xsink) override;

    DLLLOCAL virtual const char* getStateImpl() const override {
        switch (h2f_state) {
            case H2F_FLUSHING: return "flushing";
            case H2F_DONE: return "done";
            default: return "unknown";
        }
    }

    DLLLOCAL virtual void abort(ExceptionSink* xsink) override {
        Http2SessionPtr session_to_cleanup;
        bool closed_socket = false;
        {
            AutoLocker al(sock->priv->m);
            // Only tear down the shared session if this abort actually owned the
            // socket's non-blocking claim and closed it (abortLocked() leaves the
            // socket open when set_non_block is false: e.g. after a failed or
            // completed flush, an uninitialized deferred op, or a nested flush
            // running under a parent poll operation's non-block claim) (qore#9115).
            closed_socket = set_non_block && abortNeedsClose() && (h2f_state != H2F_DONE);
            session_to_cleanup = std::move(h2_session);
            stream_data_hold.release();
            SocketPollSocketOperationBase::abortLocked(xsink);
        }
        if (closed_socket && session_to_cleanup) {
            session_to_cleanup->markClosed();
            session_to_cleanup->cleanupStreamInputStreams();
        }
    }

private:
    enum FlushState { H2F_FLUSHING, H2F_DONE };
    Http2SessionPtr h2_session;
    //! held while the operation has the socket, until it ends: no stream data can be read meanwhile (qore#10124)
    /** Changed under the socket's lock, but for the destruction of the operation
    */
    Http2StreamDataHold stream_data_hold;
    FlushState h2f_state = H2F_FLUSHING;
    bool initialized = false;
    bool controller_deferred_init = false;
    bool submit_ping = false;
    bool ping_submitted = false;
    bool missing_h2_ok = false;
    int controller_deferred_tid = -1;

    DLLLOCAL virtual bool abortNeedsClose() const override { return true; }
};

//! Fused send HTTP response + idle wait + read next HTTP header poll operation
/** This operation combines three phases into a single poll operation:
    1. SENDING: Non-blocking write of the HTTP response
    2. IDLE: Wait for the next request (POLLIN) with a configurable timeout
    3. READING_HEADER: Read and parse the next HTTP header

    This eliminates the overhead of separate send, addIdleConnection, and header
    read operations in the keep-alive path.

    @since %Qore 3.0
*/
class SocketSendAndReadHeaderPollOperation : public SocketPollSocketOperationBase {
public:
    //! Returns bytes delivered in the current response, or -1 after the send phase.
    DLLLOCAL int64 getResponseSendProgress(bool& waiting_for_socket) const;

    DLLLOCAL SocketSendAndReadHeaderPollOperation(ExceptionSink* xsink, BinaryNode* response_data,
        QoreSocketObject* sock, int64 idle_timeout_ms);

    DLLLOCAL void deref(ExceptionSink* xsink) override {
        if (ROdereference()) {
            qore_socket_poll_claim::release(this);
            poll_state.reset();
            sock->deref(xsink);
            delete this;
        }
    }

    DLLLOCAL virtual bool goalReached() const override {
        return phase == Phase::Complete || phase == Phase::Timeout || phase == Phase::Closed;
    }

    DLLLOCAL bool needsCloseOnComplete() const override {
        return phase == Phase::Closed;
    }

    DLLLOCAL virtual const char* getStateImpl() const override;
    DLLLOCAL virtual QoreHashNode* continuePoll(ExceptionSink* xsink) override;
    DLLLOCAL virtual QoreValue getOutput() const override;

    DLLLOCAL virtual void abort(ExceptionSink* xsink) override;

    //! True once after a request was answered by a fast route: the operation did not complete, so the controller's
    //! timeout, which covers one request, starts again
    DLLLOCAL virtual bool renewsTimeout() override {
        bool rv = timeout_renewal;
        timeout_renewal = false;
        return rv;
    }

private:
    bool timeout_renewal = false;

    enum class Phase { Sending, Idle, ReadingHeader, Complete, Timeout, Closed, Error };
    Phase phase = Phase::Sending;

    // Sending phase: holds the pre-serialized HTTP response
    SimpleRefHolder<SimpleValueQoreNode> send_data;
    const char* buf;
    size_t size;

    // Idle phase: timeout deadline in milliseconds on the monotonic clock (q_get_monotonic_us() / 1000, #6150)
    int64 idle_timeout_ms;
    // the idle timeout (TTL) in milliseconds: enterIdle() restarts the deadline from it when a response has been sent,
    // a fast route's answer included (qore#7488)
    int64 idle_ttl_ms = 0;

    // the response of a fast route that is being sent; see serveFastRoute()
    std::shared_ptr<const std::string> fast_wire;

    // Header reading phase: parsed HTTP headers output
    mutable ReferenceHolder<QoreHashNode> header_output;

    //! Answers the request with a fast route of the socket, if one qualifies (see design/http-server-fast-routes.md)
    /** Called with the socket lock held, on the async I/O thread, when a request header has been read; it only reads
        the parsed header, and the response is sent by this operation's own send phase, so the operation does not
        complete and no Qore code or other thread is involved.

        @param hdr the parsed request header
        @param info set to the poll info to return when the request was answered
        @param xsink exception sink

        @return 0 if the request was not answered, 1 if it was (return \a info), -1 if an error occurred
    */
    DLLLOCAL int serveFastRoute(const QoreHashNode* hdr, const QoreHashNode* hdr_info, QoreHashNode*& info,
        ExceptionSink* xsink);

    //! Answers the request with a fast route of the socket from the raw header bytes, before any hash is built
    /** The strict parser of the core (HttpFastRequestParser) reads the bytes; a request that it rejects is left to
        the normal parser (and then to serveFastRoute()).  If it accepts the request and no route answers it,
        \c fast_decided is set, so that the request is not matched again after the normal parse.

        @param data the bytes of the request header, through the empty line
        @param size the number of bytes
        @param info set to the poll info to return when the request was answered
        @param xsink exception sink

        @return 0 if the request was not answered, 1 if it was (return \a info), -1 if an error occurred
    */
    DLLLOCAL int serveFastRaw(const char* data, size_t size, QoreHashNode*& info, ExceptionSink* xsink);

    //! Starts sending the response of a fast route with this operation's send phase
    /** @return 1 (return \a info) or -1 if an error occurred */
    DLLLOCAL int startFastSend(std::shared_ptr<const std::string> wire, bool close_after, QoreHashNode*& info,
            ExceptionSink* xsink);

    // true when the raw parser accepted the request and no route answered it
    bool fast_decided = false;

    // true while the response of a fast route to a request with Connection: close is sent: the operation then ends
    bool fast_close = false;

    //! Waits for the next request after a response, or ends (Phase::Closed) if the server drains the connection
    DLLLOCAL QoreHashNode* enterIdle(ExceptionSink* xsink);

    //! true once the operation has sent a response (see enterIdle()): a draining server closes the connection if no
    //! request has arrived after it; the first request of a new connection is served
    bool responded = false;

    //! true while the response that the operation was created for has not been sent completely; false while the
    //! response of a fast route is sent (see getStateImpl())
    bool own_response = false;
    int64 send_bytes = 0;

    DLLLOCAL virtual bool abortNeedsClose() const override {
        return true;
    }
};

//! Poll operation to send InputStream data over a socket
/** State machine: reading-chunk -> sending-chunk -> done

    @since %Qore 3.0
*/
class SocketSendInputStreamPollOperation : public SocketPollSocketOperationBase {
public:
    DLLLOCAL SocketSendInputStreamPollOperation(ExceptionSink* xsink, QoreSocketObject* sock,
        InputStream* input_stream, QoreObject* input_stream_obj, int64 size, int timeout_ms,
        bool emit_data_events = true);
    DLLLOCAL SocketSendInputStreamPollOperation(ExceptionSink* xsink, QoreSocketObject* sock,
        InputStream* input_stream, QoreObject* input_stream_obj, int64 size, int timeout_ms,
        bool emit_data_events, bool defer_init);

    DLLLOCAL void deref(ExceptionSink* xsink) override {
        if (ROdereference()) {
            qore_socket_poll_claim::release(this);
            poll_state.reset();
            if (input_stream) {
                stream_claim.release(*input_stream, xsink);
            }
            if (input_stream_obj) {
                input_stream_obj->deref(xsink);
                input_stream_obj = nullptr;
            }
            sock->deref(xsink);
            delete this;
        }
    }

    DLLLOCAL virtual bool goalReached() const override {
        return phase == Phase::Done;
    }

    DLLLOCAL virtual QoreHashNode* continuePoll(ExceptionSink* xsink) override;

    DLLLOCAL virtual const char* getStateImpl() const override {
        switch (phase) {
            case Phase::ReadChunk: return "reading-chunk";
            case Phase::SendChunk: return "sending-chunk";
            case Phase::Done: return "done";
            case Phase::Error: return "error";
            default: return "unknown";
        }
    }

    DLLLOCAL virtual void abort(ExceptionSink* xsink) override {
        if (input_stream) {
            stream_claim.release(*input_stream, xsink);
        }
        input_stream = nullptr;
        if (input_stream_obj) {
            input_stream_obj->deref(xsink);
            input_stream_obj = nullptr;
        }
        current_chunk = nullptr;
        SocketPollSocketOperationBase::abort(xsink);
    }

private:
    //! Continues the operation; see continuePoll()
    DLLLOCAL QoreHashNode* continuePollIntern(ExceptionSink* xsink);
    enum class Phase { ReadChunk, SendChunk, Done, Error };

    DLLLOCAL void init(ExceptionSink* xsink, bool defer_init);
    DLLLOCAL int initLocked(ExceptionSink* xsink);
    DLLLOCAL QoreHashNode* getPollInfo(ExceptionSink* xsink, int events, bool stream_wait = false);
    DLLLOCAL int64 getNextChunkSize() const;
    DLLLOCAL void complete(ExceptionSink* xsink);
    DLLLOCAL bool checkTimeout(ExceptionSink* xsink);
    DLLLOCAL void clearTimeout();

    Phase phase = Phase::ReadChunk;
    SimpleRefHolder<InputStream> input_stream;
    QoreObject* input_stream_obj = nullptr;
    int64 size = -1;
    int64 bytes_sent = 0;
    int timeout_ms = -1;
    int64 wait_deadline_ms = 0;
    int stream_fd = -1;
    bool is_pollable = true;
    PollOperationStreamClaim stream_claim;
    bool emit_data_events = true;
    bool socket_data_sent = false;
    bool initialized = false;
    bool controller_deferred_init = false;
    int controller_deferred_tid = -1;
    SimpleRefHolder<BinaryNode> current_chunk;

    DLLLOCAL virtual bool abortNeedsClose() const override {
        return socket_data_sent || bytes_sent > 0;
    }
};

//! Poll operation to send an InputStream as HTTP chunked body data
/** State machine: reading-chunk -> sending-chunk -> done

    @since %Qore 3.0
*/
class SocketSendHttpChunkedInputStreamPollOperation : public SocketPollSocketOperationBase {
public:
    DLLLOCAL SocketSendHttpChunkedInputStreamPollOperation(ExceptionSink* xsink, QoreSocketObject* sock,
        InputStream* input_stream, QoreObject* input_stream_obj, size_t max_chunk_size, int timeout_ms,
        bool send_terminal_chunk, int source = QORE_SOURCE_SOCKET);
    DLLLOCAL SocketSendHttpChunkedInputStreamPollOperation(ExceptionSink* xsink, QoreSocketObject* sock,
        InputStream* input_stream, QoreObject* input_stream_obj, size_t max_chunk_size, int timeout_ms,
        bool send_terminal_chunk, int source, bool defer_init);

    DLLLOCAL void deref(ExceptionSink* xsink) override {
        if (ROdereference()) {
            qore_socket_poll_claim::release(this);
            poll_state.reset();
            if (input_stream) {
                stream_claim.release(*input_stream, xsink);
            }
            if (input_stream_obj) {
                input_stream_obj->deref(xsink);
                input_stream_obj = nullptr;
            }
            sock->deref(xsink);
            delete this;
        }
    }

    DLLLOCAL virtual bool goalReached() const override {
        return phase == Phase::Done;
    }

    DLLLOCAL virtual QoreHashNode* continuePoll(ExceptionSink* xsink) override;

    DLLLOCAL virtual const char* getStateImpl() const override {
        switch (phase) {
            case Phase::ReadChunk: return "reading-chunk";
            case Phase::SendChunk: return "sending-chunk";
            case Phase::Done: return "done";
            case Phase::Error: return "error";
            default: return "unknown";
        }
    }

    DLLLOCAL virtual void abort(ExceptionSink* xsink) override {
        if (input_stream) {
            stream_claim.release(*input_stream, xsink);
        }
        input_stream = nullptr;
        if (input_stream_obj) {
            input_stream_obj->deref(xsink);
            input_stream_obj = nullptr;
        }
        current_chunk = nullptr;
        SocketPollSocketOperationBase::abort(xsink);
    }

private:
    //! Continues the operation; see continuePoll()
    DLLLOCAL QoreHashNode* continuePollIntern(ExceptionSink* xsink);
    enum class Phase { ReadChunk, SendChunk, Done, Error };

    DLLLOCAL void init(ExceptionSink* xsink, bool defer_init);
    DLLLOCAL int initLocked(ExceptionSink* xsink);
    DLLLOCAL QoreHashNode* getPollInfo(ExceptionSink* xsink, int events, bool stream_wait = false);
    DLLLOCAL void complete(ExceptionSink* xsink);
    DLLLOCAL bool checkTimeout(ExceptionSink* xsink);
    DLLLOCAL void clearTimeout();

    Phase phase = Phase::ReadChunk;
    SimpleRefHolder<InputStream> input_stream;
    QoreObject* input_stream_obj = nullptr;
    size_t max_chunk_size = 0;
    int timeout_ms = -1;
    int64 wait_deadline_ms = 0;
    int stream_fd = -1;
    bool is_pollable = true;
    PollOperationStreamClaim stream_claim;
    bool send_terminal_chunk = true;
    bool socket_data_sent = false;
    bool initialized = false;
    bool controller_deferred_init = false;
    int controller_deferred_tid = -1;
    int source = QORE_SOURCE_SOCKET;
    SimpleRefHolder<BinaryNode> current_chunk;
    size_t current_data_offset = 0;
    size_t current_data_size = 0;
    int64 bytes_sent = 0;
    bool current_terminal_chunk = false;

    DLLLOCAL virtual bool abortNeedsClose() const override {
        return socket_data_sent;
    }
};

//! Poll operation to receive socket data and write it to an OutputStream
/** State machine: receiving-chunk -> writing-chunk -> done

    @since %Qore 3.0
*/
class SocketRecvOutputStreamPollOperation : public SocketPollSocketOperationBase {
public:
    DLLLOCAL SocketRecvOutputStreamPollOperation(ExceptionSink* xsink, QoreSocketObject* sock,
        OutputStream* output_stream, QoreObject* output_stream_obj, int64 size, int timeout_ms,
        bool emit_data_events = true);
    DLLLOCAL SocketRecvOutputStreamPollOperation(ExceptionSink* xsink, QoreSocketObject* sock,
        OutputStream* output_stream, QoreObject* output_stream_obj, int64 size, int timeout_ms,
        bool emit_data_events, bool defer_init);

    DLLLOCAL void deref(ExceptionSink* xsink) override {
        if (ROdereference()) {
            qore_socket_poll_claim::release(this);
            poll_state.reset();
            if (output_stream) {
                stream_claim.release(*output_stream, xsink);
            }
            if (output_stream_obj) {
                output_stream_obj->deref(xsink);
                output_stream_obj = nullptr;
            }
            sock->deref(xsink);
            delete this;
        }
    }

    DLLLOCAL virtual bool goalReached() const override {
        return phase == Phase::Done;
    }

    DLLLOCAL virtual QoreHashNode* continuePoll(ExceptionSink* xsink) override;

    DLLLOCAL virtual const char* getStateImpl() const override {
        switch (phase) {
            case Phase::RecvChunk: return "receiving-chunk";
            case Phase::WriteChunk: return "writing-chunk";
            case Phase::Done: return "done";
            case Phase::Error: return "error";
            default: return "unknown";
        }
    }

    DLLLOCAL virtual void abort(ExceptionSink* xsink) override {
        if (output_stream) {
            stream_claim.release(*output_stream, xsink);
        }
        output_stream = nullptr;
        if (output_stream_obj) {
            output_stream_obj->deref(xsink);
            output_stream_obj = nullptr;
        }
        current_chunk = nullptr;
        SocketPollSocketOperationBase::abort(xsink);
    }

private:
    //! Continues the operation; see continuePoll()
    DLLLOCAL QoreHashNode* continuePollIntern(ExceptionSink* xsink);
    enum class Phase { RecvChunk, WriteChunk, Done, Error };

    DLLLOCAL void init(ExceptionSink* xsink, bool defer_init);
    DLLLOCAL int initLocked(ExceptionSink* xsink);
    DLLLOCAL QoreHashNode* getPollInfo(ExceptionSink* xsink, int events, bool output_wait = false);
    DLLLOCAL int64 getNextChunkSize() const;
    DLLLOCAL void complete(ExceptionSink* xsink);
    DLLLOCAL bool checkTimeout(ExceptionSink* xsink);
    DLLLOCAL void clearTimeout();

    Phase phase = Phase::RecvChunk;
    SimpleRefHolder<OutputStream> output_stream;
    QoreObject* output_stream_obj = nullptr;
    int64 size = -1;
    int64 bytes_received = 0;
    int timeout_ms = -1;
    int64 wait_deadline_ms = 0;
    int output_fd = -1;
    bool is_pollable = true;
    PollOperationStreamClaim stream_claim;
    bool emit_data_events = true;
    bool initialized = false;
    bool controller_deferred_init = false;
    int controller_deferred_tid = -1;
    SimpleRefHolder<BinaryNode> current_chunk;
    size_t write_offset = 0;

    DLLLOCAL virtual bool abortNeedsClose() const override {
        return bytes_received > 0 || current_chunk;
    }
};

//! Poll operation to write already-received data to an OutputStream
/** State machine: writing -> done

    @since %Qore 3.0
*/
class SocketWriteOutputStreamPollOperation : public SocketPollOperationBase, public SocketPollOperationMembers,
        public QorePollStepGate {
public:
    DLLLOCAL SocketWriteOutputStreamPollOperation(ExceptionSink* xsink, QoreSocketObject* sock,
        OutputStream* output_stream, QoreObject* output_stream_obj, BinaryNode* data, int timeout_ms);

    DLLLOCAL void deref(ExceptionSink* xsink) override {
        if (ROdereference()) {
            if (output_stream) {
                stream_claim.release(*output_stream, xsink);
            }
            if (output_stream_obj) {
                output_stream_obj->deref(xsink);
                output_stream_obj = nullptr;
            }
            sock->deref(xsink);
            delete this;
        }
    }

    DLLLOCAL virtual bool goalReached() const override {
        return phase == Phase::Done;
    }

    DLLLOCAL virtual QoreHashNode* continuePoll(ExceptionSink* xsink) override;

    DLLLOCAL virtual const char* getStateImpl() const override {
        switch (phase) {
            case Phase::Write: return "writing";
            case Phase::Done: return "done";
            case Phase::Error: return "error";
            default: return "unknown";
        }
    }

    DLLLOCAL virtual void abort(ExceptionSink* xsink) override {
        if (output_stream) {
            stream_claim.release(*output_stream, xsink);
        }
        output_stream = nullptr;
        bool close_socket = data && data->size();
        data = nullptr;
        if (close_socket) {
            sock->closeIo(xsink);
        }
        phase = Phase::Error;
    }

private:
    //! Continues the operation; see continuePoll()
    DLLLOCAL QoreHashNode* continuePollIntern(ExceptionSink* xsink);
    enum class Phase { Write, Done, Error };

    DLLLOCAL QoreHashNode* getPollInfo(ExceptionSink* xsink);
    DLLLOCAL void complete(ExceptionSink* xsink);
    DLLLOCAL bool checkTimeout(ExceptionSink* xsink);
    DLLLOCAL void clearTimeout();

    QoreSocketObject* sock = nullptr;
    SimpleRefHolder<OutputStream> output_stream;
    QoreObject* output_stream_obj = nullptr;
    SimpleRefHolder<BinaryNode> data;
    size_t write_offset = 0;
    int timeout_ms = -1;
    int64 wait_deadline_ms = 0;
    int output_fd = -1;
    bool is_pollable = true;
    PollOperationStreamClaim stream_claim;
    Phase phase = Phase::Write;
};

//! Poll operation to send HTTP response headers + stream InputStream body + optionally idle+read next header
/** State machine:
    SendHeaders -> StreamBody -> [Idle -> ReadingHeader -> Complete | Timeout]  (fused=true)
                              -> [Complete]                                     (fused=false)

    @since %Qore 3.0
*/
class SocketSendStreamAndReadHeaderPollOperation final : public SocketPollSocketOperationBase,
        public QorePollOperationValues {
public:
    //! Returns bytes delivered in the current response, or -1 after the send phase.
    DLLLOCAL int64 getResponseSendProgress(bool& waiting_for_socket) const;

    DLLLOCAL SocketSendStreamAndReadHeaderPollOperation(ExceptionSink* xsink, BinaryNode* header_data,
        QoreSocketObject* sock, InputStream* input_stream, QoreObject* input_stream_obj,
        int64 content_length, int64 idle_timeout_ms, bool fused, bool chunked = false);

    DLLLOCAL void deref(ExceptionSink* xsink) override {
        if (ROdereference()) {
            qore_socket_poll_claim::release(this);
            poll_state.reset();
            if (input_stream) {
                stream_claim.release(*input_stream, xsink);
            }
            input_stream_obj.release(xsink);
            sock->deref(xsink);
            delete this;
        }
    }

    DLLLOCAL virtual bool goalReached() const override {
        return phase == Phase::Complete || phase == Phase::Timeout || phase == Phase::Closed;
    }

    DLLLOCAL bool needsCloseOnComplete() const override {
        return phase == Phase::Closed;
    }

    DLLLOCAL virtual const char* getStateImpl() const override;
    DLLLOCAL virtual QoreHashNode* continuePoll(ExceptionSink* xsink) override;
    DLLLOCAL virtual QoreValue getOutput() const override;

    DLLLOCAL virtual void abort(ExceptionSink* xsink) override {
        header_data.discard();
        if (input_stream) {
            stream_claim.release(*input_stream, xsink);
        }
        input_stream = nullptr;
        input_stream_obj.release(xsink);
        current_chunk = nullptr;
        qore_poll_output_set(this, header_output, static_cast<QoreHashNode*>(nullptr), xsink);
        SocketPollSocketOperationBase::abort(xsink);
    }

    //! gives the object of the stream (qore#9732)
    DLLLOCAL int getValuesForCheck(QoreListNode& values) const override {
        return input_stream_obj.getValuesForCheck(values);
    }

private:
    //! Continues the operation; see continuePoll()
    DLLLOCAL QoreHashNode* continuePollIntern(ExceptionSink* xsink);
    enum class Phase { SendHeaders, StreamBody, Idle, ReadingHeader, Complete, Timeout, Closed, Error };
    Phase phase = Phase::SendHeaders;

    // SendHeaders phase: pre-serialized HTTP response headers
    SimpleRefHolder<SimpleValueQoreNode> header_data;
    const char* hdr_buf;
    size_t hdr_size;

    // StreamBody phase: InputStream body source
    SimpleRefHolder<InputStream> input_stream;
    PollOperationStreamObject input_stream_obj;  //!< Strong ref to InputStream QoreObject (prevents GC)
    int64 content_length;       //!< -1 for chunked encoding (stream until EOF)
    int64 bytes_sent = 0;
    int stream_fd = -1;
    bool is_pollable = true;
    PollOperationStreamClaim stream_claim;
    bool chunked_encoding = false; //!< True when using HTTP chunked Transfer-Encoding
    bool sent_terminal_chunk = false; //!< True after sending "0\r\n\r\n"
    SimpleRefHolder<BinaryNode> current_chunk;

    // Idle + ReadHeader phases
    bool fused;
    //! true once the response has been sent and the operation waits for the next request (see enterIdle()): an error
    //! after that is one of the connection or of the next request
    bool responded = false;

    //! Waits for the next request after a response, or ends (Phase::Closed) if the server drains the connection
    DLLLOCAL QoreHashNode* enterIdle(ExceptionSink* xsink);
    //! the idle deadline on the monotonic clock in ms: given to the constructor, and restarted when the response has
    //! been sent (see enterIdle())
    int64 idle_timeout_ms;
    //! the idle time (TTL) in ms: the time from the construction to the deadline given to it (qore#7488)
    int64 idle_ttl_ms;
    mutable ReferenceHolder<QoreHashNode> header_output;

    DLLLOCAL virtual bool abortNeedsClose() const override {
        return true;
    }
};

// HTTP/2 client multiplex poll operation states
constexpr int H2C_NONE = 0;
constexpr int H2C_SEND_PREFACE = 1;
constexpr int H2C_RECV_PREFACE = 2;
constexpr int H2C_READING = 3;
constexpr int H2C_RESPONSE_READY = 4;
constexpr int H2C_CLOSED = 5;

//! Poll operation for HTTP/2 client multiplexed connection handling
/** This poll operation manages an HTTP/2 client connection with multiple concurrent streams:
    1. Exchange connection preface (SETTINGS frames)
    2. Continuously read HTTP/2 frames
    3. Dispatch completed responses to registered stream callbacks
    4. Support submitting new requests while reading responses

    Unlike the server-side operation, this operation:
    - Queues completed responses for retrieval via getOutput()
    - Supports continuous reading mode for true multiplexing
    - goalReached() returns true when a response is ready or connection closed

    @since Qore 3.0
*/
class SocketHttp2ClientMultiplexPollOperation : public SocketPollSocketOperationBase {
public:
    DLLLOCAL SocketHttp2ClientMultiplexPollOperation(ExceptionSink* xsink, QoreSocketObject* sock);

    DLLLOCAL ~SocketHttp2ClientMultiplexPollOperation();

    DLLLOCAL void deref(ExceptionSink* xsink) override {
        if (ROdereference()) {
            qore_socket_poll_claim::release(this);
            poll_state.reset();
            sock->deref(xsink);
            delete this;
        }
    }

    //! Returns true when a response is ready or connection is closed
    DLLLOCAL virtual bool goalReached() const override {
        AutoLocker al(response_lock);
        return !completed_responses.empty() || h2_state.load(std::memory_order_acquire) == H2C_CLOSED;
    }

    DLLLOCAL virtual QoreHashNode* continuePoll(ExceptionSink* xsink) override;

    //! Returns true once the peer's SETTINGS frame has been processed; call on the thread that runs continuePoll()
    DLLLOCAL bool isRemoteSettingsReceived() const {
        return h2_session && h2_session->isRemoteSettingsReceived();
    }

    //! Returns true once the peer's GOAWAY frame has been processed; call on the thread that runs continuePoll()
    /** The connection then takes no new request; the streams the peer accepted are still answered.
    */
    DLLLOCAL bool isGoawayReceived() const {
        return h2_session && h2_session->isGoawayReceived();
    }

    //! Returns a description of the connection-error GOAWAY sent by the client (e.g. "PROTOCOL_ERROR (1)"), or ""
    DLLLOCAL std::string getGoawayErrorSentDescription() const {
        return h2_session ? h2_session->getGoawayErrorSentDescription() : std::string();
    }

    //! Resets a stream whose response nobody takes any more; the next pass sends the RST_STREAM frame
    /** I/O thread only
    */
    DLLLOCAL void resetStream(int32_t stream_id) {
        if (h2_session) {
            h2_session->submitRstStream(stream_id, NGHTTP2_CANCEL, nullptr);
        }
    }

    //! Releases the records of a stream that the application is done with; see Http2Session::releaseStream()
    /** I/O thread only
    */
    DLLLOCAL void releaseStream(int32_t stream_id) {
        if (h2_session) {
            h2_session->releaseStream(stream_id);
        }
    }

    //! Collects the response header of each stream whose header arrived and has not been reported
    /** @see Http2Session::takeResponseHeaderEvents()

        @since %Qore 3.0
    */
    DLLLOCAL void takeResponseHeaderEvents(const std::unordered_set<int32_t>& stream_ids,
        std::vector<Http2ResponseHeaderEvent>& out);

#ifdef DEBUG
    //! Sets whether the next pass holds the data of streaming responses in the session; I/O thread only
    /** Set by the read pass of the client's poll operation from its decision for the pass, so that the hold is read
        once per pass
    */
    DLLLOCAL void dbgSetOutputsHeld(bool held) {
        dbg_outputs_held = held;
    }

    //! Returns true if the next pass has output to send; I/O thread only
    DLLLOCAL bool dbgHasOutput() const {
        return h2_session && (h2_session->wantWrite() || h2_session->hasPendingData());
    }

    //! Returns the number of streaming streams whose data the session buffers
    DLLLOCAL size_t dbgStreamingDataCount() const {
        return h2_session ? h2_session->dbgStreamingDataCount() : 0;
    }
#endif

    //! Returns the number of completed responses that getOutput() has not returned yet
    DLLLOCAL size_t completedResponseCount() const {
        AutoLocker al(response_lock);
        return completed_responses.size();
    }

    //! Returns the next completed response, or NOTHING if none available
    DLLLOCAL virtual QoreValue getOutput() const override {
        AutoLocker al(response_lock);
        if (completed_responses.empty()) {
            return QoreValue();
        }
        // Return and remove the first response
        QoreHashNode* response = completed_responses.front();
        completed_responses.pop_front();
        return response;
    }

    DLLLOCAL virtual const char* getStateImpl() const override {
        switch (h2_state.load(std::memory_order_acquire)) {
            case H2C_NONE: return "none";
            case H2C_SEND_PREFACE: return "sending-preface";
            case H2C_RECV_PREFACE: return "receiving-preface";
            case H2C_READING: return "reading-frames";
            case H2C_RESPONSE_READY: return "response-ready";
            case H2C_CLOSED: return "closed";
            default: return "unknown";
        }
    }

    //! Returns true if the connection is still open for multiplexing
    DLLLOCAL bool isOpen() const { return h2_state.load(std::memory_order_acquire) != H2C_CLOSED; }

    //! Closes the operation; can run on any thread (see h2_state)
    DLLLOCAL virtual void abort(ExceptionSink* xsink) override {
        h2_state.store(H2C_CLOSED, std::memory_order_release);
        SocketPollSocketOperationBase::abort(xsink);
    }

private:
    //! Writes the pending output; a write that the peer's close made fail gives the TLS alert that the peer sent before
    /** @param xsink for the exception raised
        @param preface true if the connection preface is sent

        @return as Http2Session::sendPendingData()
    */
    DLLLOCAL int sendOutput(ExceptionSink* xsink, bool preface = false);

#ifdef DEBUG
    //! true if the current pass holds the data of streaming responses (see dbgSetOutputsHeld())
    bool dbg_outputs_held = false;
#endif

    Http2SessionPtr h2_session;
    //! The state of the connection
    /** Atomic: abort() sets it to H2C_CLOSED on the thread that calls it, which can be any thread while the I/O
        thread runs continuePoll() (the Qore-level abort() of Http2ClientPollOperationBase; issue #7699); the
        transitions of continuePoll() do not replace H2C_CLOSED (see advanceState())
    */
    std::atomic<int> h2_state{H2C_NONE};

    //! Changes the state from \a from to \a to, unless it changed meanwhile (an abort() closed the operation)
    /** @return true if the state was changed, false if it was not \a from
    */
    DLLLOCAL bool advanceState(int from, int to) {
        return h2_state.compare_exchange_strong(from, to, std::memory_order_acq_rel, std::memory_order_acquire);
    }
    bool peer_closed = false;

    //! Queue of completed responses (thread-safe)
    mutable std::deque<QoreHashNode*> completed_responses;
    mutable QoreThreadLock response_lock;

    //! Shared state for safe callback handling during destruction
    /** This struct is captured by the stream completion callback lambda (via shared_ptr).
        The mutex ensures that:
        1. The guard flag is only checked/modified while holding the mutex
        2. The destructor waits for any in-flight callback to complete
        3. No TOCTOU race between checking the flag and using 'this'
    */
    struct CallbackGuard {
        std::mutex mutex;
        bool destroyed = false;
    };
    std::shared_ptr<CallbackGuard> callback_guard = std::make_shared<CallbackGuard>();

    DLLLOCAL virtual bool abortNeedsClose() const override { return true; }

    //! Initialize HTTP/2 client session
    DLLLOCAL int initSession(ExceptionSink* xsink);

    //! Callback invoked when a stream completes
    DLLLOCAL void onStreamComplete(int32_t stream_id, Http2StreamInfo* stream, ExceptionSink* xsink);

    //! Queues the header and the data that a streaming stream received and did not deliver before its reset
    /** The outputs precede the stream's error output, which the caller queues next (qore#8130); see
        Http2Session::takeStreamingUndelivered()
    */
    DLLLOCAL void queueStreamingUndelivered(int32_t stream_id, ExceptionSink* xsink);
};

//! Poll operation for non-blocking UDP recvfrom()
/** Receives a single UDP datagram and captures the source address.
    Output is a hash with: data (binary), address (string), port (int),
    family (int), familystr (string).

    @since %Qore 3.0
*/
class SocketRecvFromPollOperation : public SocketPollSocketOperationBase {
public:
    DLLLOCAL SocketRecvFromPollOperation(ExceptionSink* xsink, size_t max_size, QoreSocketObject* sock);

    DLLLOCAL void deref(ExceptionSink* xsink) override {
        if (ROdereference()) {
            qore_socket_poll_claim::release(this);
            poll_state.reset();
            sock->deref(xsink);
            delete this;
        }
    }

    DLLLOCAL virtual bool goalReached() const override {
        return received;
    }

    DLLLOCAL virtual const char* getStateImpl() const override {
        return received ? "received" : "receiving";
    }

    DLLLOCAL virtual QoreValue getOutput() const override {
        QorePollOutputLocker ol(this);
        return output ? output->hashRefSelf() : QoreValue();
    }

    DLLLOCAL virtual QoreHashNode* continuePoll(ExceptionSink* xsink) override;

    DLLLOCAL virtual void abort(ExceptionSink* xsink) override {
        qore_poll_output_set(this, output, static_cast<QoreHashNode*>(nullptr), xsink);
        SocketPollSocketOperationBase::abort(xsink);
    }

private:
    size_t max_size;
    bool received = false;
    mutable ReferenceHolder<QoreHashNode> output;

    DLLLOCAL virtual bool abortNeedsClose() const override {
        return false;  // UDP is connectionless, no need to close on abort
    }
};

//! Poll operation for non-blocking UDP sendto()
/** Sends a datagram to the specified destination address.

    @since %Qore 3.0
*/
class SocketSendToPollOperation : public SocketPollSocketOperationBase {
public:
    //! "data" must be passed already referenced; ownership transfers to the poll state
    DLLLOCAL SocketSendToPollOperation(ExceptionSink* xsink, const char* host, int port, int family,
        BinaryNode* data, QoreSocketObject* sock);
    DLLLOCAL ~SocketSendToPollOperation() override;

    DLLLOCAL void deref(ExceptionSink* xsink) override {
        if (ROdereference()) {
            cleanup(xsink);
            delete this;
        }
    }

    DLLLOCAL virtual bool goalReached() const override {
        return sent;
    }

    DLLLOCAL virtual const char* getStateImpl() const override {
        if (sent) {
            return "sent";
        }
        return resolver ? "resolving" : "sending";
    }

    DLLLOCAL virtual QoreHashNode* continuePoll(ExceptionSink* xsink) override;
    DLLLOCAL virtual void abort(ExceptionSink* xsink) override;

private:
    DLLLOCAL void cleanup(ExceptionSink* xsink);
    DLLLOCAL QoreHashNode* getResolverPollInfo(ExceptionSink* xsink) const;
    DLLLOCAL int startSendToPollState(ExceptionSink* xsink);

    std::unique_ptr<QoreCaresAddrInfoResolver> resolver;
    std::string host;
    std::string service;
    int family = AF_UNSPEC;
    BinaryNode* data = nullptr;
    size_t data_size = 0;
    struct sockaddr_storage dest_addr{};
    socklen_t dest_addr_len = 0;
    bool sent = false;
    //! The sandbox that governs the destination, resolved on the thread that creates the operation
    SimpleRefHolder<QoreSandboxManager> sandbox_manager;

    DLLLOCAL virtual bool abortNeedsClose() const override {
        return false;  // UDP is connectionless, no need to close on abort
    }
};

//! QUIC poll operation state machine states
enum class QCS : int {
    NONE = 0,            //!< initial state
    HANDSHAKE_SEND = 1,  //!< sending handshake packets
    HANDSHAKE_RECV = 2,  //!< receiving handshake packets
    SETUP_HTTP3 = 3,     //!< setting up HTTP/3 layer
    READING = 4,         //!< reading request/response packets
    REQUEST_READY = 5,   //!< HTTP/3 request ready (server)
    RESPONSE_READY = 6,  //!< HTTP/3 response ready (client)
    SENDING = 7,         //!< sending response/request data
    FLUSHING = 8,        //!< flushing pending QUIC packets
    SENT = 9,            //!< response sent
    CLOSED = 10,         //!< connection closed
    HEADERS_READY = 11,  //!< HTTP/3 headers received (headers-only mode)
};

//! A send of QUIC datagrams kept some for a send after a delay, as it failed with ENOBUFS (see QuicSendBackoff)
/** Returned by the sendPendingPackets() of the QUIC response operations; the operation polls for input with the
    earlier of QuicSession::getSendRetryAt() and the connection's next timer as its timeout, as POLLOUT would spin
    (qore#7414)
*/
static constexpr int QUIC_SEND_BACKOFF = (1 << 8);

//! Poll operation for QUIC client: handshake + HTTP/3 request/response
/** Creates a QUIC connection, performs the TLS 1.3 handshake over QUIC,
    sets up HTTP/3, submits a request, and reads the response.

    @since %Qore 3.0
*/
class SocketQuicClientPollOperation : public SocketPollSocketOperationBase {
public:
    //! @param handshake_timeout_ns optional handshake deadline in nanoseconds
    //!     (0 = disabled); when >0, continuePoll() fails with QUIC-HANDSHAKE-TIMEOUT
    //!     if the handshake has not reached SETUP_HTTP3 by this elapsed time
    //! @param bind_unbound if true, the socket does not have to be open: an unbound socket is bound by the
    //!     operation, once the remote address is resolved, to the wildcard address of the remote address's family,
    //!     with the network policy check of a bind; nothing that can block runs in the thread that creates the
    //!     operation.  If false, the socket must be an open UDP socket.
    //! @param avoid_families address families (AF_INET, AF_INET6) to try last if the remote host has an address in
    //!     another family: the addresses in these families follow the others in the order of the connection
    //!     attempts (see @ref race_addrs_); used only when the socket is not bound
    DLLLOCAL SocketQuicClientPollOperation(ExceptionSink* xsink, QoreSocketObject* sock,
                                           const char* host, uint16_t port, int family,
                                           int64_t handshake_timeout_ns = 0,
                                           bool bind_unbound = false,
                                           std::vector<int> avoid_families = std::vector<int>(),
                                           bool http_client = false);
    DLLLOCAL ~SocketQuicClientPollOperation() override;

    DLLLOCAL void deref(ExceptionSink* xsink) override {
        if (ROdereference()) {
            qore_socket_poll_claim::release(this);
            poll_state.reset();
            // released if the error was never raised
            pending_arg_.discard(xsink);
            pending_arg_ = QoreValue();
            // the attempts' sessions refer to the socket, which can be released below; the peers are told
            releaseAttempts();
            sock->deref(xsink);
            delete this;
        }
    }

    DLLLOCAL virtual bool goalReached() const override {
        return qcs_state == QCS::RESPONSE_READY || qcs_state == QCS::CLOSED;
    }

    DLLLOCAL virtual const char* getStateImpl() const override;
    DLLLOCAL virtual QoreValue getOutput() const override;
    //! Continues the operation with its poll lock held (see @ref poll_mtx_)
    DLLLOCAL virtual QoreHashNode* continuePoll(ExceptionSink* xsink) override;

    //! Takes the next completed stream as the output of the operation
    /** @return false if there is none: also if the session has entries of streams that were cancelled after they had
        completed, which are removed
    */
    DLLLOCAL bool takeCompletedStream();

    //! Reports the stream taken by takeCompletedStream() as the result of the step, and sends what is pending
    /** The operation has reached its goal then, also if the session has closed: the close is reported by the call that
        finds no more completed streams.

        @param xsink for exception handling

        @return always nullptr: a poll info would have the caller wait for the socket with the output stored
    */
    DLLLOCAL QoreHashNode* deliverCompletedStream(ExceptionSink* xsink);

    //! Ends the reading of a session that has closed: gives a completed stream that is left, or else ends the operation
    /** Another thread can add an entry at any time of the step, after the last look for one: a request marks its stream
        as streaming when the response headers have arrived (QuicSession::setStreamStreaming()).  The entry is looked
        for after the close was seen.  Called with the socket's lock held.

        @param xsink for exception handling

        @return always nullptr
    */
    DLLLOCAL QoreHashNode* endReadingLocked(ExceptionSink* xsink);

    //! Ends the operation without more I/O: its next calls give the completed streams that are left, and then its end
    /** For an operation whose socket cannot be used any more; the state is \c "closed" when no stream is left
    */
    DLLLOCAL void endWithoutIo();

    //! Aborts the operation: sends what the application submitted and a CONNECTION_CLOSE, ends the session and
    //! closes the operation's UDP socket
    /** Can be called from any thread, as HTTP/3 client poll operations do (Http3ClientPollOperationPriv::abort()):
        it takes the operation's poll lock (see @ref poll_mtx_), so it waits for a pass of the thread that drives the
        operation to end
    */
    DLLLOCAL virtual void abort(ExceptionSink* xsink) override;

    //! Get the QuicSession
    /** Can be called from any thread: the session is replaced and released with the operation's poll lock held
    */
    DLLLOCAL std::shared_ptr<QuicSession> getSession() const {
        std::lock_guard<std::mutex> lck(session_mtx_);
        return quic_session;
    }

    //! Check if connection is still open
    /** Can be called from any thread
    */
    DLLLOCAL bool isOpen() const {
        if (qcs_state == QCS::CLOSED || no_io_.load(std::memory_order_acquire)) {
            return false;
        }
        std::shared_ptr<QuicSession> session = getSession();
        return session && !session->isClosed();
    }

    //! Returns the address family of the connection, or AF_UNSPEC if it is not known yet
    /** While the connection attempts of an address family race run (see @ref race_addrs_), the family is not known:
        it is the family of the attempt that wins the race, or, if every attempt fails, the family of the attempt
        whose error is reported.

        Can be called from any thread
    */
    DLLLOCAL int getAddressFamily() const { return address_family_.load(std::memory_order_acquire); }

    //! Returns true once the QUIC handshake of the connection has completed, also after it has closed
    /** Can be called from any thread; set before the HTTP/3 layer is set up, so an error raised while it is set up
        (such as \c QUIC-SEND-ERROR) is known to be raised after the server was reached
    */
    DLLLOCAL bool isHandshakeComplete() const { return handshake_completed_.load(std::memory_order_acquire); }

    //! Migrate the QUIC connection to a new socket (client-side active migration)
    /** Creates a new connected UDP socket, calls QuicSession::initiateMigration(),
        and swaps the fd on the underlying socket object.  Takes the operation's poll lock (see @ref poll_mtx_): it
        can be called by an application thread, and must not be called by a thread that holds it.

        @param xsink exception sink
        @param conn_id_blocked if not null, set to true instead of raising an exception when the peer has provided
        no spare connection ID for a new path (see QuicSession::initiateMigration()); nothing is changed then
        @return 0 on success, 1 if the migration was not made for lack of a spare connection ID (only with
        \a conn_id_blocked), -1 on error
    */
    DLLLOCAL int migrateConnection(ExceptionSink* xsink, bool* conn_id_blocked = nullptr);

private:
    //! A connection attempt of the address family race of an unbound socket (RFC 8305); see @ref race_addrs_
    /** Each attempt has a UDP socket and a QUIC session of its own; the socket is an owned descriptor (see
        qore_owned_descriptor_create()), which the async I/O controller polls as an extra fd of the operation, until
        the attempt wins and the operation's socket takes it over, or until it is released with the attempt.
    */
    struct QuicConnectAttempt {
        //! the attempt's socket, an owned descriptor; reset when the operation's socket takes it over
        std::shared_ptr<QoreSharedDescriptor> owned;
        int fd = -1;
        int family = AF_UNSPEC;
        std::shared_ptr<QuicSession> session;
        struct sockaddr_storage local_addr{};
        socklen_t local_addrlen = 0;
        struct sockaddr_storage remote_addr{};
        socklen_t remote_addrlen = 0;
        //! the time of the next timer of the session
        ngtcp2_tstamp next_expiry = UINT64_MAX;
        //! the end of the grace period after an ICMP refusal; 0 if none is running (see @ref econnrefused_deadline_ns_)
        int64_t econnrefused_deadline_ns = 0;
        int64_t econnrefused_grace_ns = 0;
        //! set if an ICMP refusal arrived and no datagram since
        bool refused = false;
        //! set if the last send found the socket's buffer full
        bool want_write = false;
        //! see QORE_QUIC_TEST_DROP_CLIENT_DATAGRAMS
        int test_datagram_seq = 0;
        //! set once QORE_QUIC_TEST_INJECT_ECONNREFUSED has refused the attempt (debug builds)
        bool test_refusal_injected = false;

        DLLLOCAL QuicConnectAttempt() = default;
        QuicConnectAttempt(const QuicConnectAttempt&) = delete;
        QuicConnectAttempt& operator=(const QuicConnectAttempt&) = delete;

        //! the descriptor is closed now, or by the last I/O thread that has it registered
        DLLLOCAL ~QuicConnectAttempt() {
            session.reset();
            qore_owned_descriptor_release(owned);
        }
    };

    //! continuePoll() with @ref poll_mtx_ held
    DLLLOCAL QoreHashNode* continuePollLocked(ExceptionSink* xsink);

    DLLLOCAL QoreHashNode* continueResolve(ExceptionSink* xsink);
    DLLLOCAL QoreHashNode* getResolverPollInfo(ExceptionSink* xsink) const;
    DLLLOCAL int initializeResolved(ExceptionSink* xsink);

    //! Creates the client session of a connection to the given addresses; the socket's lock must be held
    /** @param enable_0rtt true to resume with a cached session ticket and early data (0-RTT); the attempts of an
        address family race make full handshakes: they would all present the same single-use ticket, and their
        HTTP/3 layer is set up only once one has won (see @ref race_addrs_)
    */
    DLLLOCAL std::shared_ptr<QuicSession> createSessionLocked(const struct sockaddr_storage& local,
            socklen_t local_len, const struct sockaddr_storage& remote, socklen_t remote_len, bool enable_0rtt,
            ExceptionSink* xsink);

    //! Returns true if the socket was closed after the operation was created, while it had no descriptor
    /** A close of a socket without a descriptor only records the close (qore_socket_private::prepareForClose());
        the operation must not give the socket a descriptor afterwards (see adoptWinner())
    */
    DLLLOCAL bool closeRequested() const {
        return !close_requested_at_create_
            && sock->priv->socket->priv->pre_close_interrupt_fired.load(std::memory_order_acquire);
    }

    //! Runs the address family race (see @ref race_addrs_); returns poll info while it runs, nullptr when it is over
    /** When an attempt wins, the operation's socket takes its descriptor and the operation continues in
        QCS::SETUP_HTTP3; when every attempt has failed, the error of the attempt that got furthest is raised.
    */
    DLLLOCAL QoreHashNode* continueRace(ExceptionSink* xsink);
    //! Starts a connection attempt to the given address; returns -1 if an exception was raised
    DLLLOCAL int startAttempt(const SocketResolvedAddrInfo& ai, ExceptionSink* xsink);
    //! Sends and receives the datagrams of an attempt; returns 1 if its handshake completed, 0 if it runs, -1 if it
    //! failed (an exception was raised)
    DLLLOCAL int serviceAttempt(QuicConnectAttempt& a, ExceptionSink* xsink);
    //! Makes the attempt with the given index the operation's connection; returns -1 if an exception was raised
    DLLLOCAL int adoptWinner(size_t idx, ExceptionSink* xsink);
    //! Records the error of a failed attempt for the error of the race and clears it
    DLLLOCAL void recordRaceError(ExceptionSink& ax, int family);
    //! Ends the race: raises the error of the attempt that got furthest
    DLLLOCAL void failRace(ExceptionSink* xsink);
    //! Returns the poll info of a running race
    DLLLOCAL QoreHashNode* getRacePollInfo(ExceptionSink* xsink) const;
    //! Gives up the attempt with the given index: the peer is told with a CONNECTION_CLOSE if it can be
    DLLLOCAL void removeAttempt(size_t idx);
    //! Gives up all the connection attempts of the race
    DLLLOCAL void releaseAttempts() {
        while (!attempts_.empty()) {
            removeAttempt(attempts_.size() - 1);
        }
    }

    std::unique_ptr<QoreCaresAddrInfoResolver> resolver;
    SimpleRefHolder<QoreSSLCertificate> client_cert;
    SimpleRefHolder<QoreSSLPrivateKey> client_pk;
    std::string host;
    std::string service;
    //! the session is set and released with @ref poll_mtx_ held (setSession(), resetSession()) and read by any thread
    //! (getSession(), isOpen()); a thread that holds poll_mtx_ reads it without session_mtx_, as only such a thread
    //! changes it
    std::shared_ptr<QuicSession> quic_session;
    mutable std::mutex session_mtx_;
    DLLLOCAL void setSession(std::shared_ptr<QuicSession> session) {
        std::lock_guard<std::mutex> lck(session_mtx_);
        quic_session = std::move(session);
    }
    DLLLOCAL void resetSession() {
        std::shared_ptr<QuicSession> old;
        {
            std::lock_guard<std::mutex> lck(session_mtx_);
            old.swap(quic_session);
        }
        // the last reference is released outside the lock
    }
    std::atomic<QCS> qcs_state {QCS::NONE};
    struct sockaddr_storage local_addr_{};
    socklen_t local_addrlen_ = 0;
    struct sockaddr_storage remote_addr_{};
    socklen_t remote_addrlen_ = 0;
    //! Completed stream info; mutable so getOutput() (const) can take it, in any thread: see QorePollOutputLocker
    mutable std::unique_ptr<QuicStreamInfo> cached_stream;

    //! Sets \ref cached_stream; the old one is released without the lock
    DLLLOCAL void setCachedStream(std::unique_ptr<QuicStreamInfo> stream) {
        QorePollOutputLocker ol(this);
        cached_stream.swap(stream);
    }

    uint8_t recv_buf_[QUIC_RECV_BUF_SIZE]{};
    //! Reusable packet batch (avoids per-call heap allocations); used with @ref poll_mtx_ held
    QuicPacketBatch pkt_batch_;
    //! the operation's poll lock: serializes continuePoll(), abort() and migrateConnection() (qore#9552)
    /** abort() can be called by any thread (Http3ClientPollOperationPriv::abort()) and migrateConnection() by an
        application thread (SocketPollOperation::migrateQuicConnection()), while the I/O thread continues the
        operation; all of them use @ref pkt_batch_, the connection attempts and the session.  A send keeps the
        datagrams that it did not send in the batch and removes those it sent after the send system call, so a send
        of another thread in between removed datagrams from a batch that no longer held them.  Taken before the
        socket's lock (sock->priv->m); never taken by a thread that holds that lock
    */
    std::mutex poll_mtx_;
    //! Absolute deadline (ngtcp2 timestamp, ns) for completing the QUIC+TLS
    //! handshake; 0 means disabled. Checked in continuePoll() while in
    //! HANDSHAKE_SEND/HANDSHAKE_RECV; exceeding it raises QUIC-HANDSHAKE-TIMEOUT
    //! so a stalled handshake over UDP fails fast at the configured
    //! connect_timeout instead of silently waiting for the outer request_timeout.
    int64_t handshake_deadline_ns_ = 0;
    int64_t handshake_timeout_ns_ = 0;
    uint16_t port_ = 0;
    int family_ = AF_UNSPEC;
    //! if true, an unbound socket is bound once the remote address is resolved (see the constructor)
    bool bind_unbound_ = false;
    //! address families to try last if the remote host has an address in another family (see @ref race_addrs_)
    std::vector<int> avoid_families_;
    //! The addresses that an unbound socket connects to, in the order of the connection attempts (RFC 8305)
    /** The host name is resolved in all families (unless a family is given), and the addresses are ordered as RFC
        8305 section 4 says: the families alternate, starting with the family of the first address; the addresses in
        a family of @ref avoid_families_ follow the others.  With more than one address, the connection attempts race
        (RFC 8305 section 5): an attempt is started @ref QUIC_HE_CONNECTION_ATTEMPT_DELAY_NS after the previous one,
        or at once when every attempt started has failed; an attempt fails at once on an ICMP refusal while another
        attempt runs or another address is left, and the first attempt whose handshake completes wins.  The
        handshake deadline (connect timeout) applies to the race as a whole.  The attempts make full handshakes,
        without 0-RTT (see createSessionLocked()); a host with a single address keeps 0-RTT.
    */
    std::vector<SocketResolvedAddrInfo> race_addrs_;
    //! true while @ref race_addrs_ has addresses, for getState() in other threads
    std::atomic<bool> racing_ {false};
    //! the index in @ref race_addrs_ of the next address to start an attempt for
    size_t race_next_ = 0;
    //! set if a close of the socket had been recorded when the operation was created (see closeRequested())
    bool close_requested_at_create_ = false;
    //! the time (ngtcp2 timestamp) at which the next attempt is started if an address is left
    int64_t race_next_start_ns_ = 0;
    //! the attempts of the race that run; touched only by the I/O thread (and when the operation is destroyed)
    std::vector<std::unique_ptr<QuicConnectAttempt>> attempts_;
    //! the error of the attempt that got furthest: an error raised after a server was reached (or a refusal by the
    //! sandbox) is preferred to one of an attempt that reached no server (see quic_is_unreached_error())
    std::string race_err_;
    std::string race_desc_;
    //! the exception argument of that error (owned); a refused server certificate carries \c ssl_verify_error in it,
    //! which tells callers that the error is terminal (see http_is_terminal_connection_error())
    QoreValue race_arg_;
    bool race_err_unreached_ = false;
    int race_err_family_ = AF_UNSPEC;
    //! the address family of the remote address once resolved; read from other threads
    std::atomic<int> address_family_{AF_UNSPEC};
    //! set by the I/O thread when the QUIC handshake completes; never cleared (see isHandshakeComplete())
    std::atomic<bool> handshake_completed_{false};

    //! Soft deadline (ngtcp2 timestamp, ns) after which a handshake that has
    //! seen at least one ICMP port-unreachable (ECONNREFUSED on a connected
    //! UDP recv) is failed with QUIC-CONNECT-REFUSED.  Set on the first
    //! ECONNREFUSED in @ref recvAndProcessPacket; checked at the top of
    //! @ref continuePoll, which reads the datagrams queued on the socket
    //! before it fails the handshake, so that a pass made after the deadline
    //! does not fail a handshake whose peer has answered.  0 = no
    //! ECONNREFUSED observed yet.
    //!
    //! Linux rate-limits ICMP destination-unreachable to ~1 per second per
    //! peer, so a "consecutive count" approach can't distinguish a permanently
    //! closed UDP port from a transient bind race — only the first refusal
    //! reliably surfaces.  The grace window (@c QUIC_ECONNREFUSED_GRACE_NS)
    //! preserves resilience to a tight server-startup race while still failing
    //! fast on a closed port: if PTO retransmits manage to handshake within
    //! the window, recvmsg() returns data and we never check this deadline.
    int64_t econnrefused_deadline_ns_ = 0;
    //! The grace period of @ref econnrefused_deadline_ns_, for the error message
    int64_t econnrefused_grace_ns_ = 0;

    //! Number of datagrams this operation produced; see QORE_QUIC_TEST_DROP_CLIENT_DATAGRAMS (debug builds)
    int test_datagram_seq_ = 0;

    //! true if the operation does no more I/O: it failed (see @ref pending_err_) or was ended by endWithoutIo()
    /** Set with @ref poll_mtx_ held; read without it by isOpen()

        An error is kept, and ends the operation, only if a stream is left when it is raised; the same error raised with
        no stream left leaves the operation in the state \c "reading", and its next call goes on
    */
    std::atomic<bool> no_io_{false};
    //! The error of a step that had a completed stream to give, raised when all of them have been given; empty if none
    /** Kept as values, as an exception belongs to the thread that raised it, and the next step can run in another one.
        Used with @ref poll_mtx_ held
    */
    std::string pending_err_;
    //! The description of the error in @ref pending_err_
    std::string pending_desc_;
    //! The argument of the error in @ref pending_err_, referenced
    QoreValue pending_arg_;
    //! Set once QORE_QUIC_TEST_INJECT_ECONNREFUSED has refused the handshake (debug builds)
    bool test_refusal_injected_ = false;


    //! The sandbox that governs the remote address and the bind of an unbound socket, resolved on the thread that
    //! creates the operation
    SimpleRefHolder<QoreSandboxManager> sandbox_manager_;


    //! Opens the not yet open socket as a UDP socket of the given family, which is not bound: connecting it gives it
    //! the local address of the route to the server and a port of its own (qore#9158); the socket's lock must be held
    DLLLOCAL int openUnboundLocked(int family, ExceptionSink* xsink);

    //! Coalesced timer + write + send pending QUIC packets via UDP
    /** The datagrams that are not sent are kept by the session and sent before those written after them
        (QuicSession::sendPackets(), qore#7414).

        @param next_expiry output: next timer expiry for poll timeout; no later than the time to send the datagrams
        kept again after a send that failed with ENOBUFS
        @return 0 on success, also when datagrams are kept after a send that failed with ENOBUFS (every state of the
        operation sends again when it is woken), SOCK_POLLOUT if the socket's buffer is full, -1 on error
    */
    DLLLOCAL int sendPendingPackets(ngtcp2_tstamp& next_expiry, ExceptionSink* xsink);

    //! Receive and process a UDP datagram
    DLLLOCAL int recvAndProcessPacket(ExceptionSink* xsink);

    //! Try to set up HTTP/3 early when 0-RTT TX key is installed
    /** Checks isEarlyDataReady() and sets up HTTP/3 + flushes setup frames.
        @param xsink exception sink
        @return nullptr on success/no-op, poll info hash if SOCK_POLLOUT needed;
                raises exception and returns nullptr on error (check *xsink)
    */
    DLLLOCAL QoreHashNode* trySetupEarlyHttp3(ExceptionSink* xsink);

    DLLLOCAL virtual bool abortNeedsClose() const override {
        return true;  // Client QUIC owns a dedicated UDP socket
    }

    DLLLOCAL bool needsCloseOnComplete() const override {
        // Only close when the QUIC connection is truly terminal (CLOSED).
        // RESPONSE_READY means a single request/response completed — the
        // operation will be re-submitted for subsequent requests on the
        // same connection.  Closing on RESPONSE_READY kills the socket
        // before the next request can be sent.
        return qcs_state == QCS::CLOSED;
    }
};

//! The transmission result of an HTTP/3 response watched with QuicSession::watchResponseSend()
struct QuicResponseSendResult {
    int64_t session_id;
    int64_t stream_id;
    //! true if the response was sent and acknowledged, false if the stream was reset
    bool sent;
};

//! Poll operation for QUIC server: accept connection + read HTTP/3 request
/** Waits for QUIC packets, dispatches to the correct session by DCID,
    creates new sessions for Initial packets, and reads HTTP/3 requests.
    Supports multiple concurrent QUIC connections on a single UDP socket.

    @since %Qore 3.0
*/
class SocketQuicServerPollOperation : public SocketPollSocketOperationBase {
public:
    DLLLOCAL SocketQuicServerPollOperation(ExceptionSink* xsink, QoreSocketObject* sock);

    DLLLOCAL void deref(ExceptionSink* xsink) override {
        if (ROdereference()) {
            qore_socket_poll_claim::release(this);
            poll_state.reset();
            sock->deref(xsink);
            delete this;
        }
    }

    DLLLOCAL virtual bool goalReached() const override {
        return qcs_state == QCS::REQUEST_READY || qcs_state == QCS::HEADERS_READY;
    }

    DLLLOCAL virtual const char* getStateImpl() const override;
    DLLLOCAL virtual QoreValue getOutput() const override;
    DLLLOCAL virtual QoreHashNode* continuePoll(ExceptionSink* xsink) override;

    // NOTE: intentionally does NOT call SocketPollSocketOperationBase::abort() because:
    //  1. The base class closes the socket (abortNeedsClose()), but QUIC uses a shared
    //     UDP socket that must stay open for other sessions
    //  2. poll_state is never used by QUIC operations (QUIC manages its own state)
    //  3. QUIC uses qcs_state, not the base class 'state' member
    DLLLOCAL virtual void abort(ExceptionSink* xsink) override {
        std::vector<std::pair<int64_t, std::shared_ptr<QuicSession>>> sessions_to_cleanup;
        {
            // Hold socket lock for the entire abort to prevent races with
            // concurrent socket destruction (lock ordering: priv->m → quic_sessions_lock)
            AutoLocker al(sock->priv->m);
            int fd = qore_socket_ops(sock->priv->socket).getDescriptor();
            // the server ends the bodies that are being read: a reader must not take the close below for one of the
            // client, also if the operation ends with an error of its own (qore#9817); the readers are woken as by
            // markClosed() below, with the same lock held
            for (auto& [id, session] : sessions_) {
                session->shutdownStreamReads();
            }
            // Graceful QUIC shutdown (nginx pattern, see nginx-1.29.4
            // src/event/quic/ngx_event_quic.c:468-620):
            //   1. Send the frames that wait on each session, such as the
            //      resets of streams (see sendQueuedFrames()).
            //   2. Mark each session as shut down (submitShutdown()).
            //   3. Send CONNECTION_CLOSE (RFC 9000 §10.2) to notify the peer;
            //      without this clients wait for their own idle timeout.
            // All are best-effort: failures are not fatal because the peer
            // may already be gone.
            if (fd >= 0) {
                uint8_t close_buf[1280];
                for (auto& [id, session] : sessions_) {
                    // Step 1: send what the I/O thread has not sent yet, above all the resets of streams: a client
                    // must learn that a request was refused, so that it can send the request again.  The
                    // CONNECTION_CLOSE is written without the frames that wait, and discards them.
                    sendQueuedFrames(fd, *session);
                    // Step 2: no request is accepted any more.  The GOAWAY frame is data of the control stream,
                    // which is not written any more either; the CONNECTION_CLOSE says as much.
                    {
                        ExceptionSink dummy_xsink;
                        session->submitShutdown(&dummy_xsink);
                        dummy_xsink.clear();
                    }
                    // Step 3: build the CONNECTION_CLOSE packet
                    ssize_t close_len = session->writeConnectionClose(
                        close_buf, sizeof(close_buf));
                    if (close_len > 0) {
                        struct sockaddr_storage remote_addr;
                        socklen_t remote_addrlen;
                        session->getRemoteAddrCopy(remote_addr, remote_addrlen);
                        (void)sendto(fd, close_buf, static_cast<size_t>(close_len), 0,
                            reinterpret_cast<const struct sockaddr*>(&remote_addr),
                            remote_addrlen);
                    }
                }
            }
            // Wake handler threads waiting for QUIC stream data/drain
            // BEFORE removing sessions from the socket map.  Also unregister each
            // session's CIDs here and release half-read body InputStreams below:
            // a foreign thread's transient shared_ptr (e.g. cancelQuicStreamRead()
            // during a concurrent service stop) can carry the session past this
            // removal, deferring destruction — and the destructor's CID and
            // InputStream cleanup — to that thread (qore#9115).
            sessions_to_cleanup.reserve(sessions_.size());
            for (auto& [id, session] : sessions_) {
                session->markClosed();
                session->unregisterFromDispatcher();
                sessions_to_cleanup.emplace_back(id, std::move(session));
            }
            sessions_.clear();
            setCachedStream(nullptr);
            qore_socket_poll_claim::releaseLocked(this);
        }
        // Release half-read body InputStream thread assignments outside
        // sock->priv->m before removing sessions from the socket map and
        // dropping our references, so a concurrent Socket::close() still finds
        // each session in quic_sessions and serializes on QuicSession::mtx_
        // until recorded TIDs are released (qore#9115).
        for (auto& [id, session] : sessions_to_cleanup) {
            session->cleanupStreamInputStreams();
            sock->priv->socket->priv->removeQuicSession(id);
        }
    }

    //! Maximum QUIC sessions per server socket, in any state; a higher limit of connections raises it.
    //! Prevents memory exhaustion from a flood of Initial packets;
    //! new connection attempts beyond this limit are silently dropped
    //! (clients will retry or time out).
    static constexpr size_t MAX_QUIC_SERVER_SESSIONS = 10000;

    //! Set headers-only dispatch mode
    /** When true, requests are dispatched as soon as headers are received,
        before the full body arrives.  The handler reads body data incrementally
        via readQuicStreamDataBlock().
    */
    DLLLOCAL void setHeadersOnly(bool v);

    //! Sets the maximum request body size for all sessions (0 = unlimited)
    /** Consistent with Http2Session::setMaxRequestBodySize().
    */
    DLLLOCAL void setMaxRequestBodySize(int64_t size);

    //! Sets the bounds of the response bodies of the sessions as the listener's default (qore#7653)
    /** Applied to the sessions and to those accepted later; see QuicSession::setInputStreamSendBound()
    */
    DLLLOCAL void setInputStreamSendBoundDefault(int64_t min_rate, int64_t window_ms, int64_t stall_ms);

    //! Attaches a shared connection limit counter for accepting new QUIC sessions
    DLLLOCAL void setConnectionLimit(std::shared_ptr<HttpConnectionLimit> limit);

    //! Drains per-session lifecycle events accumulated since the last call
    /** Surfaces, to the H3 server poll operation (and thence the controller),
        the QUIC streams the peer reset and the sessions that closed, so a
        persistent dedicated handler thread bound to a multiplexed connection is
        torn down when its stream is abandoned or its session closes — not only
        on full listener shutdown.  Thread-safe (acquires the socket lock).

        @param resets appended with (session_id, stream_id) for each peer reset
        @param closed appended with session_id for each newly-closed session
        @param send_results appended with the transmission result of each watched response (see
        QuicSession::watchResponseSend()); a result is always taken before the close of its session
        @param released appended with (session_id, stream_id) for each server CONNECT tunnel whose record its
        session released (see QuicSession::takeReleasedServerTunnels(), qore#7802)
    */
    DLLLOCAL void takeSessionLifecycleEvents(std::vector<std::pair<int64_t, int64_t>>& resets,
            std::vector<int64_t>& closed, std::vector<QuicResponseSendResult>& send_results,
            std::vector<std::pair<int64_t, int64_t>>& released) {
        AutoLocker al(sock->priv->m);
        resets.insert(resets.end(), lifecycle_peer_resets_.begin(), lifecycle_peer_resets_.end());
        lifecycle_peer_resets_.clear();
        released.insert(released.end(), lifecycle_released_tunnels_.begin(), lifecycle_released_tunnels_.end());
        lifecycle_released_tunnels_.clear();
        closed.insert(closed.end(), lifecycle_closed_sessions_.begin(), lifecycle_closed_sessions_.end());
        lifecycle_closed_sessions_.clear();
        send_results.insert(send_results.end(), lifecycle_send_results_.begin(), lifecycle_send_results_.end());
        lifecycle_send_results_.clear();
    }

private:
    //! Cached completed stream with session ID and session pointer (for peer address extraction)
    struct CachedStream {
        int64_t session_id;
        std::unique_ptr<QuicStreamInfo> stream;
        std::shared_ptr<QuicSession> session;
        //! true if the stream has only the header of the request; kept here, as the state is not set together with it
        bool only_header;
    };

    //! Local session map — single-threaded working copy used only from the I/O
    //! thread during continuePoll().  This is NOT the authoritative map; the
    //! authoritative map is qore_socket_private::quic_sessions (protected by
    //! quic_sessions_lock).  This copy avoids lock contention in the hot path.
    std::unordered_map<int64_t, std::shared_ptr<QuicSession>> sessions_;

    std::atomic<QCS> qcs_state {QCS::NONE};

    //! Headers-only mode flag
    bool headers_only_ = false;

    //! Maximum request body size (0 = unlimited); propagated to sessions
    int64_t max_request_body_size_ = 0;

    //! the listener's default bounds of the response bodies, propagated to sessions (qore#7653)
    bool send_bound_set_ = false;
    int64_t send_bound_min_rate_ = 0;
    int64_t send_bound_window_ms_ = 0;
    int64_t send_bound_stall_ms_ = 0;

    //! Optional shared connection limit counter (shared with TCP listener when paired)
    std::shared_ptr<HttpConnectionLimit> connection_limit_;

    //! Returns the limit of the sessions in memory, whatever their state (see MAX_QUIC_SERVER_SESSIONS)
    DLLLOCAL size_t getMaxSessions() const;

    //! Logs that a new connection was refused, once in a while if the listener has a connection limit counter
    DLLLOCAL void logConnectionRefused(const char* what, int64_t max, const char* action);

    //! Counts a connection for the listener's limit when its handshake is complete
    /** If the limit is reached, the connection is closed with CONNECTION_REFUSED

        @return true if the connection counts, or if there is no limit counter; false if it was closed
    */
    DLLLOCAL bool acquireConnectionSlot(QuicSession& session);

    //! Completed stream info; mutable so getOutput() (const) can take it, in any thread: see QorePollOutputLocker
    mutable std::unique_ptr<CachedStream> cached_stream_;

    //! Sets \ref cached_stream_; the old one is released without the lock
    DLLLOCAL void setCachedStream(std::unique_ptr<CachedStream> stream) {
        QorePollOutputLocker ol(this);
        cached_stream_.swap(stream);
    }

    //! Sets \ref cached_stream_ to a stream of the session
    DLLLOCAL void setCachedStream(const std::shared_ptr<QuicSession>& session, std::unique_ptr<QuicStreamInfo> stream,
            bool only_header);

    uint8_t recv_buf_[QUIC_RECV_BUF_SIZE]{};
    //! Reusable packet batch (avoids per-call heap allocations)
    QuicPacketBatch pkt_batch_;

    //! Cached local address (from getsockname at construction time)
    //! avoids per-datagram getsockname() syscall
    struct sockaddr_storage local_addr_{};
    socklen_t local_addrlen_ = 0;

    //! The receive errors in a row after which the error is taken for the socket's own
    static constexpr int MAX_RECV_ERRORS = 16;
    //! The receive errors in a row
    int recv_errors_ = 0;

    //! Sends what waits beside the data of the streams, before the session is closed; best effort
    /** See QuicSession::writeQueuedFrames(); called on any thread, with the lock of the socket held.

        @param fd the socket
        @param session the session
    */
    DLLLOCAL void sendQueuedFrames(int fd, QuicSession& session);

    //! Ends a session after an error of its own: tells its client, wakes its waiters, and leaves the other sessions
    /** @param fd the socket, or -1
        @param session the session
        @param err the error, for the log
        @param desc the description of the error, for the log
    */
    DLLLOCAL void endFailedSession(int fd, QuicSession& session, const char* err, const char* desc);

    //! Check for headers-only dispatch during READING state
    /** @param handled set to true if a dispatch occurred
        @return nullptr if goal reached, poll info hash if I/O needed
    */
    DLLLOCAL QoreHashNode* checkHeadersOnlyDispatch(bool& handled, ExceptionSink* xsink);

    //! Coalesced timer + write + send for all sessions in a single pass
    /** Replaces separate processTimers() + sendAllPendingPackets() + getMinExpiry()
        with a single iteration over sessions.
        All sessions share the socket: the datagrams of a session that a send did not send are kept by the session
        (QuicSession::sendPackets()) and sent before any that it writes after them, so that no session's datagrams
        are dropped by another session's write (qore#7414).

        @param min_expiry output: minimum timer expiry across all sessions, no later than the time to send again the
        datagrams kept after a send that failed with ENOBUFS
        @return 0 on success, also when datagrams are kept after a send that failed with ENOBUFS, SOCK_POLLOUT if the
        socket's buffer is full, -1 on error
    */
    DLLLOCAL int processTimersAndSendAll(ngtcp2_tstamp& min_expiry, ExceptionSink* xsink);

    //! Receive and process a UDP datagram (dispatches to correct session)
    DLLLOCAL int recvAndProcessPacket(ExceptionSink* xsink, QuicSession** target_out = nullptr);

    //! Clean up closed sessions (called periodically, not every poll cycle)
    DLLLOCAL void cleanupClosedSessions();

    //! Drains the sessions of a server that stops (qore#5899; called on the I/O thread with the socket lock held)
    /** Sends each session the GOAWAY notice once, and closes (CONNECTION_CLOSE) each session that has no
        request left

        @return true if every session is closed, in which case the operation ends (isDrained())
    */
    DLLLOCAL bool drainSessions();

public:
    //! Returns true if the operation ended because the server drained all its sessions
    DLLLOCAL bool isDrained() const {
        return qcs_state == QCS::CLOSED;
    }

private:

    //! Accumulate peer-reset and session-close events into the lifecycle buffers
    /** Iterates all sessions on the I/O thread (socket lock held), draining each
        session's one-shot peer-reset reports and detecting newly-closed sessions.
        Cheap to fold into the existing per-session passes in continuePoll().
    */
    DLLLOCAL void collectSessionLifecycleEvents();

    //! Reports the close of a session once, and ends what waits for it; sock->priv->m held
    /** The one place for a session that this operation sees closed: its tunnels, its datagrams, the threads that read
        its streams and its InputStreams; does nothing for a session that is open or was reported
    */
    DLLLOCAL void reportSessionClose(int64_t session_id, QuicSession& session);

    //! Per-session lifecycle events accumulated during continuePoll(), drained by
    //! takeSessionLifecycleEvents().  Protected by sock->priv->m.
    std::vector<std::pair<int64_t, int64_t>> lifecycle_peer_resets_;  //!< (session_id, stream_id)
    std::vector<int64_t> lifecycle_closed_sessions_;                  //!< session_ids
    std::vector<QuicResponseSendResult> lifecycle_send_results_;      //!< watched response results
    //! the server CONNECT tunnels whose records their sessions released (qore#7802): (session_id, stream_id)
    std::vector<std::pair<int64_t, int64_t>> lifecycle_released_tunnels_;

    //! Takes the transmission results of watched responses from a session; sock->priv->m held
    DLLLOCAL void collectResponseSendResults(int64_t session_id, QuicSession& session);

    //! Reports the tunnels of a closed session that have got their end already as released; sock->priv->m held
    /** See QuicSession::getEndedServerTunnels()
    */
    DLLLOCAL void collectEndedTunnels(int64_t session_id, const QuicSession& session);

    //! Poll cycle counter for periodic cleanup scheduling
    //! With up to 10K sessions, iterating all sessions every poll cycle is O(n);
    //! running cleanup every CLEANUP_INTERVAL cycles amortizes the cost.
    int cleanup_counter_ = 0;
    static constexpr int CLEANUP_INTERVAL = 100;

    DLLLOCAL virtual bool abortNeedsClose() const override {
        return false;  // UDP is connectionless
    }
};

//! Poll operation to send an HTTP/3 response over QUIC
/** Queues an HTTP/3 response and flushes all pending QUIC packets.

    @since %Qore 3.0
*/
class SocketQuicSendResponsePollOperation : public SocketPollSocketOperationBase {
public:
    DLLLOCAL SocketQuicSendResponsePollOperation(ExceptionSink* xsink, QoreSocketObject* sock,
                                                  int64_t session_id, int64_t stream_id,
                                                  int status_code,
                                                  const QoreHashNode* headers,
                                                  const AbstractQoreNode* body);

    DLLLOCAL void deref(ExceptionSink* xsink) override {
        if (ROdereference()) {
            qore_socket_poll_claim::release(this);
            poll_state.reset();
            sock->deref(xsink);
            delete this;
        }
    }

    DLLLOCAL virtual bool goalReached() const override {
        return qcs_state == QCS::SENT;
    }

    DLLLOCAL virtual const char* getStateImpl() const override;
    DLLLOCAL virtual QoreHashNode* continuePoll(ExceptionSink* xsink) override;

    DLLLOCAL virtual void abort(ExceptionSink* xsink) override {
        // Hold socket lock for the entire abort to prevent races with
        // concurrent socket destruction (lock ordering: priv->m → quic_sessions_lock)
        AutoLocker al(sock->priv->m);
        // Release session reference to allow cleanup if the socket is closed
        quic_session.reset();
        qore_socket_poll_claim::releaseLocked(this);
    }

private:
    std::shared_ptr<QuicSession> quic_session;
    std::atomic<QCS> qcs_state {QCS::NONE};
    int64_t stream_id_ = -1;  //!< HTTP/3 stream ID (for ACK tracking in FLUSHING state)
    int status_code_ = 0;
    qore_http_header_pairs_t header_map_;
    SimpleRefHolder<BinaryNode> body_;

    //! Migration generation snapshot from when SENDING state began.
    /** Compared against the session's current migration_gen_ to detect whether
        a connection migration occurred during this response.  When migration is
        detected, FLUSHING waits for the stream to be fully acknowledged (via
        stream_close callback) before transitioning to SENT, so that ngtcp2 can
        retransmit data lost on the old path.
    */
    uint64_t send_migration_gen_ = 0;

    //! Stored remote peer address for sendto()
    struct sockaddr_storage peer_addr_{};
    socklen_t peer_addrlen_ = 0;

    //! Per-session local address for source IP pinning via sendmsg() cmsg
    /** Distinct from local_addr_ (which is the wildcard from getsockname()
        used for receive-side pktinfo).  This is the actual per-session local
        IP captured at connection creation via pktinfo.
    */
    struct sockaddr_storage send_local_addr_{};
    socklen_t send_local_addrlen_ = 0;

    //! Receive buffer for incoming packets (ACKs)
    uint8_t recv_buf_[QUIC_RECV_BUF_SIZE]{};
    //! Reusable packet batch (avoids per-call heap allocations)
    QuicPacketBatch pkt_batch_;

    //! Cached local address (from getsockname at construction time)
    struct sockaddr_storage local_addr_{};
    socklen_t local_addrlen_ = 0;

    //! Coalesced timer + write + send pending QUIC packets via UDP
    /** The datagrams that are not sent are kept by the session and sent before those written after them
        (QuicSession::sendPackets(), qore#7414).

        @param next_expiry output: next timer expiry for poll timeout; no later than the time to send the datagrams
        kept again after a send that failed with ENOBUFS
        @return 0 on success, SOCK_POLLOUT if the socket's buffer is full, QUIC_SEND_BACKOFF if datagrams are kept
        after a send that failed with ENOBUFS, -1 on error
    */
    DLLLOCAL int sendPendingPackets(ngtcp2_tstamp& next_expiry, ExceptionSink* xsink);

    //! Receive and process incoming packets (ACKs for flow control)
    DLLLOCAL int recvAndProcessPackets(ExceptionSink* xsink);

    DLLLOCAL virtual bool abortNeedsClose() const override {
        return false;  // UDP is connectionless
    }
};

//! Streaming states for QUIC streaming response poll operation
enum class QCS_SS : int {
    SUBMIT_HEADERS = 0, //!< submitting response headers
    READ_CHUNK = 1,     //!< reading a chunk from InputStream
    SEND_CHUNK = 2,     //!< sending chunk data to QuicSession
    FLUSH = 3,          //!< flushing QUIC packets to the network
    RECV_ACK = 4,       //!< waiting for ACKs (backpressure)
    DONE = 5,           //!< streaming complete
};

//! Poll operation for sending an HTTP/3 streaming response via InputStream
/** Reads chunks from an InputStream and sends them incrementally over a QUIC
    stream using the deferred data reader mechanism (NGHTTP3_ERR_WOULDBLOCK /
    nghttp3_conn_resume_stream).

    State machine:
    QCS_SS_READ_CHUNK -> QCS_SS_SEND_CHUNK -> QCS_SS_FLUSH -> (loop or QCS_SS_DONE)
                                                  |
                                            QCS_SS_RECV_ACK (backpressure/flow control)

    @since %Qore 3.0
*/
class SocketQuicSendStreamingResponsePollOperation final : public SocketPollSocketOperationBase,
        public QorePollOperationValues {
public:
    DLLLOCAL SocketQuicSendStreamingResponsePollOperation(ExceptionSink* xsink, QoreSocketObject* sock,
                                                           int64_t session_id, int64_t stream_id,
                                                           int status_code,
                                                           const QoreHashNode* headers,
                                                           InputStream* input_stream,
                                                           QoreObject* input_stream_obj,
                                                           int64 chunk_size = 16384);

    DLLLOCAL void deref(ExceptionSink* xsink) override {
        if (ROdereference()) {
            poll_state.reset();
            if (input_stream) {
                stream_claim.release(*input_stream, xsink);
            }
            input_stream_obj.release(xsink);
            endRateWaitOnRelease();
            // If destroyed without abort() (e.g. owner cancellation), clean up
            // the stream and clear non-block tracking
            if (quic_session && ss_state != QCS_SS::DONE) {
                ExceptionSink cancel_xsink;
                qore_socket_object_private(sock).cancelQuicStreamAsync(session_id, stream_id, &cancel_xsink);
                cancel_xsink.clear();
            }
            quic_session.reset();
            // set_non_block is tested under the socket's lock (qore#8298)
            qore_socket_poll_claim::release(this);
            sock->deref(xsink);
            delete this;
        }
    }

    DLLLOCAL virtual bool goalReached() const override {
        return ss_state == QCS_SS::DONE;
    }

    DLLLOCAL virtual const char* getStateImpl() const override;
    DLLLOCAL virtual QoreHashNode* continuePoll(ExceptionSink* xsink) override;

    //! True once after the response made progress while the connection's bounds are set: the controller's timeout
    //! then bounds the time without progress, and the connection's minimum rate the progress (qore#7280)
    DLLLOCAL virtual bool renewsTimeout() override {
        bool rv = timeout_renewal;
        timeout_renewal = false;
        return rv;
    }

    DLLLOCAL virtual void abort(ExceptionSink* xsink) override {
        // Release InputStream thread affinity and references
        if (input_stream) {
            stream_claim.release(*input_stream, xsink);
        }
        input_stream = nullptr;
        input_stream_obj.release(xsink);
        current_chunk = nullptr;
        endRateWaitOnRelease();
        // Cancel the stream through the socket's async-aware cancellation path.
        if (quic_session) {
            // the stream of an inherited session is the parent process's (qore#10143)
            if (!quic_session->isInherited()) {
                ExceptionSink cancel_xsink;
                qore_socket_object_private(sock).cancelQuicStreamAsync(session_id, stream_id, &cancel_xsink);
                cancel_xsink.clear();
            }
            quic_session.reset();
        }
        {
            AutoLocker al(sock->priv->m);
            qore_socket_poll_claim::releaseLocked(this);
        }
    }

    //! gives the object of the stream (qore#9732)
    DLLLOCAL int getValuesForCheck(QoreListNode& values) const override {
        return input_stream_obj.getValuesForCheck(values);
    }

private:
    //! Continues the operation; see continuePoll()
    DLLLOCAL QoreHashNode* continuePollIntern(ExceptionSink* xsink);
    std::shared_ptr<QuicSession> quic_session;
    int64_t session_id = -1;
    int64_t stream_id = -1;
    int status_code = 0;
    qore_http_header_pairs_t header_map;
    QCS_SS ss_state = QCS_SS::SUBMIT_HEADERS;

    //! InputStream fields
    SimpleRefHolder<InputStream> input_stream;
    PollOperationStreamObject input_stream_obj;  //!< Strong ref to InputStream QoreObject (prevents GC)
    int64 chunk_size;
    bool eof = false;
    bool is_pollable;
    PollOperationStreamClaim stream_claim;
    int stream_fd = -1;
    SimpleRefHolder<BinaryNode> current_chunk;
    //! the bytes read from the InputStream
    uint64_t bytes_read = 0;
    //! true while the operation is registered with the session as a send that waits for the client (qore#7280)
    bool rate_waiting = false;
    //! set when the response made progress, for renewsTimeout()
    bool timeout_renewal = false;
    //! the progress of the response at the last check: the bytes of the stream that the client has acknowledged and
    //! the bytes read from the InputStream
    uint64_t last_progress = 0;

    //! Applies the connection's bounds to a poll for the client: returns @p rv, or nullptr after ending the response
    //! for the connection's minimum rate (qore#7280); called with the socket's lock held, on the I/O thread
    DLLLOCAL QoreHashNode* waitForClient(QoreHashNode* rv, ExceptionSink* xsink);
    //! Ends the operation's wait for the client; returns true if the connection was found below its minimum rate
    //! while the operation waited; called on the I/O thread
    DLLLOCAL bool endClientWait();
    //! Cancels the stream and raises STREAM-SEND-TIMEOUT for the connection's minimum rate; called with the socket's
    //! lock held
    DLLLOCAL void endForRate(ExceptionSink* xsink);
    //! Ends the operation's wait for the client without a verdict when it is aborted or released
    DLLLOCAL void endRateWaitOnRelease();
    //! Records the response's progress for renewsTimeout() while the connection's bounds are set
    DLLLOCAL void checkProgress();

    //! Stored remote peer address for sendto()
    struct sockaddr_storage peer_addr_{};
    socklen_t peer_addrlen_ = 0;

    //! Per-session local address for source IP pinning via sendmsg() cmsg
    /** Distinct from local_addr_ (which is the wildcard from getsockname()
        used for receive-side pktinfo).  This is the actual per-session local
        IP captured at connection creation via pktinfo.
    */
    struct sockaddr_storage send_local_addr_{};
    socklen_t send_local_addrlen_ = 0;

    //! Receive buffer for incoming packets (ACKs)
    uint8_t recv_buf_[QUIC_RECV_BUF_SIZE]{};
    //! Reusable packet batch (avoids per-call heap allocations)
    QuicPacketBatch pkt_batch_;

    //! Cached local address (from getsockname at construction time)
    struct sockaddr_storage local_addr_{};
    socklen_t local_addrlen_ = 0;

    //! Coalesced timer + write + send pending QUIC packets via UDP
    /** The datagrams that are not sent are kept by the session and sent before those written after them
        (QuicSession::sendPackets(), qore#7414).

        @param next_expiry output: next timer expiry for poll timeout; no later than the time to send the datagrams
        kept again after a send that failed with ENOBUFS
        @return 0 on success, SOCK_POLLOUT if the socket's buffer is full, QUIC_SEND_BACKOFF if datagrams are kept
        after a send that failed with ENOBUFS, -1 on error
    */
    DLLLOCAL int sendPendingPackets(ngtcp2_tstamp& next_expiry, ExceptionSink* xsink);

    //! Receive and process incoming packets (ACKs for flow control)
    DLLLOCAL int recvAndProcessPackets(ExceptionSink* xsink);

    DLLLOCAL virtual bool abortNeedsClose() const override {
        return false;  // UDP is connectionless
    }
};

DLLLOCAL QoreClass* initSocketPollOperationClass(QoreNamespace& qorens);

#endif // _QORE_CLASS_SOCKETPOLLOPERATION_H
